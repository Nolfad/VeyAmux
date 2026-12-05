#include "StartMusic.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}
#include <pulse/simple.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>

namespace veyamux {

namespace {
constexpr double kVolume = 0.10;     // never louder than 10 %
constexpr double kFadeIn = 3.0;      // the track's first seconds
constexpr double kResumeFade = 0.8;  // back from a pause

struct Mem { const std::string* d; int64_t pos = 0; };
int readMem(void* o, uint8_t* buf, int size) {
    Mem* m = static_cast<Mem*>(o);
    const int64_t left = int64_t(m->d->size()) - m->pos;
    if (left <= 0) return AVERROR_EOF;
    const int n = int(std::min<int64_t>(size, left));
    std::memcpy(buf, m->d->data() + m->pos, size_t(n));
    m->pos += n;
    return n;
}
int64_t seekMem(void* o, int64_t off, int whence) {
    Mem* m = static_cast<Mem*>(o);
    if (whence == AVSEEK_SIZE) return int64_t(m->d->size());
    whence &= ~AVSEEK_FORCE;
    const int64_t base = whence == SEEK_CUR ? m->pos : whence == SEEK_END ? int64_t(m->d->size()) : 0;
    m->pos = std::clamp<int64_t>(base + off, 0, int64_t(m->d->size()));
    return m->pos;
}
}  // namespace

StartMusic::StartMusic(std::string opusFile) : data_(std::move(opusFile)) {}

StartMusic::~StartMusic() {
    quit_ = true;
    if (thread_.joinable()) thread_.join();
}

void StartMusic::setPlaying(bool on) {
    if (on == playing_.load()) return;
    playing_ = on;
    if (on && !thread_.joinable() && !data_.empty()) thread_ = std::thread([this] { run(); });
}

void StartMusic::setSink(const std::string& sink) {
    { std::lock_guard l(sinkM_); sink_ = sink; }
    ++sinkGen_;
}

void StartMusic::run() {
    constexpr int rate = 48000;
    pa_simple* out = nullptr;
    int outGen = -1;
    auto openOut = [&] {
        if (out) { pa_simple_free(out); out = nullptr; }
        pa_sample_spec ss{PA_SAMPLE_FLOAT32LE, rate, 2};
        pa_buffer_attr a{};
        a.maxlength = uint32_t(-1); a.prebuf = uint32_t(-1); a.minreq = uint32_t(-1); a.fragsize = uint32_t(-1);
        a.tlength = uint32_t(pa_usec_to_bytes(150000, &ss));   // (a pause is heard within 0.15 s)
        std::string sink;
        { std::lock_guard l(sinkM_); sink = sink_; }
        outGen = sinkGen_;
        int err = 0;
        out = pa_simple_new(nullptr, "VeyAmux", PA_STREAM_PLAYBACK, sink.empty() ? nullptr : sink.c_str(), "start music", &ss, nullptr, &a, &err);
        if (!out && !sink.empty()) out = pa_simple_new(nullptr, "VeyAmux", PA_STREAM_PLAYBACK, nullptr, "start music", &ss, nullptr, &a, &err);
        if (!out) std::fprintf(stderr, "Start music: no sound output\n");
    };

    while (!quit_) {   // one pass of the track; looped
        Mem mem{&data_};
        const int ioSize = 32768;
        uint8_t* ioBuf = static_cast<uint8_t*>(av_malloc(ioSize));
        AVIOContext* io = avio_alloc_context(ioBuf, ioSize, 0, &mem, readMem, nullptr, seekMem);
        AVFormatContext* fmt = avformat_alloc_context();
        fmt->pb = io;
        AVCodecContext* dec = nullptr;
        SwrContext* swr = nullptr;
        bool ok = avformat_open_input(&fmt, nullptr, nullptr, nullptr) == 0 && avformat_find_stream_info(fmt, nullptr) >= 0;
        int si = ok ? av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0) : -1;
        if (si >= 0) {
            const AVCodec* c = avcodec_find_decoder(fmt->streams[si]->codecpar->codec_id);
            dec = c ? avcodec_alloc_context3(c) : nullptr;
            ok = dec && avcodec_parameters_to_context(dec, fmt->streams[si]->codecpar) >= 0 && avcodec_open2(dec, c, nullptr) == 0;
            AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
            ok = ok && swr_alloc_set_opts2(&swr, &stereo, AV_SAMPLE_FMT_FLT, rate, &dec->ch_layout, dec->sample_fmt, dec->sample_rate, 0, nullptr) == 0 &&
                 swr_init(swr) == 0;
        } else ok = false;
        if (!ok) {
            std::fprintf(stderr, "Start music: the track could not be read\n");
            quit_ = true;
        }
        AVPacket* pkt = av_packet_alloc();
        AVFrame* frame = av_frame_alloc();
        std::vector<float> buf;
        int64_t played = 0;            // samples of this pass
        double resumeAt = -1;          // (seconds into the pass) a fade from a pause, or -1
        bool wasPlaying = true;
        while (ok && !quit_) {
            if (!playing_) {
                if (out && wasPlaying) pa_simple_flush(out, nullptr);
                wasPlaying = false;
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                continue;
            }
            if (!wasPlaying) { wasPlaying = true; resumeAt = double(played) / rate; }
            if (!out || outGen != sinkGen_) openOut();
            if (!out) { std::this_thread::sleep_for(std::chrono::milliseconds(500)); continue; }
            if (av_read_frame(fmt, pkt) < 0) break;   // the end: next pass
            if (pkt->stream_index != si || avcodec_send_packet(dec, pkt) < 0) { av_packet_unref(pkt); continue; }
            av_packet_unref(pkt);
            while (avcodec_receive_frame(dec, frame) == 0) {
                const int max = swr_get_out_samples(swr, frame->nb_samples);
                buf.resize(size_t(std::max(max, 0)) * 2);
                uint8_t* o = reinterpret_cast<uint8_t*>(buf.data());
                const int n = swr_convert(swr, &o, max, const_cast<const uint8_t**>(frame->extended_data), frame->nb_samples);
                av_frame_unref(frame);
                if (n <= 0) continue;
                for (int i = 0; i < n; ++i) {
                    const double t = double(played + i) / rate;
                    double g = kVolume * std::min(1.0, t / kFadeIn);
                    if (resumeAt >= 0) g *= std::min(1.0, (t - resumeAt) / kResumeFade);
                    buf[size_t(i) * 2] = float(buf[size_t(i) * 2] * g);
                    buf[size_t(i) * 2 + 1] = float(buf[size_t(i) * 2 + 1] * g);
                }
                played += n;
                if (resumeAt >= 0 && double(played) / rate - resumeAt > kResumeFade) resumeAt = -1;
                int err = 0;
                if (pa_simple_write(out, buf.data(), size_t(n) * 2 * sizeof(float), &err) < 0) { pa_simple_free(out); out = nullptr; }
                if (!playing_ || quit_) break;
            }
        }
        av_frame_free(&frame);
        av_packet_free(&pkt);
        swr_free(&swr);
        avcodec_free_context(&dec);
        avformat_close_input(&fmt);
        if (io) { av_freep(&io->buffer); avio_context_free(&io); }
    }
    if (out) pa_simple_free(out);
}

}  // namespace veyamux

// VeyAmux for Linux: DualSense adaptive triggers and haptics for Remote Play (see DualSense.h).
#include "DualSense.h"
#include "PulseDevices.h"

#include <pulse/simple.h>

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <dirent.h>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace veyamux::dualsense {

namespace {

struct Device {
    std::string path;   // /dev/hidrawN
    bool bluetooth = false;
};

// every DualSense (054c:0ce6) and DualSense Edge (054c:0df2) hidraw device, from sysfs
std::vector<Device> devices() {
    std::vector<Device> out;
    DIR* d = opendir("/sys/class/hidraw");
    if (!d) return out;
    while (dirent* e = readdir(d)) {
        if (std::strncmp(e->d_name, "hidraw", 6) != 0) continue;
        const std::string ue = std::string("/sys/class/hidraw/") + e->d_name + "/device/uevent";
        FILE* f = std::fopen(ue.c_str(), "r");
        if (!f) continue;
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            unsigned bus = 0, vendor = 0, product = 0;
            if (std::sscanf(line, "HID_ID=%x:%x:%x", &bus, &vendor, &product) != 3) continue;
            if (vendor == 0x054c && (product == 0x0ce6 || product == 0x0df2))
                out.push_back({std::string("/dev/") + e->d_name, bus == 0x0005});
            break;
        }
        std::fclose(f);
    }
    closedir(d);
    return out;
}

// CRC-32 (zlib's) for the Bluetooth output report
uint32_t crc32(uint32_t crc, const uint8_t* p, size_t n) {
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

std::mutex g_writeM;
uint8_t g_btSeq = 0;
bool g_warned = false;

// the 47-byte common part of the output report: only the trigger effects are marked valid
void writeTriggers(uint8_t typeL, const uint8_t* left, uint8_t typeR, const uint8_t* right) {
    uint8_t common[47]{};
    common[0] = 0x04 | 0x08;   // valid: right and left trigger effect
    common[10] = typeR;
    std::memcpy(common + 11, right, 10);
    common[21] = typeL;
    std::memcpy(common + 22, left, 10);
    std::lock_guard l(g_writeM);
    for (const Device& d : devices()) {
        const int fd = ::open(d.path.c_str(), O_WRONLY | O_CLOEXEC | O_NONBLOCK);
        if (fd < 0) {
            if (!g_warned) { std::fprintf(stderr, "DualSense: cannot write %s (no access): no adaptive triggers\n", d.path.c_str()); g_warned = true; }
            continue;
        }
        ssize_t r;
        if (d.bluetooth) {
            uint8_t rep[78]{};
            rep[0] = 0x31;
            rep[1] = uint8_t((g_btSeq++ & 0x0f) << 4);
            rep[2] = 0x10;
            std::memcpy(rep + 3, common, sizeof common);
            const uint8_t seed = 0xa2;
            const uint32_t c = crc32(crc32(0, &seed, 1), rep, 74);
            rep[74] = uint8_t(c); rep[75] = uint8_t(c >> 8); rep[76] = uint8_t(c >> 16); rep[77] = uint8_t(c >> 24);
            r = ::write(fd, rep, sizeof rep);
        } else {
            uint8_t rep[63]{};
            rep[0] = 0x02;
            std::memcpy(rep + 1, common, sizeof common);
            r = ::write(fd, rep, sizeof rep);
        }
        (void)r;
        ::close(fd);
    }
}

} // namespace

bool connected() { return !devices().empty(); }

void setTriggers(uint8_t typeLeft, const uint8_t* left, uint8_t typeRight, const uint8_t* right) {
    writeTriggers(typeLeft, left, typeRight, right);
}

void clearTriggers() {
    const uint8_t zero[10]{};
    writeTriggers(0x05, zero, 0x05, zero);   // 0x05: no effect (chiaki-ng's clear)
}

// ------------------------------------------------------------------ haptics

struct Haptics::Impl {
    std::function<void(int, int)> rumble;
    std::mutex m;
    std::condition_variable cv;
    std::deque<std::vector<int16_t>> queue;   // frames already resampled: 4 channels, 48 kHz
    bool quit = false;
    std::atomic<int> mode{0};                 // 0 finding the sound card, 1 sound, 2 rumble
    bool forceRumble = false;
    double gain = 1.0;
    std::thread worker;
    int16_t lastL = 0, lastR = 0;             // the previous input sample (for the interpolation)
    int rumbleL = 0, rumbleR = 0;             // the last rumble sent

    void run() {
        const std::string sink = forceRumble ? std::string() : pulse::dualSenseHapticSink(3000);
        pa_simple* out = nullptr;
        if (!sink.empty()) {
            pa_sample_spec ss{PA_SAMPLE_S16LE, 48000, 4};
            pa_channel_map map;
            pa_channel_map_init(&map);
            map.channels = 4;
            map.map[0] = PA_CHANNEL_POSITION_FRONT_LEFT; map.map[1] = PA_CHANNEL_POSITION_FRONT_RIGHT;
            map.map[2] = PA_CHANNEL_POSITION_REAR_LEFT; map.map[3] = PA_CHANNEL_POSITION_REAR_RIGHT;
            pa_buffer_attr a{};
            a.maxlength = uint32_t(-1); a.prebuf = uint32_t(-1); a.minreq = uint32_t(-1); a.fragsize = uint32_t(-1);
            a.tlength = 48000 * 4 * 2 * 30 / 1000;   // about 30 ms: haptics late are worse than none
            int err = 0;
            out = pa_simple_new(nullptr, "VeyAmux", PA_STREAM_PLAYBACK, sink.c_str(), "DualSense haptics", &ss, &map, &a, &err);
        }
        std::fprintf(stderr, "DualSense haptics: %s\n", out ? ("on the controller's sound card " + sink).c_str() : "as rumble");
        mode = out ? 1 : 2;
        std::unique_lock l(m);
        while (!quit) {
            cv.wait(l, [&] { return quit || !queue.empty(); });
            if (quit) break;
            std::vector<int16_t> f = std::move(queue.front());
            queue.pop_front();
            l.unlock();
            int err = 0;
            if (out && pa_simple_write(out, f.data(), f.size() * sizeof(int16_t), &err) < 0) {
                pa_simple_free(out);
                out = nullptr;
                mode = 2;   // the controller was unplugged: carry on as rumble
            }
            l.lock();
        }
        l.unlock();
        if (out) pa_simple_free(out);
    }

    // chiaki-ng's "haptics as rumble": the mean amplitude of each side, ignored below a threshold
    void asRumble(const int16_t* s, size_t n) {
        uint32_t sl = 0, sr = 0;
        for (size_t i = 0; i < n; ++i) { sl += uint32_t(std::abs(int(s[2 * i]))) * 2; sr += uint32_t(std::abs(int(s[2 * i + 1]))) * 2; }
        uint32_t l = n ? sl / n : 0, r = n ? sr / n : 0;
        if (l < 100) l = 0;
        if (r < 100) r = 0;
        const int lo = l ? std::clamp(int(l >> 8), 2, 255) : 0, hi = r ? std::clamp(int(r >> 8), 2, 255) : 0;
        // only on a real change (each one is an ioctl on the controller); silence after a buzz stops it
        if ((lo == 0) != (rumbleL == 0) || (hi == 0) != (rumbleR == 0) || std::abs(lo - rumbleL) >= 8 || std::abs(hi - rumbleR) >= 8) {
            rumbleL = lo; rumbleR = hi;
            if (rumble) rumble(lo, hi);
        }
    }
};

Haptics::Haptics(std::function<void(int, int)> rumble, bool asRumble, double gain) : p_(std::make_unique<Impl>()) {
    p_->rumble = std::move(rumble);
    p_->forceRumble = asRumble;
    p_->gain = std::clamp(gain, 0.0, 1.0);
    p_->worker = std::thread([p = p_.get()] { p->run(); });
}

Haptics::~Haptics() {
    { std::lock_guard l(p_->m); p_->quit = true; }
    p_->cv.notify_all();
    if (p_->worker.joinable()) p_->worker.join();
    if ((p_->rumbleL || p_->rumbleR) && p_->rumble) p_->rumble(0, 0);
}

void Haptics::push(const uint8_t* buf, size_t size) {
    if (!buf || size < 4 || size % 4) return;
    const size_t n = size / 4;
    std::vector<int16_t> in(n * 2);
    std::memcpy(in.data(), buf, n * 4);
    if (p_->gain < 0.999) for (int16_t& v : in) v = int16_t(std::lround(v * p_->gain));
    const int mode = p_->mode;
    if (mode == 2) { p_->asRumble(in.data(), n); return; }
    if (mode == 0) return;   // still looking for the sound card (a moment at the start)
    // 3000 -> 48000 Hz, linear, into channels 3 and 4
    std::vector<int16_t> out(n * 16 * 4, 0);
    for (size_t i = 0; i < n; ++i) {
        const int l0 = i ? in[2 * (i - 1)] : p_->lastL, r0 = i ? in[2 * (i - 1) + 1] : p_->lastR;
        const int l1 = in[2 * i], r1 = in[2 * i + 1];
        for (int k = 0; k < 16; ++k) {
            int16_t* o = &out[(i * 16 + size_t(k)) * 4];
            o[2] = int16_t(l0 + (l1 - l0) * (k + 1) / 16);
            o[3] = int16_t(r0 + (r1 - r0) * (k + 1) / 16);
        }
    }
    p_->lastL = in[2 * (n - 1)];
    p_->lastR = in[2 * (n - 1) + 1];
    {
        std::lock_guard l(p_->m);
        if (p_->queue.size() > 6) p_->queue.clear();   // fell behind (a network stall): drop, never lag
        p_->queue.push_back(std::move(out));
    }
    p_->cv.notify_one();
}

} // namespace veyamux::dualsense

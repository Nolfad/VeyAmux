// VeyAmux for Linux: Xbox Cloud Gaming through ungoogled-chromium with Better xCloud (see Xcloud.h).
// The WebSocket here is the minimum RFC 6455 needs for one local client: the upgrade, masked frames in, unmasked text
// frames out, ping, close.
#include "Xcloud.h"
#include "CaptureSource.h"

#include <openssl/evp.h>
#include <openssl/rand.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace veyamux::xcloud {

namespace {

// Binary messages from the bridge (little endian):
//   video: u8 1, u8 format, u16 0, u32 width, u32 height, then the planes (I420: Y, U, V tightly packed; NV12: Y, UV;
//          RGBA / BGRA / RGBX / BGRX: one plane of width * 4)
//   audio: u8 2, u8 channels, u16 0, u32 sample rate, u32 frames, then int16 interleaved
enum Fmt : uint8_t { I420 = 1, NV12 = 2, RGBA = 3, BGRA = 4, RGBX = 5, BGRX = 6 };

struct Server {
    std::mutex m;
    int listenFd = -1;
    int clientFd = -1;
    std::string token;
    std::thread thread;
    std::atomic<bool> quit{false};
    std::mutex sendM;   // writes to the client
};
Server g_srv;

std::mutex g_activeM;
Stream::Impl* g_active = nullptr;
std::mutex g_cbM;
std::function<void(int, int)> g_rumble;
std::function<void(const std::string&)> g_state;
std::atomic<bool> g_everConnected{false};
std::atomic<bool> g_firstPicture{false};
std::mutex g_padM;
std::string g_lastPad;   // the controller's last state sent (only changes are sent; a new connection gets it again)
void sendText(int fd, const std::string& s);
std::atomic<uint64_t> g_bytes{0};

bool readAll(int fd, void* buf, size_t n) {
    auto* p = static_cast<uint8_t*>(buf);
    while (n) {
        const ssize_t r = ::recv(fd, p, n, 0);
        if (r <= 0) return false;
        p += r;
        n -= size_t(r);
    }
    return true;
}
bool writeAll(int fd, const void* buf, size_t n) {
    auto* p = static_cast<const uint8_t*>(buf);
    while (n) {
        const ssize_t r = ::send(fd, p, n, MSG_NOSIGNAL);
        if (r <= 0) return false;
        p += r;
        n -= size_t(r);
    }
    return true;
}
std::string base64(const unsigned char* d, int n) {
    std::string out(size_t(4 * ((n + 2) / 3)) + 1, '\0');
    const int len = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(out.data()), d, n);
    out.resize(size_t(len));
    return out;
}
void sendText(int fd, const std::string& s) {
    std::vector<uint8_t> f;
    f.push_back(0x81);
    if (s.size() < 126) f.push_back(uint8_t(s.size()));
    else { f.push_back(126); f.push_back(uint8_t(s.size() >> 8)); f.push_back(uint8_t(s.size())); }
    f.insert(f.end(), s.begin(), s.end());
    writeAll(fd, f.data(), f.size());
}

} // namespace

struct Stream::Impl {
    bool web = false;   // "web:" (a streaming service), not Xbox Cloud
    std::mutex m;
    std::condition_variable cv;
    RawFrame latest, spare;
    bool fresh = false, failed = false, connected = false;
    std::string failReason;
    int w = 1920, h = 1080;
    uint8_t fmt = 0;
    std::mutex audioM;
    std::deque<int16_t> audio;

    void fail(const std::string& why) {
        std::lock_guard l(m);
        if (!failed) { failed = true; failReason = why; }
        cv.notify_all();
    }

    void video(const uint8_t* d, size_t n) {
        if (n < 12) return;
        const uint8_t f0 = d[1];
        uint32_t w0, h0;
        std::memcpy(&w0, d + 4, 4);
        std::memcpy(&h0, d + 8, 4);
        d += 12;
        n -= 12;
        if (!w0 || !h0 || w0 > 7680 || h0 > 4320) return;
        const size_t px = size_t(w0) * h0;
        RawFrame f;
        { std::lock_guard l(m); f.data.swap(spare.data); }
        f.w = int(w0) & ~1;
        f.h = int(h0) & ~1;
        if (f0 == I420 || f0 == NV12) {
            const size_t cw = (w0 + 1) / 2, ch = (h0 + 1) / 2;
            if (n < px + 2 * cw * ch) return;
            f.fmt = RawFrame::NV12;
            f.stride = f.w;
            f.data.resize(size_t(f.w) * f.h * 3 / 2);
            for (int r = 0; r < f.h; ++r) std::memcpy(f.data.data() + size_t(r) * f.w, d + size_t(r) * w0, size_t(f.w));
            uint8_t* uv = f.data.data() + size_t(f.w) * f.h;
            if (f0 == NV12) {
                for (int r = 0; r < f.h / 2; ++r) std::memcpy(uv + size_t(r) * f.w, d + px + size_t(r) * cw * 2, size_t(f.w));
            } else {
                const uint8_t* u = d + px;
                const uint8_t* v = u + cw * ch;
                for (int r = 0; r < f.h / 2; ++r) {
                    uint8_t* o = uv + size_t(r) * f.w;
                    const uint8_t* ur = u + size_t(r) * cw;
                    const uint8_t* vr = v + size_t(r) * cw;
                    for (int x = 0; x < f.w / 2; ++x) { o[2 * x] = ur[x]; o[2 * x + 1] = vr[x]; }
                }
            }
        } else if (f0 >= RGBA && f0 <= BGRX) {
            if (n < px * 4) return;
            f.fmt = RawFrame::RGBA;
            f.stride = f.w * 4;
            f.data.resize(size_t(f.w) * f.h * 4);
            const bool bgr = f0 == BGRA || f0 == BGRX;
            for (int r = 0; r < f.h; ++r) {
                const uint8_t* s = d + size_t(r) * w0 * 4;
                uint8_t* o = f.data.data() + size_t(r) * f.stride;
                if (!bgr) { std::memcpy(o, s, size_t(f.w) * 4); }
                else for (int x = 0; x < f.w; ++x) { o[4 * x] = s[4 * x + 2]; o[4 * x + 1] = s[4 * x + 1]; o[4 * x + 2] = s[4 * x]; o[4 * x + 3] = 255; }
                if (f0 == RGBX || f0 == BGRX) for (int x = 0; x < f.w; ++x) o[4 * x + 3] = 255;
            }
        } else {
            return;
        }
        f.captured = std::chrono::steady_clock::now();
        if (!g_firstPicture.exchange(true)) std::fprintf(stderr, "xcloud: first picture %dx%d (format %d)\n", f.w, f.h, int(f0));
        std::lock_guard l(m);
        w = f.w; h = f.h; fmt = f0;
        std::swap(latest, f);
        if (f.data.capacity() > spare.data.capacity()) spare.data.swap(f.data);
        fresh = true;
        cv.notify_all();
    }

    void sound(const uint8_t* d, size_t n) {
        if (n < 12) return;
        const int ch = std::max(1, int(d[1]));
        uint32_t rate, frames;
        std::memcpy(&rate, d + 4, 4);
        std::memcpy(&frames, d + 8, 4);
        if (rate != 48000 || n < 12 + size_t(frames) * ch * 2) return;   // xCloud's WebRTC sound is 48 kHz
        const auto* s = reinterpret_cast<const int16_t*>(d + 12);
        std::lock_guard l(audioM);
        for (uint32_t i = 0; i < frames; ++i) {
            audio.push_back(s[i * ch]);
            audio.push_back(s[i * ch + (ch > 1 ? 1 : 0)]);
        }
        while (audio.size() > 48000 / 5 * 2) audio.pop_front();   // never more than 200 ms behind
    }
};

namespace {

void deliver(const std::vector<uint8_t>& msg, bool binary) {
    g_bytes += msg.size();
    // the page's state and the sign-in window's "signed in": also without a stream
    if (!binary) {
        const std::string t(msg.begin(), msg.end());
        if (t.find("\"state\":") != std::string::npos || t.find("\"signedIn\":") != std::string::npos || t.find("\"event\":") != std::string::npos ||
            t.find("\"needSignIn\":") != std::string::npos || t.find("\"psnRedirect\":") != std::string::npos) {
            std::function<void(const std::string&)> cb;
            { std::lock_guard c(g_cbM); cb = g_state; }
            if (cb) cb(t);
            return;
        }
    }
    std::lock_guard l(g_activeM);
    Stream::Impl* s = g_active;
    if (!s) return;
    if (binary && !msg.empty() && msg[0] == 1) s->video(msg.data(), msg.size());
    else if (binary && !msg.empty() && msg[0] == 2) s->sound(msg.data(), msg.size());
    else if (!binary) {
        const std::string t(msg.begin(), msg.end());
        // {"rumble":[strong,weak,ms]} - strong / weak 0..1
        if (const size_t p = t.find("\"rumble\":["); p != std::string::npos) {
            // (from_chars: not the locale's decimal comma, as sscanf's %lf would be)
            double a = 0, b = 0;
            const char* q = t.c_str() + p + 10;
            const char* end = t.c_str() + t.size();
            auto r1 = std::from_chars(q, end, a);
            auto r2 = r1.ec == std::errc() && r1.ptr < end && *r1.ptr == ',' ? std::from_chars(r1.ptr + 1, end, b) : std::from_chars_result{r1.ptr, std::errc::invalid_argument};
            if (r1.ec == std::errc() && r2.ec == std::errc()) {
                std::function<void(int, int)> cb;
                { std::lock_guard c(g_cbM); cb = g_rumble; }
                if (cb) cb(int(std::lround(std::clamp(a, 0.0, 1.0) * 255)), int(std::lround(std::clamp(b, 0.0, 1.0) * 255)));
            }
        }
    }
}

// one client at a time: the bridge in the xCloud tab (it reconnects when the page reloads)
void serve() {
    while (!g_srv.quit) {
        pollfd pf{g_srv.listenFd, POLLIN, 0};
        if (::poll(&pf, 1, 200) <= 0) continue;
        const int fd = ::accept(g_srv.listenFd, nullptr, nullptr);
        if (fd < 0) continue;
        // the upgrade request
        std::string req;
        char c;
        while (req.size() < 8192 && ::recv(fd, &c, 1, 0) == 1) { req += c; if (req.size() >= 4 && req.compare(req.size() - 4, 4, "\r\n\r\n") == 0) break; }
        std::string token;
        { std::lock_guard l(g_srv.m); token = g_srv.token; }
        const size_t kp = req.find("Sec-WebSocket-Key: ");
        if (req.rfind("GET /" + token + " ", 0) != 0 || kp == std::string::npos) { ::close(fd); continue; }
        const std::string key = req.substr(kp + 19, req.find("\r\n", kp) - kp - 19) + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
        unsigned char sha[EVP_MAX_MD_SIZE];
        unsigned int shaLen = 0;
        EVP_Digest(key.data(), key.size(), sha, &shaLen, EVP_sha1(), nullptr);
        const std::string resp = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " +
                                 base64(sha, int(shaLen)) + "\r\n\r\n";
        if (!writeAll(fd, resp.data(), resp.size())) { ::close(fd); continue; }
        const int big = 32 << 20;
        ::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &big, sizeof big);
        const int one = 1;
        ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        {
            std::lock_guard l(g_srv.m);
            if (g_srv.clientFd >= 0) ::close(g_srv.clientFd);
            g_srv.clientFd = fd;
        }
        { std::lock_guard l(g_activeM); if (g_active) { std::lock_guard s(g_active->m); g_active->connected = true; } }
        g_everConnected = true;
        std::fprintf(stderr, "xcloud: the page's bridge connected\n");
        {   // the controller as it is now (the page may have reloaded)
            std::string pad;
            { std::lock_guard p(g_padM); pad = g_lastPad; }
            if (!pad.empty()) { std::lock_guard s(g_srv.sendM); sendText(fd, pad); }
        }
        std::vector<uint8_t> msg;
        bool msgBinary = false;
        for (;;) {
            uint8_t h[2];
            if (!readAll(fd, h, 2)) break;
            const bool fin = h[0] & 0x80;
            const int op = h[0] & 0x0f;
            uint64_t len = h[1] & 0x7f;
            if (len == 126) { uint8_t e[2]; if (!readAll(fd, e, 2)) break; len = (uint64_t(e[0]) << 8) | e[1]; }
            else if (len == 127) { uint8_t e[8]; if (!readAll(fd, e, 8)) break; len = 0; for (uint8_t b : e) len = (len << 8) | b; }
            if (len > (64u << 20)) break;
            uint8_t mask[4] = {0, 0, 0, 0};
            if ((h[1] & 0x80) && !readAll(fd, mask, 4)) break;
            std::vector<uint8_t> payload(len);
            if (len && !readAll(fd, payload.data(), len)) break;
            if (h[1] & 0x80) {
                // unmask four bytes at a time
                uint32_t m32;
                std::memcpy(&m32, mask, 4);
                size_t i = 0;
                for (; i + 4 <= len; i += 4) { uint32_t v; std::memcpy(&v, &payload[i], 4); v ^= m32; std::memcpy(&payload[i], &v, 4); }
                for (; i < len; ++i) payload[i] ^= mask[i & 3];
            }
            if (op == 8) break;
            if (op == 9) {   // ping -> pong
                std::lock_guard s(g_srv.sendM);
                uint8_t p[2] = {0x8a, 0};
                writeAll(fd, p, 2);
                continue;
            }
            if (op == 1 || op == 2) { msg = std::move(payload); msgBinary = op == 2; }
            else if (op == 0) msg.insert(msg.end(), payload.begin(), payload.end());
            else continue;
            if (fin) deliver(msg, msgBinary);
        }
        {
            std::lock_guard l(g_srv.m);
            if (g_srv.clientFd == fd) g_srv.clientFd = -1;
        }
        ::close(fd);
        std::fprintf(stderr, "xcloud: the page's bridge disconnected (the page reloads or closed)\n");
        { std::lock_guard l(g_activeM); if (g_active) { std::lock_guard s(g_active->m); g_active->connected = false; } }
    }
}

} // namespace

bool listen(int& port, std::string& token, std::string& error) {
    stopListening();
    g_everConnected = false;
    g_firstPicture = false;
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    socklen_t al = sizeof a;
    if (fd < 0 || ::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) < 0 || ::listen(fd, 2) < 0 ||
        ::getsockname(fd, reinterpret_cast<sockaddr*>(&a), &al) < 0) {
        if (fd >= 0) ::close(fd);
        error = "Could not open the local connection for Xbox Cloud";
        return false;
    }
    unsigned char r[16];
    RAND_bytes(r, sizeof r);
    static const char* k = "0123456789abcdef";
    std::string t;
    for (unsigned char b : r) { t += k[b >> 4]; t += k[b & 15]; }
    {
        std::lock_guard l(g_srv.m);
        g_srv.listenFd = fd;
        g_srv.token = t;
        g_srv.quit = false;
    }
    g_srv.thread = std::thread(serve);
    port = ntohs(a.sin_port);
    token = t;
    return true;
}

void stopListening() {
    g_srv.quit = true;
    {
        std::lock_guard l(g_srv.m);
        if (g_srv.clientFd >= 0) ::shutdown(g_srv.clientFd, SHUT_RDWR);
    }
    if (g_srv.thread.joinable()) g_srv.thread.join();
    std::lock_guard l(g_srv.m);
    if (g_srv.listenFd >= 0) ::close(g_srv.listenFd);
    g_srv.listenFd = -1;
    g_srv.token.clear();
}

Stream::Stream() = default;
Stream::~Stream() { close(); }

bool Stream::open(const std::string& path, std::string& error) {
    close();
    const std::string tok = path.rfind("xc:", 0) == 0 ? path.substr(3) : path.rfind("web:", 0) == 0 ? path.substr(4) : path;
    {
        std::lock_guard l(g_srv.m);
        if (g_srv.token.empty() || g_srv.token != tok) { error = "Start Xbox Cloud in the Remote Play window first"; return false; }
    }
    p_ = std::make_unique<Impl>();
    p_->web = path.rfind("web:", 0) == 0;   // a streaming service's page (PlayerBridgeWeb.cpp)
    std::lock_guard l(g_activeM);
    g_active = p_.get();
    return true;
}

void Stream::close() {
    if (!p_) return;
    { std::lock_guard l(g_activeM); if (g_active == p_.get()) g_active = nullptr; }
    p_.reset();
}

NetStream::Result Stream::readLatest(RawFrame& out, int timeoutMs, std::string& error) {
    if (!p_) { error = "Xbox Cloud is closed"; return Result::Error; }
    std::unique_lock l(p_->m);
    p_->cv.wait_for(l, std::chrono::milliseconds(timeoutMs), [&] { return p_->fresh || p_->failed; });
    if (p_->fresh) {
        std::swap(out, p_->latest);
        p_->fresh = false;
        if (p_->latest.data.capacity() > p_->spare.data.capacity()) p_->spare.data.swap(p_->latest.data);
        return Result::Frame;
    }
    if (p_->failed) { error = p_->failReason; return Result::Error; }
    return Result::Timeout;
}

int Stream::width() const { return 1920; }
int Stream::height() const { return 1080; }
double Stream::fps() const { return 60.0; }
std::string Stream::name() const { return p_ && p_->web ? "Streaming" : "Xbox Cloud"; }

void setController(uint32_t buttons, double lx, double ly, double rx, double ry, double l2, double r2) {
    {
        std::lock_guard l(g_activeM);
        if (!g_active) return;
    }
    // only on a change (the bridge holds the state between messages). The numbers are written by hand: printf's
    // %f follows the locale (VeyAmux runs with the user's), and a Danish "0,500" is not JSON - the page threw every
    // message away
    auto num = [](double v) {
        const long m = std::lround(std::clamp(v, -1.0, 1.0) * 1000);
        char b[16];
        std::snprintf(b, sizeof b, "%s%ld.%03ld", m < 0 ? "-" : "", std::labs(m) / 1000, std::labs(m) % 1000);
        return std::string(b);
    };
    const std::string buf = "{\"pad\":[" + std::to_string(buttons) + "," + num(lx) + "," + num(ly) + "," + num(rx) + "," + num(ry) +
                            "," + num(l2) + "," + num(r2) + "]}";
    {
        std::lock_guard l(g_padM);
        if (g_lastPad == buf) return;
        g_lastPad = buf;
    }
    std::lock_guard l(g_srv.m);
    if (g_srv.clientFd < 0) return;
    std::lock_guard s(g_srv.sendM);
    sendText(g_srv.clientFd, buf);
}

void setRumbleCallback(std::function<void(int, int)> cb) { std::lock_guard l(g_cbM); g_rumble = std::move(cb); }
void setStateCallback(std::function<void(const std::string&)> cb) { std::lock_guard l(g_cbM); g_state = std::move(cb); }
bool everConnected() { return g_everConnected; }

void browserExited(const std::string& reason) {
    std::lock_guard l(g_activeM);
    if (g_active) g_active->fail(reason);
}

bool active() { std::lock_guard l(g_activeM); return g_active != nullptr; }

Stats stats() {
    static auto t0 = std::chrono::steady_clock::now();
    static uint64_t b0 = 0;
    static double mbit = 0;
    const auto now = std::chrono::steady_clock::now();
    const double dt = std::chrono::duration<double>(now - t0).count();
    if (dt >= 1.0) { const uint64_t b = g_bytes.load(); mbit = double(b - b0) * 8 / 1e6 / dt; b0 = b; t0 = now; }
    std::lock_guard l(g_activeM);
    Stats s;
    if (!g_active) return s;
    std::lock_guard m(g_active->m);
    s.active = true;
    s.connected = g_active->connected;
    s.mbit = mbit;
    s.w = g_active->w;
    s.h = g_active->h;
    s.format = g_active->fmt == I420 ? "I420" : g_active->fmt == NV12 ? "NV12" : g_active->fmt ? "RGB" : "";
    return s;
}

void audio(int16_t* out, int frames) {
    std::lock_guard l(g_activeM);
    Stream::Impl* s = g_active;
    const size_t n = size_t(frames) * 2;
    if (!s) { std::fill(out, out + n, 0); return; }
    std::lock_guard a(s->audioM);
    size_t i = 0;
    for (; i < n && !s->audio.empty(); ++i) { out[i] = s->audio.front(); s->audio.pop_front(); }
    std::fill(out + i, out + n, 0);
}

} // namespace veyamux::xcloud

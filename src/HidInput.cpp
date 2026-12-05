#include "HidInput.h"

#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace veyamux::hidinput {

namespace {

constexpr float kPi = 3.14159265358979f;

enum class Kind { DualSense, DualShock4, SteamDeck, Touchpad };

struct Dev {
    Kind kind;
    std::string path;
    bool bluetooth = false;
    int fd = -1;
    // evdev touchpad: the axes' ranges and the finger
    int minX = 0, maxX = 1, minY = 0, maxY = 1, x = 0, y = 0;
    bool touching = false, clicked = false;
    // Steam Deck: what was sent last
    bool deckTouch[2] = {false, false};
    bool deckClick = false;
};

std::mutex g_m;
std::thread g_thread;
std::atomic<bool> g_run{false};
Callbacks g_cb;
bool g_motion = false, g_pads = false;

int16_t le16(const uint8_t* p) { return int16_t(uint16_t(p[0]) | uint16_t(p[1]) << 8); }
uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }

uint32_t nowUs() {
    return uint32_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

// hidraw devices of the kinds above, from sysfs
void hidrawDevices(std::vector<Dev>& out) {
    DIR* d = opendir("/sys/class/hidraw");
    if (!d) return;
    while (dirent* e = readdir(d)) {
        if (std::strncmp(e->d_name, "hidraw", 6) != 0) continue;
        const std::string ue = std::string("/sys/class/hidraw/") + e->d_name + "/device/uevent";
        FILE* f = std::fopen(ue.c_str(), "r");
        if (!f) continue;
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            unsigned bus = 0, vendor = 0, product = 0;
            if (std::sscanf(line, "HID_ID=%x:%x:%x", &bus, &vendor, &product) != 3) continue;
            Dev dv{Kind::Touchpad, std::string("/dev/") + e->d_name};
            dv.bluetooth = bus == 0x0005;
            if (vendor == 0x054c && (product == 0x0ce6 || product == 0x0df2)) { dv.kind = Kind::DualSense; out.push_back(dv); }
            else if (vendor == 0x054c && (product == 0x05c4 || product == 0x09cc || product == 0x0ba0)) { dv.kind = Kind::DualShock4; out.push_back(dv); }
            else if (vendor == 0x28de && product == 0x1205) { dv.kind = Kind::SteamDeck; out.push_back(dv); }
            break;
        }
        std::fclose(f);
    }
    closedir(d);
}

bool testBit(const unsigned long* bits, int bit) { return bits[bit / (8 * sizeof(long))] >> (bit % (8 * sizeof(long))) & 1; }

// readable evdev touchpads (a pointer with absolute axes, not a touchscreen or a controller)
void touchpadDevices(std::vector<Dev>& out) {
    DIR* d = opendir("/dev/input");
    if (!d) return;
    while (dirent* e = readdir(d)) {
        if (std::strncmp(e->d_name, "event", 5) != 0) continue;
        const std::string path = std::string("/dev/input/") + e->d_name;
        const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        unsigned long props[1] = {0}, abs[(ABS_MAX + 1) / (8 * sizeof(long)) + 1] = {0}, keys[(KEY_MAX + 1) / (8 * sizeof(long)) + 1] = {0};
        ioctl(fd, EVIOCGPROP(sizeof props), props);
        ioctl(fd, EVIOCGBIT(EV_ABS, sizeof abs), abs);
        ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys);
        const bool pad = testBit(props, INPUT_PROP_POINTER) && !testBit(props, INPUT_PROP_DIRECT) && testBit(abs, ABS_X) && testBit(abs, ABS_Y) &&
                         testBit(keys, BTN_TOUCH) && testBit(keys, BTN_TOOL_FINGER);
        if (!pad) { ::close(fd); continue; }
        Dev dv{Kind::Touchpad, path};
        input_absinfo ax{}, ay{};
        ioctl(fd, EVIOCGABS(ABS_X), &ax);
        ioctl(fd, EVIOCGABS(ABS_Y), &ay);
        dv.minX = ax.minimum; dv.maxX = std::max(ax.maximum, ax.minimum + 1);
        dv.minY = ay.minimum; dv.maxY = std::max(ay.maximum, ay.minimum + 1);
        ::close(fd);
        out.push_back(dv);
    }
    closedir(d);
}

void deliverMotion(float gx, float gy, float gz, float ax, float ay, float az, uint32_t ts) {
    if (g_cb.motion) g_cb.motion(gx, gy, gz, ax, ay, az, ts);
}

// a DualSense / DualShock 4 input report: gyro and accelerometer (raw: about 16 units per deg/s and 8192 per g, as SDL
// takes them without the calibration report)
void readSony(Dev& d, const uint8_t* b, ssize_t n, bool& motionTaken) {
    int off = -1;
    if (d.kind == Kind::DualSense) {
        if (b[0] == 0x01 && n >= 32) off = 16;             // USB
        else if (b[0] == 0x31 && n >= 33) off = 17;        // Bluetooth
    } else {
        if (b[0] == 0x01 && n >= 25) off = 13;             // USB (and Bluetooth in its basic mode)
        else if (b[0] == 0x11 && n >= 27) off = 15;        // Bluetooth
    }
    if (off < 0 || motionTaken) return;
    const float g = kPi / 180.0f / 16.0f, a = 1.0f / 8192.0f;
    deliverMotion(le16(b + off) * g, le16(b + off + 2) * g, le16(b + off + 4) * g,
                  le16(b + off + 6) * a, le16(b + off + 8) * a, le16(b + off + 10) * a,
                  d.kind == Kind::DualSense ? uint32_t(uint64_t(le32(b + off + 12)) / 3) : nowUs());   // (0.33 µs units)
    motionTaken = true;
}

// a Steam Deck's "deck state" report (SDL's SteamDeckStatePacket_t)
void readDeck(Dev& d, const uint8_t* b, ssize_t n, bool motionWanted) {
    const uint8_t* r = b;
    if (n >= 64 && r[2] != 9 && r[3] == 9) { ++r; --n; }   // (with a report number in front)
    if (n < 60 || r[2] != 9) return;
    const uint8_t* p = r + 4;   // the payload, after the header
    const uint32_t buttonsL = le32(p + 4);
    if (g_pads) {
        const bool touch[2] = {(buttonsL & 0x00100000) != 0, (buttonsL & 0x00080000) != 0};   // right, left
        const int16_t xs[2] = {le16(p + 16), le16(p + 12)}, ys[2] = {le16(p + 18), le16(p + 14)};
        for (int f = 0; f < 2; ++f) {
            if (!touch[f] && !d.deckTouch[f]) continue;
            const double x = xs[f] / 65536.0 + 0.5, y = -double(ys[f]) / 65536.0 + 0.5;
            // right pad: the right half of the PlayStation touchpad (finger 0), left pad: the left half (finger 1)
            if (g_cb.touch) g_cb.touch(f, touch[f], f == 0 ? 0.5 + x * 0.5 : x * 0.5, y);
            d.deckTouch[f] = touch[f];
        }
        const bool click = (buttonsL & (0x00020000 | 0x00040000)) != 0;
        if (click != d.deckClick && g_cb.padButton) g_cb.padButton(click);
        d.deckClick = click;
    }
    if (motionWanted) {
        // the Deck's axes to the controller's (SDL's mapping)
        const float g = 2000.0f * kPi / 180.0f / 32768.0f, a = 2.0f / 32768.0f;
        deliverMotion(le16(p + 26) * g, le16(p + 30) * g, -le16(p + 28) * g,
                      le16(p + 20) * a, le16(p + 24) * a, -le16(p + 22) * a, nowUs());
    }
}

void readTouchpad(Dev& d) {
    input_event ev[64];
    for (;;) {
        const ssize_t n = ::read(d.fd, ev, sizeof ev);
        if (n <= 0) break;
        for (ssize_t i = 0; i < n / ssize_t(sizeof(input_event)); ++i) {
            const input_event& e = ev[i];
            if (e.type == EV_ABS && e.code == ABS_X) d.x = e.value;
            else if (e.type == EV_ABS && e.code == ABS_Y) d.y = e.value;
            else if (e.type == EV_KEY && e.code == BTN_TOUCH) d.touching = e.value != 0;
            else if (e.type == EV_KEY && e.code == BTN_LEFT) {
                d.clicked = e.value != 0;
                if (g_cb.padButton) g_cb.padButton(d.clicked);
            } else if (e.type == EV_SYN && e.code == SYN_REPORT && g_cb.touch) {
                static thread_local bool was = false;
                if (d.touching || was)
                    g_cb.touch(0, d.touching, double(d.x - d.minX) / (d.maxX - d.minX), double(d.y - d.minY) / (d.maxY - d.minY));
                was = d.touching;
            }
        }
    }
}

void run() {
    std::vector<Dev> devs;
    auto rescan = [&] {
        for (Dev& d : devs) if (d.fd >= 0) ::close(d.fd);
        devs.clear();
        std::vector<Dev> found;
        hidrawDevices(found);
        if (g_pads) touchpadDevices(found);
        for (Dev& d : found) {
            if (d.kind == Kind::Touchpad && !g_pads) continue;
            if ((d.kind == Kind::DualSense || d.kind == Kind::DualShock4) && !g_motion) continue;
            d.fd = ::open(d.path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            if (d.fd < 0) continue;
            devs.push_back(d);
        }
        // the controller's sensors first: a Deck's own only without one
        std::stable_sort(devs.begin(), devs.end(), [](const Dev& a, const Dev& b) {
            auto rank = [](Kind k) { return k == Kind::DualSense ? 0 : k == Kind::DualShock4 ? 1 : 2; };
            return rank(a.kind) < rank(b.kind);
        });
        std::string names;
        for (const Dev& d : devs)
            names += std::string(names.empty() ? "" : ", ") +
                     (d.kind == Kind::DualSense ? "DualSense" : d.kind == Kind::DualShock4 ? "DualShock 4" : d.kind == Kind::SteamDeck ? "Steam Deck" : "touchpad");
        std::fprintf(stderr, "Remote Play: motion / touchpads from %s\n", names.empty() ? "nothing readable" : names.c_str());
    };
    rescan();
    auto lastScan = std::chrono::steady_clock::now();
    size_t lastCount = devs.size();
    std::vector<pollfd> pf;
    uint8_t buf[128];
    while (g_run) {
        pf.clear();
        for (const Dev& d : devs) pf.push_back({d.fd, POLLIN, 0});
        ::poll(pf.data(), pf.size(), 200);
        const bool haveSony = std::any_of(devs.begin(), devs.end(), [](const Dev& d) { return d.kind == Kind::DualSense || d.kind == Kind::DualShock4; });
        bool motionTaken = false;
        bool lost = false;
        for (size_t i = 0; i < devs.size(); ++i) {
            if (pf[i].revents & (POLLERR | POLLHUP | POLLNVAL)) { lost = true; continue; }
            if (!(pf[i].revents & POLLIN)) continue;
            Dev& d = devs[i];
            if (d.kind == Kind::Touchpad) { readTouchpad(d); continue; }
            for (;;) {
                const ssize_t n = ::read(d.fd, buf, sizeof buf);
                if (n <= 0) break;
                if (d.kind == Kind::SteamDeck) readDeck(d, buf, n, g_motion && !haveSony);
                else readSony(d, buf, n, motionTaken);
                motionTaken = false;   // (each report is a sample)
            }
        }
        const auto now = std::chrono::steady_clock::now();
        if (lost || now - lastScan > std::chrono::seconds(3)) {
            // (a controller plugged in or out)
            std::vector<Dev> probe;
            hidrawDevices(probe);
            if (g_pads) touchpadDevices(probe);
            size_t usable = 0;
            for (const Dev& d : probe) if (::access(d.path.c_str(), R_OK) == 0) ++usable;
            if (lost || usable != lastCount) { rescan(); lastCount = devs.size(); }
            lastScan = now;
        }
    }
    for (Dev& d : devs) if (d.fd >= 0) ::close(d.fd);
}

}  // namespace

void start(bool motion, bool touchpads, Callbacks cb) {
    stop();
    if (!motion && !touchpads) return;
    std::lock_guard l(g_m);
    g_cb = std::move(cb);
    g_motion = motion;
    g_pads = touchpads;
    g_run = true;
    g_thread = std::thread(run);
}

void stop() {
    std::lock_guard l(g_m);
    g_run = false;
    if (g_thread.joinable()) g_thread.join();
}

} // namespace veyamux::hidinput

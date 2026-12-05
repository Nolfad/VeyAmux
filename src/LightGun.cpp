#include "LightGun.h"
#include "Libretro.h"

#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace veyamux::lightgun {

namespace {

struct Dev {
    std::string path, name;
    int fd = -1;
    int minX = 0, maxX = 1, minY = 0, maxY = 1, x = 0, y = 0;
    uint32_t buttons = 0;
    int player = -1;   // 0 / 1 once its trigger was pulled
};

std::mutex g_m;
std::thread g_thread;
std::atomic<bool> g_run{false};
Callback g_cb;
std::vector<Dev> g_devs;   // (the thread's; names / counts are read under g_m)

bool bit(const unsigned long* bits, int n) { return (bits[n / (8 * sizeof(long))] >> (n % (8 * sizeof(long)))) & 1; }

// an absolute pointing device that is not a touchscreen, touchpad, tablet or controller
bool isGun(int fd) {
    unsigned long ev[(EV_MAX + 8 * sizeof(long)) / (8 * sizeof(long))]{}, abs[(ABS_MAX + 8 * sizeof(long)) / (8 * sizeof(long))]{},
        key[(KEY_MAX + 8 * sizeof(long)) / (8 * sizeof(long))]{}, prop[(INPUT_PROP_MAX + 8 * sizeof(long)) / (8 * sizeof(long))]{};
    if (ioctl(fd, EVIOCGBIT(0, sizeof ev), ev) < 0 || !bit(ev, EV_ABS) || !bit(ev, EV_KEY)) return false;
    if (ioctl(fd, EVIOCGBIT(EV_ABS, sizeof abs), abs) < 0 || !bit(abs, ABS_X) || !bit(abs, ABS_Y) || bit(abs, ABS_MT_POSITION_X)) return false;
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof key), key) < 0 || !bit(key, BTN_LEFT)) return false;
    if (bit(key, BTN_TOUCH) || bit(key, BTN_TOOL_PEN) || bit(key, BTN_TOOL_FINGER) || bit(key, BTN_SOUTH)) return false;
    if (ioctl(fd, EVIOCGPROP(sizeof prop), prop) >= 0 && (bit(prop, INPUT_PROP_DIRECT) || bit(prop, INPUT_PROP_BUTTONPAD))) return false;
    return true;
}

void scan() {
    DIR* d = opendir("/dev/input");
    if (!d) return;
    while (dirent* e = readdir(d)) {
        if (std::strncmp(e->d_name, "event", 5) != 0) continue;
        const std::string path = std::string("/dev/input/") + e->d_name;
        if (std::any_of(g_devs.begin(), g_devs.end(), [&](const Dev& x) { return x.path == path; })) continue;
        const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;   // (not readable for this user: the window's pointer is used)
        if (!isGun(fd)) { ::close(fd); continue; }
        Dev v;
        v.path = path; v.fd = fd;
        char name[128] = {};
        ioctl(fd, EVIOCGNAME(sizeof name - 1), name);
        v.name = name;
        input_absinfo ai{};
        if (ioctl(fd, EVIOCGABS(ABS_X), &ai) == 0) { v.minX = ai.minimum; v.maxX = std::max(ai.maximum, ai.minimum + 1); v.x = ai.value; }
        if (ioctl(fd, EVIOCGABS(ABS_Y), &ai) == 0) { v.minY = ai.minimum; v.maxY = std::max(ai.maximum, ai.minimum + 1); v.y = ai.value; }
        std::fprintf(stderr, "Light guns: %s (%s)\n", v.name.c_str(), path.c_str());
        std::lock_guard l(g_m);
        g_devs.push_back(std::move(v));
    }
    closedir(d);
}

void send(const Dev& v) {
    if (v.player < 0 || !g_cb) return;
    g_cb(v.player, double(v.x - v.minX) / double(v.maxX - v.minX), double(v.y - v.minY) / double(v.maxY - v.minY), v.buttons);
}

uint32_t buttonFor(int code) {
    switch (code) {
    case BTN_LEFT: return retro::kGunTrigger;
    case BTN_RIGHT: return retro::kGunReload;
    case BTN_MIDDLE: return retro::kGunAuxA;
    case BTN_SIDE: return retro::kGunAuxB;
    case BTN_EXTRA: return retro::kGunAuxC;
    }
    return 0;
}

void loop() {
    auto lastScan = std::chrono::steady_clock::now() - std::chrono::seconds(10);
    while (g_run.load()) {
        if (std::chrono::steady_clock::now() - lastScan > std::chrono::seconds(2)) { scan(); lastScan = std::chrono::steady_clock::now(); }
        std::vector<pollfd> pf;
        for (const Dev& v : g_devs) pf.push_back({v.fd, POLLIN, 0});
        if (pf.empty()) { std::this_thread::sleep_for(std::chrono::milliseconds(100)); continue; }
        if (::poll(pf.data(), pf.size(), 100) <= 0) continue;
        bool lost = false;
        for (size_t i = 0; i < pf.size(); ++i) {
            Dev& v = g_devs[i];
            if (pf[i].revents & (POLLERR | POLLHUP | POLLNVAL)) { lost = true; v.fd = -v.fd - 1; continue; }
            if (!(pf[i].revents & POLLIN)) continue;
            input_event ev[64];
            ssize_t n;
            while ((n = ::read(v.fd, ev, sizeof ev)) > 0) {
                for (ssize_t k = 0; k < n / ssize_t(sizeof(input_event)); ++k) {
                    const input_event& e = ev[k];
                    if (e.type == EV_ABS && e.code == ABS_X) v.x = e.value;
                    else if (e.type == EV_ABS && e.code == ABS_Y) v.y = e.value;
                    else if (e.type == EV_KEY) {
                        const uint32_t b = buttonFor(e.code);
                        if (e.value) v.buttons |= b; else v.buttons &= ~b;
                        if (b == retro::kGunTrigger && e.value && v.player < 0) {   // the next free player
                            std::lock_guard l(g_m);
                            for (int p = 0; p < 2 && v.player < 0; ++p)
                                if (std::none_of(g_devs.begin(), g_devs.end(), [&](const Dev& o) { return o.player == p; })) v.player = p;
                            if (v.player >= 0) std::fprintf(stderr, "Light guns: %s is player %d\n", v.name.c_str(), v.player + 1);
                        }
                    } else if (e.type == EV_SYN && e.code == SYN_REPORT) send(v);
                }
            }
            if (n < 0 && errno == ENODEV) { lost = true; v.fd = -v.fd - 1; }
        }
        if (lost) {   // unplugged: its player is free again (and its gun goes off screen)
            std::lock_guard l(g_m);
            for (auto it = g_devs.begin(); it != g_devs.end();) {
                if (it->fd >= 0) { ++it; continue; }
                ::close(-it->fd - 1);
                if (it->player >= 0 && g_cb) g_cb(it->player, 0, 0, retro::kGunOff);
                std::fprintf(stderr, "Light guns: %s gone\n", it->name.c_str());
                it = g_devs.erase(it);
            }
        }
    }
    std::lock_guard l(g_m);
    for (Dev& v : g_devs) if (v.fd >= 0) ::close(v.fd);
    g_devs.clear();
}

} // namespace

void start(Callback cb) {
    if (g_run.load()) return;
    g_cb = std::move(cb);
    g_run = true;
    g_thread = std::thread(loop);
}

void stop() {
    if (!g_run.load()) return;
    g_run = false;
    if (g_thread.joinable()) g_thread.join();
    g_cb = nullptr;
}

int readable() { std::lock_guard l(g_m); return int(g_devs.size()); }
int players() {
    std::lock_guard l(g_m);
    return int(std::count_if(g_devs.begin(), g_devs.end(), [](const Dev& v) { return v.player >= 0; }));
}
std::string names() {
    std::lock_guard l(g_m);
    std::vector<const Dev*> s;
    for (const Dev& v : g_devs) s.push_back(&v);
    std::sort(s.begin(), s.end(), [](const Dev* a, const Dev* b) { return (a->player < 0 ? 9 : a->player) < (b->player < 0 ? 9 : b->player); });
    std::string out;
    for (const Dev* v : s) out += (out.empty() ? "" : ", ") + v->name;
    return out;
}

} // namespace veyamux::lightgun

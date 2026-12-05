// Development check of the Xbox Cloud bridge (Xcloud.h, xcloud/extension/veyamux.js) without xbox.com: listens, prints
// "port token", then reads pictures and sound for <seconds> and sends a controller state. Never shipped.
//   veyamux-xcloud-test <seconds>
#include "CaptureSource.h"
#include "Xcloud.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace veyamux;

int main(int argc, char** argv) {
    const int secs = argc > 1 ? std::atoi(argv[1]) : 10;
    int port = 0;
    std::string token, e;
    if (!xcloud::listen(port, token, e)) { std::printf("FAIL listen: %s\n", e.c_str()); return 1; }
    std::printf("%d %s\n", port, token.c_str());
    std::fflush(stdout);
    // the page's events (its connections, its sound) on stderr
    xcloud::setStateCallback([](const std::string& j) { if (j.find("\"event\"") != std::string::npos) std::fprintf(stderr, "page: %s\n", j.c_str()); });
    xcloud::Stream s;
    if (!s.open("xc:" + token, e)) { std::printf("FAIL open: %s\n", e.c_str()); return 1; }
    int frames = 0, w = 0, h = 0, fmt = -1;
    long samples = 0, loud = 0;
    const auto t0 = std::chrono::steady_clock::now();
    auto last = t0;
    while (std::chrono::steady_clock::now() - t0 < std::chrono::seconds(secs)) {
        RawFrame f;
        if (s.readLatest(f, 100, e) == NetStream::Result::Frame) { ++frames; w = f.w; h = f.h; fmt = int(f.fmt); }
        int16_t a[960];
        xcloud::audio(a, 480);
        for (int16_t v : a) { if (v) ++samples; if (v > 8000 || v < -8000) ++loud; }
        if (std::chrono::steady_clock::now() - last > std::chrono::milliseconds(500)) {
            last = std::chrono::steady_clock::now();
            xcloud::setController(1u /*Cross*/ | (frames & 1 ? 0u : 1u << 9 /*R1*/), 0.5, -0.25, 0, 0, 0.75, 0);
        }
    }
    const auto st = xcloud::stats();
    std::printf("frames %d (%.1f fps) %dx%d fmt %d connected %d mbit %.0f audio %ld loud %ld\n", frames, frames / double(secs), w, h, fmt,
                st.connected, st.mbit, samples, loud);
    s.close();
    xcloud::stopListening();
    return frames > secs * 20 ? 0 : 1;
}

// Development check of the Moonlight client (Moonlight.h) against tests/moonlight_mock.py: identity, serverinfo,
// pairing with the PIN, the app list, launch, the stream's start (which fails at the stream itself: the mock serves
// none) and quitting the app. Never shipped.
//   veyamux-moonlight-test <address> <pin>
#include "CaptureSource.h"
#include "Moonlight.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace veyamux;

int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: %s <address> <pin>\n", argv[0]); return 2; }
    setenv("VEYAMUX_TEST_ML_PIN", argv[2], 1);
    auto id = moonlight::makeIdentity();
    if (!id.valid()) { std::puts("FAIL identity"); return 1; }
    moonlight::setIdentity(id);
    moonlight::Host h;
    std::string e;
    if (!moonlight::serverInfo(argv[1], h, e)) { std::printf("FAIL serverinfo: %s\n", e.c_str()); return 1; }
    std::printf("host %s id %s v%s codecs %d paired %d\n", h.name.c_str(), h.id.c_str(), h.appVersion.c_str(), h.codecSupport, h.paired);
    if (h.paired) { std::puts("FAIL paired before pairing"); return 1; }
    // a wrong PIN first: must be refused
    {
        moonlight::Host w = h;
        if (moonlight::pair(w, "0000", e) || e != "Wrong PIN") { std::printf("FAIL wrong PIN accepted (%s)\n", e.c_str()); return 1; }
        std::puts("wrong PIN refused");
    }
    if (!moonlight::pair(h, moonlight::randomPin(), e)) { std::printf("FAIL pair: %s\n", e.c_str()); return 1; }
    std::printf("paired, server cert %zu bytes\n", h.serverCert.size());
    moonlight::Host again = h;
    if (!moonlight::serverInfo(argv[1], again, e) || !again.paired) { std::printf("FAIL https serverinfo after pairing: %s\n", e.c_str()); return 1; }
    std::vector<moonlight::App> apps;
    if (!moonlight::apps(h, apps, e) || apps.size() != 2) { std::printf("FAIL applist: %s\n", e.c_str()); return 1; }
    for (const auto& a : apps) std::printf("app %d %s hdr %d\n", a.id, a.name.c_str(), a.hdr);
    moonlight::StreamConfig cfg;
    cfg.host = again;
    cfg.host.serverCert = h.serverCert;
    cfg.appId = apps[0].id;
    cfg.appName = apps[0].name;
    if (!moonlight::launch(cfg, e)) { std::printf("FAIL launch: %s\n", e.c_str()); return 1; }
    std::puts("launched");
    {
        moonlight::Stream s;
        if (!s.open("ml:" + h.id, e)) { std::printf("FAIL open: %s\n", e.c_str()); return 1; }
        RawFrame f;
        const auto t0 = std::chrono::steady_clock::now();
        NetStream::Result r = NetStream::Result::Timeout;
        while (r == NetStream::Result::Timeout && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(20)) r = s.readLatest(f, 200, e);
        std::printf("stream: %s (%s)\n", r == NetStream::Result::Error ? "ended as expected" : "UNEXPECTED", e.c_str());
        if (r != NetStream::Result::Error) return 1;
    }
    // a second app while one runs: refused
    cfg.appId = apps[1].id;
    if (moonlight::launch(cfg, e)) { std::puts("FAIL second app launched over the first"); return 1; }
    std::printf("second app refused: %s\n", e.c_str());
    if (!moonlight::quitApp(h, e)) { std::printf("FAIL quit: %s\n", e.c_str()); return 1; }
    std::puts("all ok");
    return 0;
}

// VeyAmux for Linux: Xbox Cloud Gaming (xCloud) as a source, through ungoogled-chromium with Better xCloud.
//
// The browser runs headless (nothing of it on screen) with VeyAmux's small extension (xcloud/extension), which loads
// Better xCloud (third_party/better-xcloud) and a bridge into xbox.com/play. The bridge captures its own tab (the
// xCloud menus and the game, getDisplayMedia accepted by --auto-accept-this-tab-capture) and the game's sound (the
// WebRTC audio track), and sends both here over a WebSocket on 127.0.0.1 with a one-time token. Here the pictures
// become the source "xc:<token>" like any other, so every VeyAmux feature works on them, and the sound is the audio
// source "@ps". The controller goes back the same way: the bridge shows the page a virtual gamepad (and rumble comes
// back). No Qt here: the Qt side (PlayerBridgeXcloud.cpp) starts the browser.
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "NetStream.h"

namespace veyamux::xcloud {

// The WebSocket the bridge connects to: started before the browser (port and token go into the extension's config).
bool listen(int& port, std::string& token, std::string& error);
void stopListening();

class Stream : public NetStream {
public:
    Stream();
    ~Stream() override;
    bool open(const std::string& path, std::string& error) override;   // "xc:<token>"
    void close() override;
    Result readLatest(RawFrame& out, int timeoutMs, std::string& error) override;
    int width() const override;
    int height() const override;
    double fps() const override;
    std::string name() const override;
    struct Impl;
private:
    std::unique_ptr<Impl> p_;
};

// the controller, PlayStation layout as in remoteplay::setController
void setController(uint32_t buttons, double lx, double ly, double rx, double ry, double l2, double r2);
void setRumbleCallback(std::function<void(int low, int high)> cb);
// the page's {"state":{"url","title","capture"}} messages (JSON text), on the server's thread
void setStateCallback(std::function<void(const std::string& json)> cb);
// the page's bridge has connected since the last listen()
bool everConnected();
// the browser went away (the Qt side saw it exit): the stream ends with this reason
void browserExited(const std::string& reason);
bool active();
struct Stats { bool active = false; bool connected = false; double mbit = 0; int w = 0, h = 0; std::string format; };
Stats stats();
// 48 kHz interleaved stereo
void audio(int16_t* out, int frames);

} // namespace veyamux::xcloud

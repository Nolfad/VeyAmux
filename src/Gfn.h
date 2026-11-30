// VeyAmux for Linux: GeForce NOW as a source, through OpenNOW's native streamer (the GeForce NOW add-on, GfnAddon.h).
//
// The streamer (libopennow_streamer_ffi.so) is loaded with dlopen and gets a Vulkan device of its own (made by the
// streamer, with Vulkan Video / VA-API decoding). Each decoded picture is recorded into a texture on that device, copied
// to memory and handed to VeyAmux like any other source's picture ("gfn:<session id>"), so every VeyAmux feature works
// on it. The streamer plays the sound itself. The controller goes to the cloud PC while the VeyAmux menu is closed.
//
// The session itself (sign-in, library, queue, the start context) is OpenNOW's core, run by the Qt side
// (PlayerBridgeGfn.cpp); it passes the context of a ready session here with setStartContext() before opening the
// stream. No Qt here.
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "NetStream.h"

namespace veyamux::gfn {

// Loads the streamer once (the add-on's .so) and asks it what it can decode: the JSON of its "hello" answer's
// capabilities, which the core needs for a session (runtimeCapabilities). Blocking (up to a few seconds).
bool load(const std::string& libraryPath, std::string& capabilitiesJson, std::string& error);
// The streamer's own log file (set before load)
void setLogFile(const std::string& path);
bool loaded();
// The context of a ready session (the core's streamer.prepare answer: {"context": ...}) for the next "gfn:<session id>".
void setStartContext(const std::string& sessionId, const std::string& contextJson, int width, int height, int fps,
                     const std::string& title);
// The streamer's events and status changes (JSON lines), for the Qt side; called on the streamer's threads.
void setEventCallback(std::function<void(const std::string& json)> cb);

class Stream : public NetStream {
public:
    Stream();
    ~Stream() override;
    bool open(const std::string& path, std::string& error) override;   // "gfn:<session id>"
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

// the controller, PlayStation layout as in remoteplay::setController (sent as an Xbox pad)
void setController(uint32_t buttons, double lx, double ly, double rx, double ry, double l2, double r2);
bool active();
struct Stats { bool active = false; double copyMs = 0; std::string format; };
Stats stats();

} // namespace veyamux::gfn

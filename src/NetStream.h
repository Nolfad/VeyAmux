// VeyAmux for Linux: a game streamed over the network as a source - PlayStation Remote Play ("ps:<id>",
// RemotePlay.h) or Moonlight from a Sunshine host ("ml:<id>", Moonlight.h). CaptureSource reads either through this.
#pragma once
#include <string>

namespace veyamux {

struct RawFrame;

class NetStream {
public:
    enum class Result { Frame, Timeout, Error };
    virtual ~NetStream() = default;
    virtual bool open(const std::string& path, std::string& error) = 0;
    virtual void close() = 0;
    // the newest decoded picture (NV12 or P010), waiting up to timeoutMs
    virtual Result readLatest(RawFrame& out, int timeoutMs, std::string& error) = 0;
    virtual int width() const = 0;
    virtual int height() const = 0;
    virtual double fps() const = 0;
    virtual std::string name() const = 0;
};

} // namespace veyamux

// VeyAmux's start music: one track (Opus, in the resources), looped while nothing else plays.
// Decoded with FFmpeg and played through PulseAudio on its own thread; fades in over the track's first 3 s and never
// goes above 15 % volume. Paused (with a short fade back in) while VeyAmux plays anything else.
#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

namespace veyamux {

class StartMusic {
public:
    explicit StartMusic(std::string opusFile);
    ~StartMusic();
    void setPlaying(bool on);      // play / pause (the thread starts the first time)
    void setSink(const std::string& sink);   // VeyAmux's sound output ("" = the default)

private:
    void run();
    std::string data_;
    std::thread thread_;
    std::atomic<bool> playing_{false}, quit_{false};
    std::mutex sinkM_;
    std::string sink_;
    std::atomic<int> sinkGen_{0};
};

}  // namespace veyamux

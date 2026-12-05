// VeyAmux for Linux: what a PS5 game sends to a DualSense in Remote Play - the adaptive triggers and the haptics.
//
// Adaptive triggers: the console's trigger effects are written to the controller as a DualSense output report on its
// hidraw device (USB report 0x02, Bluetooth report 0x31 with its CRC), with only the trigger bits valid, so the kernel
// driver's own reports (rumble, light bar) are left alone. Needs write access to /dev/hidraw* (Steam's udev rules,
// installed on Bazzite and SteamOS, give it).
//
// Haptics: the console sends them as 3 kHz stereo sound. A DualSense on USB has its own sound card whose channels 3
// and 4 drive the two actuators: the sound is resampled to 48 kHz and played there. Without that (Bluetooth, or no
// sound card found) it is turned into rumble, the way chiaki-ng does.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

namespace veyamux::dualsense {

// A DualSense or DualSense Edge is connected (USB or Bluetooth).
bool connected();

// The console's trigger effects (chiaki's ChiakiTriggerEffectsEvent: a mode and 10 bytes per trigger) on every
// connected DualSense; clear() turns them off.
void setTriggers(uint8_t typeLeft, const uint8_t* left, uint8_t typeRight, const uint8_t* right);
void clearTriggers();

class Haptics {
public:
    // rumble(low, high), 0..255: used when the haptics cannot be played as sound
    // asRumble: always as rumble (not on the controller's sound card); gain: strength 0..1
    explicit Haptics(std::function<void(int, int)> rumble, bool asRumble = false, double gain = 1.0);
    ~Haptics();
    Haptics(const Haptics&) = delete;
    Haptics& operator=(const Haptics&) = delete;
    // one frame from the console: interleaved stereo int16 at 3000 Hz
    void push(const uint8_t* buf, size_t size);
    struct Impl;
private:
    std::unique_ptr<Impl> p_;
};

} // namespace veyamux::dualsense

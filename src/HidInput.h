// VeyAmux for Linux: motion and touchpads for PlayStation Remote Play, read straight from the devices.
//
// Motion (gyro + accelerometer): a DualSense / DualShock 4 from its hidraw input reports (the evdev motion device is
// usually not readable for the user, the hidraw one is: Steam's udev rules), else a Steam Deck's own sensors (its
// hidraw "deck state" report, as SDL reads it).
// Touchpads: a Steam Deck's two trackpads (left -> left half of the PlayStation touchpad, right -> right half; a pad
// pressed down presses the touchpad), and any readable evdev touchpad (Legion Go and other handhelds; the whole pad).
//
// Units handed on: gyro rad/s, acceleration in g, the PlayStation controller's axes (x right, y up, z toward the
// player); touch x / y 0..1.
#pragma once
#include <cstdint>
#include <functional>

namespace veyamux::hidinput {

struct Callbacks {
    std::function<void(float gx, float gy, float gz, float ax, float ay, float az, uint32_t timestampUs)> motion;
    std::function<void(int finger, bool down, double x, double y)> touch;   // finger 0 or 1
    std::function<void(bool down)> padButton;                                // the touchpad pressed
};

// Starts reading (a thread; devices plugged in later are found too). Either part can be off.
void start(bool motion, bool touchpads, Callbacks cb);
void stop();

} // namespace veyamux::hidinput

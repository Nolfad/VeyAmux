// VeyAmux for Linux: light guns read straight from their devices, so two guns are two players.
//
// A PC light gun (Retro Shooter, Sinden, GUN4IR, AimTrak, ...) is an absolute mouse: the desktop merges all mice into
// one pointer, which is enough for player 1 (VeyAmux uses the window's pointer then). To tell two guns apart, the
// evdev devices are read here: every readable device with absolute X / Y and a left button that is not a touchscreen,
// touchpad, tablet or controller. A gun becomes player 1, 2 in the order its trigger is first pulled.
//
// /dev/input/event* is often readable only by the "input" group; when no device can be read, nothing comes from
// here and VeyAmux stays with the window's pointer (one gun).
#pragma once
#include <cstdint>
#include <functional>
#include <string>

namespace veyamux::lightgun {

// a gun's state: x / y 0..1 across the screen it points at, buttons as retro::kGun* (trigger, reload, aux A / B)
using Callback = std::function<void(int player, double x, double y, uint32_t buttons)>;

void start(Callback cb);   // a thread; guns plugged in later are found too
void stop();
int readable();            // absolute pointing devices that can be read now (0: only the window's pointer)
int players();             // guns that have a player (their trigger was pulled)
std::string names();       // "Retro Shooter RS3 Reaper Mouse, ..." (player order), for the menu and reports

} // namespace veyamux::lightgun

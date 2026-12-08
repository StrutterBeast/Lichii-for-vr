// Lichii Quest port - emulated Switch controller state.
// Pure C++17, no OpenXR/Vulkan/Android dependencies, so it can be unit-tested on any PC.
#pragma once
#include <cstdint>

namespace lq {

enum SwitchButton : uint32_t {
    BTN_A       = 1u << 0,
    BTN_B       = 1u << 1,
    BTN_X       = 1u << 2,
    BTN_Y       = 1u << 3,
    BTN_L       = 1u << 4,
    BTN_R       = 1u << 5,
    BTN_ZL      = 1u << 6,
    BTN_ZR      = 1u << 7,
    BTN_PLUS    = 1u << 8,
    BTN_MINUS   = 1u << 9,
    BTN_LSTICK  = 1u << 10,
    BTN_RSTICK  = 1u << 11,
    BTN_DUP     = 1u << 12,
    BTN_DDOWN   = 1u << 13,
    BTN_DLEFT   = 1u << 14,
    BTN_DRIGHT  = 1u << 15,
    BTN_HOME    = 1u << 16,
    BTN_CAPTURE = 1u << 17,
};

struct Stick {
    float x = 0.0f;  // -1 left .. +1 right
    float y = 0.0f;  // -1 down .. +1 up
};

// Motion data in Switch Pro Controller convention:
// gyro in rad/s, accel in g. The bridge converts to whatever unit Lichii's motion input wants.
struct Motion {
    float gyro[3]  = {0, 0, 0};
    float accel[3] = {0, 0, -1};
    bool  valid    = false;
};

struct SwitchPadState {
    uint32_t buttons = 0;
    Stick    left;
    Stick    right;
    Motion   motion;

    bool Has(uint32_t b) const { return (buttons & b) != 0; }
    void Set(uint32_t b, bool down) { buttons = down ? (buttons | b) : (buttons & ~b); }
};

}  // namespace lq

// Lichii Quest port - Meta Quest Touch controllers -> Switch Pro Controller.
//
// Default layout (labels match, so on-screen prompts line up):
//   Right A -> A        Right B -> B        Left X -> X        Left Y -> Y
//   Right trigger -> ZR Left trigger -> ZL  Right grip -> R    Left grip -> L
//   Left stick -> L stick (click = L3)      Right stick -> R stick (click = R3)
//   Menu (tap) -> +
//
// Hold Menu (shift layer) for the buttons Touch doesn't have:
//   Menu + left stick -> D-pad     Menu + X -> -     Menu + A -> Home
//   Menu + B -> Capture            Menu + Y -> recenter the screen (port action, not a Switch button)
//
// Right-controller rotation drives Switch motion (gyro) in VR mode for motion-control games.
#pragma once
#include <array>
#include "switch_pad.h"

namespace lq {

struct TouchHand {
    bool  tracked = false;
    float trigger = 0.0f;   // 0..1
    float grip = 0.0f;      // 0..1
    float stick_x = 0.0f, stick_y = 0.0f;
    bool  stick_click = false;
    bool  primary = false;    // A (right) / X (left)
    bool  secondary = false;  // B (right) / Y (left)
    bool  menu = false;       // left hand only
    bool  any_touch = false;  // capacitive: thumbrest, trigger, stick, buttons
    float ang_vel[3] = {0, 0, 0};  // rad/s, controller-local
    float lin_acc[3] = {0, 0, 0};  // m/s^2 (gravity excluded), controller-local
    float down_local[3] = {0, -1, 0};  // unit 'world down' in controller space (from pose)
};

struct TouchState {
    TouchHand left;
    TouchHand right;
};

struct TouchMapperConfig {
    float stick_deadzone = 0.12f;
    float trigger_press = 0.55f;    // hysteresis
    float trigger_release = 0.45f;
    float dpad_threshold = 0.5f;
    double menu_hold_s = 0.35;       // hold longer than this = shift layer
    double plus_pulse_s = 0.10;      // how long a menu tap holds + down
    bool  motion_enabled = true;
    bool  swap_ab_xy = false;        // optional Nintendo-position layout
};

struct TouchMapOutput {
    SwitchPadState pad;
    bool recenter_requested = false;
};

class TouchMapper {
public:
    explicit TouchMapper(TouchMapperConfig cfg = {}) : cfg_(cfg) {}
    TouchMapOutput Map(const TouchState& t, double now_s);
    const TouchMapperConfig& Config() const { return cfg_; }
    TouchMapperConfig& MutableConfig() { return cfg_; }

    // Forget in-flight Menu gesture state (press time, chord, pending + pulse). Call when mapping
    // stops (host unfocused / left VR) so edges missed meanwhile can't corrupt the next gesture.
    void ResetMenuState();

    static Stick ApplyDeadzone(float x, float y, float dz);

private:
    bool Trigger(bool& latched, float v) const;

    TouchMapperConfig cfg_;
    bool zl_latched_ = false, zr_latched_ = false, l_latched_ = false, r_latched_ = false;
    bool menu_was_down_ = false;
    bool menu_chord_used_ = false;
    double menu_down_s_ = 0.0;
    double plus_until_s_ = -1.0;
    bool y_was_down_in_shift_ = false;
};

}  // namespace lq

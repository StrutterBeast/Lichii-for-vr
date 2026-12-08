#include "touch_mapper.h"
#include <cmath>
#include <utility>

namespace lq {

Stick TouchMapper::ApplyDeadzone(float x, float y, float dz) {
    const float mag = std::sqrt(x * x + y * y);
    if (mag <= dz) return {};
    const float clamped = mag > 1.0f ? 1.0f : mag;
    const float scaled = (clamped - dz) / (1.0f - dz);  // rescale so output still reaches 1.0
    return {x / mag * scaled, y / mag * scaled};
}

bool TouchMapper::Trigger(bool& latched, float v) const {
    if (latched) {
        if (v < cfg_.trigger_release) latched = false;
    } else {
        if (v > cfg_.trigger_press) latched = true;
    }
    return latched;
}

TouchMapOutput TouchMapper::Map(const TouchState& t, double now_s) {
    TouchMapOutput out;
    SwitchPadState& p = out.pad;

    // ---- Menu: tap = +, hold = shift layer -------------------------------------------------
    const bool menu = t.left.menu;
    if (menu && !menu_was_down_) {
        menu_down_s_ = now_s;
        menu_chord_used_ = false;
    }
    const bool shift = menu && (now_s - menu_down_s_) >= cfg_.menu_hold_s;
    if (!menu && menu_was_down_) {
        const bool was_tap = (now_s - menu_down_s_) < cfg_.menu_hold_s && !menu_chord_used_;
        if (was_tap) plus_until_s_ = now_s + cfg_.plus_pulse_s;
    }
    menu_was_down_ = menu;
    p.Set(BTN_PLUS, now_s < plus_until_s_);

    // ---- Sticks ------------------------------------------------------------------------------
    const Stick ls = ApplyDeadzone(t.left.stick_x, t.left.stick_y, cfg_.stick_deadzone);
    const Stick rs = ApplyDeadzone(t.right.stick_x, t.right.stick_y, cfg_.stick_deadzone);
    p.right = rs;
    p.Set(BTN_LSTICK, t.left.stick_click);
    p.Set(BTN_RSTICK, t.right.stick_click && !shift);

    // ---- Shoulders / triggers (with hysteresis) --------------------------------------------
    p.Set(BTN_ZL, Trigger(zl_latched_, t.left.trigger));
    p.Set(BTN_ZR, Trigger(zr_latched_, t.right.trigger));
    p.Set(BTN_L, Trigger(l_latched_, t.left.grip));
    p.Set(BTN_R, Trigger(r_latched_, t.right.grip));

    if (shift) {
        // Left stick becomes the D-pad, face buttons become the missing system buttons.
        p.left = {};
        p.Set(BTN_DUP, ls.y > cfg_.dpad_threshold);
        p.Set(BTN_DDOWN, ls.y < -cfg_.dpad_threshold);
        p.Set(BTN_DLEFT, ls.x < -cfg_.dpad_threshold);
        p.Set(BTN_DRIGHT, ls.x > cfg_.dpad_threshold);
        p.Set(BTN_MINUS, t.left.primary);     // Menu + X
        p.Set(BTN_HOME, t.right.primary);     // Menu + A
        p.Set(BTN_CAPTURE, t.right.secondary);  // Menu + B
        const bool y = t.left.secondary;      // Menu + Y -> recenter (edge-triggered)
        out.recenter_requested = y && !y_was_down_in_shift_;
        y_was_down_in_shift_ = y;
        const bool r3 = t.right.stick_click;  // Menu + R3 -> quit to game list (edge-triggered)
        out.exit_requested = r3 && !r3_was_down_in_shift_;
        r3_was_down_in_shift_ = r3;
        if (ls.x != 0 || ls.y != 0 || t.left.primary || t.left.secondary || t.right.primary ||
            t.right.secondary || t.right.stick_click)
            menu_chord_used_ = true;
    } else {
        y_was_down_in_shift_ = false;
        r3_was_down_in_shift_ = false;
        p.left = ls;
        bool a = t.right.primary, b = t.right.secondary;
        bool x = t.left.primary, y = t.left.secondary;
        if (cfg_.swap_ab_xy) {  // Nintendo positions: bottom = B, top = X... per hand
            std::swap(a, b);
            std::swap(x, y);
        }
        p.Set(BTN_A, a);
        p.Set(BTN_B, b);
        p.Set(BTN_X, x);
        p.Set(BTN_Y, y);
        if (menu && (a || b || x || y)) menu_chord_used_ = true;
    }

    // ---- Motion (right controller acts as the Pro Controller's gyro) -----------------------
    if (cfg_.motion_enabled && t.right.tracked) {
        // OpenXR controller space: +X right, +Y up, +Z back (toward the user).
        // Switch Pro Controller:   +X right, +Y forward, +Z up.
        p.motion.gyro[0] = t.right.ang_vel[0];
        p.motion.gyro[1] = -t.right.ang_vel[2];
        p.motion.gyro[2] = t.right.ang_vel[1];
        // Accelerometers read specific force (acceleration minus gravity), so at rest they
        // point "up". Convert to g and re-axis the same way as the gyro.
        // NOTE: verify sign convention against Lichii's motion input on a real game.
        constexpr float kG = 9.80665f;
        float f[3];
        for (int i = 0; i < 3; ++i) f[i] = t.right.lin_acc[i] / kG - t.right.down_local[i];
        p.motion.accel[0] = f[0];
        p.motion.accel[1] = -f[2];
        p.motion.accel[2] = f[1];
        p.motion.valid = true;
    }
    return out;
}

}  // namespace lq

#include "input_mode_manager.h"

namespace lq {

ModeResult InputModeManager::Update(const ModeInputs& in) {
    ModeResult r;

    if (!started_) {
        started_ = true;
        // An explicit lock made before the first update wins over the startup default.
        if (!locked_) mode_ = in.gamepad_connected ? PlayMode::Flat : PlayMode::VR;
        last_switch_s_ = in.now_s;
        r.changed = true;
        r.reason = ModeReason::Startup;
    } else if (!locked_) {
        const bool can_switch = (in.now_s - last_switch_s_) >= cfg_.min_dwell_s;
        PlayMode want = mode_;
        ModeReason why = ModeReason::None;

        if (mode_ == PlayMode::Flat) {
            if (!in.gamepad_connected && in.touch_tracked) {
                want = PlayMode::VR;  // pad gone: fall back right away, ignore dwell
                why = ModeReason::GamepadDisconnected;
            } else if (in.touch_activity && !in.gamepad_activity && can_switch) {
                want = PlayMode::VR;
                why = ModeReason::TouchPickedUp;
            }
        } else {  // VR
            if (in.gamepad_connected && in.gamepad_activity && !in.touch_activity && can_switch) {
                want = PlayMode::Flat;
                why = ModeReason::GamepadUsed;
            }
        }

        if (want != mode_) {
            mode_ = want;
            last_switch_s_ = in.now_s;
            r.changed = true;
            r.reason = why;
        }
    }

    r.mode = mode_;
    // Flat is driven only by the gamepad: with it gone there is nothing to play with, even if a
    // Touch controller is tracked (a locked Flat mode never falls back to VR). Reconnecting
    // clears the request. VR needs a Touch controller or a gamepad.
    r.pause_requested = (mode_ == PlayMode::Flat && !in.gamepad_connected) ||
                        (mode_ == PlayMode::VR && !in.touch_tracked && !in.gamepad_connected);
    return r;
}

}  // namespace lq

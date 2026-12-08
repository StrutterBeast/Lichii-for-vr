// Lichii Quest port - decides Flat (gamepad + big virtual screen) vs VR (Touch controllers).
//
// Rules:
//  * Pick up the Touch controllers (they move, or you touch a button/trigger/thumbrest) -> VR.
//  * Press anything on a connected gamepad -> Flat.
//  * Gamepad unplugged while in Flat -> VR if Touch is tracked, otherwise pause and wait.
//    (If Flat is locked it never falls back: it pauses until the gamepad returns.)
//  * A short dwell time stops the mode flapping if both are used at once.
#pragma once

namespace lq {

enum class PlayMode { Flat, VR };

enum class ModeReason {
    None,
    Startup,
    TouchPickedUp,
    GamepadUsed,
    GamepadDisconnected,
};

struct ModeInputs {
    double now_s = 0.0;              // monotonic seconds
    bool   gamepad_connected = false;
    bool   gamepad_activity  = false;  // any button/stick past deadzone this tick
    bool   touch_tracked     = false;  // at least one Touch controller pose is active
    bool   touch_activity    = false;  // pick-up detected: motion, capacitive touch or press
};

struct ModeResult {
    PlayMode   mode = PlayMode::VR;
    bool       changed = false;
    ModeReason reason = ModeReason::None;
    bool       pause_requested = false;  // no usable input device at all
};

struct ModeConfig {
    double min_dwell_s = 0.75;  // minimum time between switches
};

class InputModeManager {
public:
    explicit InputModeManager(ModeConfig cfg = {}) : cfg_(cfg) {}

    ModeResult Update(const ModeInputs& in);
    PlayMode   Mode() const { return mode_; }

    // Lets the user lock a mode from the settings menu (nullptr-like: Unlock()).
    void Lock(PlayMode m) { locked_ = true; mode_ = m; }
    void Unlock() { locked_ = false; }

private:
    ModeConfig cfg_;
    PlayMode   mode_ = PlayMode::VR;
    bool       started_ = false;
    bool       locked_ = false;
    double     last_switch_s_ = -1e9;
};

}  // namespace lq

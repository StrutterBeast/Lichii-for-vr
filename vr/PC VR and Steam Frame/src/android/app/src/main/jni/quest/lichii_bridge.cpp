// SPDX-License-Identifier: GPL-3.0-or-later
// Lichii Quest port - concrete bridge onto Lichii's EmulationSession and virtual gamepad.
#include "emu_bridge.h"

#include <algorithm>
#include <chrono>
#include <mutex>

#include "common/settings.h"
#include "core/core.h"
#include "input_common/drivers/android.h"
#include "input_common/drivers/virtual_gamepad.h"
#include "input_common/main.h"
#include "jni/native.h"

namespace lq {
namespace {

using VB = InputCommon::VirtualGamepad::VirtualButton;
using VS = InputCommon::VirtualGamepad::VirtualStick;

struct ButtonMap {
    uint32_t bit;
    VB button;
};
constexpr ButtonMap kButtons[] = {
    {BTN_A, VB::ButtonA},         {BTN_B, VB::ButtonB},         {BTN_X, VB::ButtonX},
    {BTN_Y, VB::ButtonY},         {BTN_L, VB::TriggerL},        {BTN_R, VB::TriggerR},
    {BTN_ZL, VB::TriggerZL},      {BTN_ZR, VB::TriggerZR},      {BTN_PLUS, VB::ButtonPlus},
    {BTN_MINUS, VB::ButtonMinus}, {BTN_LSTICK, VB::StickL},     {BTN_RSTICK, VB::StickR},
    {BTN_DUP, VB::ButtonUp},      {BTN_DDOWN, VB::ButtonDown},  {BTN_DLEFT, VB::ButtonLeft},
    {BTN_DRIGHT, VB::ButtonRight}, {BTN_HOME, VB::ButtonHome}, {BTN_CAPTURE, VB::ButtonCapture},
};

// Lichii's phone-sensor path (EmulationActivity.onSensorChanged) feeds the virtual gamepad
// gyro in rad/s divided by 6, and accelerometer in g with the sign flipped (resting = -1 on
// the axis pointing up). Match that so motion games behave the same as on a phone.
// If a motion game turns the wrong way on the headset, flip the sign here.
constexpr float kGyroScale = 1.0f / 6.0f;
constexpr float kGyroSign[3] = {1.0f, 1.0f, 1.0f};
constexpr float kAccelSign = -1.0f;

class LichiiBridge final : public EmuBridge {
public:
    bool IsRunning() override { return EmulationSession::GetInstance().IsRunning(); }

    void SetPadState(int player, const SwitchPadState& s, double dt_s) override {
        auto& session = EmulationSession::GetInstance();
        if (!session.IsRunning()) return;
        auto* pad = session.GetInputSubsystem().GetVirtualGamepad();
        const std::size_t port = static_cast<std::size_t>(player);

        // Only send changes; the virtual gamepad fires callbacks per call.
        const uint32_t changed = s.buttons ^ last_buttons_;
        for (const auto& m : kButtons)
            if (changed & m.bit) pad->SetButtonState(port, m.button, s.Has(m.bit));
        last_buttons_ = s.buttons;

        pad->SetStickPosition(port, VS::Left, s.left.x, s.left.y);
        pad->SetStickPosition(port, VS::Right, s.right.x, s.right.y);

        if (s.motion.valid) {
            const auto us = static_cast<u64>(std::max(0.0, dt_s) * 1'000'000.0);
            pad->SetMotionState(port, us,
                                s.motion.gyro[0] * kGyroScale * kGyroSign[0],
                                s.motion.gyro[1] * kGyroScale * kGyroSign[1],
                                s.motion.gyro[2] * kGyroScale * kGyroSign[2],
                                s.motion.accel[0] * kAccelSign, s.motion.accel[1] * kAccelSign,
                                s.motion.accel[2] * kAccelSign);
        }
    }

    void ResetPad(int player) override {
        auto& session = EmulationSession::GetInstance();
        if (!session.IsRunning()) return;
        auto* pad = session.GetInputSubsystem().GetVirtualGamepad();
        const std::size_t port = static_cast<std::size_t>(player);
        for (const auto& m : kButtons) pad->SetButtonState(port, m.button, false);
        pad->SetStickPosition(port, VS::Left, 0.0f, 0.0f);
        pad->SetStickPosition(port, VS::Right, 0.0f, 0.0f);
        last_buttons_ = 0;
    }

    void GetRumble(int player, float& low, float& high) override {
        // Lichii mirrors player 1's rumble to the Android overlay output; we tap that.
        low = high = 0.0f;
        if (player == 0) InputCommon::Android::GetOverlayVibration(low, high);
    }

    void SetPortPause(bool paused) override {
        auto& session = EmulationSession::GetInstance();
        if (!session.IsRunning()) {
            port_paused_ = false;
            return;
        }
        if (paused && !port_paused_ && !session.IsPaused()) {
            session.PauseEmulation();
            port_paused_ = true;
        } else if (!paused && port_paused_) {
            session.UnPauseEmulation();
            port_paused_ = false;
        }
    }

    void ApplySettings(const SettingsMap& s, bool include_resolution) override {
        auto& by_key = Settings::values.linkage.by_key;
        for (const auto& [key, value] : s) {
            if (!include_resolution && key == "resolution_setup") continue;
            if (auto it = by_key.find(key); it != by_key.end() && it->second)
                it->second->LoadString(value);
        }
    }

    double SystemFrameMs() override {
        // GetAndResetPerfStats is shared with Lichii's perf overlay (hidden in the headset),
        // so sample at most twice a second and cache.
        const auto now = std::chrono::steady_clock::now();
        if (now - last_sample_ >= std::chrono::milliseconds(500)) {
            last_sample_ = now;
            cached_ms_ = -1.0;  // unknown unless this sample yields real work time
            auto& session = EmulationSession::GetInstance();
            if (session.IsRunning() && !session.IsPaused()) {
                const auto r = session.System().GetAndResetPerfStats();
                cached_ms_ = WorkMs(r.frametime * 1000.0, r.emulation_speed);
            }
        }
        return cached_ms_;
    }

private:
    // Real work per system frame, with speed-limiter sleeps taken out.
    // With the speed limiter on, PerfStats' frametime can contain the limiter's sleep, which
    // pins it near the target frame time and hides both headroom and (mildly) overload. The
    // limiter only sleeps when emulation is AHEAD of its target, so:
    //   * limiter off (or multicore, where it never sleeps) -> frametime is pure work;
    //   * limiter on, falling behind (speed below target) -> no sleeping happens, wall time per
    //     emulated frame is the work: 16.67 ms / emulation_speed;
    //   * limiter on, keeping up   -> work is unmeasurable (somewhere below the budget): unknown.
    // Returns < 0 for unknown, which the governor ignores.
    static double WorkMs(double frametime_ms, double emulation_speed) {
        // SpeedLimiter::DoSpeedLimiting returns immediately in multicore mode or with the limit off.
        if (Settings::values.use_multi_core.GetValue() || !Settings::SpeedLimitEnabled())
            return frametime_ms > 0.0 ? frametime_ms : -1.0;
        const double target = Settings::SpeedLimit() / 100.0;
        if (emulation_speed <= 0.0 || target <= 0.0) return -1.0;
        if (emulation_speed >= 0.97 * target) return -1.0;
        return (1000.0 / 60.0) / emulation_speed;
    }

    uint32_t last_buttons_ = 0;
    bool port_paused_ = false;
    std::chrono::steady_clock::time_point last_sample_{};
    double cached_ms_ = -1.0;
};

}  // namespace

EmuBridge* GetLichiiBridge() {
    static LichiiBridge bridge;
    return &bridge;
}

}  // namespace lq

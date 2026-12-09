// SPDX-License-Identifier: GPL-3.0-or-later
#include "lichii/xr/xr_host.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <future>
#include <map>
#include <mutex>
#include <optional>
#include <string>

#include "common/logging.h"
#include "common/param_package.h"
#include "common/settings.h"
#include "core/core.h"
#include "hid_core/frontend/emulated_controller.h"
#include "hid_core/hid_core.h"
#include "input_common/drivers/virtual_gamepad.h"
#include "input_common/main.h"
#include "lichii/xr/xr_desktop_app.h"

namespace lq {
namespace {

using VB = InputCommon::VirtualGamepad::VirtualButton;
using VS = InputCommon::VirtualGamepad::VirtualStick;

struct ButtonMap {
    uint32_t bit;
    VB button;
};
constexpr ButtonMap kButtons[] = {
    {BTN_A, VB::ButtonA},          {BTN_B, VB::ButtonB},         {BTN_X, VB::ButtonX},
    {BTN_Y, VB::ButtonY},          {BTN_L, VB::TriggerL},        {BTN_R, VB::TriggerR},
    {BTN_ZL, VB::TriggerZL},       {BTN_ZR, VB::TriggerZR},      {BTN_PLUS, VB::ButtonPlus},
    {BTN_MINUS, VB::ButtonMinus},  {BTN_LSTICK, VB::StickL},     {BTN_RSTICK, VB::StickR},
    {BTN_DUP, VB::ButtonUp},       {BTN_DDOWN, VB::ButtonDown},  {BTN_DLEFT, VB::ButtonLeft},
    {BTN_DRIGHT, VB::ButtonRight}, {BTN_HOME, VB::ButtonHome},   {BTN_CAPTURE, VB::ButtonCapture},
};

// Same motion convention as the Quest bridge (and Lichii's phone sensor path).
constexpr float kGyroScale = 1.0f / 6.0f;
constexpr float kGyroSign[3] = {1.0f, 1.0f, 1.0f};
constexpr float kAccelSign = -1.0f;

// Physical controllers as InputSubsystem::GetInputDevices names their engines.
bool IsGamepadEngine(const std::string& engine) {
    return engine == "sdl" || engine == "joycon" || engine == "gcpad";
}

// Keyboard-only play: a keyboard counts as the "gamepad" while player 1 is actually mapped to it
// (a keyboard device always exists, so its mere presence says nothing). Without this, a player
// with no controller would be paused forever in the headset.
bool PlayerOneUsesKeyboard() {
    const auto& p1 = Settings::values.players.GetValue()[0];
    for (const auto& binding : p1.buttons) {
        if (Common::ParamPackage{binding}.Get("engine", "") == "keyboard") {
            return true;
        }
    }
    return false;
}

// The XR thread is the only thread that feeds the virtual gamepad; controller callbacks
// arriving on any other thread are real gamepad (or keyboard) input.
thread_local bool tls_is_xr_thread = false;

std::optional<PresetId> ParsePreset(const char* s) {
    if (!s) {
        return std::nullopt;
    }
    std::string v = s;
    std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) { return std::tolower(c); });
    if (v == "potato") return PresetId::Potato;
    if (v == "low") return PresetId::Low;
    if (v == "balanced") return PresetId::Balanced;
    if (v == "high") return PresetId::High;
    if (v == "ultra") return PresetId::Ultra;
    return std::nullopt;
}

} // namespace

// EmuBridge for the Qt desktop app. The XR thread never touches Core::System except for the
// rumble values, which live in HIDCore for the whole life of the app.
class DesktopBridge final : public EmuBridge {
public:
    DesktopBridge(Core::System& system, InputCommon::InputSubsystem& input,
                  std::function<void(bool)> set_paused)
        : system_(system), input_(input), set_paused_(std::move(set_paused)) {}

    std::atomic<bool> running{false};
    // Set when the host gives up on a stuck XR thread: every call from it becomes a no-op, so it
    // can never touch input, HID or settings after Stop() has returned.
    std::atomic<bool> detached{false};
    std::atomic<bool> gamepad_connected{false};
    std::atomic<bool> gamepad_activity{false};
    std::atomic<double> frame_ms{-1.0};

    bool IsRunning() override { return running; }

    void SetPadState(int player, const SwitchPadState& s, double dt_s) override {
        if (detached) {
            return;
        }
        auto* pad = input_.GetVirtualGamepad();
        const std::size_t port = static_cast<std::size_t>(player);
        const uint32_t changed = s.buttons ^ last_buttons_;
        for (const auto& m : kButtons) {
            if (changed & m.bit) {
                pad->SetButtonState(port, m.button, s.Has(m.bit));
            }
        }
        last_buttons_ = s.buttons;
        pad->SetStickPosition(port, VS::Left, s.left.x, s.left.y);
        pad->SetStickPosition(port, VS::Right, s.right.x, s.right.y);
        if (s.motion.valid) {
            const auto us = static_cast<u64>(std::max(0.0, dt_s) * 1'000'000.0);
            pad->SetMotionState(port, us, s.motion.gyro[0] * kGyroScale * kGyroSign[0],
                                s.motion.gyro[1] * kGyroScale * kGyroSign[1],
                                s.motion.gyro[2] * kGyroScale * kGyroSign[2],
                                s.motion.accel[0] * kAccelSign, s.motion.accel[1] * kAccelSign,
                                s.motion.accel[2] * kAccelSign);
        }
    }

    void ResetPad(int player) override {
        if (detached) {
            return;
        }
        auto* pad = input_.GetVirtualGamepad();
        const std::size_t port = static_cast<std::size_t>(player);
        for (const auto& m : kButtons) {
            pad->SetButtonState(port, m.button, false);
        }
        pad->SetStickPosition(port, VS::Left, 0.0f, 0.0f);
        pad->SetStickPosition(port, VS::Right, 0.0f, 0.0f);
        last_buttons_ = 0;
    }

    // Desktop meaning: low = left Joy-Con side -> left hand, high = right side -> right hand.
    void GetRumble(int player, float& left, float& right) override {
        left = right = 0.0f;
        if (player != 0 || !running || detached) {
            return;
        }
        auto& hid = system_.HIDCore();
        for (const auto id : {Core::HID::NpadIdType::Player1, Core::HID::NpadIdType::Handheld}) {
            const auto* c = hid.GetEmulatedController(id);
            if (!c) {
                continue;
            }
            const auto l = c->GetActualVibrationValue(Core::HID::DeviceIndex::Left);
            const auto r = c->GetActualVibrationValue(Core::HID::DeviceIndex::Right);
            left = std::max({left, l.low_amplitude, l.high_amplitude});
            right = std::max({right, r.low_amplitude, r.high_amplitude});
        }
    }

    void SetPortPause(bool paused) override {
        if (detached) {
            return;
        }
        if (paused != port_paused_ && set_paused_) {
            set_paused_(paused);
        }
        port_paused_ = paused;
    }

    // Preset values are temporary. They are written to the settings' CUSTOM (per-game) slot, which
    // normal config saves never write, and the previous state is restored by RestoreSettings().
    // Settings without a custom slot (not Switchable) cannot be kept out of a config save, so
    // they are left alone.
    void ApplySettings(const SettingsMap& s, bool include_resolution) override {
        if (detached) {
            return;
        }
        std::scoped_lock lock{settings_mutex_};
        auto& by_key = Settings::values.linkage.by_key;
        for (const auto& [key, value] : s) {
            if (!include_resolution && key == "resolution_setup") {
                continue;
            }
            const auto it = by_key.find(key);
            if (it == by_key.end() || !it->second) {
                continue;
            }
            Settings::BasicSetting* setting = it->second;
            if (!setting->Switchable()) {
                LOG_DEBUG(Frontend, "[VR] preset key '{}' has no custom slot, skipped", key);
                continue;
            }
            const auto [saved, inserted] = originals_.try_emplace(key);
            if (inserted) {
                saved->second.was_global = setting->UsingGlobal();
                saved->second.value = setting->ToString();
            }
            setting->SetGlobal(false); // from here on the custom slot is in effect
            setting->LoadString(value);
        }
    }

    void RestoreSettings() {
        std::scoped_lock lock{settings_mutex_};
        auto& by_key = Settings::values.linkage.by_key;
        for (const auto& [key, saved] : originals_) {
            const auto it = by_key.find(key);
            if (it == by_key.end() || !it->second) {
                continue;
            }
            if (!saved.was_global) {
                it->second->LoadString(saved.value); // a per-game custom value was in effect
            }
            it->second->SetGlobal(saved.was_global);
        }
        originals_.clear();
    }

    double SystemFrameMs() override { return frame_ms; }

private:
    Core::System& system_;
    InputCommon::InputSubsystem& input_;
    std::function<void(bool)> set_paused_;
    uint32_t last_buttons_ = 0;
    bool port_paused_ = false;
    std::mutex settings_mutex_;
    struct SavedSetting {
        std::string value;     // effective value before VR touched it
        bool was_global = true; // whether the global slot was the effective one
    };
    std::map<std::string, SavedSetting> originals_;
};

// Hooks as seen by one XR session. Stop() clears `live`, so a thread that is abandoned (and may
// still fire callbacks later) can never call into a MainWindow that has moved on.
struct SessionHooks {
    XrHost::Hooks hooks;
    std::atomic<bool> live{true};
};

XrHost::XrHost(Core::System& system, InputCommon::InputSubsystem& input, Hooks hooks)
    : system_(system), input_(input), hooks_(std::move(hooks)) {}

XrHost::~XrHost() {
    Stop();
}

bool XrHost::BeforeLoad() {
    Stop();
    if (const char* e = std::getenv("LICHII_XR"); e && std::string{e} == "0") {
        return false;
    }
    session_hooks_ = std::make_shared<SessionHooks>();
    session_hooks_->hooks = hooks_;
    bridge_ = std::make_unique<DesktopBridge>(
        system_, input_, [box = session_hooks_](bool paused) {
            if (box->live && box->hooks.set_paused) box->hooks.set_paused(paused);
        });
    PollDevices();

#if defined(__aarch64__) || defined(_M_ARM64)
    const std::string model = "steam frame"; // native SteamOS ARM64 build
#else
    const std::string model = "pc";          // everything rendered on the PC GPU
#endif
    const PresetId fallback = DefaultPresetForModel(model);
    const PresetId user_max = ParsePreset(std::getenv("LICHII_XR_PRESET")).value_or(fallback);
    const PresetId start = std::min(fallback, user_max);

    DesktopCallbacks cb;
    std::promise<bool> ready;
    auto ready_future = ready.get_future();
    auto ready_ptr = std::make_shared<std::promise<bool>>(std::move(ready));
    cb.on_init_result = [ready_ptr](bool ok) { ready_ptr->set_value(ok); };
    cb.on_exit = [box = session_hooks_] {
        if (box->live && box->hooks.stop_game) box->hooks.stop_game();
    };
    cb.on_mode = [box = session_hooks_](PlayMode m) {
        if (box->live && box->hooks.mode_changed) box->hooks.mode_changed(m == PlayMode::VR);
    };

    app_ = std::make_unique<XrDesktopApp>(std::move(cb), bridge_.get(), start, user_max);
    if (const char* m = std::getenv("LICHII_XR_MODE")) {
        const std::string mode = m;
        if (mode == "flat") app_->SetModeLock(0);
        if (mode == "vr") app_->SetModeLock(1);
    }
    app_->SetGamepadConnected(bridge_->gamepad_connected);
    bridge_->running = true;

    XrDesktopApp* app = app_.get();
    thread_done_ = std::make_shared<std::atomic<bool>>(false);
    thread_ = std::thread([app, done = thread_done_] {
        tls_is_xr_thread = true;
        app->Run();
        *done = true;
    });

    // xrCreateInstance can start SteamVR, which takes a few seconds on a cold start.
    const bool ok = ready_future.wait_for(std::chrono::seconds(15)) == std::future_status::ready &&
                    ready_future.get();
    if (!ok) {
        LOG_INFO(Frontend, "[VR] no OpenXR headset available, playing on the desktop");
        Stop();
        return false;
    }
    LOG_INFO(Frontend, "[VR] started on '{}'", app_->SystemName());
    return true;
}

void XrHost::OnGameStarted() {
    if (!app_) {
        return;
    }
    // Any button or stick change on player 1 / handheld that did not come from the XR thread is
    // physical input: switch to the flat cinema screen.
    auto& hid = system_.HIDCore();
    const Core::HID::NpadIdType ids[2] = {Core::HID::NpadIdType::Player1,
                                          Core::HID::NpadIdType::Handheld};
    for (int i = 0; i < 2; ++i) {
        auto* c = hid.GetEmulatedController(ids[i]);
        if (!c || callback_keys_[i] >= 0) {
            continue;
        }
        DesktopBridge* bridge = bridge_.get();
        XrDesktopApp* app = app_.get();
        callback_keys_[i] = c->SetCallback({
            .on_change =
                [bridge, app](Core::HID::ControllerTriggerType type) {
                    if (tls_is_xr_thread) return;
                    if (type == Core::HID::ControllerTriggerType::Button ||
                        type == Core::HID::ControllerTriggerType::Stick ||
                        type == Core::HID::ControllerTriggerType::Trigger) {
                        bridge->gamepad_activity = true;
                        app->NotifyGamepadActivity();
                    }
                },
            .is_npad_service = false,
        });
    }
}

void XrHost::Stop() {
    auto& hid = system_.HIDCore();
    const Core::HID::NpadIdType ids[2] = {Core::HID::NpadIdType::Player1,
                                          Core::HID::NpadIdType::Handheld};
    for (int i = 0; i < 2; ++i) {
        if (callback_keys_[i] >= 0) {
            if (auto* c = hid.GetEmulatedController(ids[i])) {
                c->DeleteCallback(callback_keys_[i]);
            }
            callback_keys_[i] = -1;
        }
    }
    if (session_hooks_) {
        session_hooks_->live = false; // no more callbacks into MainWindow from this session
    }
    if (app_) {
        app_->RequestExit();
    }
    bool abandoned = false;
    if (thread_.joinable()) {
        // xrWaitFrame & co. can hang inside a misbehaving runtime: never wait forever on the
        // thread that runs them (this is called from the UI thread, at boot and at shutdown).
        constexpr auto kStopWait = std::chrono::seconds(2);
        const auto deadline = std::chrono::steady_clock::now() + kStopWait;
        while (!*thread_done_ && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (*thread_done_) {
            thread_.join();
        } else {
            LOG_ERROR(Frontend, "[VR] XR thread did not exit within {} s; abandoning it",
                      kStopWait.count());
            abandoned = true;
            if (bridge_) {
                bridge_->detached = true; // everything it still calls is now a no-op
            }
            thread_.detach();
        }
    }
    thread_done_.reset();
    session_hooks_.reset();
    if (bridge_) {
        bridge_->running = false;
        bridge_->RestoreSettings();
    }
    if (abandoned) {
        // The stuck thread still holds pointers to the app and the bridge: leak them (a few
        // hundred bytes, once) instead of freeing memory under it.
        (void)app_.release();
        (void)bridge_.release();
    } else {
        app_.reset();
        bridge_.reset();
    }
}

// Real work per emulated frame, speed-limiter sleeps excluded (the governor would otherwise see
// a frame time pinned at the target and never find headroom). The limiter only sleeps when
// emulation is ahead of its target, and never in multicore mode or with the limit off.
static double WorkMs(double frametime_s, double emulation_speed) {
    const double frametime_ms = frametime_s * 1000.0;
    if (Settings::values.use_multi_core.GetValue() || !Settings::SpeedLimitEnabled()) {
        return frametime_ms > 0.0 ? frametime_ms : -1.0;
    }
    const double target = Settings::SpeedLimit() / 100.0;
    if (emulation_speed <= 0.0 || target <= 0.0 || emulation_speed >= 0.97 * target) {
        return -1.0; // keeping up while limited: work is somewhere below the budget, unknown
    }
    return (1000.0 / 60.0) / emulation_speed; // behind target: nothing slept, wall time = work
}

void XrHost::OnPerfStats(double frametime_s, double emulation_speed) {
    if (bridge_) {
        bridge_->frame_ms = WorkMs(frametime_s, emulation_speed);
    }
}

void XrHost::PollDevices() {
    if (!bridge_) {
        return;
    }
    bool connected = false;
    for (const auto& device : input_.GetInputDevices()) {
        if (IsGamepadEngine(device.Get("engine", ""))) {
            connected = true;
            break;
        }
    }
    if (!connected) {
        connected = PlayerOneUsesKeyboard();
    }
    bridge_->gamepad_connected = connected;
    if (app_) {
        app_->SetGamepadConnected(connected);
    }
}

} // namespace lq

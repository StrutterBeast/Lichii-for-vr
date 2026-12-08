// SPDX-License-Identifier: GPL-3.0-or-later
// Lichii VR port - desktop host lifecycle (PC VR / Steam Frame).
//
// MainWindow owns one XrHost. BeforeLoad() is called right before a game is loaded: if VR is
// enabled and an OpenXR runtime with a headset answers, the XR thread starts and the boot
// preset (including internal resolution) is applied. Stop() runs when the game stops and puts
// every setting it changed back, so nothing VR-specific is saved to the user's config.
//
// Environment overrides (handy for testing, all optional):
//   LICHII_XR=0                     never start VR
//   LICHII_XR_PRESET=potato|low|balanced|high|ultra   highest preset the governor may use
//   LICHII_XR_MODE=auto|flat|vr     lock the play mode
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <thread>

namespace Core {
class System;
}
namespace InputCommon {
class InputSubsystem;
}

namespace lq {

class XrDesktopApp;
class DesktopBridge;
enum class PlayMode;

class XrHost {
public:
    // All hooks are called from the XR thread; MainWindow queues them onto the UI thread.
    struct Hooks {
        std::function<void(bool paused)> set_paused; // only for pauses VR itself requested
        std::function<void()> stop_game;             // Menu + R3
        std::function<void(bool vr)> mode_changed;   // status bar message
    };

    XrHost(Core::System& system, InputCommon::InputSubsystem& input, Hooks hooks);
    ~XrHost();

    /// Starts VR for the next game if possible. Blocks up to a few seconds for the runtime.
    bool BeforeLoad();
    /// Game is running: start listening for physical gamepad input.
    void OnGameStarted();
    /// Game stopped (or failed to load): stop VR and restore settings. Safe to call repeatedly.
    void Stop();

    /// From the status bar's perf sample (seconds per emulated frame).
    void OnPerfStats(double frametime_s);
    /// Called about once a second on the UI thread: refreshes "is a gamepad connected".
    void PollDevices();

    [[nodiscard]] bool Active() const { return app_ != nullptr; }

private:
    Core::System& system_;
    InputCommon::InputSubsystem& input_;
    Hooks hooks_;
    std::unique_ptr<DesktopBridge> bridge_;
    std::unique_ptr<XrDesktopApp> app_;
    std::thread thread_;
    int callback_keys_[2] = {-1, -1};
};

} // namespace lq

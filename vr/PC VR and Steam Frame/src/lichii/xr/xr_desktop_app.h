// SPDX-License-Identifier: GPL-3.0-or-later
// Lichii VR port - desktop OpenXR host (PC VR through SteamVR / any OpenXR runtime, and Steam
// Frame running Lichii natively on SteamOS ARM64).
//
// Video path: RendererVulkan publishes each finished frame to VideoCore::XrMirror (RGBA8,
// read back without stalls). This host owns a separate small Vulkan device created through
// XR_KHR_vulkan_enable2 and copies the newest frame into its swapchain, shown as one quad layer.
// Lichii's own device, queue and window are never touched by the XR runtime.
#pragma once

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#define XR_USE_GRAPHICS_API_VULKAN
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "emu_bridge.h"
#include "input_mode_manager.h"
#include "perf_presets.h"
#include "touch_mapper.h"

namespace Common {
class DynamicLibrary;
}

namespace lq {

struct DesktopCallbacks {
    std::function<void()> on_exit;               // Menu + R3: stop the game
    std::function<void(PlayMode)> on_mode;       // status bar message
    std::function<void(bool ok)> on_init_result; // once, after Init
};

class XrDesktopApp {
public:
    XrDesktopApp(DesktopCallbacks cb, EmuBridge* emu, PresetId start, PresetId user_max);
    ~XrDesktopApp();

    // Runs Init + the frame loop on the calling thread until RequestExit. False if init failed.
    bool Run();
    void RequestExit() { exit_requested_ = true; }

    void SetGamepadConnected(bool c) { gamepad_connected_ = c; }
    void NotifyGamepadActivity() { gamepad_activity_ = true; }
    void SetModeLock(int lock) { pending_mode_lock_ = lock; } // -1 auto, 0 flat, 1 vr
    int CurrentPreset() const { return current_preset_.load(); }
    std::string SystemName() const;

private:
    struct Vk;

    bool Init();
    bool InitInstance();
    bool InitVulkan();
    bool InitSession();
    bool InitActions();
    bool InitSwapchain();
    void ApplyPreset(PresetId id, bool boot);

    void PollEvents();
    void Frame();
    bool UploadLatestFrame();
    void ReadControllers(XrTime t, double dt, TouchState& out, bool& activity, bool& tracked);
    void Recenter(XrTime t);
    void Rumble(int hand, float amp);
    void Shutdown();

    DesktopCallbacks cb_;
    EmuBridge* emu_;

    XrInstance instance_ = XR_NULL_HANDLE;
    XrSystemId system_ = XR_NULL_SYSTEM_ID;
    std::string system_name_;
    XrSession session_ = XR_NULL_HANDLE;
    XrSessionState state_ = XR_SESSION_STATE_UNKNOWN;
    bool session_running_ = false;
    XrSpace local_space_ = XR_NULL_HANDLE;
    XrSpace view_space_ = XR_NULL_HANDLE;
    PFN_xrRequestDisplayRefreshRateFB pfn_set_refresh_ = nullptr;
    PFN_xrPerfSettingsSetPerformanceLevelEXT pfn_perf_level_ = nullptr;

    std::shared_ptr<Common::DynamicLibrary> vk_library_;
    std::unique_ptr<Vk> vk_;

    XrActionSet set_ = XR_NULL_HANDLE;
    XrAction a_trigger_ = XR_NULL_HANDLE, a_grip_ = XR_NULL_HANDLE, a_stick_ = XR_NULL_HANDLE,
             a_stick_click_ = XR_NULL_HANDLE, a_primary_ = XR_NULL_HANDLE,
             a_secondary_ = XR_NULL_HANDLE, a_menu_ = XR_NULL_HANDLE, a_touch_ = XR_NULL_HANDLE,
             a_pose_ = XR_NULL_HANDLE, a_haptic_ = XR_NULL_HANDLE;
    XrPath hand_[2] = {XR_NULL_PATH, XR_NULL_PATH};
    XrSpace hand_space_[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
    float prev_lin_vel_[2][3] = {};
    bool rumbling_[2] = {false, false};

    XrSwapchain screen_ = XR_NULL_HANDLE;
    std::vector<XrSwapchainImageVulkan2KHR> screen_images_;
    bool screen_bgra_ = false;    // swapchain is BGRA: swizzle while copying
    bool screen_has_image_ = false;
    int screen_w_ = 0, screen_h_ = 0;
    std::vector<uint8_t> frame_pixels_;
    uint64_t frame_serial_ = 0;
    XrPosef screen_pose_{{0, 0, 0, 1}, {0, 0, -2}};
    bool needs_recenter_ = true;

    InputModeManager modes_;
    TouchMapper mapper_;
    PerfGovernor governor_;
    PresetId applied_preset_;
    PresetId user_max_;
    std::atomic<int> current_preset_;
    bool pad_neutral_sent_ = true;
    double start_s_ = 0, last_s_ = 0;

    std::atomic<bool> exit_requested_{false};
    std::atomic<bool> gamepad_connected_{false};
    std::atomic<bool> gamepad_activity_{false};
    std::atomic<int> pending_mode_lock_{-2};
};

}  // namespace lq

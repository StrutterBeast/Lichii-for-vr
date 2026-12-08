// Lichii Quest port - OpenXR host: one virtual screen, Touch input, mode switching, perf control.
#pragma once
#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_VULKAN
#include <jni.h>
#include <vulkan/vulkan.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <atomic>
#include <vector>

#include "../core/input_mode_manager.h"
#include "../core/perf_presets.h"
#include "../core/touch_mapper.h"
#include "emu_bridge.h"

namespace lq {

struct ScreenPlacement {
    float distance_m;
    float width_m;
    float height_offset_m;  // relative to eye height
};

class XrApp {
public:
    XrApp(JavaVM* vm, jobject activity, EmuBridge* emu, PresetId start_preset);
    ~XrApp();

    bool Init();
    void Run();   // blocks until the app exits; call on its own thread
    void RequestExit() { exit_requested_ = true; }

    // Called from Java (any thread).
    void SetGamepadConnected(bool c) { gamepad_connected_ = c; }
    void NotifyGamepadActivity() { gamepad_activity_ = true; }
    void SetUserMaxPreset(PresetId p) { pending_user_max_ = static_cast<int>(p); }
    void SetModeLock(int lock) { pending_mode_lock_ = lock; }  // -1 auto, 0 flat, 1 vr

private:
    bool InitLoaderAndInstance();
    bool InitVulkan();
    bool InitSession();
    bool InitActions();
    bool CreateScreenSwapchain(int w, int h);
    void DestroyScreenSwapchain();
    void ApplyPreset(PresetId id, bool boot);

    void PollEvents();
    void EndSessionSafely();  // quiesce emulator output, then xrEndSession
    void Frame();
    void ReadTouch(XrTime t, double dt, TouchState& out, bool& any_activity, bool& tracked);
    void Recenter(XrTime t);
    void Rumble(int hand, float amp);

    // platform
    JavaVM* vm_;
    jobject activity_;
    EmuBridge* emu_;

    // xr
    XrInstance instance_ = XR_NULL_HANDLE;
    XrSystemId system_ = XR_NULL_SYSTEM_ID;
    XrSession session_ = XR_NULL_HANDLE;
    XrSessionState state_ = XR_SESSION_STATE_UNKNOWN;
    bool session_running_ = false;
    XrSpace local_space_ = XR_NULL_HANDLE;
    XrSpace view_space_ = XR_NULL_HANDLE;

    bool has_refresh_ext_ = false;
    bool has_perf_ext_ = false;
    PFN_xrRequestDisplayRefreshRateFB pfn_set_refresh_ = nullptr;
    PFN_xrPerfSettingsSetPerformanceLevelEXT pfn_perf_level_ = nullptr;

    // actions
    XrActionSet set_ = XR_NULL_HANDLE;
    XrAction a_trigger_ = XR_NULL_HANDLE, a_grip_ = XR_NULL_HANDLE, a_stick_ = XR_NULL_HANDLE,
             a_stick_click_ = XR_NULL_HANDLE, a_primary_ = XR_NULL_HANDLE,
             a_secondary_ = XR_NULL_HANDLE, a_menu_ = XR_NULL_HANDLE, a_touch_ = XR_NULL_HANDLE,
             a_pose_ = XR_NULL_HANDLE, a_haptic_ = XR_NULL_HANDLE;
    XrPath hand_[2] = {XR_NULL_PATH, XR_NULL_PATH};
    XrSpace hand_space_[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
    float prev_lin_vel_[2][3] = {};
    bool rumbling_[2] = {false, false};

    // vulkan (shared with Lichii)
    SharedVulkan vk_;
    VkCommandPool cmd_pool_ = VK_NULL_HANDLE;
    std::vector<VkCommandBuffer> cmds_;
    std::vector<VkFence> fences_;

    // screen
    XrSwapchain screen_ = XR_NULL_HANDLE;
    int screen_w_ = 0, screen_h_ = 0;
    std::vector<XrSwapchainImageVulkan2KHR> screen_images_;
    XrPosef screen_pose_{{0, 0, 0, 1}, {0, 0, -2}};
    bool needs_recenter_ = true;
    bool have_frame_ = false;

    // logic
    InputModeManager modes_;
    TouchMapper mapper_;
    PerfGovernor governor_;
    PresetId applied_preset_;
    bool pad_neutral_sent_ = false;
    double start_s_ = 0, last_s_ = 0;

    std::atomic<bool> exit_requested_{false};
    std::atomic<bool> gamepad_connected_{false};
    std::atomic<bool> gamepad_activity_{false};
    std::atomic<int> pending_user_max_{-1};
    std::atomic<int> pending_mode_lock_{-2};
};

}  // namespace lq

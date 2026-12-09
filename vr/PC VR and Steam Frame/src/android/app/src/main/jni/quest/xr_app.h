// SPDX-License-Identifier: GPL-3.0-or-later
// Lichii Quest port - OpenXR host.
//
// How video gets into the headset without touching Lichii's renderer:
//   1. We open an OpenXR session with a tiny EGL/GLES context (needed only to satisfy OpenXR).
//   2. We ask the compositor for an *Android Surface* swapchain (XR_KHR_android_surface_swapchain).
//   3. That Surface goes to Java, which hands it to Lichii exactly like a SurfaceView surface.
//   4. Lichii's Vulkan renderer (FSR included) draws into it; we show it as a quad layer.
#pragma once
#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#include <EGL/egl.h>
#include <jni.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <atomic>
#include <condition_variable>
#include <mutex>

#include "emu_bridge.h"
#include "input_mode_manager.h"
#include "perf_presets.h"
#include "touch_mapper.h"

namespace lq {

struct ScreenPlacement {
    float distance_m;
    float width_m;
    float height_offset_m;
};

struct JavaCallbacks {
    JavaVM* vm = nullptr;
    jclass bridge_class = nullptr;      // global ref to QuestBridge
    jmethodID on_surface = nullptr;     // static void onXrSurface(Surface)
    jmethodID on_exit = nullptr;        // static void onExitRequested()
    jmethodID on_mode = nullptr;        // static void onModeChanged(int)  0 flat, 1 vr
    jmethodID on_failed = nullptr;      // static void onXrInitFailed()
    jmethodID on_exiting = nullptr;     // static void onXrHostExiting()
};

class XrApp {
public:
    XrApp(jobject activity, JavaCallbacks cb, EmuBridge* emu, PresetId start, PresetId user_max);
    ~XrApp();

    // Runs Init + the frame loop on the calling thread until exit. Returns false if init failed.
    bool Run();
    void RequestExit() { exit_requested_ = true; }

    void SetGamepadConnected(bool c) { gamepad_connected_ = c; }
    void NotifyGamepadActivity() { gamepad_activity_ = true; }
    void SetModeLock(int lock) { pending_mode_lock_ = lock; }  // -1 auto, 0 flat, 1 vr
    int CurrentPreset() const { return current_preset_.load(); }

    // Applies the current preset's emulator settings including internal resolution. Called (from
    // any thread) once the game's own configuration is loaded, right before it boots.
    void ApplyBootPreset() { ApplyPreset(static_cast<PresetId>(current_preset_.load()), true); }
    // Java confirms Lichii no longer writes to the headset surface (see Run()).
    void NotifySurfaceReleased();

private:
    bool Init(JNIEnv* env);
    bool InitInstance();
    bool InitEgl();
    bool InitSession();
    bool InitActions();
    bool CreateSurfaceSwapchain(JNIEnv* env);
    void ApplyPreset(PresetId id, bool boot);

    void PollEvents();
    void Frame(JNIEnv* env);
    void ReadTouch(XrTime t, double dt, TouchState& out, bool& activity, bool& tracked);
    void Recenter(XrTime t);
    void Rumble(int hand, float amp);
    void Shutdown();

    jobject activity_;
    JavaCallbacks cb_;
    EmuBridge* emu_;

    XrInstance instance_ = XR_NULL_HANDLE;
    XrSystemId system_ = XR_NULL_SYSTEM_ID;
    XrSession session_ = XR_NULL_HANDLE;
    XrSessionState state_ = XR_SESSION_STATE_UNKNOWN;
    bool session_running_ = false;
    XrSpace local_space_ = XR_NULL_HANDLE;
    XrSpace view_space_ = XR_NULL_HANDLE;

    PFN_xrRequestDisplayRefreshRateFB pfn_set_refresh_ = nullptr;
    PFN_xrPerfSettingsSetPerformanceLevelEXT pfn_perf_level_ = nullptr;
    PFN_xrCreateSwapchainAndroidSurfaceKHR pfn_surface_swapchain_ = nullptr;

    EGLDisplay egl_display_ = EGL_NO_DISPLAY;
    EGLConfig egl_config_ = nullptr;
    EGLContext egl_context_ = EGL_NO_CONTEXT;
    EGLSurface egl_pbuffer_ = EGL_NO_SURFACE;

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
    jobject screen_surface_ = nullptr;  // global ref
    int screen_w_ = 0, screen_h_ = 0;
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

    std::mutex preset_mutex_;  // ApplyPreset writes Settings; boot (Java) and governor (XR) race
    std::mutex surface_mutex_;
    std::condition_variable surface_cv_;
    bool surface_released_ = false;
    std::atomic<bool> runtime_exit_{false};  // the XR runtime ended the session (not RequestExit)

    std::atomic<bool> exit_requested_{false};
    std::atomic<bool> gamepad_connected_{false};
    std::atomic<bool> gamepad_activity_{false};
    std::atomic<int> pending_mode_lock_{-2};
};

}  // namespace lq

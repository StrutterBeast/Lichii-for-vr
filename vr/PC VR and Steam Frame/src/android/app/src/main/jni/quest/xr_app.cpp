// SPDX-License-Identifier: GPL-3.0-or-later
#include "xr_app.h"

#include <android/log.h>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "LichiiQuest", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "LichiiQuest", __VA_ARGS__)
#define XR_OK(x) (XR_SUCCEEDED(x))
#define XR_CHECK(call)                                                            \
    do {                                                                          \
        XrResult r_ = (call);                                                     \
        if (XR_FAILED(r_)) {                                                      \
            LOGE("%s failed: %d", #call, static_cast<int>(r_));                   \
            return false;                                                         \
        }                                                                         \
    } while (0)

namespace lq {

namespace {
struct V3 {
    float x, y, z;
};
V3 Rotate(const XrQuaternionf& q, V3 v) {
    const V3 u{q.x, q.y, q.z};
    const float s = q.w;
    const float d = u.x * v.x + u.y * v.y + u.z * v.z;
    const float uu = u.x * u.x + u.y * u.y + u.z * u.z;
    const V3 c{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
    return {2 * d * u.x + (s * s - uu) * v.x + 2 * s * c.x,
            2 * d * u.y + (s * s - uu) * v.y + 2 * s * c.y,
            2 * d * u.z + (s * s - uu) * v.z + 2 * s * c.z};
}
XrQuaternionf Inverse(const XrQuaternionf& q) { return {-q.x, -q.y, -q.z, q.w}; }
XrQuaternionf YawOnly(const XrQuaternionf& q) {
    const V3 fwd = Rotate(q, {0, 0, -1});
    const float yaw = std::atan2(-fwd.x, -fwd.z);
    return {0, std::sin(yaw / 2), 0, std::cos(yaw / 2)};
}
float Len(V3 v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

constexpr ScreenPlacement kFlatScreen{3.0f, 3.2f, -0.15f};  // cinema screen for gamepad play
constexpr ScreenPlacement kVrScreen{1.5f, 1.5f, -0.10f};    // closer screen while holding Touch

// Emulated Switch "system frames" run at 60 Hz; the governor compares real work per frame
// against that budget (EmuBridge::SystemFrameMs strips speed-limiter sleeps).
constexpr double kSystemFps = 60.0;

XrPerfSettingsLevelEXT ToXr(XrPerfLevel l) {
    switch (l) {
    case XrPerfLevel::PowerSavings:
        return XR_PERF_SETTINGS_LEVEL_POWER_SAVINGS_EXT;
    case XrPerfLevel::SustainedLow:
        return XR_PERF_SETTINGS_LEVEL_SUSTAINED_LOW_EXT;
    case XrPerfLevel::SustainedHigh:
        return XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT;
    case XrPerfLevel::Boost:
        return XR_PERF_SETTINGS_LEVEL_BOOST_EXT;
    }
    return XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT;
}
}  // namespace

XrApp::XrApp(jobject activity, JavaCallbacks cb, EmuBridge* emu, PresetId start, PresetId user_max)
    : activity_(activity), cb_(cb), emu_(emu), governor_(start, user_max, kSystemFps),
      applied_preset_(start), user_max_(user_max), current_preset_(static_cast<int>(start)) {}

XrApp::~XrApp() = default;

// ---- init ------------------------------------------------------------------------------------
bool XrApp::Init(JNIEnv* env) {
    if (!InitInstance() || !InitEgl() || !InitSession() || !InitActions()) return false;
    // The emulator settings of the boot preset are NOT applied here: the game's own configuration
    // has not been loaded yet and would overwrite them. Kotlin calls ApplyBootPreset() after the
    // config load, right before the game boots.
    return CreateSurfaceSwapchain(env);
}

bool XrApp::InitInstance() {
    PFN_xrInitializeLoaderKHR init_loader = nullptr;
    XR_CHECK(xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR",
                                   reinterpret_cast<PFN_xrVoidFunction*>(&init_loader)));
    XrLoaderInitInfoAndroidKHR li{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
    li.applicationVM = cb_.vm;
    li.applicationContext = activity_;
    XR_CHECK(init_loader(reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR*>(&li)));

    uint32_t n = 0;
    xrEnumerateInstanceExtensionProperties(nullptr, 0, &n, nullptr);
    std::vector<XrExtensionProperties> props(n, {XR_TYPE_EXTENSION_PROPERTIES});
    xrEnumerateInstanceExtensionProperties(nullptr, n, &n, props.data());
    auto has = [&](const char* name) {
        for (auto& p : props)
            if (!std::strcmp(p.extensionName, name)) return true;
        return false;
    };

    std::vector<const char*> exts = {XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME,
                                     XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME,
                                     XR_KHR_ANDROID_SURFACE_SWAPCHAIN_EXTENSION_NAME};
    for (auto e : exts) {
        if (!has(e)) {
            LOGE("runtime is missing required extension %s", e);
            return false;
        }
    }
    const bool has_refresh = has(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
    const bool has_perf = has(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);
    if (has_refresh) exts.push_back(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
    if (has_perf) exts.push_back(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);

    XrInstanceCreateInfoAndroidKHR android{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    android.applicationVM = cb_.vm;
    android.applicationActivity = activity_;
    XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
    ci.next = &android;
    std::strcpy(ci.applicationInfo.applicationName, "Lichii Quest");
    std::strcpy(ci.applicationInfo.engineName, "Lichii");
    ci.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    ci.enabledExtensionCount = static_cast<uint32_t>(exts.size());
    ci.enabledExtensionNames = exts.data();
    XR_CHECK(xrCreateInstance(&ci, &instance_));

    XrSystemGetInfo si{XR_TYPE_SYSTEM_GET_INFO};
    si.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XR_CHECK(xrGetSystem(instance_, &si, &system_));

    if (has_refresh)
        xrGetInstanceProcAddr(instance_, "xrRequestDisplayRefreshRateFB",
                              reinterpret_cast<PFN_xrVoidFunction*>(&pfn_set_refresh_));
    if (has_perf)
        xrGetInstanceProcAddr(instance_, "xrPerfSettingsSetPerformanceLevelEXT",
                              reinterpret_cast<PFN_xrVoidFunction*>(&pfn_perf_level_));
    XR_CHECK(xrGetInstanceProcAddr(instance_, "xrCreateSwapchainAndroidSurfaceKHR",
                                   reinterpret_cast<PFN_xrVoidFunction*>(&pfn_surface_swapchain_)));
    return true;
}

bool XrApp::InitEgl() {
    // A 1x1 pbuffer context. Nothing is drawn with it; OpenXR just needs a graphics binding.
    egl_display_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (egl_display_ == EGL_NO_DISPLAY || !eglInitialize(egl_display_, nullptr, nullptr))
        return false;
    const EGLint cfg_attr[] = {EGL_RENDERABLE_TYPE, 0x0040 /*EGL_OPENGL_ES3_BIT*/,
                               EGL_SURFACE_TYPE,    EGL_PBUFFER_BIT,
                               EGL_RED_SIZE,        8,
                               EGL_GREEN_SIZE,      8,
                               EGL_BLUE_SIZE,       8,
                               EGL_NONE};
    EGLint count = 0;
    if (!eglChooseConfig(egl_display_, cfg_attr, &egl_config_, 1, &count) || count == 0)
        return false;
    const EGLint ctx_attr[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    egl_context_ = eglCreateContext(egl_display_, egl_config_, EGL_NO_CONTEXT, ctx_attr);
    const EGLint pb_attr[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
    egl_pbuffer_ = eglCreatePbufferSurface(egl_display_, egl_config_, pb_attr);
    if (egl_context_ == EGL_NO_CONTEXT || egl_pbuffer_ == EGL_NO_SURFACE) return false;
    return eglMakeCurrent(egl_display_, egl_pbuffer_, egl_pbuffer_, egl_context_) == EGL_TRUE;
}

bool XrApp::InitSession() {
    PFN_xrGetOpenGLESGraphicsRequirementsKHR get_reqs = nullptr;
    XR_CHECK(xrGetInstanceProcAddr(instance_, "xrGetOpenGLESGraphicsRequirementsKHR",
                                   reinterpret_cast<PFN_xrVoidFunction*>(&get_reqs)));
    XrGraphicsRequirementsOpenGLESKHR reqs{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
    XR_CHECK(get_reqs(instance_, system_, &reqs));  // required before xrCreateSession

    XrGraphicsBindingOpenGLESAndroidKHR binding{XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR};
    binding.display = egl_display_;
    binding.config = egl_config_;
    binding.context = egl_context_;
    XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
    sci.next = &binding;
    sci.systemId = system_;
    XR_CHECK(xrCreateSession(instance_, &sci, &session_));

    XrReferenceSpaceCreateInfo rs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    rs.poseInReferenceSpace.orientation.w = 1;
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    XR_CHECK(xrCreateReferenceSpace(session_, &rs, &local_space_));
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    XR_CHECK(xrCreateReferenceSpace(session_, &rs, &view_space_));
    return true;
}

bool XrApp::InitActions() {
    XrActionSetCreateInfo asci{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::strcpy(asci.actionSetName, "switch_pad");
    std::strcpy(asci.localizedActionSetName, "Switch controller");
    XR_CHECK(xrCreateActionSet(instance_, &asci, &set_));

    xrStringToPath(instance_, "/user/hand/left", &hand_[0]);
    xrStringToPath(instance_, "/user/hand/right", &hand_[1]);

    auto make = [&](XrAction& a, const char* name, XrActionType type) {
        XrActionCreateInfo ci{XR_TYPE_ACTION_CREATE_INFO};
        std::strcpy(ci.actionName, name);
        std::strcpy(ci.localizedActionName, name);
        ci.actionType = type;
        ci.countSubactionPaths = 2;
        ci.subactionPaths = hand_;
        return XR_OK(xrCreateAction(set_, &ci, &a));
    };
    if (!(make(a_trigger_, "trigger", XR_ACTION_TYPE_FLOAT_INPUT) &&
          make(a_grip_, "grip", XR_ACTION_TYPE_FLOAT_INPUT) &&
          make(a_stick_, "stick", XR_ACTION_TYPE_VECTOR2F_INPUT) &&
          make(a_stick_click_, "stick_click", XR_ACTION_TYPE_BOOLEAN_INPUT) &&
          make(a_primary_, "primary", XR_ACTION_TYPE_BOOLEAN_INPUT) &&
          make(a_secondary_, "secondary", XR_ACTION_TYPE_BOOLEAN_INPUT) &&
          make(a_menu_, "menu", XR_ACTION_TYPE_BOOLEAN_INPUT) &&
          make(a_touch_, "any_touch", XR_ACTION_TYPE_BOOLEAN_INPUT) &&
          make(a_pose_, "grip_pose", XR_ACTION_TYPE_POSE_INPUT) &&
          make(a_haptic_, "rumble", XR_ACTION_TYPE_VIBRATION_OUTPUT)))
        return false;

    std::vector<XrActionSuggestedBinding> b;
    auto bind = [&](XrAction a, const std::string& path) {
        XrPath p;
        xrStringToPath(instance_, path.c_str(), &p);
        b.push_back({a, p});
    };
    for (const std::string h : {"/user/hand/left", "/user/hand/right"}) {
        bind(a_trigger_, h + "/input/trigger/value");
        bind(a_grip_, h + "/input/squeeze/value");
        bind(a_stick_, h + "/input/thumbstick");
        bind(a_stick_click_, h + "/input/thumbstick/click");
        bind(a_pose_, h + "/input/grip/pose");
        bind(a_haptic_, h + "/output/haptic");
        // Capacitive sensors OR'd together = "a hand is on this controller".
        bind(a_touch_, h + "/input/trigger/touch");
        bind(a_touch_, h + "/input/thumbstick/touch");
        bind(a_touch_, h + "/input/thumbrest/touch");
    }
    bind(a_primary_, "/user/hand/left/input/x/click");
    bind(a_secondary_, "/user/hand/left/input/y/click");
    bind(a_primary_, "/user/hand/right/input/a/click");
    bind(a_secondary_, "/user/hand/right/input/b/click");
    bind(a_menu_, "/user/hand/left/input/menu/click");
    bind(a_touch_, "/user/hand/left/input/x/touch");
    bind(a_touch_, "/user/hand/left/input/y/touch");
    bind(a_touch_, "/user/hand/right/input/a/touch");
    bind(a_touch_, "/user/hand/right/input/b/touch");

    XrPath profile;
    xrStringToPath(instance_, "/interaction_profiles/oculus/touch_controller", &profile);
    XrInteractionProfileSuggestedBinding sb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    sb.interactionProfile = profile;
    sb.countSuggestedBindings = static_cast<uint32_t>(b.size());
    sb.suggestedBindings = b.data();
    XR_CHECK(xrSuggestInteractionProfileBindings(instance_, &sb));

    for (int i = 0; i < 2; ++i) {
        XrActionSpaceCreateInfo sci{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        sci.action = a_pose_;
        sci.subactionPath = hand_[i];
        sci.poseInActionSpace.orientation.w = 1;
        XR_CHECK(xrCreateActionSpace(session_, &sci, &hand_space_[i]));
    }
    XrSessionActionSetsAttachInfo ai{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    ai.countActionSets = 1;
    ai.actionSets = &set_;
    XR_CHECK(xrAttachSessionActionSets(session_, &ai));
    return true;
}

bool XrApp::CreateSurfaceSwapchain(JNIEnv* env) {
    // Size is fixed for the session at the user's max preset, so the governor never has to
    // swap Lichii's surface mid-game. Lower presets render less and FSR fills the gap.
    const PerfPreset& p = GetPreset(user_max_);
    // XR_KHR_android_surface_swapchain reserves format, sampleCount, faceCount, arraySize and
    // mipCount: they must be zero (the Surface's producer, Lichii's Vulkan swapchain, decides).
    XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
    ci.format = 0;
    ci.sampleCount = 0;
    ci.width = static_cast<uint32_t>(p.screen_tex_w);
    ci.height = static_cast<uint32_t>(p.screen_tex_h);
    ci.faceCount = 0;
    ci.arraySize = 0;
    ci.mipCount = 0;
    jobject surface = nullptr;
    XR_CHECK(pfn_surface_swapchain_(session_, &ci, &screen_, &surface));
    if (!surface) return false;
    screen_surface_ = env->NewGlobalRef(surface);
    screen_w_ = p.screen_tex_w;
    screen_h_ = p.screen_tex_h;
    // Hand the Surface to Kotlin -> EmulationFragment -> NativeLibrary.surfaceChanged().
    env->CallStaticVoidMethod(cb_.bridge_class, cb_.on_surface, screen_surface_);
    LOGI("compositor surface %dx%d handed to Lichii", screen_w_, screen_h_);
    return true;
}

void XrApp::ApplyPreset(PresetId id, bool boot) {
    std::lock_guard<std::mutex> lock(preset_mutex_);
    const PerfPreset& p = GetPreset(id);
    // Lichii reads internal resolution when a game boots, so live changes skip it.
    emu_->ApplySettings(ToEmulatorSettings(p), boot);
    if (session_ && pfn_set_refresh_)
        pfn_set_refresh_(session_, static_cast<float>(p.display_hz));
    if (session_ && pfn_perf_level_) {
        pfn_perf_level_(session_, XR_PERF_SETTINGS_DOMAIN_CPU_EXT, ToXr(p.cpu_level));
        pfn_perf_level_(session_, XR_PERF_SETTINGS_DOMAIN_GPU_EXT, ToXr(p.gpu_level));
    }
    applied_preset_ = id;
    current_preset_ = static_cast<int>(id);
    LOGI("preset -> %s", p.name);
}

// ---- loop ------------------------------------------------------------------------------------
bool XrApp::Run() {
    JNIEnv* env = nullptr;
    cb_.vm->AttachCurrentThread(&env, nullptr);
    const bool ok = Init(env);
    if (ok) {
        while (!exit_requested_) {
            PollEvents();
            if (!session_running_) {
                emu_->SetPortPause(true);
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            Frame(env);
        }
        if (runtime_exit_ && !surface_released_) {
            // The runtime ended the session on its own. Lichii may still be drawing into the
            // swapchain's Surface: have Java detach it first, then destroy the swapchain. (When
            // Kotlin asked us to stop, it has already detached before calling nativeStop.)
            env->CallStaticVoidMethod(cb_.bridge_class, cb_.on_exiting);
            std::unique_lock<std::mutex> lk(surface_mutex_);
            surface_cv_.wait_for(lk, std::chrono::seconds(1), [this] { return surface_released_; });
        }
    }
    Shutdown();
    if (screen_surface_) env->DeleteGlobalRef(screen_surface_);
    screen_surface_ = nullptr;
    // Init ran on this worker thread after nativeStart had already returned success.
    if (!ok) env->CallStaticVoidMethod(cb_.bridge_class, cb_.on_failed);
    cb_.vm->DetachCurrentThread();
    return ok;
}

void XrApp::NotifySurfaceReleased() {
    {
        std::lock_guard<std::mutex> lk(surface_mutex_);
        surface_released_ = true;
    }
    surface_cv_.notify_all();
}

void XrApp::Shutdown() {
    emu_->SetPortPause(false);
    if (session_running_) xrEndSession(session_);
    session_running_ = false;
    if (screen_) xrDestroySwapchain(screen_);
    if (set_) xrDestroyActionSet(set_);
    if (local_space_) xrDestroySpace(local_space_);
    if (view_space_) xrDestroySpace(view_space_);
    if (session_) xrDestroySession(session_);
    if (instance_) xrDestroyInstance(instance_);
    screen_ = XR_NULL_HANDLE;
    set_ = XR_NULL_HANDLE;
    local_space_ = view_space_ = XR_NULL_HANDLE;
    session_ = XR_NULL_HANDLE;
    instance_ = XR_NULL_HANDLE;
    if (egl_display_ != EGL_NO_DISPLAY) {
        eglMakeCurrent(egl_display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (egl_pbuffer_ != EGL_NO_SURFACE) eglDestroySurface(egl_display_, egl_pbuffer_);
        if (egl_context_ != EGL_NO_CONTEXT) eglDestroyContext(egl_display_, egl_context_);
        eglTerminate(egl_display_);
        egl_display_ = EGL_NO_DISPLAY;
    }
}

void XrApp::PollEvents() {
    XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(instance_, &ev) == XR_SUCCESS) {
        if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            auto* sc = reinterpret_cast<XrEventDataSessionStateChanged*>(&ev);
            state_ = sc->state;
            if (state_ == XR_SESSION_STATE_READY) {
                XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
                bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                if (XR_OK(xrBeginSession(session_, &bi))) {
                    session_running_ = true;
                    ApplyPreset(applied_preset_, false);  // refresh + CPU/GPU need a live session
                }
            } else if (state_ == XR_SESSION_STATE_STOPPING) {
                xrEndSession(session_);
                session_running_ = false;
            } else if (state_ == XR_SESSION_STATE_EXITING ||
                       state_ == XR_SESSION_STATE_LOSS_PENDING) {
                runtime_exit_ = true;
                exit_requested_ = true;
            }
        } else if (ev.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
            needs_recenter_ = true;  // user held the Meta button to recenter
        }
        ev = {XR_TYPE_EVENT_DATA_BUFFER};
    }
}

void XrApp::Recenter(XrTime t) {
    XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
    if (!XR_OK(xrLocateSpace(view_space_, local_space_, t, &head)) ||
        !(head.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT))
        return;
    const ScreenPlacement& sp = modes_.Mode() == PlayMode::Flat ? kFlatScreen : kVrScreen;
    const XrQuaternionf yaw = YawOnly(head.pose.orientation);
    const V3 fwd = Rotate(yaw, {0, 0, -sp.distance_m});
    screen_pose_.orientation = yaw;
    screen_pose_.position = {head.pose.position.x + fwd.x,
                             head.pose.position.y + sp.height_offset_m,
                             head.pose.position.z + fwd.z};
    needs_recenter_ = false;
}

void XrApp::ReadTouch(XrTime t, double dt, TouchState& out, bool& activity, bool& tracked) {
    activity = false;
    tracked = false;
    TouchHand* hands[2] = {&out.left, &out.right};
    for (int i = 0; i < 2; ++i) {
        TouchHand& h = *hands[i];
        XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
        gi.subactionPath = hand_[i];

        XrActionStateFloat f{XR_TYPE_ACTION_STATE_FLOAT};
        gi.action = a_trigger_;
        xrGetActionStateFloat(session_, &gi, &f);
        h.trigger = f.currentState;
        gi.action = a_grip_;
        xrGetActionStateFloat(session_, &gi, &f);
        h.grip = f.currentState;

        XrActionStateVector2f v{XR_TYPE_ACTION_STATE_VECTOR2F};
        gi.action = a_stick_;
        xrGetActionStateVector2f(session_, &gi, &v);
        h.stick_x = v.currentState.x;
        h.stick_y = v.currentState.y;

        XrActionStateBoolean bo{XR_TYPE_ACTION_STATE_BOOLEAN};
        auto get_bool = [&](XrAction a) {
            gi.action = a;
            xrGetActionStateBoolean(session_, &gi, &bo);
            return bo.currentState == XR_TRUE;
        };
        h.stick_click = get_bool(a_stick_click_);
        h.primary = get_bool(a_primary_);
        h.secondary = get_bool(a_secondary_);
        h.menu = get_bool(a_menu_);
        h.any_touch = get_bool(a_touch_);

        XrActionStatePose ps{XR_TYPE_ACTION_STATE_POSE};
        gi.action = a_pose_;
        xrGetActionStatePose(session_, &gi, &ps);
        h.tracked = ps.isActive == XR_TRUE;
        if (!h.tracked) continue;
        tracked = true;

        XrSpaceVelocity vel{XR_TYPE_SPACE_VELOCITY};
        XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
        loc.next = &vel;
        if (!XR_OK(xrLocateSpace(hand_space_[i], local_space_, t, &loc)) ||
            !(loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT))
            continue;

        const XrQuaternionf inv = Inverse(loc.pose.orientation);
        const V3 down = Rotate(inv, {0, -1, 0});
        h.down_local[0] = down.x;
        h.down_local[1] = down.y;
        h.down_local[2] = down.z;
        V3 w{0, 0, 0}, lv{0, 0, 0};
        if (vel.velocityFlags & XR_SPACE_VELOCITY_ANGULAR_VALID_BIT) {
            w = Rotate(inv, {vel.angularVelocity.x, vel.angularVelocity.y, vel.angularVelocity.z});
            h.ang_vel[0] = w.x;
            h.ang_vel[1] = w.y;
            h.ang_vel[2] = w.z;
        }
        if (vel.velocityFlags & XR_SPACE_VELOCITY_LINEAR_VALID_BIT) {
            lv = {vel.linearVelocity.x, vel.linearVelocity.y, vel.linearVelocity.z};
            if (dt > 0) {
                const V3 a{static_cast<float>((lv.x - prev_lin_vel_[i][0]) / dt),
                           static_cast<float>((lv.y - prev_lin_vel_[i][1]) / dt),
                           static_cast<float>((lv.z - prev_lin_vel_[i][2]) / dt)};
                const V3 al = Rotate(inv, a);
                h.lin_acc[0] = al.x;
                h.lin_acc[1] = al.y;
                h.lin_acc[2] = al.z;
            }
            prev_lin_vel_[i][0] = lv.x;
            prev_lin_vel_[i][1] = lv.y;
            prev_lin_vel_[i][2] = lv.z;
        }
        // "Picked up": a hand on the sensors, a press, or the controller clearly moving.
        if (h.any_touch || h.primary || h.secondary || h.menu || h.stick_click ||
            h.trigger > 0.2f || h.grip > 0.2f || Len(lv) > 0.3f || Len(w) > 1.5f)
            activity = true;
    }
}

void XrApp::Rumble(int hand, float amp) {
    XrHapticActionInfo hi{XR_TYPE_HAPTIC_ACTION_INFO};
    hi.action = a_haptic_;
    hi.subactionPath = hand_[hand];
    if (amp < 0.02f) {
        if (rumbling_[hand]) xrStopHapticFeedback(session_, &hi);
        rumbling_[hand] = false;
        return;
    }
    XrHapticVibration vib{XR_TYPE_HAPTIC_VIBRATION};
    vib.amplitude = amp > 1.0f ? 1.0f : amp;
    vib.duration = 50'000'000;  // 50 ms, refreshed each frame while the game rumbles
    vib.frequency = XR_FREQUENCY_UNSPECIFIED;
    xrApplyHapticFeedback(session_, &hi, reinterpret_cast<XrHapticBaseHeader*>(&vib));
    rumbling_[hand] = true;
}

void XrApp::Frame(JNIEnv* env) {
    XrFrameState fs{XR_TYPE_FRAME_STATE};
    if (!XR_OK(xrWaitFrame(session_, nullptr, &fs))) return;
    xrBeginFrame(session_, nullptr);

    const double now = static_cast<double>(fs.predictedDisplayTime) * 1e-9;
    if (start_s_ == 0) start_s_ = last_s_ = now;
    const double dt = now - last_s_;
    last_s_ = now;
    const double t = now - start_s_;

    if (int l = pending_mode_lock_.exchange(-2); l != -2) {
        if (l < 0)
            modes_.Unlock();
        else
            modes_.Lock(l == 0 ? PlayMode::Flat : PlayMode::VR);
        needs_recenter_ = true;
    }

    // ---- input -------------------------------------------------------------------------------
    const bool focused = state_ == XR_SESSION_STATE_FOCUSED;
    TouchState touch;
    bool touch_activity = false, touch_tracked = false;
    if (focused) {
        XrActiveActionSet as{set_, XR_NULL_PATH};
        XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
        sync.countActiveActionSets = 1;
        sync.activeActionSets = &as;
        xrSyncActions(session_, &sync);
        ReadTouch(fs.predictedDisplayTime, dt, touch, touch_activity, touch_tracked);
    }

    ModeInputs mi;
    mi.now_s = t;
    mi.gamepad_connected = gamepad_connected_;
    mi.gamepad_activity = gamepad_activity_.exchange(false);
    mi.touch_tracked = touch_tracked;
    mi.touch_activity = touch_activity;
    const ModeResult mr = modes_.Update(mi);
    if (mr.changed) {
        needs_recenter_ = true;  // resize/move the screen for the new mode
        LOGI("mode -> %s (reason %d)", mr.mode == PlayMode::Flat ? "flat" : "vr",
             static_cast<int>(mr.reason));
        env->CallStaticVoidMethod(cb_.bridge_class, cb_.on_mode,
                                  mr.mode == PlayMode::Flat ? 0 : 1);
    }
    // Quest system menu open (not focused) or nothing to play with -> pause the game.
    emu_->SetPortPause(!focused || mr.pause_requested);

    if (focused && mr.mode == PlayMode::VR && emu_->IsRunning()) {
        const TouchMapOutput mo = mapper_.Map(touch, t);
        emu_->SetPadState(0, mo.pad, dt);
        pad_neutral_sent_ = false;
        if (mo.recenter_requested) needs_recenter_ = true;
        if (mo.exit_requested) env->CallStaticVoidMethod(cb_.bridge_class, cb_.on_exit);
        float lo = 0, hi = 0;
        emu_->GetRumble(0, lo, hi);
        Rumble(0, lo);  // left hand = low-frequency motor
        Rumble(1, hi);  // right hand = high-frequency motor
    } else if (!pad_neutral_sent_) {
        // Leaving VR: release everything Touch was holding. In Flat mode Lichii's normal
        // Android gamepad input drives player 1.
        emu_->ResetPad(0);
        Rumble(0, 0);
        Rumble(1, 0);
        pad_neutral_sent_ = true;
    }

    // ---- performance governor ---------------------------------------------------------------
    const double ms = emu_->SystemFrameMs();
    if (ms > 0 && governor_.Update(t, ms) && governor_.Current() != applied_preset_)
        ApplyPreset(governor_.Current(), false);

    // ---- compose: one quad showing Lichii's surface -----------------------------------------
    if (needs_recenter_) Recenter(fs.predictedDisplayTime);

    XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    const XrCompositionLayerBaseHeader* layers[1] = {
        reinterpret_cast<XrCompositionLayerBaseHeader*>(&quad)};
    const ScreenPlacement& sp = modes_.Mode() == PlayMode::Flat ? kFlatScreen : kVrScreen;
    quad.space = local_space_;
    quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    quad.subImage.swapchain = screen_;  // Android-surface swapchain: no acquire/release
    quad.subImage.imageRect = {{0, 0}, {screen_w_, screen_h_}};
    quad.pose = screen_pose_;
    quad.size = {sp.width_m, sp.width_m * static_cast<float>(screen_h_) / screen_w_};

    XrFrameEndInfo fe{XR_TYPE_FRAME_END_INFO};
    fe.displayTime = fs.predictedDisplayTime;
    fe.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    fe.layerCount = fs.shouldRender ? 1 : 0;
    fe.layers = layers;
    xrEndFrame(session_, &fe);
}

}  // namespace lq

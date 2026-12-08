#include "xr_app.h"

#include <android/log.h>
#include <chrono>
#include <cmath>
#include <thread>
#include <cstring>
#include <string>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "LichiiQuest", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "LichiiQuest", __VA_ARGS__)
#define XR_OK(x) (XR_SUCCEEDED(x))
#define XR_CHECK(call)                                                   \
    do {                                                                 \
        XrResult r_ = (call);                                            \
        if (XR_FAILED(r_)) { LOGE("%s failed: %d", #call, r_); return false; } \
    } while (0)

namespace lq {

// ---- small math ------------------------------------------------------------------------------
namespace {
struct V3 { float x, y, z; };
V3 Rotate(const XrQuaternionf& q, V3 v) {
    // v' = q * v * q^-1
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

constexpr ScreenPlacement kFlatScreen{3.0f, 3.2f, -0.15f};  // big cinema screen for gamepad play
constexpr int kMaxSubmitFailures = 30;                    // ~0.4 s at 72 Hz, then give up
constexpr uint64_t kFenceTimeoutNs = 1'000'000'000;       // 1 s
constexpr ScreenPlacement kVrScreen{1.5f, 1.5f, -0.10f};    // closer screen while holding Touch

XrPerfSettingsLevelEXT ToXr(XrPerfLevel l) {
    switch (l) {
        case XrPerfLevel::PowerSavings: return XR_PERF_SETTINGS_LEVEL_POWER_SAVINGS_EXT;
        case XrPerfLevel::SustainedLow: return XR_PERF_SETTINGS_LEVEL_SUSTAINED_LOW_EXT;
        case XrPerfLevel::SustainedHigh: return XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT;
        case XrPerfLevel::Boost: return XR_PERF_SETTINGS_LEVEL_BOOST_EXT;
    }
    return XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT;
}
}  // namespace

XrApp::XrApp(JavaVM* vm, jobject activity, EmuBridge* emu, PresetId start)
    : vm_(vm), activity_(activity), emu_(emu), governor_(start, start), applied_preset_(start) {}

XrApp::~XrApp() {
    DestroyScreenTarget(scr_);
    if (vk_.device) {
        WaitDeviceIdle();
        if (cmd_pool_) vkDestroyCommandPool(vk_.device, cmd_pool_, nullptr);
        cmd_pool_ = VK_NULL_HANDLE;
    }
    if (set_) xrDestroyActionSet(set_);
    if (local_space_) xrDestroySpace(local_space_);
    if (view_space_) xrDestroySpace(view_space_);
    if (session_) xrDestroySession(session_);
    // The port is gone: drop its pause request (no-op if already released by Run()).
    emu_->SetPaused(false);
    // The session no longer uses the device, so the Vulkan objects can go now.
    DestroyVulkan();
    if (instance_) xrDestroyInstance(instance_);
}

void XrApp::WaitDeviceIdle() {
    if (!vk_.device) return;
    // vkDeviceWaitIdle requires external synchronization of all the device's queues. Hold the
    // emulator's locks so its render thread cannot submit while we wait.
    emu_->LockDeviceQueues();
    vkDeviceWaitIdle(vk_.device);
    emu_->UnlockDeviceQueues();
}

// Tears down the Vulkan instance/device the XR runtime created for us. Handles whatever stage
// InitVulkan reached: nothing, instance only, instance + device, or fully adopted by Lichii.
void XrApp::DestroyVulkan() {
    WaitDeviceIdle();
    // Lichii must drop (and destroy) everything built on these handles before they die, so it
    // never retains a destroyed VkDevice/VkInstance/VkQueue.
    if (vulkan_adopted_) {
        emu_->ReleaseVulkan();
        vulkan_adopted_ = false;
    }
    if (vk_.device) vkDestroyDevice(vk_.device, nullptr);
    if (vk_.instance) vkDestroyInstance(vk_.instance, nullptr);
    vk_ = SharedVulkan{};
}

// ---- init ------------------------------------------------------------------------------------
bool XrApp::Init() {
    return InitLoaderAndInstance() && InitVulkan() && InitSession() && InitActions() &&
           (ApplyPreset(applied_preset_, true), true);
}

bool XrApp::InitLoaderAndInstance() {
    PFN_xrInitializeLoaderKHR init_loader = nullptr;
    XR_CHECK(xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR",
                                   reinterpret_cast<PFN_xrVoidFunction*>(&init_loader)));
    XrLoaderInitInfoAndroidKHR li{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
    li.applicationVM = vm_;
    li.applicationContext = activity_;
    XR_CHECK(init_loader(reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR*>(&li)));

    uint32_t n = 0;
    xrEnumerateInstanceExtensionProperties(nullptr, 0, &n, nullptr);
    std::vector<XrExtensionProperties> props(n, {XR_TYPE_EXTENSION_PROPERTIES});
    xrEnumerateInstanceExtensionProperties(nullptr, n, &n, props.data());
    auto has = [&](const char* name) {
        for (auto& p : props) if (!std::strcmp(p.extensionName, name)) return true;
        return false;
    };

    std::vector<const char*> exts = {XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME,
                                     XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME};
    for (auto e : exts) if (!has(e)) { LOGE("missing required extension %s", e); return false; }
    if ((has_refresh_ext_ = has(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME)))
        exts.push_back(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
    if ((has_perf_ext_ = has(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME)))
        exts.push_back(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);

    XrInstanceCreateInfoAndroidKHR android{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    android.applicationVM = vm_;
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

    if (has_refresh_ext_)
        xrGetInstanceProcAddr(instance_, "xrRequestDisplayRefreshRateFB",
                              reinterpret_cast<PFN_xrVoidFunction*>(&pfn_set_refresh_));
    if (has_perf_ext_)
        xrGetInstanceProcAddr(instance_, "xrPerfSettingsSetPerformanceLevelEXT",
                              reinterpret_cast<PFN_xrVoidFunction*>(&pfn_perf_level_));
    return true;
}

bool XrApp::InitVulkan() {
    PFN_xrGetVulkanGraphicsRequirements2KHR get_reqs = nullptr;
    PFN_xrCreateVulkanInstanceKHR create_inst = nullptr;
    PFN_xrGetVulkanGraphicsDevice2KHR get_dev = nullptr;
    PFN_xrCreateVulkanDeviceKHR create_dev = nullptr;
    xrGetInstanceProcAddr(instance_, "xrGetVulkanGraphicsRequirements2KHR",
                          reinterpret_cast<PFN_xrVoidFunction*>(&get_reqs));
    xrGetInstanceProcAddr(instance_, "xrCreateVulkanInstanceKHR",
                          reinterpret_cast<PFN_xrVoidFunction*>(&create_inst));
    xrGetInstanceProcAddr(instance_, "xrGetVulkanGraphicsDevice2KHR",
                          reinterpret_cast<PFN_xrVoidFunction*>(&get_dev));
    xrGetInstanceProcAddr(instance_, "xrCreateVulkanDeviceKHR",
                          reinterpret_cast<PFN_xrVoidFunction*>(&create_dev));
    if (!get_reqs || !create_inst || !get_dev || !create_dev) return false;

    XrGraphicsRequirementsVulkan2KHR reqs{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR};
    XR_CHECK(get_reqs(instance_, system_, &reqs));

    // Instance: Lichii's requirements, created through the XR runtime.
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    emu_->GetInstanceCreateInfo(ici);
    XrVulkanInstanceCreateInfoKHR xici{XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR};
    xici.systemId = system_;
    xici.pfnGetInstanceProcAddr = &vkGetInstanceProcAddr;
    xici.vulkanCreateInfo = &ici;
    VkResult vr = VK_SUCCESS;
    // Create into locals: on failure the outputs are unspecified, and only a successfully
    // created instance/device may ever reach vk_ (and so be destroyed by DestroyVulkan).
    VkInstance new_instance = VK_NULL_HANDLE;
    XR_CHECK(create_inst(instance_, &xici, &new_instance, &vr));
    if (vr != VK_SUCCESS) return false;
    vk_.instance = new_instance;  // from here on, ~XrApp destroys it if a later step fails

    XrVulkanGraphicsDeviceGetInfoKHR gi{XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR};
    gi.systemId = system_;
    gi.vulkanInstance = vk_.instance;
    XR_CHECK(get_dev(instance_, &gi, &vk_.physical_device));

    // Pick a graphics queue family.
    uint32_t qn = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(vk_.physical_device, &qn, nullptr);
    std::vector<VkQueueFamilyProperties> qf(qn);
    vkGetPhysicalDeviceQueueFamilyProperties(vk_.physical_device, &qn, qf.data());
    for (uint32_t i = 0; i < qn; ++i)
        if (qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { vk_.queue_family = i; break; }

    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    emu_->GetDeviceCreateInfo(vk_.physical_device, dci);
    XrVulkanDeviceCreateInfoKHR xdci{XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR};
    xdci.systemId = system_;
    xdci.pfnGetInstanceProcAddr = &vkGetInstanceProcAddr;
    xdci.vulkanPhysicalDevice = vk_.physical_device;
    xdci.vulkanCreateInfo = &dci;
    VkDevice new_device = VK_NULL_HANDLE;
    XR_CHECK(create_dev(instance_, &xdci, &new_device, &vr));
    if (vr != VK_SUCCESS) return false;
    vk_.device = new_device;
    vkGetDeviceQueue(vk_.device, vk_.queue_family, vk_.queue_index, &vk_.queue);

    vulkan_adopted_ = true;  // set first: ReleaseVulkan must run even if adoption half-completes
    emu_->AdoptVulkan(vk_);

    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = vk_.queue_family;
    return vkCreateCommandPool(vk_.device, &pci, nullptr, &cmd_pool_) == VK_SUCCESS;
}

bool XrApp::InitSession() {
    XrGraphicsBindingVulkan2KHR binding{XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR};
    binding.instance = vk_.instance;
    binding.physicalDevice = vk_.physical_device;
    binding.device = vk_.device;
    binding.queueFamilyIndex = vk_.queue_family;
    binding.queueIndex = vk_.queue_index;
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

    const PerfPreset& p = GetPreset(applied_preset_);
    return CreateScreenTarget(p.screen_tex_w, p.screen_tex_h, scr_);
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
    auto bind = [&](XrAction a, const char* path) {
        XrPath p;
        xrStringToPath(instance_, path, &p);
        b.push_back({a, p});
    };
    for (const char* h : {"/user/hand/left", "/user/hand/right"}) {
        const std::string s(h);
        bind(a_trigger_, (s + "/input/trigger/value").c_str());
        bind(a_grip_, (s + "/input/squeeze/value").c_str());
        bind(a_stick_, (s + "/input/thumbstick").c_str());
        bind(a_stick_click_, (s + "/input/thumbstick/click").c_str());
        bind(a_pose_, (s + "/input/grip/pose").c_str());
        bind(a_haptic_, (s + "/output/haptic").c_str());
        // Several touch sensors OR'd into one "hand is on the controller" signal.
        bind(a_touch_, (s + "/input/trigger/touch").c_str());
        bind(a_touch_, (s + "/input/thumbstick/touch").c_str());
        bind(a_touch_, (s + "/input/thumbrest/touch").c_str());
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

bool XrApp::CreateScreenTarget(int w, int h, ScreenTarget& t) {
    t = ScreenTarget{};
    auto fail = [&](const char* what) {
        LOGE("screen target %dx%d: %s failed", w, h, what);
        DestroyScreenTarget(t);
        t = ScreenTarget{};
        return false;
    };

    uint32_t n = 0;
    xrEnumerateSwapchainFormats(session_, 0, &n, nullptr);
    std::vector<int64_t> fmts(n);
    xrEnumerateSwapchainFormats(session_, n, &n, fmts.data());
    int64_t fmt = fmts.empty() ? VK_FORMAT_R8G8B8A8_SRGB : fmts[0];
    for (auto f : fmts) if (f == VK_FORMAT_R8G8B8A8_SRGB) fmt = f;

    XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
    ci.format = fmt;
    ci.sampleCount = 1;
    ci.width = static_cast<uint32_t>(w);
    ci.height = static_cast<uint32_t>(h);
    ci.faceCount = 1;
    ci.arraySize = 1;
    ci.mipCount = 1;
    if (XR_FAILED(xrCreateSwapchain(session_, &ci, &t.swapchain))) {
        t.swapchain = XR_NULL_HANDLE;
        return fail("xrCreateSwapchain");
    }
    t.w = w;
    t.h = h;

    xrEnumerateSwapchainImages(t.swapchain, 0, &n, nullptr);
    t.images.assign(n, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
    if (n == 0 || XR_FAILED(xrEnumerateSwapchainImages(
                      t.swapchain, n, &n,
                      reinterpret_cast<XrSwapchainImageBaseHeader*>(t.images.data()))))
        return fail("xrEnumerateSwapchainImages");

    t.cmds.resize(n, VK_NULL_HANDLE);
    VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cai.commandPool = cmd_pool_;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = n;
    if (vkAllocateCommandBuffers(vk_.device, &cai, t.cmds.data()) != VK_SUCCESS) {
        t.cmds.clear();  // nothing was allocated
        return fail("vkAllocateCommandBuffers");
    }
    t.fences.resize(n, VK_NULL_HANDLE);
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    for (auto& f : t.fences)
        if (vkCreateFence(vk_.device, &fci, nullptr, &f) != VK_SUCCESS) return fail("vkCreateFence");
    return true;
}

void XrApp::DestroyScreenTarget(ScreenTarget& t) {
    if (!t.swapchain && t.cmds.empty() && t.fences.empty()) return;
    WaitDeviceIdle();  // work from earlier frames may still reference these objects
    for (auto f : t.fences) if (f) vkDestroyFence(vk_.device, f, nullptr);
    t.fences.clear();
    if (!t.cmds.empty())
        vkFreeCommandBuffers(vk_.device, cmd_pool_, static_cast<uint32_t>(t.cmds.size()),
                             t.cmds.data());
    t.cmds.clear();
    if (t.swapchain) xrDestroySwapchain(t.swapchain);
    t = ScreenTarget{};
}

// Builds the wanted screen size and only then retires the current one, so a failed rebuild
// leaves the working screen in place. Callers retry later (see Frame) while the sizes differ.
bool XrApp::TryResizeScreen() {
    if (want_screen_w_ == scr_.w && want_screen_h_ == scr_.h) return true;
    ScreenTarget fresh;
    if (!CreateScreenTarget(want_screen_w_, want_screen_h_, fresh)) {
        next_screen_retry_s_ = (last_s_ - start_s_) + 1.0;  // back off, keep the old screen
        return false;
    }
    std::swap(scr_, fresh);
    DestroyScreenTarget(fresh);  // `fresh` now holds the previous screen
    return true;
}

void XrApp::ApplyPreset(PresetId id, bool boot) {
    const PerfPreset& p = GetPreset(id);
    SettingsMap s = ToEmulatorSettings(p);
    if (!boot && !emu_->SupportsLiveResolutionChange()) s.erase("resolution_setup");
    emu_->ApplySettings(s);

    if (session_ && pfn_set_refresh_) pfn_set_refresh_(session_, static_cast<float>(p.display_hz));
    if (session_ && pfn_perf_level_) {
        pfn_perf_level_(session_, XR_PERF_SETTINGS_DOMAIN_CPU_EXT, ToXr(p.cpu_level));
        pfn_perf_level_(session_, XR_PERF_SETTINGS_DOMAIN_GPU_EXT, ToXr(p.gpu_level));
    }
    // The wanted size is remembered even if the rebuild fails: the old screen keeps rendering
    // and Frame() retries until it matches, so a transient failure is never forgotten.
    want_screen_w_ = p.screen_tex_w;
    want_screen_h_ = p.screen_tex_h;
    if (!boot) TryResizeScreen();
    applied_preset_ = id;
    LOGI("preset -> %s", p.name);
}

// ---- loop ------------------------------------------------------------------------------------
void XrApp::Run() {
    while (!exit_requested_) {
        PollEvents();
        if (!session_running_) {
            emu_->SetPaused(true);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));  // idle while headset is off
            continue;
        }
        Frame();
    }
    if (session_running_) xrEndSession(session_);
    // The host is done (exit requested, or EXITING / LOSS_PENDING): release the pause request
    // the port raised, so it cannot outlive the port. Whether emulation then actually resumes
    // is Lichii's call (it stays paused if any other pause reason remains).
    emu_->SetPaused(false);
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
                    ApplyPreset(applied_preset_, false);  // refresh/perf need a live session
                }
            } else if (state_ == XR_SESSION_STATE_STOPPING) {
                xrEndSession(session_);
                session_running_ = false;
            } else if (state_ == XR_SESSION_STATE_EXITING ||
                       state_ == XR_SESSION_STATE_LOSS_PENDING) {
                exit_requested_ = true;
            }
        } else if (ev.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
            needs_recenter_ = true;  // user long-pressed the Oculus button to recenter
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
        gi.action = a_trigger_; xrGetActionStateFloat(session_, &gi, &f); h.trigger = f.currentState;
        gi.action = a_grip_;    xrGetActionStateFloat(session_, &gi, &f); h.grip = f.currentState;
        XrActionStateVector2f v{XR_TYPE_ACTION_STATE_VECTOR2F};
        gi.action = a_stick_; xrGetActionStateVector2f(session_, &gi, &v);
        h.stick_x = v.currentState.x; h.stick_y = v.currentState.y;
        XrActionStateBoolean bo{XR_TYPE_ACTION_STATE_BOOLEAN};
        gi.action = a_stick_click_; xrGetActionStateBoolean(session_, &gi, &bo); h.stick_click = bo.currentState;
        gi.action = a_primary_;     xrGetActionStateBoolean(session_, &gi, &bo); h.primary = bo.currentState;
        gi.action = a_secondary_;   xrGetActionStateBoolean(session_, &gi, &bo); h.secondary = bo.currentState;
        gi.action = a_menu_;        xrGetActionStateBoolean(session_, &gi, &bo); h.menu = bo.currentState;
        gi.action = a_touch_;       xrGetActionStateBoolean(session_, &gi, &bo); h.any_touch = bo.currentState;

        XrActionStatePose ps{XR_TYPE_ACTION_STATE_POSE};
        gi.action = a_pose_;
        xrGetActionStatePose(session_, &gi, &ps);
        h.tracked = ps.isActive;
        if (!h.tracked) continue;
        tracked = true;

        XrSpaceVelocity vel{XR_TYPE_SPACE_VELOCITY};
        XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
        loc.next = &vel;
        if (XR_OK(xrLocateSpace(hand_space_[i], local_space_, t, &loc)) &&
            (loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)) {
            const XrQuaternionf inv = Inverse(loc.pose.orientation);
            const V3 down = Rotate(inv, {0, -1, 0});
            h.down_local[0] = down.x; h.down_local[1] = down.y; h.down_local[2] = down.z;
            V3 w{0, 0, 0}, lv{0, 0, 0};
            if (vel.velocityFlags & XR_SPACE_VELOCITY_ANGULAR_VALID_BIT) {
                w = Rotate(inv, {vel.angularVelocity.x, vel.angularVelocity.y, vel.angularVelocity.z});
                h.ang_vel[0] = w.x; h.ang_vel[1] = w.y; h.ang_vel[2] = w.z;
            }
            if (vel.velocityFlags & XR_SPACE_VELOCITY_LINEAR_VALID_BIT) {
                lv = {vel.linearVelocity.x, vel.linearVelocity.y, vel.linearVelocity.z};
                if (dt > 0) {
                    const V3 a{static_cast<float>((lv.x - prev_lin_vel_[i][0]) / dt),
                               static_cast<float>((lv.y - prev_lin_vel_[i][1]) / dt),
                               static_cast<float>((lv.z - prev_lin_vel_[i][2]) / dt)};
                    const V3 al = Rotate(inv, a);
                    h.lin_acc[0] = al.x; h.lin_acc[1] = al.y; h.lin_acc[2] = al.z;
                }
                prev_lin_vel_[i][0] = lv.x; prev_lin_vel_[i][1] = lv.y; prev_lin_vel_[i][2] = lv.z;
            }
            // "Picked up": hand on the sensors, a press, or the controller clearly moving.
            if (h.any_touch || h.primary || h.secondary || h.menu || h.stick_click ||
                h.trigger > 0.2f || h.grip > 0.2f || Len(lv) > 0.3f || Len(w) > 1.5f)
                activity = true;
        }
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
    vib.duration = 50'000'000;  // 50 ms, refreshed every frame while the game rumbles
    vib.frequency = XR_FREQUENCY_UNSPECIFIED;
    xrApplyHapticFeedback(session_, &hi, reinterpret_cast<XrHapticBaseHeader*>(&vib));
    rumbling_[hand] = true;
}

void XrApp::Frame() {
    XrFrameState fs{XR_TYPE_FRAME_STATE};
    if (!XR_OK(xrWaitFrame(session_, nullptr, &fs))) return;
    xrBeginFrame(session_, nullptr);

    const double now = fs.predictedDisplayTime * 1e-9;
    if (start_s_ == 0) start_s_ = last_s_ = now;
    const double dt = now - last_s_;
    last_s_ = now;
    const double t = now - start_s_;

    // A failed screen rebuild left the old screen in use: retry until the sizes match.
    if ((want_screen_w_ != scr_.w || want_screen_h_ != scr_.h) && t >= next_screen_retry_s_)
        TryResizeScreen();

    // ---- settings from the Java UI -----------------------------------------------------------
    if (int m = pending_user_max_.exchange(-1); m >= 0) governor_.SetUserMax(static_cast<PresetId>(m));
    if (int l = pending_mode_lock_.exchange(-2); l != -2) {
        if (l < 0) modes_.Unlock(); else modes_.Lock(l == 0 ? PlayMode::Flat : PlayMode::VR);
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
        needs_recenter_ = true;  // move the screen to the right size/distance for the new mode
        LOGI("mode -> %s (reason %d)", mr.mode == PlayMode::Flat ? "flat" : "vr",
             static_cast<int>(mr.reason));
    }
    // System menu open (not focused) or nothing to play with -> pause the game.
    emu_->SetPaused(!focused || mr.pause_requested);

    if (focused && mr.mode == PlayMode::VR) {
        const TouchMapOutput mo = mapper_.Map(touch, t);
        emu_->SetPadState(0, mo.pad);
        if (mo.recenter_requested) needs_recenter_ = true;
        pad_neutral_sent_ = false;
        float lo = 0, hi = 0;
        emu_->GetRumble(0, lo, hi);
        Rumble(0, lo);
        Rumble(1, hi);
    } else if (!pad_neutral_sent_) {
        // Leaving VR: release every Touch-driven button so nothing sticks.
        // In Flat mode Lichii's normal Android gamepad input drives player 1.
        emu_->SetPadState(0, SwitchPadState{});
        mapper_.ResetMenuState();  // Menu edges while unmapped are never seen
        Rumble(0, 0);
        Rumble(1, 0);
        pad_neutral_sent_ = true;
    }

    // ---- performance governor ---------------------------------------------------------------
    if (governor_.Update(t, emu_->LastGameFrameMs()) && governor_.Current() != applied_preset_)
        ApplyPreset(governor_.Current(), false);

    // ---- render: copy the game frame into the screen layer ---------------------------------
    if (needs_recenter_) Recenter(fs.predictedDisplayTime);

    std::vector<XrCompositionLayerBaseHeader*> layers;
    XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    if (fs.shouldRender && scr_.swapchain) {
        uint32_t idx = 0;
        XrSwapchainImageAcquireInfo acq{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wi.timeout = XR_INFINITE_DURATION;
        if (XR_OK(xrAcquireSwapchainImage(scr_.swapchain, &acq, &idx)) &&
            XR_OK(xrWaitSwapchainImage(scr_.swapchain, &wi))) {
            const bool ok = idx < scr_.cmds.size() && RecordAndSubmitScreen(idx);

            // The acquired image must always be released, submitted or not.
            XrSwapchainImageReleaseInfo rel{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
            xrReleaseSwapchainImage(scr_.swapchain, &rel);

            if (ok) {
                submit_failures_ = 0;
                const ScreenPlacement& sp =
                    modes_.Mode() == PlayMode::Flat ? kFlatScreen : kVrScreen;
                quad.space = local_space_;
                quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                quad.subImage.swapchain = scr_.swapchain;
                quad.subImage.imageRect = {{0, 0}, {scr_.w, scr_.h}};
                quad.pose = screen_pose_;
                quad.size = {sp.width_m, sp.width_m * 9.0f / 16.0f};
                layers.push_back(reinterpret_cast<XrCompositionLayerBaseHeader*>(&quad));
            } else if (++submit_failures_ >= kMaxSubmitFailures) {
                // Persistent failure: stop the frame loop instead of spinning (nativeStop can
                // then join this thread).
                LOGE("screen submission failed %d frames in a row; stopping", submit_failures_);
                exit_requested_ = true;
            }
        }
    }

    XrFrameEndInfo fe{XR_TYPE_FRAME_END_INFO};
    fe.displayTime = fs.predictedDisplayTime;
    fe.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    fe.layerCount = static_cast<uint32_t>(layers.size());
    fe.layers = layers.data();
    xrEndFrame(session_, &fe);
}

// Records the newest game frame into screen image `idx` and submits it. Returns true only if the
// work was submitted (so the image holds a frame and the image's fence will be signalled).
bool XrApp::RecordAndSubmitScreen(uint32_t idx) {
    VkCommandBuffer cmd = scr_.cmds[idx];
    VkFence fence = scr_.fences[idx];

    // Bounded wait: an unsignalled fence must never hang the loop (nativeStop joins this thread).
    const VkResult wr = vkWaitForFences(vk_.device, 1, &fence, VK_TRUE, kFenceTimeoutNs);
    if (wr != VK_SUCCESS) {
        LOGE("vkWaitForFences failed: %d", wr);
        if (wr == VK_ERROR_DEVICE_LOST) exit_requested_ = true;
        return false;
    }
    // The fence stays signalled until just before the submit, so every early return below
    // leaves it in a state later frames can wait on.
    if (vkResetCommandBuffer(cmd, 0) != VK_SUCCESS) return false;
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(cmd, &bi) != VK_SUCCESS) return false;

    VkImage img = scr_.images[idx].image;
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    b.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);

    if (emu_->RecordPresent(cmd, img, scr_.w, scr_.h)) {
        have_frame_ = true;
    } else {
        // No game frame yet (booting): show black instead of garbage.
        VkClearColorValue black{{0, 0, 0, 1}};
        vkCmdClearColorImage(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1,
                             &b.subresourceRange);
    }

    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr,
                         1, &b);
    if (vkEndCommandBuffer(cmd) != VK_SUCCESS) return false;

    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vkResetFences(vk_.device, 1, &fence);
    emu_->LockQueue();
    const VkResult sr = vkQueueSubmit(vk_.queue, 1, &si, fence);
    emu_->UnlockQueue();
    if (sr == VK_SUCCESS) return true;

    // Submission failed (e.g. recoverable out-of-memory) after the fence was reset: nothing
    // will ever signal it, and the next use of this image would wait on it forever. Swap in a
    // fresh, signalled fence.
    LOGE("vkQueueSubmit failed: %d", sr);
    vkDestroyFence(vk_.device, fence, nullptr);
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    VkFence fresh = VK_NULL_HANDLE;
    if (vkCreateFence(vk_.device, &fci, nullptr, &fresh) != VK_SUCCESS) {
        scr_.fences[idx] = VK_NULL_HANDLE;
        exit_requested_ = true;  // cannot make this image reusable: terminate the loop
        return false;
    }
    scr_.fences[idx] = fresh;
    if (sr == VK_ERROR_DEVICE_LOST) exit_requested_ = true;  // not recoverable
    return false;
}

}  // namespace lq

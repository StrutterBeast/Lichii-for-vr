// SPDX-License-Identifier: GPL-3.0-or-later
#include "lichii/xr/xr_desktop_app.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>

#include "common/dynamic_library.h"
#include "common/logging.h"
#include "video_core/vulkan_common/vulkan_library.h"
#include "video_core/xr_mirror.h"

#define XR_OK(x) (XR_SUCCEEDED(x))
#define XR_CHECK(call)                                                                   \
    do {                                                                                 \
        const XrResult r_ = (call);                                                      \
        if (XR_FAILED(r_)) {                                                             \
            LOG_ERROR(Frontend, "[VR] {} failed: {}", #call, static_cast<int>(r_));      \
            return false;                                                                \
        }                                                                                \
    } while (0)
#define VK_CHECK(call)                                                                   \
    do {                                                                                 \
        const VkResult r_ = (call);                                                      \
        if (r_ != VK_SUCCESS) {                                                          \
            LOG_ERROR(Frontend, "[VR] {} failed: {}", #call, static_cast<int>(r_));      \
            return false;                                                                \
        }                                                                                \
    } while (0)

namespace lq {

// The XR host's own tiny Vulkan device: only buffer -> image copies.
struct XrDesktopApp::Vk {
    PFN_vkGetInstanceProcAddr GetInstanceProcAddr = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    uint32_t queue_family = 0;
    VkQueue queue = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory staging_memory = VK_NULL_HANDLE;
    void* staging_map = nullptr;
    VkDeviceSize staging_size = 0;

#define LQ_VK_FN(name) PFN_##name name = nullptr
    LQ_VK_FN(vkDestroyInstance);
    LQ_VK_FN(vkGetPhysicalDeviceQueueFamilyProperties);
    LQ_VK_FN(vkGetPhysicalDeviceMemoryProperties);
    LQ_VK_FN(vkGetDeviceProcAddr);
    LQ_VK_FN(vkDestroyDevice);
    LQ_VK_FN(vkGetDeviceQueue);
    LQ_VK_FN(vkDeviceWaitIdle);
    LQ_VK_FN(vkCreateCommandPool);
    LQ_VK_FN(vkDestroyCommandPool);
    LQ_VK_FN(vkAllocateCommandBuffers);
    LQ_VK_FN(vkBeginCommandBuffer);
    LQ_VK_FN(vkEndCommandBuffer);
    LQ_VK_FN(vkResetCommandBuffer);
    LQ_VK_FN(vkCmdPipelineBarrier);
    LQ_VK_FN(vkCmdCopyBufferToImage);
    LQ_VK_FN(vkQueueSubmit);
    LQ_VK_FN(vkCreateFence);
    LQ_VK_FN(vkDestroyFence);
    LQ_VK_FN(vkWaitForFences);
    LQ_VK_FN(vkResetFences);
    LQ_VK_FN(vkCreateBuffer);
    LQ_VK_FN(vkDestroyBuffer);
    LQ_VK_FN(vkGetBufferMemoryRequirements);
    LQ_VK_FN(vkAllocateMemory);
    LQ_VK_FN(vkFreeMemory);
    LQ_VK_FN(vkBindBufferMemory);
    LQ_VK_FN(vkMapMemory);
#undef LQ_VK_FN
};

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
XrQuaternionf Inverse(const XrQuaternionf& q) {
    return {-q.x, -q.y, -q.z, q.w};
}
XrQuaternionf YawOnly(const XrQuaternionf& q) {
    const V3 fwd = Rotate(q, {0, 0, -1});
    const float yaw = std::atan2(-fwd.x, -fwd.z);
    return {0, std::sin(yaw / 2), 0, std::cos(yaw / 2)};
}
float Len(V3 v) {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

struct ScreenPlacement {
    float distance_m;
    float width_m;
    float height_offset_m;
};
constexpr ScreenPlacement kFlatScreen{3.0f, 3.2f, -0.15f}; // cinema screen for gamepad play
constexpr ScreenPlacement kVrScreen{1.5f, 1.5f, -0.10f};   // closer while holding controllers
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
} // namespace

XrDesktopApp::XrDesktopApp(DesktopCallbacks cb, EmuBridge* emu, PresetId start,
                           PresetId user_max)
    : cb_(std::move(cb)), emu_(emu), vk_(std::make_unique<Vk>()),
      governor_(start, user_max, kSystemFps), applied_preset_(start), user_max_(user_max),
      current_preset_(static_cast<int>(start)) {}

XrDesktopApp::~XrDesktopApp() = default;

std::string XrDesktopApp::SystemName() const {
    return system_name_;
}

// ---- init ------------------------------------------------------------------------------------
bool XrDesktopApp::Init() {
    if (!InitInstance() || !InitVulkan() || !InitSession() || !InitActions() ||
        !InitSwapchain()) {
        return false;
    }
    // Boot: everything including internal resolution (read when the game's video core starts,
    // which happens after this, because the host is started just before LoadROM).
    ApplyPreset(applied_preset_, true);
    return true;
}

bool XrDesktopApp::InitInstance() {
    uint32_t n = 0;
    XR_CHECK(xrEnumerateInstanceExtensionProperties(nullptr, 0, &n, nullptr));
    std::vector<XrExtensionProperties> props(n, {XR_TYPE_EXTENSION_PROPERTIES});
    XR_CHECK(xrEnumerateInstanceExtensionProperties(nullptr, n, &n, props.data()));
    const auto has = [&](const char* name) {
        return std::any_of(props.begin(), props.end(), [name](const XrExtensionProperties& p) {
            return std::strcmp(p.extensionName, name) == 0;
        });
    };
    std::vector<const char*> exts = {XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME};
    if (!has(XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME)) {
        LOG_ERROR(Frontend, "[VR] OpenXR runtime lacks XR_KHR_vulkan_enable2");
        return false;
    }
    // Usually absent on SteamVR; used when a runtime offers them.
    const bool has_refresh = has(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
    const bool has_perf = has(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);
    if (has_refresh) {
        exts.push_back(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
    }
    if (has_perf) {
        exts.push_back(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);
    }

    XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
    std::strcpy(ci.applicationInfo.applicationName, "Lichii VR");
    std::strcpy(ci.applicationInfo.engineName, "Lichii");
    ci.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    ci.enabledExtensionCount = static_cast<uint32_t>(exts.size());
    ci.enabledExtensionNames = exts.data();
    XR_CHECK(xrCreateInstance(&ci, &instance_));

    XrSystemGetInfo si{XR_TYPE_SYSTEM_GET_INFO};
    si.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    // XR_ERROR_FORM_FACTOR_UNAVAILABLE: SteamVR is installed but no headset is connected.
    XR_CHECK(xrGetSystem(instance_, &si, &system_));
    XrSystemProperties sp{XR_TYPE_SYSTEM_PROPERTIES};
    if (XR_OK(xrGetSystemProperties(instance_, system_, &sp))) {
        system_name_ = sp.systemName;
    }
    XrInstanceProperties ip{XR_TYPE_INSTANCE_PROPERTIES};
    xrGetInstanceProperties(instance_, &ip);
    LOG_INFO(Frontend, "[VR] runtime '{}', headset '{}'", ip.runtimeName, system_name_);

    if (has_refresh) {
        xrGetInstanceProcAddr(instance_, "xrRequestDisplayRefreshRateFB",
                              reinterpret_cast<PFN_xrVoidFunction*>(&pfn_set_refresh_));
    }
    if (has_perf) {
        xrGetInstanceProcAddr(instance_, "xrPerfSettingsSetPerformanceLevelEXT",
                              reinterpret_cast<PFN_xrVoidFunction*>(&pfn_perf_level_));
    }
    return true;
}

bool XrDesktopApp::InitVulkan() {
    vk_library_ = Vulkan::OpenLibrary();
    if (!vk_library_ || !vk_library_->IsOpen() ||
        !vk_library_->GetSymbol("vkGetInstanceProcAddr", &vk_->GetInstanceProcAddr)) {
        LOG_ERROR(Frontend, "[VR] could not load the Vulkan library");
        return false;
    }
    Vk& v = *vk_;

    PFN_xrGetVulkanGraphicsRequirements2KHR get_reqs = nullptr;
    PFN_xrCreateVulkanInstanceKHR create_instance = nullptr;
    PFN_xrGetVulkanGraphicsDevice2KHR get_device = nullptr;
    PFN_xrCreateVulkanDeviceKHR create_device = nullptr;
    XR_CHECK(xrGetInstanceProcAddr(instance_, "xrGetVulkanGraphicsRequirements2KHR",
                                   reinterpret_cast<PFN_xrVoidFunction*>(&get_reqs)));
    XR_CHECK(xrGetInstanceProcAddr(instance_, "xrCreateVulkanInstanceKHR",
                                   reinterpret_cast<PFN_xrVoidFunction*>(&create_instance)));
    XR_CHECK(xrGetInstanceProcAddr(instance_, "xrGetVulkanGraphicsDevice2KHR",
                                   reinterpret_cast<PFN_xrVoidFunction*>(&get_device)));
    XR_CHECK(xrGetInstanceProcAddr(instance_, "xrCreateVulkanDeviceKHR",
                                   reinterpret_cast<PFN_xrVoidFunction*>(&create_device)));

    XrGraphicsRequirementsVulkan2KHR reqs{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR};
    XR_CHECK(get_reqs(instance_, system_, &reqs));

    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "Lichii VR";
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo vici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    vici.pApplicationInfo = &app;
    XrVulkanInstanceCreateInfoKHR xvici{XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR};
    xvici.systemId = system_;
    xvici.pfnGetInstanceProcAddr = v.GetInstanceProcAddr;
    xvici.vulkanCreateInfo = &vici;
    VkResult vr = VK_SUCCESS;
    XR_CHECK(create_instance(instance_, &xvici, &v.instance, &vr));
    VK_CHECK(vr);

    const auto load = [&](const char* name, auto& fn) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(
            v.GetInstanceProcAddr(v.instance, name));
        return fn != nullptr;
    };
#define LQ_LOAD(name)                                                                     \
    if (!load(#name, v.name)) {                                                           \
        LOG_ERROR(Frontend, "[VR] missing Vulkan function {}", #name);                   \
        return false;                                                                     \
    }
    LQ_LOAD(vkDestroyInstance);
    LQ_LOAD(vkGetPhysicalDeviceQueueFamilyProperties);
    LQ_LOAD(vkGetPhysicalDeviceMemoryProperties);
    LQ_LOAD(vkGetDeviceProcAddr);

    XrVulkanGraphicsDeviceGetInfoKHR gdi{XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR};
    gdi.systemId = system_;
    gdi.vulkanInstance = v.instance;
    XR_CHECK(get_device(instance_, &gdi, &v.physical));

    uint32_t families = 0;
    v.vkGetPhysicalDeviceQueueFamilyProperties(v.physical, &families, nullptr);
    std::vector<VkQueueFamilyProperties> fp(families);
    v.vkGetPhysicalDeviceQueueFamilyProperties(v.physical, &families, fp.data());
    bool found = false;
    for (uint32_t i = 0; i < families; ++i) {
        if (fp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
            v.queue_family = i;
            found = true;
            break;
        }
    }
    if (!found) {
        LOG_ERROR(Frontend, "[VR] headset GPU has no graphics queue");
        return false;
    }

    const float priority = 0.5f; // below Lichii's renderer: copies are tiny
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = v.queue_family;
    qci.queueCount = 1;
    qci.pQueuePriorities = &priority;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    XrVulkanDeviceCreateInfoKHR xdci{XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR};
    xdci.systemId = system_;
    xdci.pfnGetInstanceProcAddr = v.GetInstanceProcAddr;
    xdci.vulkanPhysicalDevice = v.physical;
    xdci.vulkanCreateInfo = &dci;
    XR_CHECK(create_device(instance_, &xdci, &v.device, &vr));
    VK_CHECK(vr);

    const auto load_dev = [&](const char* name, auto& fn) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(
            v.vkGetDeviceProcAddr(v.device, name));
        return fn != nullptr;
    };
#define LQ_LOAD_DEV(name)                                                                 \
    if (!load_dev(#name, v.name)) {                                                       \
        LOG_ERROR(Frontend, "[VR] missing Vulkan function {}", #name);                   \
        return false;                                                                     \
    }
    LQ_LOAD_DEV(vkDestroyDevice);
    LQ_LOAD_DEV(vkGetDeviceQueue);
    LQ_LOAD_DEV(vkDeviceWaitIdle);
    LQ_LOAD_DEV(vkCreateCommandPool);
    LQ_LOAD_DEV(vkDestroyCommandPool);
    LQ_LOAD_DEV(vkAllocateCommandBuffers);
    LQ_LOAD_DEV(vkBeginCommandBuffer);
    LQ_LOAD_DEV(vkEndCommandBuffer);
    LQ_LOAD_DEV(vkResetCommandBuffer);
    LQ_LOAD_DEV(vkCmdPipelineBarrier);
    LQ_LOAD_DEV(vkCmdCopyBufferToImage);
    LQ_LOAD_DEV(vkQueueSubmit);
    LQ_LOAD_DEV(vkCreateFence);
    LQ_LOAD_DEV(vkDestroyFence);
    LQ_LOAD_DEV(vkWaitForFences);
    LQ_LOAD_DEV(vkResetFences);
    LQ_LOAD_DEV(vkCreateBuffer);
    LQ_LOAD_DEV(vkDestroyBuffer);
    LQ_LOAD_DEV(vkGetBufferMemoryRequirements);
    LQ_LOAD_DEV(vkAllocateMemory);
    LQ_LOAD_DEV(vkFreeMemory);
    LQ_LOAD_DEV(vkBindBufferMemory);
    LQ_LOAD_DEV(vkMapMemory);
#undef LQ_LOAD_DEV
#undef LQ_LOAD

    v.vkGetDeviceQueue(v.device, v.queue_family, 0, &v.queue);
    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = v.queue_family;
    VK_CHECK(v.vkCreateCommandPool(v.device, &pci, nullptr, &v.pool));
    VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cai.commandPool = v.pool;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = 1;
    VK_CHECK(v.vkAllocateCommandBuffers(v.device, &cai, &v.cmd));
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    VK_CHECK(v.vkCreateFence(v.device, &fci, nullptr, &v.fence));
    return true;
}

bool XrDesktopApp::InitSession() {
    XrGraphicsBindingVulkan2KHR binding{XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR};
    binding.instance = vk_->instance;
    binding.physicalDevice = vk_->physical;
    binding.device = vk_->device;
    binding.queueFamilyIndex = vk_->queue_family;
    binding.queueIndex = 0;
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

bool XrDesktopApp::InitActions() {
    XrActionSetCreateInfo asci{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::strcpy(asci.actionSetName, "switch_pad");
    std::strcpy(asci.localizedActionSetName, "Switch controller");
    XR_CHECK(xrCreateActionSet(instance_, &asci, &set_));

    xrStringToPath(instance_, "/user/hand/left", &hand_[0]);
    xrStringToPath(instance_, "/user/hand/right", &hand_[1]);

    const auto make = [&](XrAction& a, const char* name, const char* label, XrActionType type) {
        XrActionCreateInfo ci{XR_TYPE_ACTION_CREATE_INFO};
        std::strcpy(ci.actionName, name);
        std::strcpy(ci.localizedActionName, label);
        ci.actionType = type;
        ci.countSubactionPaths = 2;
        ci.subactionPaths = hand_;
        return XR_OK(xrCreateAction(set_, &ci, &a));
    };
    // Labels show up in SteamVR's controller binding UI, which is how Steam Frame controllers
    // and anything else without a suggested profile get mapped.
    if (!(make(a_trigger_, "trigger", "ZL / ZR", XR_ACTION_TYPE_FLOAT_INPUT) &&
          make(a_grip_, "grip", "L / R", XR_ACTION_TYPE_FLOAT_INPUT) &&
          make(a_stick_, "stick", "Sticks", XR_ACTION_TYPE_VECTOR2F_INPUT) &&
          make(a_stick_click_, "stick_click", "L3 / R3", XR_ACTION_TYPE_BOOLEAN_INPUT) &&
          make(a_primary_, "primary", "X (left) / A (right)", XR_ACTION_TYPE_BOOLEAN_INPUT) &&
          make(a_secondary_, "secondary", "Y (left) / B (right)", XR_ACTION_TYPE_BOOLEAN_INPUT) &&
          make(a_menu_, "menu", "Plus + shift layer", XR_ACTION_TYPE_BOOLEAN_INPUT) &&
          make(a_touch_, "any_touch", "Hand on controller", XR_ACTION_TYPE_BOOLEAN_INPUT) &&
          make(a_pose_, "grip_pose", "Controller pose", XR_ACTION_TYPE_POSE_INPUT) &&
          make(a_haptic_, "rumble", "Rumble", XR_ACTION_TYPE_VIBRATION_OUTPUT))) {
        return false;
    }

    const auto suggest = [&](const char* profile_path,
                             const std::vector<std::pair<XrAction, std::string>>& list) {
        std::vector<XrActionSuggestedBinding> b;
        for (const auto& [action, path] : list) {
            XrPath p = XR_NULL_PATH;
            if (XR_OK(xrStringToPath(instance_, path.c_str(), &p))) {
                b.push_back({action, p});
            }
        }
        XrPath profile = XR_NULL_PATH;
        xrStringToPath(instance_, profile_path, &profile);
        XrInteractionProfileSuggestedBinding sb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        sb.interactionProfile = profile;
        sb.countSuggestedBindings = static_cast<uint32_t>(b.size());
        sb.suggestedBindings = b.data();
        const XrResult r = xrSuggestInteractionProfileBindings(instance_, &sb);
        if (XR_FAILED(r)) {
            LOG_WARNING(Frontend, "[VR] bindings for {} rejected: {}", profile_path,
                        static_cast<int>(r));
        }
        return XR_OK(r);
    };
    const auto common = [&](std::vector<std::pair<XrAction, std::string>>& list) {
        for (const std::string h : {"/user/hand/left", "/user/hand/right"}) {
            list.push_back({a_trigger_, h + "/input/trigger/value"});
            list.push_back({a_stick_, h + "/input/thumbstick"});
            list.push_back({a_stick_click_, h + "/input/thumbstick/click"});
            list.push_back({a_pose_, h + "/input/grip/pose"});
            list.push_back({a_haptic_, h + "/output/haptic"});
            list.push_back({a_touch_, h + "/input/trigger/touch"});
            list.push_back({a_touch_, h + "/input/thumbstick/touch"});
        }
    };

    // Meta Touch (Quest Link / Air Link / Steam Link, Rift S).
    std::vector<std::pair<XrAction, std::string>> touch;
    common(touch);
    for (const std::string h : {"/user/hand/left", "/user/hand/right"}) {
        touch.push_back({a_grip_, h + "/input/squeeze/value"});
        touch.push_back({a_touch_, h + "/input/thumbrest/touch"});
    }
    touch.push_back({a_primary_, "/user/hand/left/input/x/click"});
    touch.push_back({a_secondary_, "/user/hand/left/input/y/click"});
    touch.push_back({a_primary_, "/user/hand/right/input/a/click"});
    touch.push_back({a_secondary_, "/user/hand/right/input/b/click"});
    touch.push_back({a_menu_, "/user/hand/left/input/menu/click"});
    touch.push_back({a_touch_, "/user/hand/left/input/x/touch"});
    touch.push_back({a_touch_, "/user/hand/left/input/y/touch"});
    touch.push_back({a_touch_, "/user/hand/right/input/a/touch"});
    touch.push_back({a_touch_, "/user/hand/right/input/b/touch"});

    // Valve Index (and SteamVR's fallback for newer Valve controllers). Index has A/B on both
    // hands and no menu button the app may use, so Menu = left trackpad press.
    std::vector<std::pair<XrAction, std::string>> index;
    common(index);
    for (const std::string h : {"/user/hand/left", "/user/hand/right"}) {
        index.push_back({a_grip_, h + "/input/squeeze/value"});
        index.push_back({a_primary_, h + "/input/a/click"});
        index.push_back({a_secondary_, h + "/input/b/click"});
        index.push_back({a_touch_, h + "/input/a/touch"});
        index.push_back({a_touch_, h + "/input/b/touch"});
        index.push_back({a_touch_, h + "/input/trackpad/touch"});
    }
    index.push_back({a_menu_, "/user/hand/left/input/trackpad/force"});

    const bool ok_touch = suggest("/interaction_profiles/oculus/touch_controller", touch);
    const bool ok_index = suggest("/interaction_profiles/valve/index_controller", index);
    if (!ok_touch && !ok_index) {
        return false;
    }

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

bool XrDesktopApp::InitSwapchain() {
    // Fixed for the session at the user's max preset; lower presets render less and the
    // renderer's upscaler (FSR) fills the screen texture.
    const PerfPreset& p = GetPreset(user_max_);
    uint32_t n = 0;
    XR_CHECK(xrEnumerateSwapchainFormats(session_, 0, &n, nullptr));
    std::vector<int64_t> formats(n);
    XR_CHECK(xrEnumerateSwapchainFormats(session_, n, &n, formats.data()));
    int64_t format = 0;
    for (const int64_t want : {static_cast<int64_t>(VK_FORMAT_R8G8B8A8_SRGB),
                               static_cast<int64_t>(VK_FORMAT_B8G8R8A8_SRGB)}) {
        if (std::find(formats.begin(), formats.end(), want) != formats.end()) {
            format = want;
            break;
        }
    }
    if (format == 0) {
        LOG_ERROR(Frontend, "[VR] runtime offers no 8-bit sRGB swapchain format");
        return false;
    }
    screen_bgra_ = format == VK_FORMAT_B8G8R8A8_SRGB;

    XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    ci.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT |
                    XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
    ci.format = format;
    ci.sampleCount = 1;
    ci.width = static_cast<uint32_t>(p.screen_tex_w);
    ci.height = static_cast<uint32_t>(p.screen_tex_h);
    ci.faceCount = 1;
    ci.arraySize = 1;
    ci.mipCount = 1;
    XR_CHECK(xrCreateSwapchain(session_, &ci, &screen_));
    XR_CHECK(xrEnumerateSwapchainImages(screen_, 0, &n, nullptr));
    screen_images_.assign(n, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
    XR_CHECK(xrEnumerateSwapchainImages(
        screen_, n, &n, reinterpret_cast<XrSwapchainImageBaseHeader*>(screen_images_.data())));
    screen_w_ = p.screen_tex_w;
    screen_h_ = p.screen_tex_h;

    // One host-visible staging buffer for a full frame.
    Vk& v = *vk_;
    v.staging_size = VkDeviceSize{static_cast<uint32_t>(screen_w_)} * screen_h_ * 4;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = v.staging_size;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VK_CHECK(v.vkCreateBuffer(v.device, &bci, nullptr, &v.staging));
    VkMemoryRequirements req{};
    v.vkGetBufferMemoryRequirements(v.device, v.staging, &req);
    VkPhysicalDeviceMemoryProperties mp{};
    v.vkGetPhysicalDeviceMemoryProperties(v.physical, &mp);
    constexpr VkMemoryPropertyFlags want =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t type = UINT32_MAX;
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
        if ((req.memoryTypeBits & (1u << i)) &&
            (mp.memoryTypes[i].propertyFlags & want) == want) {
            type = i;
            break;
        }
    }
    if (type == UINT32_MAX) {
        LOG_ERROR(Frontend, "[VR] no host-visible memory for the staging buffer");
        return false;
    }
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = type;
    VK_CHECK(v.vkAllocateMemory(v.device, &mai, nullptr, &v.staging_memory));
    VK_CHECK(v.vkBindBufferMemory(v.device, v.staging, v.staging_memory, 0));
    VK_CHECK(v.vkMapMemory(v.device, v.staging_memory, 0, VK_WHOLE_SIZE, 0, &v.staging_map));

    // Ask the renderer for frames at exactly this size.
    VideoCore::XrMirror::SetWanted(static_cast<u32>(screen_w_), static_cast<u32>(screen_h_));
    LOG_INFO(Frontend, "[VR] screen texture {}x{} ({})", screen_w_, screen_h_,
             screen_bgra_ ? "BGRA" : "RGBA");
    return true;
}

void XrDesktopApp::ApplyPreset(PresetId id, bool boot) {
    const PerfPreset& p = GetPreset(id);
    emu_->ApplySettings(ToEmulatorSettings(p), boot);
    if (session_running_ && pfn_set_refresh_) {
        pfn_set_refresh_(session_, static_cast<float>(p.display_hz));
    }
    if (session_running_ && pfn_perf_level_) {
        pfn_perf_level_(session_, XR_PERF_SETTINGS_DOMAIN_CPU_EXT, ToXr(p.cpu_level));
        pfn_perf_level_(session_, XR_PERF_SETTINGS_DOMAIN_GPU_EXT, ToXr(p.gpu_level));
    }
    applied_preset_ = id;
    current_preset_ = static_cast<int>(id);
    LOG_INFO(Frontend, "[VR] preset -> {}", p.name);
}

// ---- loop ------------------------------------------------------------------------------------
bool XrDesktopApp::Run() {
    const bool ok = Init();
    if (cb_.on_init_result) {
        cb_.on_init_result(ok);
    }
    if (ok) {
        while (!exit_requested_) {
            PollEvents();
            if (!session_running_) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            Frame();
        }
    }
    Shutdown();
    return ok;
}

void XrDesktopApp::Shutdown() {
    VideoCore::XrMirror::SetWanted(0, 0);
    emu_->ResetPad(0);
    emu_->SetPortPause(false);
    Vk& v = *vk_;
    if (v.device && v.vkDeviceWaitIdle) {
        v.vkDeviceWaitIdle(v.device);
    }
    if (session_running_) {
        xrEndSession(session_);
    }
    session_running_ = false;
    if (screen_) {
        xrDestroySwapchain(screen_);
    }
    for (XrSpace& s : hand_space_) {
        if (s) {
            xrDestroySpace(s);
        }
        s = XR_NULL_HANDLE;
    }
    if (set_) {
        xrDestroyActionSet(set_);
    }
    if (local_space_) {
        xrDestroySpace(local_space_);
    }
    if (view_space_) {
        xrDestroySpace(view_space_);
    }
    if (session_) {
        xrDestroySession(session_);
    }
    screen_ = XR_NULL_HANDLE;
    set_ = XR_NULL_HANDLE;
    local_space_ = view_space_ = XR_NULL_HANDLE;
    session_ = XR_NULL_HANDLE;
    if (v.device) {
        if (v.staging) {
            v.vkDestroyBuffer(v.device, v.staging, nullptr);
        }
        if (v.staging_memory) {
            v.vkFreeMemory(v.device, v.staging_memory, nullptr);
        }
        if (v.fence) {
            v.vkDestroyFence(v.device, v.fence, nullptr);
        }
        if (v.pool) {
            v.vkDestroyCommandPool(v.device, v.pool, nullptr);
        }
        v.vkDestroyDevice(v.device, nullptr);
    }
    if (v.instance && v.vkDestroyInstance) {
        v.vkDestroyInstance(v.instance, nullptr);
    }
    *vk_ = Vk{};
    if (instance_) {
        xrDestroyInstance(instance_);
    }
    instance_ = XR_NULL_HANDLE;
}

void XrDesktopApp::PollEvents() {
    XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(instance_, &ev) == XR_SUCCESS) {
        if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            const auto* sc = reinterpret_cast<XrEventDataSessionStateChanged*>(&ev);
            state_ = sc->state;
            if (state_ == XR_SESSION_STATE_READY) {
                XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
                bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                if (XR_OK(xrBeginSession(session_, &bi))) {
                    session_running_ = true;
                    ApplyPreset(applied_preset_, false); // refresh/perf need a live session
                }
            } else if (state_ == XR_SESSION_STATE_STOPPING) {
                xrEndSession(session_);
                session_running_ = false;
            } else if (state_ == XR_SESSION_STATE_EXITING ||
                       state_ == XR_SESSION_STATE_LOSS_PENDING) {
                // SteamVR closed or the headset was unplugged: keep playing on the monitor.
                LOG_INFO(Frontend, "[VR] session ended by the runtime; continuing on desktop");
                exit_requested_ = true;
            }
        } else if (ev.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
            needs_recenter_ = true;
        } else if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
            exit_requested_ = true;
        }
        ev = {XR_TYPE_EVENT_DATA_BUFFER};
    }
}

void XrDesktopApp::Recenter(XrTime t) {
    XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
    if (!XR_OK(xrLocateSpace(view_space_, local_space_, t, &head)) ||
        !(head.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)) {
        return;
    }
    const ScreenPlacement& sp = modes_.Mode() == PlayMode::Flat ? kFlatScreen : kVrScreen;
    const XrQuaternionf yaw = YawOnly(head.pose.orientation);
    const V3 fwd = Rotate(yaw, {0, 0, -sp.distance_m});
    screen_pose_.orientation = yaw;
    screen_pose_.position = {head.pose.position.x + fwd.x,
                             head.pose.position.y + sp.height_offset_m,
                             head.pose.position.z + fwd.z};
    needs_recenter_ = false;
}

void XrDesktopApp::ReadControllers(XrTime t, double dt, TouchState& out, bool& activity,
                                   bool& tracked) {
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
        const auto get_bool = [&](XrAction a) {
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
        if (!h.tracked) {
            continue;
        }
        tracked = true;

        XrSpaceVelocity vel{XR_TYPE_SPACE_VELOCITY};
        XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
        loc.next = &vel;
        if (!XR_OK(xrLocateSpace(hand_space_[i], local_space_, t, &loc)) ||
            !(loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)) {
            continue;
        }
        const XrQuaternionf inv = Inverse(loc.pose.orientation);
        const V3 down = Rotate(inv, {0, -1, 0});
        h.down_local[0] = down.x;
        h.down_local[1] = down.y;
        h.down_local[2] = down.z;
        V3 w{0, 0, 0};
        V3 lv{0, 0, 0};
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
        if (h.any_touch || h.primary || h.secondary || h.menu || h.stick_click ||
            h.trigger > 0.2f || h.grip > 0.2f || Len(lv) > 0.3f || Len(w) > 1.5f) {
            activity = true;
        }
    }
}

void XrDesktopApp::Rumble(int hand, float amp) {
    XrHapticActionInfo hi{XR_TYPE_HAPTIC_ACTION_INFO};
    hi.action = a_haptic_;
    hi.subactionPath = hand_[hand];
    if (amp < 0.02f) {
        if (rumbling_[hand]) {
            xrStopHapticFeedback(session_, &hi);
        }
        rumbling_[hand] = false;
        return;
    }
    XrHapticVibration vib{XR_TYPE_HAPTIC_VIBRATION};
    vib.amplitude = std::min(amp, 1.0f);
    vib.duration = 50'000'000; // 50 ms, refreshed each frame while the game rumbles
    vib.frequency = XR_FREQUENCY_UNSPECIFIED;
    xrApplyHapticFeedback(session_, &hi, reinterpret_cast<XrHapticBaseHeader*>(&vib));
    rumbling_[hand] = true;
}

bool XrDesktopApp::UploadLatestFrame() {
    u32 w = 0;
    u32 h = 0;
    if (!VideoCore::XrMirror::TakeLatest(frame_pixels_, w, h, frame_serial_)) {
        return false;
    }
    if (static_cast<int>(w) != screen_w_ || static_cast<int>(h) != screen_h_) {
        return false; // stale frame from before SetWanted took effect
    }
    Vk& v = *vk_;

    uint32_t index = 0;
    XrSwapchainImageAcquireInfo acq{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    if (!XR_OK(xrAcquireSwapchainImage(screen_, &acq, &index))) {
        return false;
    }
    XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wait.timeout = XR_INFINITE_DURATION;
    if (!XR_OK(xrWaitSwapchainImage(screen_, &wait))) {
        return false;
    }

    // The previous copy has finished by now (waited below); reuse the staging buffer.
    auto* dst = static_cast<uint8_t*>(v.staging_map);
    const std::size_t bytes = std::size_t{w} * h * 4;
    if (screen_bgra_) {
        const uint8_t* src = frame_pixels_.data();
        for (std::size_t i = 0; i < bytes; i += 4) {
            dst[i + 0] = src[i + 2];
            dst[i + 1] = src[i + 1];
            dst[i + 2] = src[i + 0];
            dst[i + 3] = 255;
        }
    } else {
        std::memcpy(dst, frame_pixels_.data(), bytes);
    }

    const VkImage image = screen_images_[index].image;
    v.vkResetCommandBuffer(v.cmd, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    v.vkBeginCommandBuffer(v.cmd, &bi);
    VkImageMemoryBarrier to_dst{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    to_dst.srcAccessMask = 0;
    to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_dst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; // whole image is overwritten
    to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_dst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_dst.image = image;
    to_dst.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    v.vkCmdPipelineBarrier(v.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                           &to_dst);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {w, h, 1};
    v.vkCmdCopyBufferToImage(v.cmd, v.staging, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                             &region);
    // OpenXR expects color-attachment swapchain images back in COLOR_ATTACHMENT_OPTIMAL.
    VkImageMemoryBarrier to_color = to_dst;
    to_color.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_color.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
    to_color.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_color.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    v.vkCmdPipelineBarrier(v.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0,
                           nullptr, 1, &to_color);
    v.vkEndCommandBuffer(v.cmd);

    v.vkResetFences(v.device, 1, &v.fence);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &v.cmd;
    v.vkQueueSubmit(v.queue, 1, &si, v.fence);
    // A 1080p copy takes well under a millisecond; waiting keeps the staging buffer simple.
    v.vkWaitForFences(v.device, 1, &v.fence, VK_TRUE, UINT64_MAX);

    XrSwapchainImageReleaseInfo rel{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    xrReleaseSwapchainImage(screen_, &rel);
    screen_has_image_ = true;
    return true;
}

void XrDesktopApp::Frame() {
    XrFrameState fs{XR_TYPE_FRAME_STATE};
    if (!XR_OK(xrWaitFrame(session_, nullptr, &fs))) {
        return;
    }
    xrBeginFrame(session_, nullptr);

    const double now = static_cast<double>(fs.predictedDisplayTime) * 1e-9;
    if (start_s_ == 0) {
        start_s_ = last_s_ = now;
    }
    const double dt = now - last_s_;
    last_s_ = now;
    const double t = now - start_s_;

    if (const int l = pending_mode_lock_.exchange(-2); l != -2) {
        if (l < 0) {
            modes_.Unlock();
        } else {
            modes_.Lock(l == 0 ? PlayMode::Flat : PlayMode::VR);
        }
        needs_recenter_ = true;
    }

    // ---- input -------------------------------------------------------------------------------
    const bool focused = state_ == XR_SESSION_STATE_FOCUSED;
    TouchState touch;
    bool touch_activity = false;
    bool touch_tracked = false;
    if (focused) {
        XrActiveActionSet as{set_, XR_NULL_PATH};
        XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
        sync.countActiveActionSets = 1;
        sync.activeActionSets = &as;
        xrSyncActions(session_, &sync);
        ReadControllers(fs.predictedDisplayTime, dt, touch, touch_activity, touch_tracked);
    }

    ModeInputs mi;
    mi.now_s = t;
    mi.gamepad_connected = gamepad_connected_;
    mi.gamepad_activity = gamepad_activity_.exchange(false);
    mi.touch_tracked = touch_tracked;
    mi.touch_activity = touch_activity;
    const ModeResult mr = modes_.Update(mi);
    if (mr.changed) {
        needs_recenter_ = true;
        LOG_INFO(Frontend, "[VR] mode -> {} (reason {})",
                 mr.mode == PlayMode::Flat ? "flat" : "vr", static_cast<int>(mr.reason));
        if (cb_.on_mode) {
            cb_.on_mode(mr.mode);
        }
    }
    // Unlike the Quest, taking the headset off does not pause: on a PC you may simply keep
    // playing on the monitor. Pause only while the headset is in use and nothing can play.
    emu_->SetPortPause(focused && mr.pause_requested);

    if (focused && mr.mode == PlayMode::VR && emu_->IsRunning()) {
        const TouchMapOutput mo = mapper_.Map(touch, t);
        emu_->SetPadState(0, mo.pad, dt);
        pad_neutral_sent_ = false;
        if (mo.recenter_requested) {
            needs_recenter_ = true;
        }
        if (mo.exit_requested && cb_.on_exit) {
            cb_.on_exit();
        }
        float lo = 0;
        float hi = 0;
        emu_->GetRumble(0, lo, hi);
        Rumble(0, lo);
        Rumble(1, hi);
    } else if (!pad_neutral_sent_) {
        emu_->ResetPad(0);
        if (focused) {
            Rumble(0, 0);
            Rumble(1, 0);
        }
        pad_neutral_sent_ = true;
    }

    // ---- performance governor ---------------------------------------------------------------
    const double ms = emu_->SystemFrameMs();
    if (ms > 0 && governor_.Update(t, ms) && governor_.Current() != applied_preset_) {
        ApplyPreset(governor_.Current(), false);
    }

    // ---- compose -----------------------------------------------------------------------------
    if (fs.shouldRender) {
        UploadLatestFrame();
    }
    if (needs_recenter_) {
        Recenter(fs.predictedDisplayTime);
    }

    XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    const XrCompositionLayerBaseHeader* layers[1] = {
        reinterpret_cast<XrCompositionLayerBaseHeader*>(&quad)};
    const ScreenPlacement& sp = modes_.Mode() == PlayMode::Flat ? kFlatScreen : kVrScreen;
    quad.space = local_space_;
    quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    quad.subImage.swapchain = screen_;
    quad.subImage.imageRect = {{0, 0}, {screen_w_, screen_h_}};
    quad.pose = screen_pose_;
    quad.size = {sp.width_m, sp.width_m * static_cast<float>(screen_h_) / screen_w_};

    XrFrameEndInfo fe{XR_TYPE_FRAME_END_INFO};
    fe.displayTime = fs.predictedDisplayTime;
    fe.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    // A layer may only use a swapchain that has had an image released at least once.
    fe.layerCount = (fs.shouldRender && screen_has_image_) ? 1 : 0;
    fe.layers = layers;
    xrEndFrame(session_, &fe);
}

}  // namespace lq

// Lichii side of the bridge. THIS FILE IS A TEMPLATE: every TODO points at a place inside
// Lichii's own source (yuzu/Eden lineage) that has to call into, or be changed for, the port.
// Copy it into Lichii's Android JNI folder (src/android/app/src/main/jni/ in the Eden layout)
// and fill in the TODOs against the exact Lichii revision you are building.
#include <atomic>
#include <mutex>
#include "emu_bridge.h"

namespace lq {

class LichiiBridge final : public EmuBridge {
public:
    void GetInstanceCreateInfo(VkInstanceCreateInfo& out) override {
        // TODO: return the same extension/layer lists Lichii's Vulkan backend passes to
        // vkCreateInstance (video_core/vulkan_common/vulkan_instance.cpp).
        static const char* exts[] = {"VK_KHR_surface", "VK_KHR_android_surface",
                                     "VK_KHR_get_physical_device_properties2"};
        static VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "Lichii Quest";
        app.apiVersion = VK_API_VERSION_1_1;
        out.pApplicationInfo = &app;
        out.enabledExtensionCount = 3;
        out.ppEnabledExtensionNames = exts;
    }

    void GetDeviceCreateInfo(VkPhysicalDevice pd, VkDeviceCreateInfo& out) override {
        // TODO: return the queue/extension/feature chain Lichii's Device class builds
        // (video_core/vulkan_common/vulkan_device.cpp). It must request the same graphics
        // queue family the XR layer picks (first family with VK_QUEUE_GRAPHICS_BIT).
        (void)pd;
        (void)out;
    }

    void AdoptVulkan(const SharedVulkan& vk) override {
        // TODO (biggest change): make Lichii's Vulkan renderer use vk.instance /
        // vk.physical_device / vk.device / vk.queue instead of creating its own, and render
        // to an offscreen image instead of an Android surface swapchain.
        vk_ = vk;
    }

    void ReleaseVulkan() override {
        // TODO: stop Lichii's render thread and destroy every Vulkan object it created on
        // vk_.device (the XR layer destroys the device itself right after this returns), then
        // drop the handles so nothing can touch them. Idempotent.
        std::lock_guard<std::mutex> lock(queue_mutex_);
        vk_ = SharedVulkan{};
    }

    void LockQueue() override { queue_mutex_.lock(); }      // TODO: share Lichii's queue mutex
    void UnlockQueue() override { queue_mutex_.unlock(); }

    void LockDeviceQueues() override {
        // TODO: also lock every other queue Lichii's renderer submits to on vk.device (async
        // compute / transfer queues), always in the same order, after queue_mutex_.
        queue_mutex_.lock();
    }
    void UnlockDeviceQueues() override { queue_mutex_.unlock(); }  // TODO: reverse order

    bool RecordPresent(VkCommandBuffer cmd, VkImage dst, uint32_t w, uint32_t h) override {
        // TODO: hook Lichii's presentation step (where it would normally blit to the
        // Android swapchain). Run its FSR / bilinear scaling pass from the latest game frame
        // into `dst` (w x h, TRANSFER_DST_OPTIMAL), e.g. with vkCmdBlitImage for bilinear.
        (void)cmd; (void)dst; (void)w; (void)h;
        return false;
    }

    double LastGameFrameMs() override {
        // TODO: Lichii's perf stats (core's PerfStats, "game FPS") -> ms per game frame.
        return last_frame_ms_.load();
    }

    void SetPadState(int player, const SwitchPadState& s) override {
        // TODO: feed Lichii's virtual Android controller for `player` the same way its
        // on-screen overlay / gamepad code does (button down/up, stick axes, motion).
        // Map lq::BTN_* to Lichii's NativeButton values and convert motion units if needed.
        (void)player; (void)s;
    }

    void GetRumble(int player, float& low, float& high) override {
        // TODO: read the vibration values the game sent to `player` (0..1).
        (void)player;
        low = high = 0.0f;
    }

    // The port owns exactly one pause request (this flag). SetPaused(true) raises it,
    // SetPaused(false) releases only it; emulation resumes only if no OTHER pause reason (the
    // user's own pause, Lichii's menus, ...) remains. XrApp releases it when the host stops, so
    // it can never outlive the port.
    void SetPaused(bool paused) override {
        if (paused == paused_) return;
        paused_ = paused;
        // TODO: call Lichii's pause/unpause (what its Android pause button calls).
    }

    void ApplySettings(const SettingsMap& s) override {
        // TODO: write each key into Lichii's Settings::values and save. Verify every key name
        // in core/perf_presets.cpp against Lichii's common/settings.h first.
        // Pass each value to the setting's LoadString(). Values are already in the form it
        // expects: enum-typed keys are NUMERIC ("5"), only Boolean keys are "true"/"false".
        // Do not translate or re-stringify enum values here.
        (void)s;
    }

    bool SupportsLiveResolutionChange() override { return false; }  // TODO: true if it is

private:
    SharedVulkan vk_;
    std::mutex queue_mutex_;
    std::atomic<double> last_frame_ms_{33.3};
    bool paused_ = false;
};

EmuBridge* GetLichiiBridge() {
    static LichiiBridge bridge;
    return &bridge;
}

}  // namespace lq

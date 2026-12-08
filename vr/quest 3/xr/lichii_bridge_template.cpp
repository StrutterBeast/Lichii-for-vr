// Lichii side of the bridge. THIS FILE IS A TEMPLATE: every TODO points at a place inside
// Lichii's own source (yuzu/Eden lineage) that has to call into, or be changed for, the port.
// Copy it into Lichii's Android JNI folder (src/android/app/src/main/jni/ in the Eden layout)
// and fill in the TODOs against the exact Lichii revision you are building.
#include <atomic>
#include <cstdint>
#include <mutex>
#include <set>
#include <string>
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

    void LockQueue() override { queue_mutex_.lock(); }      // TODO: share Lichii's queue mutex
    void UnlockQueue() override { queue_mutex_.unlock(); }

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

    void WaitForPresentIdle() override {
        // TODO: block until Lichii's render/present thread has acknowledged the pause (it must
        // not start another frame) and its queued presents are complete: wait on the present
        // fence / drain its present queue, with a timeout so a hung renderer can't wedge the
        // session. Do this on Lichii's side, not just by pausing the CPU threads.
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

    // Pause reasons live in ONE shared mask (put it in Lichii's session/emulation state, next to
    // whatever its own pause button toggles). The port only ever sets/clears its own bit, and
    // emulation resumes only when no reason is left, so a user pause made while the port was
    // paused (or the other way round) survives the headset regaining focus.
    enum PauseReason : uint32_t { PAUSE_PORT = 1u << 0, PAUSE_USER = 1u << 1 };

    void SetPaused(bool paused) override {  // port reason only; called from the XR thread
        if (paused) {
            if (!(pause_reasons_.fetch_or(PAUSE_PORT) & PAUSE_PORT) && !was_paused_) {
                was_paused_ = true;
                // TODO: call Lichii's pause (what its Android pause button calls).
            }
        } else {
            const uint32_t before = pause_reasons_.fetch_and(~uint32_t{PAUSE_PORT});
            if ((before & PAUSE_PORT) && (before & ~uint32_t{PAUSE_PORT}) == 0) {
                was_paused_ = false;
                // TODO: call Lichii's unpause. Only reached when no other reason remains.
            }
        }
    }

    // TODO: call this from Lichii's own pause/resume button so the user reason is recorded in
    // the same mask. Not part of EmuBridge: it is driven from Lichii's side.
    void SetUserPaused(bool paused) {
        if (paused) {
            pause_reasons_.fetch_or(PAUSE_USER);
        } else {
            const uint32_t before = pause_reasons_.fetch_and(~uint32_t{PAUSE_USER});
            if ((before & PAUSE_USER) && (before & ~uint32_t{PAUSE_USER}) == 0) {
                was_paused_ = false;
                // TODO: call Lichii's unpause.
            }
        }
    }

    // Runs on the XR thread, so it must NOT touch Settings::values (the GPU/renderer threads
    // read those without synchronisation). It only records the request.
    void ApplySettings(const SettingsMap& s) override {
        std::lock_guard lock(settings_mutex_);
        for (const auto& [key, value] : s) {
            if (IsBootOnly(key) && emulation_running_.load()) boot_settings_[key] = value;
            else live_settings_[key] = value;  // before boot nothing is rendering yet
        }
        // TODO: persist boot_settings_ to Lichii's config so the next boot picks them up.
        // TODO: verify every key against Lichii's common/settings.h first.
    }

    // TODO: call this from Lichii's renderer thread at a frame boundary (e.g. right before it
    // starts recording the next frame), i.e. the one place that is already synchronised with
    // the GPU thread. Writes the queued values into Settings::values and saves.
    void ApplyPendingSettings() override {
        SettingsMap batch;
        {
            std::lock_guard lock(settings_mutex_);
            batch.swap(live_settings_);
        }
        for (const auto& [key, value] : batch) {
            (void)key; (void)value;
            // TODO: Settings::values.<key>.LoadString(value) for each key.
        }
    }

    // TODO: Lichii sets this true once emulation has started and false when it stops.
    void SetEmulationRunning(bool running) { emulation_running_.store(running); }

    bool SupportsLiveResolutionChange() override { return false; }  // TODO: true if it is

private:
    // Read by the GPU thread while the game runs (gpu_clock timestamps, shader/cache setup,
    // resolution), so they are never changed live: they wait for the next boot.
    static bool IsBootOnly(const std::string& key) {
        static const std::set<std::string> k{"use_fast_gpu_time", "resolution_setup",
                                             "use_disk_shader_cache", "gpu_accuracy"};
        return k.count(key) != 0;
    }

    SharedVulkan vk_;
    std::mutex queue_mutex_;
    std::atomic<double> last_frame_ms_{33.3};
    std::atomic<uint32_t> pause_reasons_{0};
    bool was_paused_ = false;  // whether Lichii's pause is currently applied
    std::mutex settings_mutex_;
    SettingsMap live_settings_;
    SettingsMap boot_settings_;
    std::atomic<bool> emulation_running_{false};
};

EmuBridge* GetLichiiBridge() {
    static LichiiBridge bridge;
    return &bridge;
}

}  // namespace lq

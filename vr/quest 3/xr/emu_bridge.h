// Lichii Quest port - the only surface the Quest layer needs from the emulator.
// Implement this once inside Lichii's Android build (see lichii_bridge_template.cpp).
#pragma once
#include <vulkan/vulkan.h>
#include <cstdint>
#include "../core/perf_presets.h"
#include "../core/switch_pad.h"

namespace lq {

struct SharedVulkan {
    VkInstance       instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device = VK_NULL_HANDLE;
    VkDevice         device = VK_NULL_HANDLE;
    uint32_t         queue_family = 0;
    uint32_t         queue_index = 0;
    VkQueue          queue = VK_NULL_HANDLE;
};

class EmuBridge {
public:
    virtual ~EmuBridge() = default;

    // --- Vulkan: OpenXR must create the instance/device, so Lichii has to adopt them --------
    // Fill in what Lichii would normally pass to vkCreateInstance / vkCreateDevice
    // (its extension + feature lists). The XR layer adds what the headset needs.
    virtual void GetInstanceCreateInfo(VkInstanceCreateInfo& out) = 0;
    virtual void GetDeviceCreateInfo(VkPhysicalDevice pd, VkDeviceCreateInfo& out) = 0;
    // Called once the shared objects exist. Lichii must use these instead of making its own.
    virtual void AdoptVulkan(const SharedVulkan& vk) = 0;
    // Called before the XR layer destroys the shared VkDevice/VkInstance, whenever AdoptVulkan
    // has run (normal shutdown AND a failed Init after adoption). Lichii must stop using and
    // destroy everything built on those handles (render thread, swapchain-less targets, pools,
    // pipelines), then forget them. The XR layer destroys the device right after this returns.
    // Must be safe to call more than once. Not called if AdoptVulkan never ran.
    virtual void ReleaseVulkan() = 0;
    // Queue access is shared with Lichii's render thread. LockQueue guards the one shared
    // queue (vkQueueSubmit on it).
    virtual void LockQueue() = 0;
    virtual void UnlockQueue() = 0;
    // vkDeviceWaitIdle needs EVERY queue of the device externally synchronized, not just the
    // shared one. Acquire every lock that guards a queue of the shared device (the shared queue
    // plus any extra queues Lichii creates: async compute, transfer, present...) in one fixed
    // order, so no renderer thread can submit while the XR layer waits for the device to idle.
    // Never call from code that already holds LockQueue (the locks are not recursive).
    virtual void LockDeviceQueues() = 0;
    virtual void UnlockDeviceQueues() = 0;

    // --- Video --------------------------------------------------------------------------------
    // Record commands that copy/scale the newest finished game frame into `dst`
    // (already in TRANSFER_DST_OPTIMAL). Return false if no frame is ready yet.
    // The FSR upscale, when enabled, happens here: game frame (low res) -> dst (screen res).
    virtual bool RecordPresent(VkCommandBuffer cmd, VkImage dst, uint32_t w, uint32_t h) = 0;
    virtual double LastGameFrameMs() = 0;

    // --- Input / output -----------------------------------------------------------------------
    virtual void SetPadState(int player, const SwitchPadState& s) = 0;
    virtual void GetRumble(int player, float& low, float& high) = 0;
    virtual void SetPaused(bool paused) = 0;

    // --- Settings -----------------------------------------------------------------------------
    virtual void ApplySettings(const SettingsMap& s) = 0;
    // If false, resolution changes from the governor are saved and applied on next boot.
    virtual bool SupportsLiveResolutionChange() = 0;
};

// Provided by the Lichii side (lichii_bridge_template.cpp).
EmuBridge* GetLichiiBridge();

}  // namespace lq

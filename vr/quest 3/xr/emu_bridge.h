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
    // Queue access is shared with Lichii's render thread.
    virtual void LockQueue() = 0;
    virtual void UnlockQueue() = 0;

    // --- Video --------------------------------------------------------------------------------
    // Record commands that copy/scale the newest finished game frame into `dst`
    // (already in TRANSFER_DST_OPTIMAL). Return false if no frame is ready yet.
    // The FSR upscale, when enabled, happens here: game frame (low res) -> dst (screen res).
    virtual bool RecordPresent(VkCommandBuffer cmd, VkImage dst, uint32_t w, uint32_t h) = 0;
    virtual double LastGameFrameMs() = 0;
    // Blocks until the emulator's renderer has stopped producing frames AND every queued
    // present/surface write has completed. Called (after SetPaused(true)) right before
    // xrEndSession, which forbids any further writes to the session's surfaces.
    virtual void WaitForPresentIdle() = 0;

    // --- Input / output -----------------------------------------------------------------------
    virtual void SetPadState(int player, const SwitchPadState& s) = 0;
    virtual void GetRumble(int player, float& low, float& high) = 0;
    // Sets/clears only the port's own pause reason; a user pause must survive it.
    virtual void SetPaused(bool paused) = 0;

    // --- Settings -----------------------------------------------------------------------------
    // Called from the XR thread: must only queue the values, never write the emulator's
    // settings directly (the renderer reads them concurrently).
    virtual void ApplySettings(const SettingsMap& s) = 0;
    // Called from the emulator's renderer thread at a frame boundary; applies what was queued.
    virtual void ApplyPendingSettings() = 0;
    // If false, resolution changes from the governor are saved and applied on next boot.
    virtual bool SupportsLiveResolutionChange() = 0;
};

// Provided by the Lichii side (lichii_bridge_template.cpp).
EmuBridge* GetLichiiBridge();

}  // namespace lq

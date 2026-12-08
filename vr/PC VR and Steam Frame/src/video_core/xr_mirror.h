// SPDX-License-Identifier: GPL-3.0-or-later
// Lichii VR port (desktop): hands finished frames from the renderer to the OpenXR host.
//
// The renderer keeps drawing to the desktop window as usual. While a VR host is attached
// (SetWanted with a non-zero size), RendererVulkan also composites each frame at that size,
// reads it back without stalling (ring of download buffers, published when the GPU is done)
// and publishes the RGBA8 pixels here. The XR thread takes the newest frame and uploads it to
// its own swapchain, so the XR runtime never has to share Lichii's Vulkan device or queue.
#pragma once

#include <cstddef>
#include <vector>

#include "common/common_types.h"

namespace VideoCore::XrMirror {

/// Called by the VR host. 0x0 turns the mirror off (no extra GPU work).
void SetWanted(u32 width, u32 height);

/// Renderer side: the size to composite at, false while no VR host is attached.
[[nodiscard]] bool Wanted(u32& width, u32& height);

/// Renderer side: copies one finished RGBA8 frame (sRGB-encoded, tightly packed).
void Publish(const u8* rgba, u32 width, u32 height);

/// VR host side: swaps the newest frame into `pixels` when it is newer than `serial`.
/// Returns false (and leaves everything untouched) when there is nothing new.
[[nodiscard]] bool TakeLatest(std::vector<u8>& pixels, u32& width, u32& height, u64& serial);

} // namespace VideoCore::XrMirror

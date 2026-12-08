// SPDX-License-Identifier: GPL-3.0-or-later
#include "video_core/xr_mirror.h"

#include <atomic>
#include <cstring>
#include <mutex>

namespace VideoCore::XrMirror {
namespace {

// Triple buffering: the renderer fills `writing` outside the lock, then swaps it into `ready`.
// The VR host swaps `ready` out. Neither side ever waits on the other's memcpy.
struct Mailbox {
    std::atomic<u64> wanted{0}; // width << 32 | height
    std::mutex mutex;
    std::vector<u8> writing;
    std::vector<u8> ready;
    u32 ready_width = 0;
    u32 ready_height = 0;
    u64 ready_serial = 0;
};

Mailbox& Box() {
    static Mailbox box;
    return box;
}

} // namespace

void SetWanted(u32 width, u32 height) {
    Box().wanted.store((u64{width} << 32) | height, std::memory_order_release);
}

bool Wanted(u32& width, u32& height) {
    const u64 packed = Box().wanted.load(std::memory_order_acquire);
    width = static_cast<u32>(packed >> 32);
    height = static_cast<u32>(packed & 0xFFFFFFFFu);
    return width != 0 && height != 0;
}

void Publish(const u8* rgba, u32 width, u32 height) {
    auto& box = Box();
    const std::size_t size = std::size_t{width} * height * 4;
    box.writing.resize(size);
    std::memcpy(box.writing.data(), rgba, size);
    std::scoped_lock lock{box.mutex};
    box.writing.swap(box.ready);
    box.ready_width = width;
    box.ready_height = height;
    ++box.ready_serial;
}

bool TakeLatest(std::vector<u8>& pixels, u32& width, u32& height, u64& serial) {
    auto& box = Box();
    std::scoped_lock lock{box.mutex};
    if (box.ready_serial == serial || box.ready.empty()) {
        return false;
    }
    pixels.swap(box.ready);
    width = box.ready_width;
    height = box.ready_height;
    serial = box.ready_serial;
    return true;
}

} // namespace VideoCore::XrMirror

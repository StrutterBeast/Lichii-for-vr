// SPDX-License-Identifier: GPL-3.0-or-later
// Lichii VR port - what the OpenXR host needs from the running emulator.
// Video is NOT part of this: Lichii renders into the Android Surface the XR compositor gives us,
// through its normal NativeLibrary.surfaceChanged path, so the Vulkan renderer is untouched.
#pragma once
#include "perf_presets.h"
#include "switch_pad.h"

namespace lq {

class EmuBridge {
public:
    virtual ~EmuBridge() = default;

    virtual bool IsRunning() = 0;
    virtual void SetPadState(int player, const SwitchPadState& s, double dt_s) = 0;
    virtual void ResetPad(int player) = 0;
    virtual void GetRumble(int player, float& low, float& high) = 0;
    // Pauses only on the port's behalf; never resumes a pause the user made in Lichii's menu.
    virtual void SetPortPause(bool paused) = 0;
    virtual void ApplySettings(const SettingsMap& s, bool include_resolution) = 0;
    // Milliseconds of real work per emulated 60 Hz system frame. Must exclude speed-limiter sleeps
    // (the governor treats a pinned, slept-up frame time as "no headroom"). <0 = unknown, and the
    // governor then neither steps down nor up.
    virtual double SystemFrameMs() = 0;
};

EmuBridge* GetLichiiBridge();

}  // namespace lq

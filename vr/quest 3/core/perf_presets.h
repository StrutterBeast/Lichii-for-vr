// Lichii Quest port - performance presets for weak hardware + an automatic governor.
//
// Two halves:
//  1. Emulator side (what Lichii renders): internal resolution, upscaler, shader pipeline.
//  2. Headset side (what the Quest composites): refresh rate, CPU/GPU levels, screen texture size.
// The port never renders a 3D environment, only one flat screen layer, so nearly all GPU time
// goes to the emulated game.
#pragma once
#include <map>
#include <string>

namespace lq {

enum class PresetId { Potato = 0, Low = 1, Balanced = 2, High = 3 };

enum class XrPerfLevel { PowerSavings, SustainedLow, SustainedHigh, Boost };

struct PerfPreset {
    PresetId    id;
    const char* name;
    // Emulator
    float res_scale;          // 0.5 = half of native Switch resolution
    bool  fsr_upscale;        // FSR1 spatial upscale back up to the screen texture
    bool  async_shaders;      // compile shaders in background (brief pop-in instead of stutter)
    bool  disk_shader_cache;
    bool  fast_gpu_time;
    bool  gpu_astc_decode;    // Quest GPUs decode ASTC natively - big win, Switch games use it a lot
    bool  audio_stretch;      // smooth audio if the game dips below full speed
    // Headset
    int         display_hz;   // 72 / 90 / 120
    XrPerfLevel cpu_level;    // emulation is CPU-heavy: keep CPU high even on Potato
    XrPerfLevel gpu_level;
    int         screen_tex_w; // swapchain size of the virtual screen
    int         screen_tex_h;
};

const PerfPreset& GetPreset(PresetId id);

// Default for the headset model (Build.MODEL on Android).
PresetId DefaultPresetForModel(const std::string& model);

// Settings Lichii understands. Key names follow the yuzu/Eden lineage Lichii is built on.
// VERIFY each key against Lichii's src/common/settings.h before shipping.
// Values are strings parsed by Lichii's Setting::LoadString: enum-typed settings take their
// NUMERIC enumerator value ("5", not "fsr"); only Boolean settings take "true"/"false".
using SettingsMap = std::map<std::string, std::string>;
SettingsMap ToEmulatorSettings(const PerfPreset& p);

// Watches frame time and steps the preset down when the game can't hold the target,
// and back up (never above the user's chosen max) once there is plenty of headroom.
struct GovernorConfig {
    double down_after_s = 2.0;     // sustained over budget this long -> step down
    double up_after_s = 12.0;      // sustained headroom this long -> step up
    double over_budget = 1.10;     // frame time > budget * this = struggling
    double headroom = 0.70;        // frame time < budget * this = lots of room
};

class PerfGovernor {
public:
    PerfGovernor(PresetId start, PresetId user_max, double target_game_fps = 30.0,
                 GovernorConfig cfg = {});

    // Feed the emulator's game frame time each frame. Returns true if the preset changed.
    bool Update(double now_s, double game_frame_ms);
    PresetId Current() const { return cur_; }
    void SetUserMax(PresetId m);
    void SetTargetFps(double fps) { budget_ms_ = 1000.0 / fps; }

private:
    GovernorConfig cfg_;
    PresetId cur_, max_;
    double budget_ms_;
    double avg_ms_ = 0.0;
    bool   have_avg_ = false;
    double over_since_ = -1.0;
    double under_since_ = -1.0;
};

}  // namespace lq

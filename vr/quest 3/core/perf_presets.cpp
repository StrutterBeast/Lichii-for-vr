#include "perf_presets.h"
#include <algorithm>
#include <cctype>

namespace lq {

namespace {
using L = XrPerfLevel;
// clang-format off
const PerfPreset kPresets[] = {
    //  id                 name        res   fsr   async cache fastgpu astc  stretch hz  cpu               gpu               tex_w tex_h
    {PresetId::Potato,   "Potato",   0.50f, true, true, true, true,  true, true,  72, L::SustainedHigh, L::SustainedLow,  1280, 720},
    {PresetId::Low,      "Low",      0.75f, true, true, true, true,  true, true,  72, L::SustainedHigh, L::SustainedHigh, 1280, 720},
    {PresetId::Balanced, "Balanced", 1.00f, false,true, true, true,  true, true,  72, L::SustainedHigh, L::SustainedHigh, 1920, 1080},
    {PresetId::High,     "High",     1.00f, false,true, true, false, true, false, 90, L::Boost,         L::SustainedHigh, 1920, 1080},
};
// clang-format on

// Numeric values for enum-typed settings. Lichii's LoadString parses these with std::stoll, so a
// symbolic string ("fsr", "normal", ...) throws and silently falls back to the setting's default.
// Each value is the enumerator's position in its declaration in Lichii's common/settings_enums.h.
// VERIFY against the Lichii revision being built; the yuzu/Eden lineage orders them like this:
//   ScalingFilter { NearestNeighbor, Bilinear, Bicubic, Gaussian, ScaleForce, Fsr, ... }
//   GpuAccuracy   { Normal, High, Extreme }
//   AntiAliasing  { None, Fxaa, Smaa }
//   AstcDecodeMode{ Cpu, Gpu, CpuAsynchronous }
//   VSyncMode     { Immediate, Mailbox, Fifo, FifoRelaxed }
//   ResolutionSetup { Res1_4X, Res1_2X, Res3_4X, Res1X, ... }  (index, NOT a scale label)
namespace enum_value {
constexpr const char* kScalingBilinear = "1";
constexpr const char* kScalingFsr = "5";
constexpr const char* kGpuAccuracyNormal = "0";
constexpr const char* kAntiAliasingNone = "0";
constexpr const char* kAstcCpu = "0";
constexpr const char* kAstcGpu = "1";
constexpr const char* kVSyncImmediate = "0";
constexpr const char* kRes1_2X = "1";  // 0.5x   (index 0 is Res1_4X = 0.25x)
constexpr const char* kRes3_4X = "2";  // 0.75x
constexpr const char* kRes1X = "3";    // 1x
}  // namespace enum_value

std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
    return s;
}
}  // namespace

const PerfPreset& GetPreset(PresetId id) { return kPresets[static_cast<int>(id)]; }

PresetId DefaultPresetForModel(const std::string& model) {
    const std::string m = Lower(model);
    if (m.find("quest 3s") != std::string::npos) return PresetId::Low;
    if (m.find("quest 3") != std::string::npos) return PresetId::Balanced;
    if (m.find("quest pro") != std::string::npos) return PresetId::Low;
    return PresetId::Potato;  // Quest 2 and anything unknown: assume the weakest
}

SettingsMap ToEmulatorSettings(const PerfPreset& p) {
    SettingsMap s;
    const char* res = p.res_scale <= 0.5f ? enum_value::kRes1_2X     // 0.5x
                    : p.res_scale <= 0.75f ? enum_value::kRes3_4X    // 0.75x
                    : enum_value::kRes1X;                            // 1x
    s["resolution_setup"] = res;
    s["scaling_filter"] = p.fsr_upscale ? enum_value::kScalingFsr : enum_value::kScalingBilinear;
    s["use_asynchronous_shaders"] = p.async_shaders ? "true" : "false";
    s["use_disk_shader_cache"] = p.disk_shader_cache ? "true" : "false";
    s["use_fast_gpu_time"] = p.fast_gpu_time ? "true" : "false";
    s["accelerate_astc"] = p.gpu_astc_decode ? enum_value::kAstcGpu : enum_value::kAstcCpu;
    s["enable_audio_stretching"] = p.audio_stretch ? "true" : "false";
    s["gpu_accuracy"] = enum_value::kGpuAccuracyNormal;  // High is far too slow on a phone-class GPU
    s["anti_aliasing"] = enum_value::kAntiAliasingNone;
    s["max_anisotropy"] = p.id == PresetId::Potato ? "0" : "1";
    s["use_vsync"] = enum_value::kVSyncImmediate;  // the headset compositor paces frames, not the emulator
    return s;
}

PerfGovernor::PerfGovernor(PresetId start, PresetId user_max, double target_game_fps,
                           GovernorConfig cfg)
    : cfg_(cfg), cur_(start), max_(user_max), budget_ms_(1000.0 / target_game_fps) {
    if (static_cast<int>(cur_) > static_cast<int>(max_)) cur_ = max_;
}

void PerfGovernor::SetUserMax(PresetId m) {
    max_ = m;
    if (static_cast<int>(cur_) > static_cast<int>(max_)) cur_ = max_;
}

bool PerfGovernor::Update(double now_s, double ms) {
    // Exponential moving average so a single hitch doesn't drop quality.
    avg_ms_ = have_avg_ ? avg_ms_ * 0.9 + ms * 0.1 : ms;
    have_avg_ = true;

    const bool over = avg_ms_ > budget_ms_ * cfg_.over_budget;
    const bool roomy = avg_ms_ < budget_ms_ * cfg_.headroom;

    if (over) {
        if (over_since_ < 0) over_since_ = now_s;
    } else {
        over_since_ = -1;
    }
    if (roomy) {
        if (under_since_ < 0) under_since_ = now_s;
    } else {
        under_since_ = -1;
    }

    const int c = static_cast<int>(cur_);
    if (over_since_ >= 0 && now_s - over_since_ >= cfg_.down_after_s && c > 0) {
        cur_ = static_cast<PresetId>(c - 1);
        over_since_ = -1;
        have_avg_ = false;  // re-measure at the new level
        return true;
    }
    if (under_since_ >= 0 && now_s - under_since_ >= cfg_.up_after_s &&
        c < static_cast<int>(max_)) {
        cur_ = static_cast<PresetId>(c + 1);
        under_since_ = -1;
        have_avg_ = false;
        return true;
    }
    return false;
}

}  // namespace lq

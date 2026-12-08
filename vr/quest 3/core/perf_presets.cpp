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
    const char* res = p.res_scale <= 0.5f ? "0"    // 0.5x
                    : p.res_scale <= 0.75f ? "1"   // 0.75x
                    : "2";                          // 1x
    s["resolution_setup"] = res;
    s["scaling_filter"] = p.fsr_upscale ? "fsr" : "bilinear";
    s["use_asynchronous_shaders"] = p.async_shaders ? "true" : "false";
    s["use_disk_shader_cache"] = p.disk_shader_cache ? "true" : "false";
    s["use_fast_gpu_time"] = p.fast_gpu_time ? "true" : "false";
    s["accelerate_astc"] = p.gpu_astc_decode ? "true" : "false";
    s["enable_audio_stretching"] = p.audio_stretch ? "true" : "false";
    s["gpu_accuracy"] = "normal";      // "high" is far too slow on a phone-class GPU
    s["anti_aliasing"] = "none";
    s["max_anisotropy"] = p.id == PresetId::Potato ? "0" : "1";
    s["use_vsync"] = "false";          // the headset compositor paces frames, not the emulator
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

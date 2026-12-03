#include "hle/nvn/enhanced_rendering/live_settings.h"
#include "runtime/runtime.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <mutex>
namespace dsr::enhanced_rendering {
namespace {
std::mutex mutex;
std::map<std::string,std::string> pending;
bool supported(const std::string& k) {
    for (const char* key : {"original_post_fx","enhanced_post_fx","enhanced_grade","enhanced_glow",
        "enhanced_detail","enhanced_vignette","enhanced_visual_test","fxaa","fsr","rcas_only","fsr_half","fsr_sharpness",
        "color_grade","sharp_hud","anisotropy","skip_prepass","mali_barriers","mali_tile_turbo",
        "late_depth","low_latency","present_mode","adaptive_output","adaptive_output_scale"})
        if (k == key) return true;
    return false;
}
}
bool QueueSetting(const std::string& key, const std::string& value) {
    if (!supported(key) || (key == "original_post_fx" && !NativePostFxAdjustable())) return false;
    std::lock_guard<std::mutex> lock(mutex);
    pending[key] = value;
    return true;
}
std::map<std::string,std::string> TakeSettings() {
    std::lock_guard<std::mutex> lock(mutex);
    std::map<std::string,std::string> result;
    result.swap(pending);
    return result;
}
Change ApplySetting(RuntimeConfig& c, const std::string& k, const std::string& value) {
    const int i = std::atoi(value.c_str());
    const bool b = i != 0;
    const float f = std::strtof(value.c_str(), nullptr);
    if (k == "original_post_fx") c.original_post_fx = b;
    else if (k == "enhanced_post_fx") c.enhanced_post_fx = b;
    else if (k == "enhanced_grade") c.enhanced_grade = b;
    else if (k == "enhanced_glow") c.enhanced_glow = b;
    else if (k == "enhanced_detail") c.enhanced_detail = b;
    else if (k == "enhanced_vignette") c.enhanced_vignette = b;
    else if (k == "enhanced_visual_test") c.enhanced_visual_test = b;
    else if (k == "fxaa") c.fxaa = std::clamp(i,0,2);
    else if (k == "fsr") c.fsr = b;
    else if (k == "rcas_only") c.rcas_only = b;
    else if (k == "fsr_half") c.fsr_half = b;
    else if (k == "fsr_sharpness" && std::isfinite(f)) c.fsr_sharpness = std::clamp(f,0.0f,1.0f);
    else if (k == "color_grade") c.color_grade = std::clamp(i,0,3);
    else if (k == "sharp_hud") c.sharp_hud = b;
    else if (k == "anisotropy") c.anisotropy = std::clamp(i,-1,16);
    else if (k == "skip_prepass") c.skip_prepass = std::clamp(i,0,2);
    else if (k == "mali_barriers") c.mali_barriers = b;
    else if (k == "mali_tile_turbo") c.mali_tile_turbo = b;
    else if (k == "late_depth") c.late_depth = b;
    else if (k == "low_latency") { c.low_latency = b; return Change::Swapchain; }
    else if (k == "present_mode" && (value == "fifo" || value == "mailbox")) { c.present_mode = value; return Change::Swapchain; }
    else if (k == "adaptive_output") { c.adaptive_output = b; return Change::Swapchain; }
    else if (k == "adaptive_output_scale" && std::isfinite(f)) { c.adaptive_output_scale = std::clamp(f,0.5f,1.0f); return Change::Swapchain; }
    else return Change::None;
    return Change::Frame;
}
}

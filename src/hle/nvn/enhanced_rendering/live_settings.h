#pragma once
#include <cstdint>
#include <map>
#include <string>
namespace dsr { struct RuntimeConfig; }
namespace dsr::enhanced_rendering {
enum class Change { None, Frame, Swapchain };
bool QueueSetting(const std::string& key, const std::string& value);
// Client-side developer lease gate; debug requests are never loaded from disk.
void SetDeveloperAccess(bool allowed);
uint32_t LiveEffects(const RuntimeConfig& c);
bool LiveUnlitTest(const RuntimeConfig& c);
bool LiveReforgedShadows(const RuntimeConfig& c);
std::map<std::string,std::string> TakeSettings();
Change ApplySetting(RuntimeConfig& c, const std::string& key, const std::string& value);
}

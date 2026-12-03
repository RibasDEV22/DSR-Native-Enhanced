#pragma once
#include <map>
#include <string>
namespace dsr { struct RuntimeConfig; }
namespace dsr::enhanced_rendering {
enum class Change { None, Frame, Swapchain };
bool QueueSetting(const std::string& key, const std::string& value);
std::map<std::string,std::string> TakeSettings();
Change ApplySetting(RuntimeConfig& c, const std::string& key, const std::string& value);
}

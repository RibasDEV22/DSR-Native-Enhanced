#pragma once
#include <cstdint>
#include <string>

namespace dsr {
struct Runtime;
namespace player_reader { struct MimicSource; }

namespace player_mimic {
void Install(Runtime& runtime);
void SetWanted(bool wanted);
void SetFollow(bool enabled);
uint64_t Health(bool mimic);
bool HasMimic();
void SubmitLocal(const player_reader::MimicSource& source);
const char* Status();
std::string AnimationStatus();
}
}

#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <cstddef>

namespace dsr {
struct Runtime;
namespace player_reader { struct MimicSource; }

namespace player_mimic {
void Install(Runtime& runtime);
void SetWanted(bool wanted);
void SetFollow(bool enabled);
void SetNetwork(bool enabled);
bool ValidateNetworkState(const int32_t* words,size_t count);
std::string NetworkStatus();
std::vector<int32_t> NetworkLocal();
std::vector<int32_t> WorldProbe();
void RequestWorldReset();
std::vector<int32_t> WorldResetStatus();
void NetworkSubmit(const int32_t* words,size_t count);
uint64_t Health(bool mimic);
bool HasMimic();
void SubmitLocal(const player_reader::MimicSource& source);
const char* Status();
std::string AnimationStatus();
}
}

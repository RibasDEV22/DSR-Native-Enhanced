#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <cstddef>

namespace dsr {
struct Runtime;
namespace player_reader { struct MimicSource; }

namespace player_mimic {
inline constexpr size_t kNetworkStateWords=123,kNetworkHintWords=4,kNetworkPeers=5;
inline constexpr size_t kNetworkLegacyFrameWords=kNetworkPeers*(kNetworkStateWords+3);
inline constexpr size_t kNetworkFrameWords=kNetworkPeers*(kNetworkStateWords+kNetworkHintWords+3)+2;
inline constexpr size_t kNetworkOldCombatFrameWords=kNetworkPeers*(kNetworkStateWords+kNetworkHintWords+5+3)+2;
inline constexpr size_t kNetworkCombatWords=64;
inline constexpr size_t kNetworkCombatFrameWords=kNetworkPeers*(kNetworkStateWords+kNetworkHintWords+kNetworkCombatWords+3)+2;
void Install(Runtime& runtime);
inline constexpr size_t kNetworkRoleFrameWords=kNetworkCombatFrameWords+1+kNetworkPeers;
void SetWanted(bool wanted,bool invader=false);
void SetReplayAttacks(bool enabled);
void SetNetwork(bool enabled);
int32_t ClientReturn(int32_t action);
int32_t VictoryBanner(int32_t action);
std::vector<int32_t> InvasionReward(int32_t action,int32_t token,int32_t souls,int32_t humanity,int32_t resin);
void SetInvasionRoster(bool blocked);
bool ValidateNetworkState(const int32_t* words,size_t count);
std::string NetworkStatus();
std::vector<int32_t> NetworkLocal();
std::vector<int32_t> CombatReceipts();
std::vector<int32_t> PvpReceipts();
bool PvpSubmit(int32_t slot,int32_t generation,int32_t map,int32_t damage);
void SetWorldDiagnostics(bool enabled);
void RequestHacTrial();
std::string WorldDiagnostics();
std::vector<int32_t> WorldProbe();
void RequestWorldReset(uint32_t map);
std::vector<int32_t> WorldResetStatus();
std::vector<int32_t> WorldGateStatus();
std::vector<int32_t> WorldRegistrySample();
int WorldRegistrySubmit(const int32_t* words,size_t count);
void WorldGateSubmit(const int32_t* words,size_t count);
void NetworkSubmit(const int32_t* words,size_t count);
uint64_t Health(bool mimic);
bool HasMimic();
void SubmitLocal(const player_reader::MimicSource& source);
const char* Status();
std::string AnimationStatus();
}
}

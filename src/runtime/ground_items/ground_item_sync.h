#pragma once
#include <cstdint>
#include <cstddef>
#include <vector>
#include <string>
namespace dsr { struct Runtime; }
namespace dsr::ground_items {
void Install(Runtime& rt);
bool NeedsTick();
void Tick(const Runtime& rt, uintptr_t local, bool gameplay);
void Session(int32_t token);
std::vector<int32_t> Poll(int32_t token);
bool Submit(int32_t session,const int32_t* words,size_t count);
std::string Status();
std::vector<int32_t> PollPickupNotices();
int GrantInvasionGood(const Runtime& rt,uint32_t id,int quantity);
std::string MenuTextureNames();
}

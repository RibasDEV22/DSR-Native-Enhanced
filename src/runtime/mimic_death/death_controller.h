#pragma once
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include "runtime/mimic_animation/animation_state.h"
#include "runtime/mimic_runtime_access.h"

namespace dsr::player_mimic::death {
using runtime_access::Heap;
using animation::Clock;
using animation::NetState;
// Death owns a separate, terminal lifecycle, never a locomotion/trigger lease.
struct DeathState {
    Clock::time_point since{};
    int32_t priorId=-1, observedId=-1, sourceCandidate=-1;
    int32_t sourceToken=-1;
    Clock::time_point candidateAt{};
    uint64_t lastManualSourceTick=0;
    bool nativeMotion=false, submitted=false, advanced=false, completed=false;
    int32_t requested=-1;
    unsigned attempts=0;
    uint32_t terminalMask=(1u<<29)-1u; // exclusive terminal ownership of all native request slots
    int32_t priorLowerToken=-1,priorUpperToken=-1;
    bool tookPriority=false;
    bool criticalDeferred=false,criticalReleased=false;
    int32_t criticalToken=-1,criticalSlot=-1,criticalId=-1;
    float criticalTime=-1.f;
    Clock::time_point resolveUntil{};
    std::array<float,2> layerTime{-1.f,-1.f};
    std::array<int32_t,2> layerToken{-1,-1};
    std::array<bool,2> layerAdvanced{},layerFinished{};
    Clock::time_point submittedAt{},nextTry{},lastProgress{},completedAt{};
};

// Uses the native death controller first, and an observed remote death
// snapshot only as a guarded one-shot fallback. Returns true at retirement.
int32_t CurrentBaseClip(const Heap&,uintptr_t entity);
bool TickDeath(const Runtime&,const Heap&,uintptr_t local,uintptr_t entity,DeathState&,
               Clock::time_point now,int remoteIndex=-1,const NetState* source=nullptr,
               Clock::time_point sampled={});

// Terminal lease is separate from the ordinary network animation authority.
void ProtectDeath(const Heap&,uintptr_t actor,uintptr_t slots,int id,int index,uint32_t mask);
void ClearDeath(int index);

std::optional<uint64_t> SuppressPlay(uintptr_t slots,int32_t slot,bool overlay);
std::string DeathStatus();
} // namespace dsr::player_mimic::death

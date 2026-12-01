#pragma once
#include "runtime/mimic_animation/animation_state.h"
#include "runtime/mimic_runtime_access.h"
namespace dsr::player_mimic::animation {
using runtime_access::Heap;
void InstallHooks(Runtime& runtime);
void ClearAnimation();
void ResetLocalDiagnostics();
struct LocalCounters { unsigned hooks,replayed,skipped; };
LocalCounters GetLocalCounters();
void ResetLocalHistory(LocalState& state,bool full=false);
void ReplayLocalAttacks(const Runtime&,const Heap&,uintptr_t local,uintptr_t entity,LocalState&,Clock::time_point spawned,Clock::time_point now);
void TickLocalClips(const Runtime&,const Heap&,uintptr_t local,uintptr_t entity,LocalState&,bool following,Clock::time_point now);
void CaptureSnapshot(const Runtime&,const Heap&,uintptr_t local,NetState&,NetHints&);
void TickRemote(const Runtime&,const Heap&,uintptr_t local,uintptr_t entity,Clock::time_point spawned,size_t index,RemoteState&,const NetState&,const NetHints&,Clock::time_point sampled,Clock::time_point now);
// Uses the native death controller first, and an observed remote death
// snapshot only as a guarded one-shot fallback. Returns true at retirement.
int32_t CurrentBaseClip(const Heap&,uintptr_t entity);
bool TickDeath(const Runtime&,const Heap&,uintptr_t local,uintptr_t entity,DeathState&,
               Clock::time_point now,int remoteIndex=-1,const NetState* source=nullptr,
               Clock::time_point sampled={});
void SuspendRemote(size_t index);
void DetachRemote(size_t index);
RemoteState PreserveOnRetirement(const RemoteState&);
void StartRemote(size_t index,RemoteState&,bool generationChanged);
void Diagnose(const Runtime&,const Heap&,uintptr_t local,uintptr_t entity,LocalState&,Clock::time_point now);
std::string DeathStatus();
std::string LocalStatus();
std::string NetworkStatus();
} // namespace dsr::player_mimic::animation

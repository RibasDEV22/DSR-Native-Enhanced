#pragma once
#include <cstdint>
#include <string>
#include "runtime/mimic_runtime_access.h"
namespace dsr::player_mimic::death {
using runtime_access::Heap;
// Read-only observation; no classification of a one-shot as death by ID.
void InstallResolver(Runtime&);
void ObserveLocal(const Heap&,uintptr_t actor);
// Returns only an empirically observed, context-matched candidate; -1 if unknown.
int ResolveObserved(const Heap&,uintptr_t actor);
constexpr bool CriticalSequence(int32_t id){
    if(id<0)return false;
    const int suffix=id%10000,hand=suffix/1000,action=suffix%1000;
    if(suffix>=9000&&suffix<=9469)return true;
    return hand>=3&&hand<=5&&((action>=201&&action<=203)||
        (action>=206&&action<=208)||(action>=400&&action<=408)||action==980||action==985);
}
constexpr bool FallingSequence(int32_t id){return id>=0&&id%10000>=1500&&id%10000<=1580;}
constexpr bool LandingDeath(int32_t id){return id>=0&&id%10000==1600;}
constexpr bool ReactionCandidate(int32_t id){return id>=0&&id%10000>=2000&&id%10000<=2213&&!CriticalSequence(id);}
static_assert(CriticalSequence(9000)&&CriticalSequence(9421)&&CriticalSequence(124201));
static_assert(!CriticalSequence(120000)&&!CriticalSequence(123000)&&!CriticalSequence(1600));
static_assert(FallingSequence(1500)&&!FallingSequence(120000));
static_assert(LandingDeath(121600)&&!LandingDeath(120000));
int ResolveNativeReaction(const Heap&,uintptr_t actor);
void NoteSelection(int32_t id,int source);
void ArmFatalTrace(const Heap&,uintptr_t actor,size_t slot);
void TraceRequest(uintptr_t slots,int32_t id,int32_t slot,int32_t flag,int32_t variant,
                  float blend,float rate,uint64_t handle,bool blocked);
std::string ResolverStatus();
// Completion starts the hold; elapsed time since the fatal hit is irrelevant.
constexpr bool ReadyToRetire(bool completed,int64_t elapsedSinceCompletionMs){
    return completed&&elapsedSinceCompletionMs>=700;
}
static_assert(!ReadyToRetire(false,100000));
static_assert(!ReadyToRetire(true,699));
static_assert(ReadyToRetire(true,700));
// Retry only an unstarted request, not a live or already advancing track.
constexpr bool MayRetry(unsigned attempts,bool advanced,bool trackExists,int64_t elapsedMs){
    return attempts<3&&!advanced&&!trackExists&&elapsedMs>=250;
}
static_assert(MayRetry(1,false,false,250));
static_assert(!MayRetry(3,false,false,900));
static_assert(!MayRetry(1,true,false,900));
static_assert(!MayRetry(1,false,true,900));
static_assert(!MayRetry(1,false,false,249));
}

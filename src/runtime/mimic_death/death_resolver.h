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

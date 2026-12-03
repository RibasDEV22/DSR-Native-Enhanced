#pragma once
#include "runtime/mimic_animation/animation_controller.h"
#include "runtime/native_clip_timeline.h"
#include "common/log.h"
namespace dsr::player_mimic::animation {
using namespace runtime_access;
constexpr uint64_t kNativePlay=0x97388, kNativePlaySimple=0x974a4, kComponentPlay=0x2a50e4;
constexpr uint64_t kNativePlayOverlay=0x9756c;
constexpr uint64_t kConsumeSlots=0x96818, kUpdateComponent=0x2a29cc;
constexpr uint64_t kConsumeCallsite=0x2a2a10;
constexpr uint64_t kLocomotionId=0x2a76a8;
extern std::atomic<uintptr_t> animationSource;
extern std::atomic<unsigned> animationHooks, animationReplayed, animationSkipped, animationCaptured;
extern std::atomic<int32_t> sourceAnim, targetAnim, sourceRequest, targetRequest;
extern std::atomic<unsigned> animationResources, resourceRejected;
extern std::atomic<unsigned> animationSimpleHooks, animationOverlayHooks;
extern std::atomic<uintptr_t> updateLocalSlots, updateMimicSlots;
extern std::atomic<uint64_t> localTicks, mimicTicks, manualTicks, suppressedRepeats;
extern std::atomic<int64_t> lastLocalTick, lastMimicTick;
extern std::atomic<float> nativeStep;
extern std::atomic<int> localTickIntervalMs;
extern std::atomic<bool> updateHook;
extern std::atomic<int32_t> localTrack, mimicTrack;
extern std::atomic<int32_t> localTrackId, mimicTrackId;
extern std::atomic<float> localTrackTime, mimicTrackTime;
extern std::atomic<unsigned> localTrackFlags, mimicTrackFlags;
extern std::mutex animationMutex;
extern std::deque<AnimationCommand> animationQueue;
extern std::array<std::atomic<uintptr_t>,kNetPeers> remoteSlots,remoteComponents;
extern std::array<std::atomic<unsigned>,kNetPeers> remoteTicks;
extern std::atomic<bool> remoteManual;
extern std::array<std::atomic<int64_t>,kNetPeers> remoteLastTick,remoteLease;
extern std::array<std::atomic<uint32_t>,kNetPeers> remoteProtected,remoteActionMask;
extern std::array<std::array<std::atomic<int32_t>,29>,kNetPeers> remoteWanted;
extern std::atomic<unsigned> netNativeSuppressed,netManualUpdates,netLoopRecoveries;
extern std::atomic<unsigned> netTriggersPlayed,netTriggersIgnored,netTriggersExpired,netTriggerLoopsStopped;
extern std::atomic<unsigned> netTriggerPosesReleased,netTriggerReleaseRetries,netTriggerClaimsReleased;
extern std::atomic<unsigned> netTriggerContinuations,netTriggerHandoffDeferred;
extern std::atomic<unsigned> netUpperPoseRestored,netCriticalHandleSamples,netCriticalFallbackSamples,netCriticalPlayed;
extern std::atomic<int32_t> netLastCriticalId;
extern std::array<network_animation::TriggerIds,kNetPeers> remoteTriggerIds;
extern thread_local bool networkPlay;
extern std::atomic<unsigned> netAnimSamples,netAnimFallbackSamples,netAnimUnavailable,netAnimRejected;
extern std::atomic<unsigned> netPhaseCorrections,netAnimRestarts,netAnimSuppressed,netAnimSlotChanges;
struct TrackProbe {int32_t key=-1,id=-1;float time=-1;unsigned flags=0;};
uintptr_t Slots(const Heap&,uintptr_t);
uintptr_t SlotPool(const Heap&,uintptr_t);
bool SlotLoops(const Heap&,uintptr_t,int);
bool AssetLoops(const Runtime&,const Heap&,uintptr_t,int);
int32_t RequestedId(const Heap&,uintptr_t,int which=0);
int64_t TickStamp();
TrackProbe ProbeTrack(const Heap&,uintptr_t);
Timeline ReadTimeline(const Heap&,uintptr_t,int);
bool FinishedRemoteTrigger(const Heap&,uintptr_t,uintptr_t,int);
int32_t Locomotion(const Runtime&,const Heap&,uintptr_t);
} // namespace dsr::player_mimic::animation

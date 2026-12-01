#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include "runtime/player_mimic.h"
#include "runtime/network_animation.h"
namespace dsr::player_mimic::animation {
using Clock = std::chrono::steady_clock;
constexpr size_t kNetPeers=kNetworkPeers;
using NetState=std::array<int32_t,kNetworkStateWords>;
using NetHints=std::array<int32_t,kNetworkHintWords>;
struct AnimationCommand {
    uintptr_t source;
    int32_t key, slot, flag, variant;
    float blend, rate;
    Clock::time_point time;
    enum class Kind { Normal, Simple, Overlay } kind;
    int32_t overlayIndex=0;
};
struct LocalState {
    Clock::time_point nextAnim{};
    struct ClipSample {
        Clock::time_point at;
        std::array<int32_t,2> ids, layers;
        std::array<bool,2> loops;
    };
    std::deque<ClipSample> clips;
    std::array<int32_t,2> lastClip{-1,-1};
    std::array<int32_t,2> lastClipLayer{-1,-1};
    std::array<Clock::time_point,2> lastClipAttempt{};
    std::array<int32_t,29> lastEventIds{};
    std::array<int32_t,2> attackTrackToken{-1,-1},attackTrackId{-1,-1};
    std::array<Clock::time_point,29> lastEvents{};
    Clock::time_point lastReplay{};
    std::array<std::optional<AnimationCommand>,29> lastCommands{};
    Clock::time_point nextManual{}, nextGraphLog{};
};
// Death owns a separate, terminal lifecycle, never a locomotion/trigger lease.
struct DeathState {
    Clock::time_point since{};
    int32_t priorId=-1, observedId=-1, sourceCandidate=-1;
    int32_t sourceToken=-1;
    Clock::time_point candidateAt{};
    uint64_t lastManualSourceTick=0;
    bool nativeMotion=false, submitted=false, advanced=false, completed=false;
    int32_t requested=-1;
    float lastTime=-1.f;
    Clock::time_point submittedAt{},nextTry{};
};
struct RemoteState {
    struct PlayingTrigger {
        int id=-1,requested=-1;
        Clock::time_point deadline{};
    };
    Clock::time_point nextAnim{},nextManual{};
    std::array<Clock::time_point,29> clipRetry{};
    std::array<int32_t,29> failedClip{};
    std::array<int32_t,29> clips{};
    std::array<bool,29> clipLoop{};
    std::array<network_animation::LoopWatch,29> loopWatch{};
    int32_t lowerId=-1,lowerSlot=-1;
    Clock::time_point lowerRetry{};
    std::array<int32_t,2> clockToken{-1,-1};
    std::array<Clock::time_point,2> tokenRetry{};
    std::array<int,2> layerId{-1,-1},layerSlot{-1,-1};
    std::array<network_animation::StableSlot,29> stableSlots{};
    Clock::time_point lastAnimSample{};
    std::array<network_animation::StableSlot,2> layerCandidate{};
    std::array<Clock::time_point,2> layerMissing{};
    std::array<bool,2> layerLoop{};
    std::array<int,2> continuousRaw{-1,-1},continuousGrip{-1,-1};
    uint64_t lastManualSourceTick=0;
    struct PhaseObservation {
        int sourceToken=-1, trackToken=-1;
        float time=-1.f;
        unsigned slowSamples=0;
        Clock::time_point at{};
    };
    std::array<PhaseObservation,2> phase{};
    std::array<network_animation::TriggerLedger,2> triggers{};
    std::array<int,2> failedTrigger{-1,-1};
    std::array<Clock::time_point,2> triggerRetry{};
    std::array<PlayingTrigger,29> playingTriggers{};
    // Per layer: old repeating slots explicitly suspended by its one-shot.
    std::array<uint32_t,2> suspendedLoops{};
};
} // namespace dsr::player_mimic::animation

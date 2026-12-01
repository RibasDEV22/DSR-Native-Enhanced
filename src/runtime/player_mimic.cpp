#include "runtime/player_mimic.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <vector>
#include <mutex>
#include <optional>

#include "arch/arch.h"
#include "common/log.h"
#include "hle/os/heap.h"
#include "runtime/player_reader.h"
#include "runtime/join_landing.h"
#include "runtime/world_sync.h"
#include "runtime/network_animation.h"
#include "runtime/runtime.h"

namespace dsr::player_mimic {
namespace {
using Clock = std::chrono::steady_clock;
using player_reader::InRange;
using player_reader::MimicSource;

// Exact base Switch NSO. The launcher patches the loaded image at startup.
constexpr uint64_t kFrameCall = 0x66c9d4, kOriginalFrameCall = 0x6a8480;
constexpr uint64_t kCharacterManager = 0x22cf620, kPlayerDataManager = 0x22cadc8;
constexpr uint64_t kCreate = 0x2ecbfc, kRemove = 0x3225c8;
constexpr uint64_t kEmptyIdentity = 0x917204, kDestroyIdentity = 0x91734c;
constexpr uint64_t kFindProfile = 0x260a54, kResolveProfile = 0x260898;
constexpr uint64_t kReserveProfile = 0x260ab8, kReleaseProfile = 0x260af0;
constexpr uint64_t kSetPosition = 0x2d33d4, kBindCharacter = 0x30dc1c;
constexpr uint64_t kPlayerVtable = 0x1b02b20;
// Native spawn caller main+6c4624 dispatches vtable+0x88 with the HG writer
// and a world graphics handle. The subsequent model setup reuses entity+0x138.
constexpr uint64_t kWorldMapManager = 0x22cf7a8, kGraphicsRoot = 0x2317588;
constexpr uint64_t kGraphicsBind = 0x300d74;
// Native packet 0x0a export/import (20 equipment IDs, gender and appearance scalars).
constexpr uint64_t kExportEquipment = 0x269580, kImportEquipment = 0x269730;
constexpr uint64_t kCopyFace = 0x2697e8, kCopyActorEquipment = 0x27f168;
using EquipmentPacket = std::array<std::byte, 0x78>;
using FaceData = std::array<std::byte, 0x84>;
constexpr uint64_t kSetRotation = 0x2d33a8;
constexpr uint64_t kEffectApply = 0x2db620, kEffectRemove = 0x33e2cc;
constexpr uint64_t kNativePlay=0x97388, kNativePlaySimple=0x974a4, kComponentPlay=0x2a50e4;
constexpr uint64_t kNativePlayOverlay=0x9756c;
constexpr uint64_t kConsumeSlots=0x96818, kUpdateComponent=0x2a29cc;
constexpr uint64_t kConsumeCallsite=0x2a2a10;
constexpr uint64_t kLocomotionId=0x2a76a8;
constexpr uint64_t kAnimationKeyValid = 0x8d110;
constexpr auto kFollowDelay = std::chrono::milliseconds(750);
constexpr auto kSampleInterval = std::chrono::milliseconds(50);
constexpr auto kPoseInterval = std::chrono::nanoseconds(1000000000 / 18);
constexpr uint64_t kSetHp = 0x2cf8cc;
std::atomic<uint64_t> localHealth{0}, mimicHealth{0};
Clock::time_point nextHealth{};
constexpr int32_t kCharacterKey = 32766;
constexpr size_t kSlotCount = 6, kSlotStride = 0x38, kProfileStride = 0x640;

std::atomic<bool> installed{false}, pending{false}, hasInstance{false};
std::atomic<const char*> status{"indisponível para este executável"};
std::mutex mutex;
bool wanted = false;
std::atomic<bool> followMovement{false};
std::atomic<uintptr_t> animationSource{0};
std::atomic<unsigned> animationHooks{0}, animationReplayed{0}, animationSkipped{0}, animationCaptured{0};
std::atomic<int32_t> sourceAnim{-1}, targetAnim{-1}, sourceRequest{-1}, targetRequest{-1};
std::atomic<unsigned> animationResources{0}, resourceRejected{0};
std::atomic<unsigned> animationSimpleHooks{0}, animationOverlayHooks{0};
std::atomic<uintptr_t> updateLocalSlots{0}, updateMimicSlots{0};
std::atomic<uint64_t> localTicks{0}, mimicTicks{0}, manualTicks{0}, suppressedRepeats{0};
std::atomic<int64_t> lastLocalTick{0}, lastMimicTick{0};
std::atomic<float> nativeStep{0};
std::atomic<bool> updateHook{false};
std::atomic<int32_t> localTrack{-1}, mimicTrack{-1};
std::atomic<int32_t> localTrackId{-1}, mimicTrackId{-1};
std::atomic<float> localTrackTime{-1}, mimicTrackTime{-1};
std::atomic<unsigned> localTrackFlags{0}, mimicTrackFlags{0};
struct AnimationCommand {
    uintptr_t source;
    int32_t key, slot, flag, variant;
    float blend, rate;
    Clock::time_point time;
    enum class Kind { Normal, Simple, Overlay } kind;
    int32_t overlayIndex=0;
};
std::mutex animationMutex;
std::deque<AnimationCommand> animationQueue;
struct Pose {
    Clock::time_point time;
    std::array<float, 4> rotation, position;
};
struct Request { MimicSource source; Clock::time_point sampled; };
std::optional<Request> request;

struct Instance {
    uintptr_t manager = 0, entity = 0, profileBase = 0, flags = 0, profile = 0;
    size_t slot = 0;
    int profileIndex = -1;
    int32_t savedKey = -1, savedBody = 0;
    uint8_t savedProfileState = 0;
    EquipmentPacket savedEquipment{};
    FaceData savedFace{};
    std::array<uint8_t,2> savedHair{};
    std::array<int32_t, 2> savedHP{};
    std::array<std::byte, 0x58> savedEquipIndices{};
    std::array<std::byte, 0x6c> savedEquipValues{};
    bool setEquipment = false;
    Clock::time_point spawned{};
    unsigned observations = 0;
    uintptr_t local = 0;
    uint32_t map = 0;
    int32_t key = kCharacterKey;
    Clock::time_point nextSample{}, nextSlow{}, nextReport{}, nextWorld{};
    bool worldValid = false;
    Clock::time_point nextPose{}, lastPoseFrame{}, nextAnim{};
    std::optional<Pose> desiredPose;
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
    std::array<Clock::time_point,29> lastEvents{};
    Clock::time_point lastReplay{};
    std::array<std::optional<AnimationCommand>,29> lastCommands{};
    Clock::time_point nextManual{}, nextGraphLog{};
    std::array<int32_t,2> lastHealth{-1,-1};
    std::deque<Pose> poses;
    bool following = false;
    struct OwnedEffect { int32_t id; uintptr_t node; };
    std::vector<OwnedEffect> appliedEffects;
    std::vector<int32_t> rejectedEffects;
    std::array<int32_t, 19> lastEquipment{};
    int32_t lastBody = -1;
    bool haveEquipment = false;
};
Instance active; // Only accessed at the guest frame call.
constexpr size_t kNetWords=kNetworkStateWords,kNetPeers=kNetworkPeers;
using NetState=std::array<int32_t,kNetWords>;
// PSV3 still sends the 123 base words. The optional JSON fields become a
// loop mask and three host landing coordinates in the native bridge.
using NetHints=std::array<int32_t,kNetworkHintWords>;
constexpr NetHints kEmptyHints{-1,INT32_MIN,INT32_MIN,INT32_MIN};
struct NetInput {
    int32_t generation=0,sequence=0;
    NetState state{};
    Clock::time_point at{};
    NetHints hints=kEmptyHints;
};
struct NetActor {
    struct PlayingTrigger {
        int id=-1,requested=-1;
        Clock::time_point deadline{};
    };
    Instance actor;
    int32_t generation=0;
    Clock::time_point retry{},nextAnim{},nextAppearance{},lastPose{};
    std::array<Clock::time_point,29> clipRetry{};
    std::array<int32_t,29> failedClip{};
    std::array<int32_t,29> clips{};
    std::array<bool,29> clipLoop{};
    std::array<int32_t,20> gear{};
    std::array<int32_t,3> selectors{};
    std::deque<Pose> history;
    bool appearance=false;
    std::array<int32_t,39> appearanceWords{};
    int32_t lowerId=-1,lowerSlot=-1;
    Clock::time_point lowerRetry{};
    int32_t hair=-1;
    std::array<int32_t,2> clockToken{-1,-1};
    std::array<Clock::time_point,2> tokenRetry{};
    std::array<int,2> layerId{-1,-1},layerSlot{-1,-1};
    std::array<network_animation::StableSlot,29> stableSlots{};
    Clock::time_point lastAnimSample{};
    std::array<network_animation::StableSlot,2> layerCandidate{};
    std::array<Clock::time_point,2> layerMissing{};
    std::array<bool,2> layerLoop{};
    int64_t lastManualSourceTick=0;
    std::array<network_animation::TriggerLedger,2> triggers{};
    std::array<int,2> failedTrigger{-1,-1};
    std::array<Clock::time_point,2> triggerRetry{};
    std::array<PlayingTrigger,29> playingTriggers{};
};
std::array<NetActor,kNetPeers> remote;
std::mutex netMutex;
std::array<NetInput,kNetPeers> netInputs{};
NetState netLocal{};
NetHints netLocalHints=kEmptyHints;
Clock::time_point netLocalAt{};
struct WorldGateCommand {
    int revision=0,elapsed=0,duration=0;
    world_sync::GatePhase phase=world_sync::GatePhase::Unknown;
    Clock::time_point received{};
};
std::mutex gateMutex;
WorldGateCommand gateCommand{};
std::array<int32_t,3> gateHostSample{-1,0,0};
Clock::time_point gateHostAt{};
std::atomic<int32_t> gateApplied{0},gateLocalPhase{-1},gateLocalStatus{0};
std::atomic<bool> gateOverrideActive{false};
std::atomic<unsigned> gateNativeRequests{0},gateScope{0};
// Local-only admission token; never serialized to peers.
int32_t joinSpawnToken=0; // protected by netMutex
std::atomic<const char*> joinSpawnStatus{"inativo"};
std::atomic<uint32_t> joinSpawnFrom{0},joinSpawnTo{0};
std::atomic<unsigned> joinSpawnAttempts{0},joinSpawnVerified{0};
std::atomic<bool> joinWarpActive{false};
std::atomic<unsigned> joinWarpRequests{0},joinWarpArrived{0};
std::atomic<int32_t> joinTokenSeen{0},joinPendingRegion{-1},joinWarpFlag{-1};
std::atomic<uint32_t> joinPendingMap{0xffffffffu};
std::atomic<unsigned> joinWarpConsumed{0},joinFrames{0};
std::atomic<const char*> joinWarpGate{"não avaliado"};
std::atomic<bool> joinLoadHook{false};
std::atomic<int32_t> joinLoadToken{0},joinLoadPlacedToken{0},joinErrorMm{-1};
std::mutex joinLandingMutex;
Pose joinLoadLanding{};
std::atomic<unsigned> joinLoadPlacements{0},joinPositionRetries{0};
std::array<std::atomic<int32_t>,3> joinTargetMm{},joinActualMm{};
std::atomic<bool> netEnabled{false},netHosting{false};
std::atomic<unsigned> netCount{0},netRejected{0},netSamples{0},netAccepted{0},netSpawnAttempts{0},netSpawnSuccess{0};
std::atomic<uint32_t> netMap{0};
std::mutex worldProbeMutex;
world_sync::Probe worldProbe{};
Clock::time_point worldProbeAt{};
std::atomic<unsigned> resetLocal{0},resetApplied{0},resetDropped{0},resetGeneration{0};
// Zero means idle. Legacy room packets have no target map.
constexpr uint32_t kUnscopedReset=UINT32_MAX;
std::atomic<uint32_t> resetPending{0};
std::atomic<int> resetStage{-1};
std::atomic<unsigned> resetTrace{0},resetCompleted{0},objRebuilt{0},objRejected{0};
std::atomic<int> resetGate{-1},objResult{0},objEntries{-1};
std::atomic<bool> rebuildQueued{false};
std::atomic<int> propsLoaded{-1},propsEligible{0},propsTracked{0},propsResult{0};
std::atomic<unsigned> propsRequested{0},propsVerified{0},propsRejected{0};
std::atomic<bool> propsQueued{false};
std::atomic<unsigned> characterRecovered{0},characterRecoveryFailed{0};
std::atomic<int> characterRecoveryResult{0},characterRefill{0},characterHpBefore{-1},characterHpAfter{-1},characterHpMax{-1};
std::atomic<const char*> netSampleStatus{"desativado"};
std::array<std::atomic<const char*>,kNetPeers> netPeerStatus{};
std::array<std::atomic<uint32_t>,kNetPeers> netPeerMap{};
const char* spawnFailure="nenhum"; // guest frame thread only
std::array<std::atomic<uintptr_t>,kNetPeers> remoteSlots{},remoteComponents{};
std::array<std::atomic<unsigned>,kNetPeers> remoteTicks{};
std::atomic<bool> remoteManual{false};
std::array<std::atomic<int64_t>,kNetPeers> remoteLastTick{},remoteLease{};
std::array<std::array<std::atomic<int32_t>,29>,kNetPeers> remoteWanted{};
std::array<std::array<std::atomic<bool>,29>,kNetPeers> remoteWantedLoop{};
std::atomic<unsigned> netNativeSuppressed{0},netManualUpdates{0},netLoopRecoveries{0};
std::atomic<unsigned> netTriggersPlayed{0},netTriggersIgnored{0},netTriggersExpired{0},netTriggerLoopsStopped{0};
std::array<network_animation::TriggerIds,kNetPeers> remoteTriggerIds{};
thread_local bool networkPlay=false;

void ClearAnimation() {
    animationSource.store(0, std::memory_order_release);
    updateMimicSlots.store(0,std::memory_order_release);
    std::lock_guard lock(animationMutex);
    animationQueue.clear();
}
void CaptureAnimation(uintptr_t slots,int32_t id,int32_t slot,int32_t flag,int32_t variant,float blend,float rate,
                      AnimationCommand::Kind kind=AnimationCommand::Kind::Normal,int32_t overlayIndex=0) {
    if(!hasInstance.load(std::memory_order_relaxed) || !slots ||
        slots!=animationSource.load(std::memory_order_acquire) ||
        id < -1 || slot<0 || slot>28 || !std::isfinite(blend) || !std::isfinite(rate)) return;
    std::unique_lock lock(animationMutex,std::try_to_lock);
    if(!lock || slots!=animationSource.load(std::memory_order_relaxed))return;
    if(animationQueue.size()>=256)animationQueue.pop_front();
    animationQueue.push_back({slots,id,slot,flag,variant,blend,rate,Clock::now(),kind,overlayIndex});
    ++animationCaptured;
}

// The runtime log is unbuffered; the last begin without a matching end identifies the failing stage.
void Trace(const char* stage) { LOGI("PlayerMimic", "%s", stage); }

bool TextTarget(const Runtime& rt, uintptr_t address) {
    return InRange(rt.main.Addr(rt.main_nso.text.mem_offset), rt.main_nso.text.size, address, 4) && address % 4 == 0;
}

struct Heap {
    uintptr_t base = 0;
    size_t size = 0;
    Heap() { hle::os::GuestHeapRange(&base, &size); }

    bool Contains(uintptr_t address, size_t bytes, size_t alignment = 8) const {
        return base && address % alignment == 0 && InRange(base, size, address, bytes);
    }
    template<class T> T Read(uintptr_t address) const {
        T result{};
        if (Contains(address, sizeof(T), alignof(T))) memcpy(&result, reinterpret_cast<const void*>(address), sizeof(T));
        return result;
    }
};

template<class Result = void, class... Args>
Result Call(const Runtime& runtime, uint64_t offset, Args... args) {
    return arch::GuestCall<Result>(reinterpret_cast<const void*>(runtime.main.Addr(offset)), args...);
}

template<class T>
void Write(uintptr_t address, const T& value) {
    memcpy(reinterpret_cast<void*>(address), &value, sizeof(value));
}

uintptr_t Root(const Runtime& runtime, uint64_t offset) {
    uintptr_t value;
    memcpy(&value, reinterpret_cast<const void*>(runtime.main.Addr(offset)), sizeof(value));
    return value;
}

struct World {
    uintptr_t manager = 0, local = 0, entries = 0, profiles = 0, flags = 0, dataManager = 0;
    uintptr_t Slot(const Heap& heap, size_t i) const { return heap.Read<uintptr_t>(entries + i * kSlotStride); }
};

World ReadWorld(const Runtime& runtime, const Heap& heap) {
    World world;
    world.manager = Root(runtime, kCharacterManager);
    if (!heap.Contains(world.manager, 0x1e18) || heap.Read<int32_t>(world.manager + 0x30) != kSlotCount)
        return {};
    world.local = heap.Read<uintptr_t>(world.manager + 0x60);
    world.entries = heap.Read<uintptr_t>(world.manager + 0x38);
    if (!heap.Contains(world.entries, kSlotCount * kSlotStride) ||
        !heap.Contains(world.local, 0x7e0) || world.Slot(heap, 0) != world.local)
        return {};
    world.dataManager = Root(runtime, kPlayerDataManager);
    if (heap.Contains(world.dataManager, 0xd0)) {
        world.profiles = heap.Read<uintptr_t>(world.dataManager + 0x18);
        world.flags = heap.Read<uintptr_t>(world.dataManager + 0x28);
        if (!heap.Contains(world.profiles, 5 * kProfileStride) || !heap.Contains(world.flags, 5, 1)) {
            world.profiles = 0;
            world.flags = 0;
        }
    }
    return world;
}

struct GraphicsContext { uintptr_t writer; uint32_t handle; };

std::optional<GraphicsContext> ReadGraphicsContext(const Runtime& rt, const Heap& heap, uint32_t expectedMap) {
    const auto manager = Root(rt, kWorldMapManager);
    if (!heap.Contains(manager, 0x2c)) return {};
    const auto table = heap.Read<uintptr_t>(manager + 0x10);
    const auto index = heap.Read<int32_t>(manager + 0x28);
    if (!heap.Contains(table, 0x28)) return {};
    const auto count = heap.Read<int32_t>(table + 0x18);
    const auto entries = heap.Read<uintptr_t>(table + 0x20);
    if (index < 0 || count <= index || count > 1024 ||
        !heap.Contains(entries, size_t(count) * 0x68)) return {};
    const auto entry = entries + size_t(index) * 0x68;
    if (heap.Read<uint32_t>(entry + 8) != expectedMap) return {};
    const auto handle = heap.Read<uint32_t>(entry + 0x50);
    // HG handle decoder main+8ac1f0 rejects handles without the high bit.
    if (!(handle & 0x80000000u) || handle == 0xffffffffu) {
        LOGW("PlayerMimic", "map graphics handle unavailable: %08x", handle);
        return {};
    }

    // Checked version of the native getter main+66d10c (no unchecked pointer derefs).
    const auto root = Root(rt, kGraphicsRoot);
    if (!heap.Contains(root, 0x10)) return {};
    const auto first = heap.Read<uintptr_t>(root + 8);
    if (!heap.Contains(first, 8)) return {};
    const auto second = heap.Read<uintptr_t>(first);
    if (!heap.Contains(second, 0x58)) return {};
    const auto writer = heap.Read<uintptr_t>(second + 0x50);
    if (!heap.Contains(writer, 0x38)) return {};
    if (Root(rt, kWorldMapManager) != manager ||
        heap.Read<int32_t>(manager + 0x28) != index ||
        heap.Read<uintptr_t>(manager + 0x10) != table ||
        heap.Read<uintptr_t>(table + 0x20) != entries ||
        heap.Read<uint32_t>(entry + 0x50) != handle) return {};
    return GraphicsContext{writer, handle};
}

void ReleaseProfile(const Runtime& runtime, const Heap& heap, const World& world, const Instance& actor) {
    if (world.profiles != actor.profileBase || world.flags != actor.flags ||
        heap.Read<uint8_t>(actor.flags + actor.profileIndex) != 1 ||
        heap.Read<int32_t>(actor.profile + 0x10) != actor.key)
        return;
    if (actor.setEquipment) {
        Write(actor.profile + 0xa4, actor.savedBody);
        Call<int>(runtime, kImportEquipment, actor.profile, actor.savedEquipment.data());
        Call(runtime, kCopyFace, actor.profile, actor.savedFace.data());
        Write(actor.profile+0x145,actor.savedHair);
        Write(actor.profile + 0x14, actor.savedHP);
        // Restore the scalar slot indices/flags that the packet importer normalizes.
        Write(actor.profile + 0x284, actor.savedEquipIndices);
        Write(actor.profile + 0x2e8, actor.savedEquipValues);
    }
    Call(runtime, kReleaseProfile, actor.profileIndex);
    Write(actor.profile + 0x10, actor.savedKey);
    Write(actor.profile + 0xa4, actor.savedBody);
    Write(world.dataManager + 0xc8 + actor.profileIndex, actor.savedProfileState);
}

bool RemoveActor(const Runtime& rt,const Heap& heap,const World& w,Instance& a,bool offline){
    const auto target=w.Slot(heap,a.slot);
    if(a.manager!=w.manager||target!=a.entity||target==w.local||!heap.Contains(target,0x510)||
        heap.Read<int32_t>(target+0x500)!=a.key||heap.Read<uintptr_t>(target+0x508)!=a.profile)return false;
    Call(rt,kRemove,w.manager,target);
    if(w.Slot(heap,a.slot)==target)return false;
    if(offline)ClearAnimation();
    ReleaseProfile(rt,heap,w,a);a={};
    if(offline)hasInstance=false;
    return true;
}
bool Remove(const Runtime& rt,const Heap& heap,const World& w){return RemoveActor(rt,heap,w,active,true);}

void Spawn(const Runtime& runtime, const Heap& heap, const World& world, const MimicSource& source,Instance& destination=active,int32_t key=kCharacterKey,bool offline=true,const NetState* snapshot=nullptr) {
    spawnFailure="inicializando";
    if (!world.profiles || !world.flags || !heap.Contains(heap.Read<uintptr_t>(world.manager + 8), 0x1c)) {
        spawnFailure="fichas do jogo ainda indisponíveis";if(offline)status = "fichas do jogo ainda indisponíveis";
        return;
    }
    const auto graphics = ReadGraphicsContext(runtime, heap, *source.mapId);
    if (!graphics) {
        spawnFailure="contexto gráfico do mapa indisponível";if(offline)status = "contexto gráfico do mapa indisponível";
        LOGW("PlayerMimic", "graphics preflight rejected before spawn");
        return;
    }
    const auto hp = *source.hp;
    if (hp[0] <= 0 || hp[1] < hp[0]) {
        spawnFailure="HP local inválido";if(offline)status = "HP local inválido";
        return;
    }
    LOGI("PlayerMimic", "graphics preflight: map=%08x handle=%08x localHandle=%08x writer=%p",
         *source.mapId, graphics->handle, heap.Read<uint32_t>(world.local + 0x138),
         reinterpret_cast<void*>(graphics->writer));
    size_t slot = 1;
    while (slot < kSlotCount && world.Slot(heap, slot)) ++slot;
    if (slot == kSlotCount) {
        spawnFailure="sem vaga de jogador";if(offline)status = "sem vaga de jogador";
        return;
    }
    for (size_t i = 0; i < kSlotCount; ++i) {
        const auto entity = world.Slot(heap, i);
        if (entity && (!heap.Contains(entity, 0x510) || heap.Read<int32_t>(entity + 0x500) == key)) {
            spawnFailure="registro de jogador inválido ou chave ocupada";if(offline)status = "registro de jogador inválido ou chave ocupada";
            return;
        }
    }
    const auto localProfile = heap.Read<uintptr_t>(world.dataManager + 0x10);
    if (!heap.Contains(localProfile, kProfileStride)) {
        spawnFailure="referência da ficha local indisponível";if(offline)status = "referência da ficha local indisponível";
        return;
    }
    // The native resolver walks its auxiliary list after visiting the five multiplayer profiles.
    // Reserve a distinct key before entering the constructor so it resolves our initialized sheet.
    if (heap.Read<int32_t>(localProfile + 0x10) == key) {
        spawnFailure="chave de diagnóstico ocupada na ficha local";if(offline)status = "chave de diagnóstico ocupada na ficha local";
        return;
    }
    for (size_t i = 0; i < 5; ++i) {
        if (heap.Read<int32_t>(world.profiles + i * kProfileStride + 0x10) == key) {
            spawnFailure="chave de diagnóstico já consta em uma ficha";if(offline)status = "chave de diagnóstico já consta em uma ficha";
            return;
        }
    }
    Trace("01 find profile: begin");
    const int index = Call<int>(runtime, kFindProfile);
    LOGI("PlayerMimic", "01 find profile: end index=%d", index);
    if (index < 0 || index >= 5 || heap.Read<uint8_t>(world.flags + index) != 0) {
        spawnFailure="sem ficha livre";if(offline)status = "sem ficha livre";
        return;
    }
    Instance actor{world.manager, 0, world.profiles, world.flags, world.profiles + index * kProfileStride, slot, index};
    if (actor.profile == localProfile) {
        spawnFailure="ficha reservada coincide com a ficha local";if(offline)status = "ficha reservada coincide com a ficha local";
        return;
    }
    actor.key=key;
    actor.savedKey = heap.Read<int32_t>(actor.profile + 0x10);
    actor.savedBody = heap.Read<int32_t>(actor.profile + 0xa4);
    actor.savedProfileState = heap.Read<uint8_t>(world.dataManager + 0xc8 + index);
    // Native packet import updates the profile's equipment table and its linked
    // appearance object. Never copy a profile wholesale or share a local pointer.
    const auto localLinked = heap.Read<uintptr_t>(localProfile + 0x360);
    const auto remoteLinked = heap.Read<uintptr_t>(actor.profile + 0x360);
    const auto localEquip = heap.Read<uintptr_t>(world.local + 0x7d8);
    if (!heap.Contains(localEquip, 0x80) ||
        (remoteLinked && (!heap.Contains(remoteLinked, 0x8a) ||
                          remoteLinked == localLinked || remoteLinked == localEquip))) {
        spawnFailure="ficha de aparência não isolada";if(offline)status = "ficha de aparência não isolada";
        return;
    }
    alignas(16) EquipmentPacket equipment{};
    if (!Call<int>(runtime, kExportEquipment, localProfile, equipment.data()) ||
        !Call<int>(runtime, kExportEquipment, actor.profile, actor.savedEquipment.data())) {
        spawnFailure="exportação nativa de equipamentos falhou";if(offline)status = "exportação nativa de equipamentos falhou";
        return;
    }
    actor.savedFace = heap.Read<FaceData>(actor.profile + 0x4a0);
    actor.savedHair = heap.Read<std::array<uint8_t,2>>(actor.profile+0x145);
    actor.savedHP = heap.Read<std::array<int32_t, 2>>(actor.profile + 0x14);
    actor.savedEquipIndices = heap.Read<decltype(actor.savedEquipIndices)>(actor.profile + 0x284);
    actor.savedEquipValues = heap.Read<decltype(actor.savedEquipValues)>(actor.profile + 0x2e8);
    const auto face = heap.Read<FaceData>(localProfile + 0x4a0);
    // Hair uses a gender-specific native model ID, not an equipment PARAM row.
    if(snapshot&&(*snapshot)[110]>=0){
        const auto hair=uint32_t((*snapshot)[110]&255);
        const auto gender=std::to_integer<uint8_t>(equipment[4]);
        const int32_t model=Call<int32_t>(runtime,0x4b58b4,hair,uint32_t(gender));
        memcpy(equipment.data()+8+12*4,&model,4);
    }
    memcpy(equipment.data(), &key, sizeof(key));
    Trace("02 reserve profile: begin");
    Call(runtime, kReserveProfile, index);
    if (heap.Read<uint8_t>(world.flags + index) != 1) {
        spawnFailure="reserva de ficha não confirmada";if(offline)status = "reserva de ficha não confirmada";
        Trace("02 reserve profile: rejected");
        return;
    }
    Write(actor.profile + 0x10, key);
    Write(actor.profile + 0xa4, *source.bodyType);
    Trace("02 reserve profile: end");
    // Same native importer used at main+5be880, before constructing the actor.
    Trace("02b import appearance: begin");
    actor.setEquipment = true;
    const bool imported = Call<int>(runtime, kImportEquipment, actor.profile, equipment.data()) != 0;
    Call(runtime, kCopyFace, actor.profile, face.data());
    if(snapshot&&(*snapshot)[110]>=0){
        Write(actor.profile+0x145,uint8_t((*snapshot)[110]&255));
        if(((*snapshot)[110]>>8)!=255)Write(actor.profile+0x146,uint8_t((*snapshot)[110]>>8));
    }
    Write(actor.profile + 0x14, hp);
    EquipmentPacket verified{};
    const bool exported = Call<int>(runtime, kExportEquipment, actor.profile, verified.data()) != 0;
    // Ignore packet padding: 0..5, 8..55 and 60..73 are the actual serialized fields.
    if (!imported || !exported || memcmp(equipment.data(), verified.data(), 6) ||
        memcmp(equipment.data() + 8, verified.data() + 8, 0x50) ||
        memcmp(equipment.data() + 0x60, verified.data() + 0x60, 0x14)) {
        ReleaseProfile(runtime, heap, world, actor);
        spawnFailure="importação da aparência não confirmada";if(offline)status = "importação da aparência não confirmada";
        Trace("02b import appearance: rejected");
        return;
    }
    LOGI("PlayerMimic", "02b import appearance: end hp=%d/%d, native packet verified", hp[0], hp[1]);
    Trace("03 resolve profile: begin");
    const auto resolved = Call<uintptr_t>(runtime, kResolveProfile, key);
    if (resolved != actor.profile) {
        ReleaseProfile(runtime, heap, world, actor);
        spawnFailure="resolução da ficha não corresponde à reserva";if(offline)status = "resolução da ficha não corresponde à reserva";
        Trace("03 resolve profile: rejected");
        return;
    }
    Trace("03 resolve profile: end");

    // Use the native empty identity object. The debug actor is owned by this bridge.
    alignas(16) std::array<std::byte, 0x30> identity{};
    Trace("04 identity constructor: begin");
    Call(runtime, kEmptyIdentity, identity.data());
    Trace("04 identity constructor: end");
    spawnFailure="pedido recebido · inicializando entidade";if(offline)status = "pedido recebido · inicializando entidade";
    LOGI("PlayerMimic", "spawn begin: slot=%zu sheet=%d map=%08x", slot, index, *source.mapId);
    Trace("05 native character constructor: begin");
    actor.entity = Call<uintptr_t>(runtime, kCreate, world.manager + 0x30, *source.bodyType,
                                    key, identity.data());
    LOGI("PlayerMimic", "05 native character constructor: end entity=%p", reinterpret_cast<void*>(actor.entity));
    Trace("06 identity destructor: begin");
    Call(runtime, kDestroyIdentity, identity.data());
    Trace("06 identity destructor: end");
    if (!actor.entity) {
        ReleaseProfile(runtime, heap, world, actor);
        spawnFailure="criação recusada pelo jogo";if(offline)status = "criação recusada pelo jogo";
        return;
    }
    if (actor.entity == world.local || actor.entity != world.Slot(heap, slot) ||
        !heap.Contains(actor.entity, 0xa00) ||
        heap.Read<int32_t>(actor.entity + 0x500) != key ||
        heap.Read<uintptr_t>(actor.entity + 0x508) != actor.profile) {
        spawnFailure="entidade retornada sem registro confirmado";if(offline)status = "entidade retornada sem registro confirmado";
        LOGW("PlayerMimic", "spawn returned unexpected native registration");
        return;
    }
    destination = actor;
    if(offline)hasInstance = true;
    if (heap.Read<uintptr_t>(actor.entity) != runtime.main.Addr(kPlayerVtable)) {
        RemoveActor(runtime,heap,world,destination,offline);
        spawnFailure="tipo nativo inesperado";if(offline)status = "tipo nativo inesperado";
        return;
    }

    const auto hpBefore = heap.Read<std::array<int32_t, 2>>(actor.entity + 0x388);
    LOGI("PlayerMimic", "HP after construction: %d/%d; initialize from local %d/%d",
         hpBefore[0], hpBefore[1], hp[0], hp[1]);
    Write(actor.entity + 0x388, hp);

    // The remote constructor can skip equipment initialization without a native
    // online identity. Copy the profile's value-only appearance via its own routine.
    const auto actorEquip = heap.Read<uintptr_t>(actor.entity + 0x7d8);
    if (!heap.Contains(actorEquip, 0x80) || actorEquip == localEquip ||
        actorEquip == localLinked) {
        spawnFailure="equipamento da entidade não isolado";if(offline)status = "equipamento da entidade não isolado";
        RemoveActor(runtime,heap,world,destination,offline);
        return;
    }
    Trace("06b actor equipment: begin");
    Call(runtime, kCopyActorEquipment, actorEquip, actor.profile);
    Trace("06b actor equipment: end");

    // The body refresh and native bind do not substitute for the graphics context.
    // Initialize the actor's handle before the asynchronous model build reuses it.
    LOGI("PlayerMimic", "graphics before bind: handle=%08x model=%p",
         heap.Read<uint32_t>(actor.entity + 0x138),
         reinterpret_cast<void*>(heap.Read<uintptr_t>(actor.entity + 0x7e8)));
    const auto binder = heap.Read<uintptr_t>(world.manager + 0x1e10);
    Trace("07 bind character: begin");
    if (binder) Call(runtime, kBindCharacter, actor.entity, binder);
    Trace("07 bind character: end");
    // Native caller main+6c4614 writes body type then invokes vtable+0x140.
    // Appearance is initialized before this refresh; graphics binding remains unchanged.
    uintptr_t refresh = 0;
    memcpy(&refresh, reinterpret_cast<const void*>(runtime.main.Addr(kPlayerVtable + 0x140)), sizeof(refresh));
    if (!TextTarget(runtime, refresh)) {
        spawnFailure="entidade registrada · callback corporal inválido";if(offline)status = "entidade registrada · callback corporal inválido";
        Trace("08 refresh body: invalid target");
        RemoveActor(runtime,heap,world,destination,offline);
        return;
    }
    Write(actor.entity + 0xac, *source.bodyType);
    Trace("08 refresh body: begin");
    arch::GuestCall<void>(reinterpret_cast<const void*>(refresh), actor.entity);
    Trace("08 refresh body: end");
    const auto hpRefreshed = heap.Read<std::array<int32_t, 2>>(actor.entity + 0x388);
    LOGI("PlayerMimic", "HP after body refresh: %d/%d", hpRefreshed[0], hpRefreshed[1]);
    Write(actor.entity + 0x388, hp);
    uintptr_t graphicsBind = 0;
    memcpy(&graphicsBind, reinterpret_cast<const void*>(runtime.main.Addr(kPlayerVtable + 0x88)), sizeof(graphicsBind));
    if (graphicsBind != runtime.main.Addr(kGraphicsBind) || !TextTarget(runtime, graphicsBind)) {
        spawnFailure="callback gráfico inesperado";if(offline)status = "callback gráfico inesperado";
        RemoveActor(runtime,heap,world,destination,offline);
        return;
    }
    Trace("08b native graphics bind: begin");
    // Native model setup main+300bcc subsequently passes the stored handle to this same callback.
    // Provide the selected map's verified handle rather than the zero from a fresh actor.
    arch::GuestCall<void>(reinterpret_cast<const void*>(graphicsBind), actor.entity, graphics->writer, graphics->handle);
    const auto bound = heap.Read<uint32_t>(actor.entity + 0x138);
    LOGI("PlayerMimic", "08b native graphics bind: end handle=%08x expected=%08x", bound, graphics->handle);
    if (bound != graphics->handle) {
        spawnFailure="vinculação gráfica não confirmada";if(offline)status = "vinculação gráfica não confirmada";
        RemoveActor(runtime,heap,world,destination,offline);
        return;
    }

    const auto component = heap.Read<uintptr_t>(actor.entity + 0x48);
    const auto transform = heap.Read<uintptr_t>(component + 0x20);
    if (!heap.Contains(component, 0x28) || !heap.Contains(transform, 0x1f0) ||
        !heap.Read<uintptr_t>(transform + 0x38)) {
        RemoveActor(runtime,heap,world,destination,offline);
        spawnFailure="personagem sem transform pronto";if(offline)status = "personagem sem transform pronto";
        return;
    }
    auto xyz = *source.position;
    alignas(16) std::array<float, 4> position{xyz[0] + (offline?0.75f:0.f), xyz[1], xyz[2], 1.0f};
    // Use the character-level wrapper at main+2d33d4, which obtains the component itself.
    Trace("09 set position: begin");
    Call(runtime, kSetPosition, actor.entity, position.data());
    Trace("09 set position: end");
    spawnFailure="ativo · registrado na tabela do jogo";if(offline)status = "ativo · registrado na tabela do jogo";
    spawnFailure="registrado";
    destination.spawned = Clock::now();
    destination.observations = 0;
    destination.local = world.local;
    destination.map = *source.mapId;
    destination.lastBody = *source.bodyType;
    destination.lastEquipment = heap.Read<std::array<int32_t, 19>>(localEquip + 8);
    destination.haveEquipment = true;
    if(offline){
    animationReplayed = 0;
    animationSkipped = 0;
    animationCaptured = 0;
    resourceRejected = 0;
    mimicTicks=0;manualTicks=0;suppressedRepeats=0;lastMimicTick=0;
    }
    const auto finalHP = heap.Read<std::array<int32_t, 2>>(actor.entity + 0x388);
    LOGI("PlayerMimic", "10 spawn registered: slot=%zu key=%d hp=%d/%d graphics=%08x",
         slot, key, finalHP[0], finalHP[1], heap.Read<uint32_t>(actor.entity + 0x138));
}

// Runtime mirroring is deliberately frame-thread only. Never publish local pointers
// into the mimic. All source and target objects are independently range checked.
uintptr_t Component(const Heap& heap, uintptr_t actor) {
    if(!actor || !heap.Contains(actor,0x50))return 0;
    const auto p = heap.Read<uintptr_t>(actor + 0x48);
    return heap.Contains(p, 0x48) ? p : 0;
}
uintptr_t Controller(const Heap& heap, uintptr_t actor) {
    const auto c = Component(heap, actor);
    if (!c) return 0;
    const auto p = heap.Read<uintptr_t>(c + 0x40);
    return heap.Contains(p, 0x600) ? p : 0;
}
uintptr_t Slots(const Heap& heap,uintptr_t component) {
    if(!component)return 0;
    const auto slots=heap.Read<uintptr_t>(component+0x18);
    return heap.Contains(slots,0x1338)?slots:0;
}
uintptr_t SlotPool(const Heap& heap,uintptr_t slots) {
    if(!slots)return 0;
    const auto pool=heap.Read<uintptr_t>(slots+0x1308);
    return heap.Contains(pool,0x74)&&heap.Contains(heap.Read<uintptr_t>(pool+0x10),0x10)?pool:0;
}
bool SlotLoops(const Heap& heap,uintptr_t slots,int slot){
    // Native Play stores w3 at slot+0x24. The slot consumer passes it
    // through to the clip constructor as the Havok repeat flag.
    return (heap.Read<uint8_t>(slots+size_t(slot)*0xa8+0x24)&1)!=0;
}
bool AssetLoops(const Runtime& rt,const Heap& heap,uintptr_t pool,int id){
    if(id<0||!heap.Contains(pool,0x74))return false;
    const auto dictionary=heap.Read<uintptr_t>(pool+0x10);
    if(!heap.Contains(dictionary,0x10))return false;
    const auto count=heap.Read<int32_t>(dictionary);
    if(count<=0||count>512||!heap.Contains(heap.Read<uintptr_t>(dictionary+8),size_t(count)*8))return false;
    // Resolve the same animation variant and asset flag as 8CC6C/9BB50/88C3C.
    const int resolved=Call<int>(rt,0x8cc6c,pool,id);
    const auto descriptor=Call<uintptr_t>(rt,0x9bb50,dictionary,resolved);
    if(!heap.Contains(descriptor,0x18))return false;
    const auto data=heap.Read<uintptr_t>(descriptor+0x10);
    if(!heap.Contains(data,0x38))return false;
    const auto metadata=heap.Read<uintptr_t>(data+0x30);
    if(!heap.Contains(metadata,0x10))return false;
    const auto flags=heap.Read<uintptr_t>(metadata+8);
    return heap.Contains(flags,9,1)&&heap.Read<uint8_t>(flags+8)!=0;
}
bool FinishedRemoteTrigger(const Heap& heap,uintptr_t component,uintptr_t slots,int slot);
// A remote actor's local behavior can submit the very same animation every
// frame. Reissuing 97388 marks its record dirty and resets blending. Only
// suppress requests on currently owned network slots with an expiring lease.
std::optional<uint64_t> SuppressRemotePlay(uintptr_t slots,int32_t id,int32_t slot,int32_t flag,bool overlay=false){
    if(networkPlay||!netEnabled.load()||!slots||slot<0||slot>28||slots==updateLocalSlots.load()||slots==updateMimicSlots.load())return {};
    const auto stamp=std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
    for(size_t i=0;i<kNetPeers;++i){
        if(remoteSlots[i].load()!=slots||remoteLease[i].load()<stamp)continue;
        const int wanted=remoteWanted[i][slot].load();
        // A historical action ID does not own a slot: the same key may
        // later be used by locomotion or by an independent overlay.
        if(overlay||id<0||wanted!=id)return {};
        Heap heap;const auto record=slots+size_t(slot)*0xa8;
        if(!heap.Contains(record,0xa8)||heap.Read<int32_t>(record)!=id)return {};
        const bool currentLoop=SlotLoops(heap,slots,slot);
        const bool pending=heap.Read<uint8_t>(record+0xa1)!=0;
        if(remoteWantedLoop[i][slot].load()&&!currentLoop)return {};
        if(currentLoop){
            // Preserve a healthy network-owned loop even when the native
            // behavior asks to play the same key without the repeat bit.
            if(!(flag&1)&&!remoteWantedLoop[i][slot].load())return {};
            const auto key=heap.Read<uint32_t>(record+4);
            if(!pending&&((key&0xffff)>5||FinishedRemoteTrigger(heap,remoteComponents[i].load(),slots,slot)))return {};
        }else{
            // Suppress a duplicate only for the currently owned one-shot.
            if(!pending&&FinishedRemoteTrigger(heap,remoteComponents[i].load(),slots,slot)){
                ++netNativeSuppressed;return uint64_t(0x1effffffffull);
            }
        }
        ++netNativeSuppressed;
        return uint64_t(uint32_t(id))|(uint64_t(uint32_t(slot))<<32);
    }
    return {};
}
// Repair a native repeat request only for an explicitly owned loop.
int32_t RemoteRepeatFlag(uintptr_t slots,int32_t id,int32_t slot,int32_t flag){
    if(networkPlay||!netEnabled.load()||!slots||id<0||slot<0||slot>28||
       slots==updateLocalSlots.load()||slots==updateMimicSlots.load())return flag;
    const auto stamp=std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
    for(size_t i=0;i<kNetPeers;++i)
        if(remoteSlots[i].load()==slots&&remoteLease[i].load()>=stamp&&
           remoteWanted[i][slot].load()==id&&remoteWantedLoop[i][slot].load())return flag|1;
    return flag;
}
// Native AAPCS64 signature: x0 slots, w1 id, w2 slot, w3 flag, w4 variant,
// s0 blend, s1 rate. Return value is the native packed 64-bit handle.
uint64_t NativePlayHook(uintptr_t slots,int32_t id,int32_t slot,int32_t flag,int32_t variant,float blend,float rate) {
    if(auto h=SuppressRemotePlay(slots,id,slot,flag))return *h;
    const auto result=Call<uint64_t>(GetRuntime(),kNativePlay,slots,id,slot,RemoteRepeatFlag(slots,id,slot,flag),variant,blend,rate);
    CaptureAnimation(slots,id,slot,flag,variant,blend,rate);
    return result;
}
uint64_t NativeSimpleHook(uintptr_t slots,int32_t id,int32_t slot,int32_t flag) {
    if(auto h=SuppressRemotePlay(slots,id,slot,flag))return *h;
    const auto result=Call<uint64_t>(GetRuntime(),kNativePlaySimple,slots,id,slot,RemoteRepeatFlag(slots,id,slot,flag));
    CaptureAnimation(slots,id,slot,flag,0,0.f,0.f,AnimationCommand::Kind::Simple);
    return result;
}
uint64_t NativeOverlayHook(uintptr_t slots,int32_t id,int32_t slot,int32_t flag,int32_t secondary,int32_t index,float rate) {
    if(auto h=SuppressRemotePlay(slots,id,slot,flag,true))return *h;
    const auto result=Call<uint64_t>(GetRuntime(),kNativePlayOverlay,slots,id,slot,flag,secondary,index,rate);
    if(index>=0 && index<=2)
        CaptureAnimation(slots,id,slot,flag,secondary,0.f,rate,AnimationCommand::Kind::Overlay,index);
    return result;
}
// Requested native slot ID is not a resolved clip. The native play routine
// main+97388 stores w1 in record+0, independent of track creation.
int32_t RequestedId(const Heap& heap,uintptr_t component,int which=0) {
    const auto slots=Slots(heap,component);
    if(!slots || (which!=0 && which!=14))return -1;
    const auto record=slots+size_t(which)*0xa8;
    const auto id=heap.Read<int32_t>(record);
    return id>=0 && id<0x01000000?id:-1;
}
int64_t TickStamp(){
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}
void ConsumeSlotsHook(uintptr_t slots,float step){
    Call(GetRuntime(),kConsumeSlots,slots,step);
    if(slots && slots==updateLocalSlots.load(std::memory_order_acquire)){
        ++localTicks;lastLocalTick.store(TickStamp());nativeStep.store(step);
    }else if(slots && slots==updateMimicSlots.load(std::memory_order_acquire)){
        ++mimicTicks;lastMimicTick.store(TickStamp());
    }else if(slots&&!remoteManual.load()){
        for(size_t i=0;i<kNetPeers;++i)if(slots==remoteSlots[i].load()){++remoteTicks[i];remoteLastTick[i]=TickStamp();break;}
    }
}
struct TrackProbe {int32_t key=-1,id=-1;float time=-1;unsigned flags=0;};
// Inspect the actual playback path (not the requested ID at slot+0).
TrackProbe ProbeTrack(const Heap& heap,uintptr_t component){
    TrackProbe best;
    const auto slots=Slots(heap,component);
    if(!slots)return best;
    const auto manager=heap.Read<uintptr_t>(slots+0x1310);
    const auto pool=heap.Read<uintptr_t>(component+0x10);
    if(!heap.Contains(manager,0x38)||!heap.Contains(pool,0x10))return best;
    const auto entries=heap.Read<uintptr_t>(pool+8);
    const auto count=heap.Read<uint32_t>(pool);
    for(int index:{0,14}){
        TrackProbe result;
        const auto record=slots+size_t(index)*0xa8;
        result.flags=unsigned(heap.Read<uint8_t>(record+0xa0))|(unsigned(heap.Read<uint8_t>(record+0xa1))<<8);
        const auto key=heap.Read<uint32_t>(record+4);
        if((key&0xffff)>5||key==UINT32_MAX){if(best.key<0)best.flags|=result.flags;continue;}
        const auto track=heap.Read<uintptr_t>(manager+8+(key&0xffff)*8);
        if(!heap.Contains(track,0x180)||heap.Read<uint32_t>(track)!=key)continue;
        result.key=int32_t(key);
        const auto clipKey=heap.Read<uint32_t>(track+0x150);
        const auto ci=clipKey&0xffff;
        if(ci<count&&heap.Contains(entries,0x78)&&heap.Contains(entries+size_t(ci)*0x78,0x78)){
            const auto entry=entries+size_t(ci)*0x78;
            if(heap.Read<uint32_t>(entry)==clipKey){
                const auto descriptor=heap.Read<uintptr_t>(entry+0x20);
                const auto clock=heap.Read<uintptr_t>(entry+8);
                if(heap.Contains(descriptor,0x10)&&heap.Read<uintptr_t>(descriptor+8))result.id=heap.Read<int32_t>(descriptor);
                if(heap.Contains(clock,0x18)){
                    const auto time=heap.Read<float>(clock+0x14);
                    if(std::isfinite(time)&&time>=0&&time<100000.f)result.time=time;
                }
            }
        }
        if(result.id>=0)return result;
        if(best.key<0)best=result;
    }
    return best;
}
struct Timeline {
    int32_t id=-1,slot=-1,token=-1,state=-1;
    float time=-1,duration=-1;
    bool loop=false;
    uintptr_t clock=0,entry=0;
};
Timeline ReadClipTimeline(const Heap& heap,uintptr_t pool,uint32_t ck){
    Timeline t;
    if(ck==UINT32_MAX||!heap.Contains(pool,0x10))return t;
    const auto idx=ck&0xffff;
    const auto count=heap.Read<uint32_t>(pool);
    const auto entries=heap.Read<uintptr_t>(pool+8);
    if(idx>=count||!heap.Contains(entries,0x78)||!heap.Contains(entries+size_t(idx)*0x78,0x78))return t;
    const auto entry=entries+size_t(idx)*0x78;
    if(heap.Read<uint32_t>(entry)!=ck)return t;
    const auto desc=heap.Read<uintptr_t>(entry+0x20),clock=heap.Read<uintptr_t>(entry+8);
    if(!heap.Contains(desc,0x10)||!heap.Contains(clock,0x18))return t;
    const auto binding=heap.Read<uintptr_t>(desc+8);
    if(!heap.Contains(binding,0x28))return t;
    const auto clip=heap.Read<uintptr_t>(binding+0x20);
    if(!heap.Contains(clip,0x1c,4))return t;
    const float time=heap.Read<float>(clock+0x14),duration=heap.Read<float>(clip+0x18);
    const int id=heap.Read<int32_t>(desc),state=heap.Read<int32_t>(entry+0x4c);
    if(id<0||id>0xffffff||state<1||state>4||!std::isfinite(time)||!std::isfinite(duration)||
       duration<.001f||duration>120.f||time<0.f||time>duration+.25f)return t;
    t.id=id;t.token=int32_t(ck&0x7fffffff);t.state=state;t.loop=(heap.Read<uint8_t>(entry+0x50)&1)!=0;
    t.clock=clock;t.entry=entry;t.time=time;t.duration=duration;
    if(!t.loop&&heap.Contains(clock,0x68)&&heap.Read<int32_t>(clock+0x64)!=0)t.state=3;
    return t;
}
Timeline ReadTimeline(const Heap& heap,uintptr_t component,int slot){
    Timeline t;
    const auto slots=Slots(heap,component);
    if(!slots||slot<0||slot>28)return t;
    const auto manager=heap.Read<uintptr_t>(slots+0x1310),pool=heap.Read<uintptr_t>(component+0x10);
    if(!heap.Contains(manager,0x38)||!heap.Contains(pool,0x10))return t;
    const auto key=heap.Read<uint32_t>(slots+size_t(slot)*0xa8+4);
    if((key&0xffff)>5)return t;
    const auto track=heap.Read<uintptr_t>(manager+8+(key&0xffff)*8);
    if(!heap.Contains(track,0x180)||heap.Read<uint32_t>(track)!=key)return t;
    t=ReadClipTimeline(heap,pool,heap.Read<uint32_t>(track+0x150));
    t.slot=slot;
    return t;
}
bool FinishedRemoteTrigger(const Heap& heap,uintptr_t component,uintptr_t slots,int slot){
    if(Slots(heap,component)!=slots)return false;
    const auto clip=ReadTimeline(heap,component,slot);
    return clip.id>=0&&clip.state>=3;
}
int32_t Locomotion(const Runtime& rt,const Heap& heap,uintptr_t component) {
    if(!component || !heap.Contains(component,0x1a0))return -1;
    const auto behavior=heap.Read<uintptr_t>(component+0x198);
    if(!heap.Contains(behavior,8))return -1;
    const auto vt=heap.Read<uintptr_t>(behavior);
    if(!InRange(rt.main.base(),rt.main.size(),vt,0x98))return -1;
    uintptr_t target=0;memcpy(&target,reinterpret_cast<const void*>(vt+0x90),8);
    if(!TextTarget(rt,target))return -1;
    return Call<int32_t>(rt,kLocomotionId,component);
}
void ReplayAnimations(const Runtime& rt,const Heap& heap,const World& world,Clock::time_point now) {
    const auto sc=Component(heap,world.local),dc=Component(heap,active.entity);
    const auto src=Slots(heap,sc),dst=Slots(heap,dc);
    const auto sp=SlotPool(heap,src),dp=SlotPool(heap,dst);
    animationResources.store((src?1u:0u)|(dst?2u:0u)|(sp?4u:0u)|(dp?8u:0u));
    if(!src || !dst || src==dst){ClearAnimation();return;}
    // Capture even if the destination resource table is not yet ready.
    if(animationSource.exchange(src)!=src){std::lock_guard lock(animationMutex);animationQueue.clear();}
    if(!sp||!dp)return;
    std::deque<AnimationCommand> due;
    {
        std::lock_guard lock(animationMutex);
        const auto delay=active.following?kFollowDelay:std::chrono::milliseconds(0);
        while(!animationQueue.empty()&&animationQueue.front().time+delay<=now){
            due.push_back(animationQueue.front());animationQueue.pop_front();
        }
    }
    for(const auto& cmd:due){
        if(cmd.source!=src||now-cmd.time>std::chrono::seconds(2)){++animationSkipped;continue;}
        if(cmd.key>=0&&!Call<int>(rt,kAnimationKeyValid,dp,cmd.key)){
            const unsigned n=++resourceRejected;
            if(n<=8 || n%100==0)LOGW("PlayerMimic","animation resource unavailable id=%d slot=%d local=%d",cmd.key,cmd.slot,Call<int>(rt,kAnimationKeyValid,sp,cmd.key));
            ++animationSkipped;continue;
        }
        const int slot=cmd.slot;
        // 97388 sets dirty=1 and resets blend/time-related scalar fields every
        // time it is called. Repeating the same command can starve playback.
        const auto& last=active.lastCommands[slot];
        const auto record=dst+size_t(slot)*0xa8;
        if(last && last->key==cmd.key && last->kind==cmd.kind &&
            last->flag==cmd.flag && last->variant==cmd.variant &&
            last->overlayIndex==cmd.overlayIndex &&
            std::abs(last->blend-cmd.blend)<0.001f && std::abs(last->rate-cmd.rate)<0.001f &&
            heap.Read<int32_t>(record)==cmd.key){
            ++suppressedRepeats;
            continue;
        }
        if(cmd.key<0&&active.lastEvents[slot]==Clock::time_point{})continue; // only clear slots we mirrored
        uint64_t handle=0;
        switch(cmd.kind){
        case AnimationCommand::Kind::Simple: handle=Call<uint64_t>(rt,kNativePlaySimple,dst,cmd.key,slot,cmd.flag);break;
        case AnimationCommand::Kind::Overlay: handle=Call<uint64_t>(rt,kNativePlayOverlay,dst,cmd.key,slot,cmd.flag,cmd.variant,cmd.overlayIndex,cmd.rate);break;
        case AnimationCommand::Kind::Normal: handle=Call<uint64_t>(rt,kNativePlay,dst,cmd.key,slot,cmd.flag,cmd.variant,cmd.blend,cmd.rate);break;
        }
        if(uint32_t(handle>>32)>28){++animationSkipped;continue;}
        active.lastEvents[slot]=now;active.lastEventIds[slot]=cmd.key;active.lastReplay=now;
        active.lastCommands[slot]=cmd;
        ++animationReplayed;
        LOGI("PlayerMimic","animation native id=%d slot=%d handle=%llx",cmd.key,slot,static_cast<unsigned long long>(handle));
    }
}
void MirrorClips(const Runtime& rt,const Heap& heap,const World& world,Clock::time_point now) {
    const auto sc=Component(heap,world.local),dc=Component(heap,active.entity);
    const auto src=Slots(heap,sc),dst=Slots(heap,dc),dp=SlotPool(heap,dst);
    if(!sc||!dc||!src||!dst||src==dst||!dp)return;
    auto read=[&](uint64_t p,void* out,size_t n){
        if(!heap.Contains(p,n,1))return false;
        memcpy(out,reinterpret_cast<const void*>(p),n);return true;
    };
    auto ids=player_reader::ReadAnimationIds(sc,heap.base,heap.size,read);
    const auto controller=Controller(heap,world.local);
    std::array<int32_t,2> slots{-1,-1};
    if(controller){
        for(int i=0;i<2;++i){
            const auto h=heap.Read<std::array<uint32_t,2>>(controller+0x70+i*8);
            if(h[1]<=28&&heap.Read<uint32_t>(src+h[1]*0xa8)==h[0])slots[i]=int32_t(h[1]);
        }
    }
    // The native multiplayer sender uses the behavior animation ID if the
    // lower layer has no resolved clip. Native full-body requests at 2c77bc
    // and 2c77e4 use the paired slots 0 / 14.
    if(ids[1]<0 || slots[1]<0){
        const int id=Locomotion(rt,heap,sc);
        if(id>=0){ids[1]=id;slots[1]=0;}
        else {
            // Slot 0/14 pair used by the native full-body state machine. If
            // both agree and the local dictionary recognizes the request, this
            // is a safer fallback than a guessed walk/idle ID.
            const auto requested=RequestedId(heap,sc,0), paired=RequestedId(heap,sc,14);
            const auto sp=SlotPool(heap,src);
            if(requested>=0 && requested==paired && sp && Call<int>(rt,kAnimationKeyValid,sp,requested)){
                ids[1]=requested;slots[1]=0;
            }
        }
    }
    std::array<bool,2> loops{};
    for(int i=0;i<2;++i)
        if(slots[i]>=0&&ids[i]>=0)
            loops[i]=heap.Read<int32_t>(src+size_t(slots[i])*0xa8)==ids[i]?
                SlotLoops(heap,src,slots[i]):AssetLoops(rt,heap,heap.Read<uintptr_t>(sc+0x10),ids[i]);
    active.clips.push_back({now,ids,slots,loops});
    while(active.clips.size()>40)active.clips.pop_front();
    const auto desired=now-(active.following?kFollowDelay:std::chrono::milliseconds(0));
    if(active.clips.front().at>desired)return;
    while(active.clips.size()>1&&active.clips[1].at<=desired)active.clips.pop_front();
    const auto& sample=active.clips.front();
    // Prefer actual commands, and only use the polling fallback after a gap.
    if(active.lastReplay!=Clock::time_point{}&&now-active.lastReplay<std::chrono::milliseconds(400))return;
    const auto actual=player_reader::ReadAnimationIds(dc,heap.base,heap.size,read);
    const auto vt=heap.Read<uintptr_t>(dc);
    uintptr_t play=0;
    if(InRange(rt.main.base(),rt.main.size(),vt,0x48))
        memcpy(&play,reinterpret_cast<const void*>(vt+0x40),8);
    for(int i=1;i>=0;--i){
        const int id=sample.ids[i],slot=sample.layers[i];
        if(active.lastClip[i]!=id||active.lastClipLayer[i]!=slot){
            active.lastClip[i]=-1;active.lastClipLayer[i]=-1;
        }
        if(id<0||slot<0||slot>28)continue;
        // A matching requested/behavior ID is not proof of a resolved clip.
        const auto track=ProbeTrack(heap,dc);
        if(actual[i]==id || (i==1&&track.id==id))continue;
        const auto record=dst+size_t(slot)*0xa8;
        if(heap.Read<int32_t>(record)==id &&
           (heap.Read<uint8_t>(record+0xa1)!=0 || track.id==id))continue;
        if(active.lastClip[i]==id&&active.lastClipLayer[i]==slot&&
           (!sample.loops[i]||now-active.lastClipAttempt[i]<std::chrono::milliseconds(600)))continue;
        active.lastClip[i]=id;active.lastClipLayer[i]=slot;active.lastClipAttempt[i]=now;
        if(!Call<int>(rt,kAnimationKeyValid,dp,id)){++resourceRejected;++animationSkipped;continue;}
        // Prefer component wrapper when the native vtable matches, otherwise
        // use the same validated native slot routine as the captured events.
        auto apply=[&](int s){
            const int loop=sample.loops[i];
            return play==rt.main.Addr(kComponentPlay)?Call<uint64_t>(rt,kComponentPlay,dc,id,s,loop,0,0.1f):
                Call<uint64_t>(rt,kNativePlay,dst,id,s,loop,0,0.1f,0.f);
        };
        const auto handle=apply(slot);
        if(uint32_t(handle>>32)>28){++animationSkipped;continue;}
        if(i==1&&slot==0)apply(14);
        const auto targetController=Controller(heap,active.entity);
        // Record only the handle returned by the target's native play routine.
        if(targetController&&heap.Read<uintptr_t>(targetController+8)==dc)
            Write(targetController+0x70+i*8,handle);
        ++animationReplayed;
        LOGI("PlayerMimic","animation fallback id=%d slot=%d targetBefore=%d handle=%llx",id,slot,actual[i],static_cast<unsigned long long>(handle));
    }
}

// Restrict active-effect writes to known visible buffs/debuffs; internal/script
// effects are not safe to recreate blindly. Nodes, links and parameter pointers
// always remain owned by their respective native effect managers.
bool MirrorableEffect(int32_t id) {
    switch (id) {
        case 530: case 1000: case 1010: case 1020: case 1040: case 1050:
        case 1060: case 1070: case 1090: case 1120: case 1130: case 1140:
        case 1160: case 1170: case 2000: case 2010: case 2013: case 2023:
        case 2090: case 2250: case 2290: case 3040: case 3041: case 3160:
        case 3170: case 3180: case 3190: case 5269: case 5279: return true;
        default: return (id>=1080 && id<=1083) || (id>=5250 && id<=5255) ||
            (id>=5260 && id<=5265) || (id>=5270 && id<=5275) ||
            (id>=5280 && id<=5284) || (id>=5290 && id<=5294);
    }
}
struct EffectEntry { int32_t id; uintptr_t node; };
std::optional<std::vector<EffectEntry>> Effects(const Heap& heap, uintptr_t manager) {
    if (!heap.Contains(manager, 0x40)) return {};
    std::vector<EffectEntry> result;
    auto head = heap.Read<uintptr_t>(manager + 8), node = head;
    uintptr_t prev = 0;
    for (unsigned n = 0; node; ++n) {
        if (n >= 512 || !heap.Contains(node, 0x48) || heap.Read<uintptr_t>(node + 0x40) != prev) return {};
        const auto flags = heap.Read<uint32_t>(node + 0x14);
        const auto id = heap.Read<int32_t>(node + 0x28);
        if (!(flags & 0x800c0003u) && MirrorableEffect(id)) result.push_back({id,node});
        prev = node;
        node = heap.Read<uintptr_t>(node + 0x38);
    }
    if (head != heap.Read<uintptr_t>(manager + 8)) return {};
    return result;
}
void MirrorEffects(const Runtime& runtime, const Heap& heap, const World& world) {
    const auto src = heap.Read<uintptr_t>(world.local + 0x248);
    const auto dst = heap.Read<uintptr_t>(active.entity + 0x248);
    if (!src || !dst || src == dst) return;
    auto source = Effects(heap, src), target = Effects(heap, dst);
    if (!source || !target) return;
    auto has = [](const auto& entries, int32_t id) {
        return std::any_of(entries.begin(),entries.end(),[&](const auto& e){return e.id == id;});
    };
    auto& rejected=active.rejectedEffects;
    rejected.erase(std::remove_if(rejected.begin(),rejected.end(),[&](int32_t id){return !has(*source,id);}),rejected.end());
    for (auto it=active.appliedEffects.begin(); it!=active.appliedEffects.end();) {
        auto current=Effects(heap,dst);
        if (!current) return;
        auto found=std::find_if(current->begin(),current->end(),[&](const auto& e){return e.id==it->id && e.node==it->node;});
        if (found==current->end()) { it=active.appliedEffects.erase(it); continue; }
        if (has(*source,it->id)) { ++it; continue; }
        LOGI("PlayerMimic","effect remove id=%d",it->id);
        Call(runtime,kEffectRemove,dst,found->node,1);
        it=active.appliedEffects.erase(it);
    }
    for (const auto& e:*source) {
        auto current=Effects(heap,dst);
        if (!current) return;
        if (has(*current,e.id) || std::find(rejected.begin(),rejected.end(),e.id)!=rejected.end()) continue;
        LOGI("PlayerMimic","effect apply id=%d",e.id);
        Call(runtime,kEffectApply,active.entity,e.id,0);
        auto after=Effects(heap,dst);
        if (!after) return;
        const auto added=std::find_if(after->begin(),after->end(),[&](const auto& v){return v.id==e.id;});
        if (added!=after->end()) active.appliedEffects.push_back({added->id,added->node});
        else {
            rejected.push_back(e.id);
            LOGI("PlayerMimic","effect declined or transient id=%d",e.id);
        }
    }
}

void MirrorAppearance(const Runtime& runtime, const Heap& heap, const World& world) {
    const auto localProfile = heap.Read<uintptr_t>(world.dataManager + 0x10);
    const auto src = heap.Read<uintptr_t>(world.local + 0x7d8);
    const auto dst = heap.Read<uintptr_t>(active.entity + 0x7d8);
    if (!heap.Contains(localProfile,kProfileStride) || localProfile==active.profile ||
        !heap.Contains(src,0x80) || !heap.Contains(dst,0x80) || src==dst) return;
    const auto srcLinked=heap.Read<uintptr_t>(localProfile+0x360);
    const auto dstLinked=heap.Read<uintptr_t>(active.profile+0x360);
    if (dstLinked && (!heap.Contains(dstLinked,0x8a) || dstLinked==srcLinked || dstLinked==src)) return;
    const auto body=heap.Read<int32_t>(world.local+0xac);
    if (body!=0 && body!=8) return;
    auto values=heap.Read<std::array<int32_t,19>>(src+8);
    if (values[0]<0 || values[0]>3 || values[1]<0 || values[1]>1 || values[2]<0 || values[2]>1) return;
    if (active.haveEquipment && values==active.lastEquipment && body==active.lastBody) return;
    uintptr_t refresh=0;
    memcpy(&refresh,reinterpret_cast<const void*>(runtime.main.Addr(kPlayerVtable+0x140)),sizeof(refresh));
    if (!TextTarget(runtime,refresh)) return;
    alignas(16) EquipmentPacket packet{};
    if (!Call<int>(runtime,kExportEquipment,localProfile,packet.data())) return;
    memcpy(packet.data(),&kCharacterKey,sizeof(kCharacterKey));
    LOGI("PlayerMimic","mirror appearance begin body=%d",body);
    if (!Call<int>(runtime,kImportEquipment,active.profile,packet.data())) return;
    Write(active.profile+0xa4,body);
    // Selectors are scalar values in the native profile's equipment value block.
    const std::array<int32_t,3> selectors{values[0],values[1],values[2]};
    Write(active.profile+0x2e8,selectors);
    Call(runtime,kCopyActorEquipment,dst,active.profile);
    Write(active.entity+0xac,body);
    arch::GuestCall<void>(reinterpret_cast<const void*>(refresh),active.entity);
    active.lastEquipment=values;
    active.lastBody=body;
    active.haveEquipment=true;
    LOGI("PlayerMimic","mirror appearance end");
}

bool ReadPose(const Heap& heap, uintptr_t actor, Pose& pose) {
    const auto component=Component(heap,actor);
    if (!component) return false;
    const auto transform=heap.Read<uintptr_t>(component+0x20);
    if (!heap.Contains(transform,0x1f0) || !heap.Read<uintptr_t>(transform+0x38)) return false;
    pose.rotation=heap.Read<std::array<float,4>>(transform);
    pose.position=heap.Read<std::array<float,4>>(transform+0x10);
    for (float value:pose.rotation) if (!std::isfinite(value)) return false;
    for (float value:pose.position) if (!std::isfinite(value)) return false;
    return true;
}
void MirrorPose(const Runtime& runtime,const Heap& heap,const World& world,Clock::time_point now) {
    Pose current{now}, target{now};
    if (!ReadPose(heap,world.local,current) || !ReadPose(heap,active.entity,target)) {
        active.poses.clear(); active.desiredPose.reset(); active.nextPose={}; active.lastPoseFrame={}; return;
    }
    if(now>=active.nextPose) {
    if(active.nextPose==Clock::time_point{} || now-active.nextPose>kPoseInterval*3) active.nextPose=now;
    active.nextPose+=kPoseInterval;
    active.poses.push_back(current);
    while (active.poses.size()>32) active.poses.pop_front();
    if (active.poses.front().time+kFollowDelay>now) return;
    const auto desired=now-kFollowDelay;
    while (active.poses.size()>1 && active.poses[1].time<=desired) active.poses.pop_front();
    auto pose=active.poses.front();
    if (active.poses.size()>1) {
        const auto& b=active.poses[1];
        const float duration=std::chrono::duration<float>(b.time-pose.time).count();
        const float fraction=duration>0?std::clamp(std::chrono::duration<float>(desired-pose.time).count()/duration,0.f,1.f):0.f;
        for (int i=0;i<3;++i) pose.position[i]+=(b.position[i]-pose.position[i])*fraction;
        // Interpolate yaw over the shortest arc; preserve other raw orientation values.
        pose.rotation[1]+=std::remainder(b.rotation[1]-pose.rotation[1],6.28318530718f)*fraction;
    }
    // Offset horizontally in world space, without changing the original player.
    pose.position[0]+=1.25f;
    const float dx=pose.position[0]-current.position[0], dz=pose.position[2]-current.position[2];
    if (dx*dx+dz*dz<0.81f && std::abs(pose.position[1]-current.position[1])<1.5f) {
        pose.position[0]=current.position[0]+1.25f;
        pose.position[2]=current.position[2];
    }
    pose.position[3]=1.f;
    active.desiredPose=pose;
    }
    if(!active.desiredPose) return;
    const float dt=active.lastPoseFrame==Clock::time_point{} ? 1.f/60.f :
        std::clamp(std::chrono::duration<float>(now-active.lastPoseFrame).count(),0.f,0.1f);
    active.lastPoseFrame=now;
    const float alpha=std::clamp(dt*18.f,0.f,1.f);
    auto pose=*active.desiredPose;
    for(int i=0;i<3;++i) pose.position[i]=target.position[i]+(pose.position[i]-target.position[i])*alpha;
    pose.rotation[1]=target.rotation[1]+std::remainder(pose.rotation[1]-target.rotation[1],6.28318530718f)*alpha;
    alignas(16) auto position=pose.position;
    alignas(16) auto rotation=pose.rotation;
    Call(runtime,kSetPosition,active.entity,position.data());
    Call(runtime,kSetRotation,active.entity,rotation.data());
}
// The normal virtual update at component vtable+f8 calls 96818, then
// evaluates the pose and publishes the native result. Only use a fallback
// if the source is being updated and the target has missed native ticks.
void EnsureAnimationUpdate(const Runtime& rt,const Heap& heap,const World& world,Clock::time_point now){
    if(!updateHook.load()||now<active.nextManual)return;
    const auto sc=Component(heap,world.local),dc=Component(heap,active.entity);
    const auto ss=Slots(heap,sc),ds=Slots(heap,dc);
    if(!ss||!ds||ss==ds||sc==dc||!SlotPool(heap,ds))return;
    if(!heap.Contains(dc,0x1a0))return;
    const auto vt=heap.Read<uintptr_t>(dc);
    if(!InRange(rt.main.base(),rt.main.size(),vt,0x100))return;
    uintptr_t update=0,play=0;
    memcpy(&update,reinterpret_cast<const void*>(vt+0xf8),8);
    memcpy(&play,reinterpret_cast<const void*>(vt+0x40),8);
    if(update!=rt.main.Addr(kUpdateComponent)||play!=rt.main.Addr(kComponentPlay))return;
    const auto pool=heap.Read<uintptr_t>(dc+0x10),sourcePool=heap.Read<uintptr_t>(sc+0x10);
    const auto manager=heap.Read<uintptr_t>(ds+0x1310);
    if(!heap.Contains(pool,0xb4)||pool==sourcePool||!heap.Contains(manager,0x38)||
       manager==heap.Read<uintptr_t>(ss+0x1310)||
       !heap.Contains(heap.Read<uintptr_t>(pool+0x18),8)||
       !heap.Contains(heap.Read<uintptr_t>(pool+0x20),0x48))return;
    const auto stamp=TickStamp(),lt=lastLocalTick.load(),mt=lastMimicTick.load();
    const float step=nativeStep.load();
    if(lt<=0||stamp-lt>100||!std::isfinite(step)||step<=0||step>2.f||
       now-active.spawned<std::chrono::seconds(2))return;
    // Once native target updates are observed, never run a parallel updater.
    // Manual updates are only for a target with no native consumer observed.
    if(mimicTicks.load()!=0 || (mt>0 && stamp-mt<250))return;
    const auto record=ds;
    if(heap.Read<int32_t>(record)<0 && heap.Read<int32_t>(ds+14*0xa8)<0)return;
    active.nextManual=now+std::chrono::milliseconds(16);
    if(manualTicks.load()==0)LOGI("PlayerMimic","animation component fallback begin step=%f",step);
    // Prevent the callsite probe from classifying our explicit tick as native.
    updateMimicSlots.store(0,std::memory_order_release);
    Call(rt,kUpdateComponent,dc,step);
    updateMimicSlots.store(ds,std::memory_order_release);
    ++manualTicks;
    if(manualTicks.load()==1)LOGI("PlayerMimic","animation component fallback completed");
}
void Mirror(const Runtime& runtime,const Heap& heap,const World& world) {
    const auto now=Clock::now();
    if (active.spawned==Clock::time_point{} || now-active.spawned<std::chrono::milliseconds(500)) return;
    const bool follow=followMovement.load();
    if (active.following!=follow) {
        active.following=follow;
        active.poses.clear(); active.clips.clear(); active.desiredPose.reset(); active.nextPose={}; active.lastPoseFrame={};
        active.lastClip.fill(-1); active.lastEvents.fill({}); active.lastReplay={};
        active.lastCommands.fill(std::nullopt);
        ClearAnimation();
    }
    ReplayAnimations(runtime,heap,world,now);
    EnsureAnimationUpdate(runtime,heap,world,now);
    if(follow) MirrorPose(runtime,heap,world,now);
    if(now>=active.nextAnim) {active.nextAnim=now+std::chrono::milliseconds(50);MirrorClips(runtime,heap,world,now);}
    if (now<active.nextSample) return;
    active.nextSample=now+kSampleInterval;
    const auto hp=heap.Read<std::array<int32_t,2>>(world.local+0x388);
    if (hp[0]>0 && hp[1]>=hp[0]) {
        const auto before=heap.Read<std::array<int32_t,2>>(active.entity+0x388);
        if (heap.Read<std::array<int32_t,2>>(active.profile+0x14)!=hp)
            Write(active.profile+0x14,hp);
        if(before[1]!=hp[1]) Write(active.entity+0x38c,hp[1]);
        if(before[0]!=hp[0]) Call(runtime,kSetHp,active.entity,hp[0]);
        const auto after=heap.Read<std::array<int32_t,2>>(active.entity+0x388);
        if(active.lastHealth!=after || (before!=hp && now>=active.nextReport)) {
            LOGI("PlayerMimic","HP mirror source=%d/%d before=%d/%d actual=%d/%d",hp[0],hp[1],before[0],before[1],after[0],after[1]);
            active.lastHealth=after;
        }
    }
    if (now>=active.nextSlow) {
        active.nextSlow=now+std::chrono::milliseconds(250);
        MirrorAppearance(runtime,heap,world);
        MirrorEffects(runtime,heap,world);
    }
    if (now>=active.nextReport) {
        active.nextReport=now+std::chrono::seconds(2);
        LOGI("PlayerMimic","mirror active hp=%d/%d follow=%d animation hooks=%u replayed=%u skipped=%u effects=%zu",
            hp[0],hp[1],int(follow),animationHooks.load(),animationReplayed.load(),animationSkipped.load(),active.appliedEffects.size());
    }
    status=follow?"espelhamento offline · movimento 750 ms":"espelhamento offline · posição fixa";
}

void Tick(const Runtime& runtime) {
    if (!pending.load(std::memory_order_acquire) && !hasInstance.load(std::memory_order_acquire)) return;
    std::unique_lock lock(mutex, std::try_to_lock);
    if (!lock) return;
    if (!pending && !active.entity) return;
    if (wanted && !request && !active.entity) return;
    Heap heap;
    const World world = ReadWorld(runtime, heap);
    if (!world.manager) {
        if (wanted && !active.entity) status = "aguardando mundo e tabela de jogadores";
        if (active.entity) { ClearAnimation(); active.poses.clear(); active.clips.clear(); active.desiredPose.reset(); active.nextPose={}; active.lastPoseFrame={}; active.lastClip.fill(-1); active.worldValid=false; active.nextWorld={}; }
        return;
    }

    if (active.entity) {
        if (world.manager != active.manager || world.Slot(heap, active.slot) != active.entity ||
            heap.Read<int32_t>(active.entity + 0x500) != kCharacterKey ||
            heap.Read<uintptr_t>(active.entity + 0x508) != active.profile) {
            ClearAnimation();
            ReleaseProfile(runtime, heap, world, active);
            active = {};
            hasInstance = false;
            wanted = false;
            pending = false;
            status = "entidade liberada pelo jogo";
        } else if (!wanted && pending) {
            const bool removed = Remove(runtime, heap, world);
            pending = false;
            status = removed ? "removido · vaga liberada" : "remoção sem confirmação";
        } else if (active.local != world.local ||
                   heap.Read<int32_t>(world.local+0x388) <= 0) {
            ClearAnimation();
            active.poses.clear();
            wanted=false;
            pending=false;
            const bool removed=Remove(runtime,heap,world);
            status=removed?"removido · mudança de jogador ou HP zerado":"espelhamento suspenso · entidade indisponível";
        } else if (active.spawned != Clock::time_point{} && active.observations < 2 &&
                   Clock::now() - active.spawned >= std::chrono::milliseconds(active.observations ? 2000 : 500)) {
            const auto hp = heap.Read<std::array<int32_t, 2>>(active.entity + 0x388);
            const auto equip = heap.Read<uintptr_t>(active.entity + 0x7d8);
            const auto values = heap.Read<std::array<int32_t, 19>>(equip + 8);
            const auto component = heap.Read<uintptr_t>(active.entity + 0x48);
            LOGI("PlayerMimic", "11 live check %u: hp=%d/%d armor=%d,%d,%d,%d weapons=%d,%d component=%p model=%p",
                 ++active.observations, hp[0], hp[1], values[15], values[16], values[17], values[18],
                 values[7], values[8], reinterpret_cast<void*>(component),
                 reinterpret_cast<void*>(heap.Read<uintptr_t>(active.entity + 0x7e8)));
        }
        if (active.entity && wanted && !pending) {
            const auto now=Clock::now();
            if (now>=active.nextWorld) {
                active.nextWorld=now+std::chrono::milliseconds(100);
                const auto map=player_reader::ReadMimicMap(runtime,heap.base,heap.size);
                active.worldValid=map && *map==active.map;
                if (!active.worldValid) {
                    ClearAnimation();
                    active.poses.clear(); active.clips.clear(); active.desiredPose.reset(); active.nextPose={}; active.lastPoseFrame={}; active.lastClip.fill(-1);
                    status="espelhamento suspenso · transição de mapa";
                    if (map && *map!=active.map) {
                        wanted=false;
                        const bool removed=Remove(runtime,heap,world);
                        status=removed?"removido · mudança de mapa":"espelhamento suspenso · mudança de mapa";
                    }
                }
            }
            if (active.entity && wanted && active.worldValid) Mirror(runtime,heap,world);
        }
        return;
    }

    if (!wanted) { pending = false; return; }
    if (!request) return;
    const Request captured = *request;
    request.reset();
    if (Clock::now() - captured.sampled > std::chrono::seconds(1) ||
        player_reader::ReadMimicMap(runtime, heap.base, heap.size) != captured.source.mapId) {
        status = "aguardando amostra recente no mapa atual";
        return;
    }
    pending = false;
    wanted = false;
    Trace("00 local spawn request accepted");
    Spawn(runtime, heap, world, captured.source);
    LOGI("PlayerMimic", "spawn result: %s", status.load());
    wanted = active.entity != 0;
}

uint64_t PackHealth(const Heap& heap,uintptr_t actor) {
    if(!actor || !heap.Contains(actor,0x390)) return 0;
    auto hp=heap.Read<std::array<int32_t,2>>(actor+0x388);
    if(hp[0]<0 || hp[1]<=0 || hp[0]>hp[1] || hp[1]>10000000) return 0;
    return (uint64_t(uint32_t(hp[1]))<<32)|uint32_t(hp[0]);
}
// PSV2 appends behavior ID, two appearance bytes, five body scalars,
// 132-byte native face packet, and resolved lower clip + its native slot.
// The original 68 words retain their positions. No pointers or identity keys.
bool NetFloat(int32_t bits){float f;memcpy(&f,&bits,4);return std::isfinite(f)&&f>=-4.f&&f<=4.f;}
bool NetLooks(const NetState& v){
    if(v[69]<0||v[69]>0xffff||(v[69]&0xff)>1)return false;
    for(size_t i=70;i<83;++i)if(!NetFloat(v[i]))return false;
    return true;
}
// Native parameter lookup wrappers populate a stack descriptor; +8 is the
// row pointer (null for absent ID). Weapon/armor normalize upgrades natively.
bool KnownGear(const Runtime& rt,const Heap& heap,size_t slot,int32_t id){
    if(id==-1)return true;
    if(id<0||slot==12)return false;
    const uint64_t fn=slot<8?0x5fd588:slot<12?0x5fac00:slot<15?0x5f2d40:0x5f8c10;
    if(!TextTarget(rt,rt.main.Addr(fn)))return false;
    alignas(16) std::array<std::byte,64> row{};
    Call(rt,fn,row.data(),uint32_t(id));
    uintptr_t ptr=0;memcpy(&ptr,row.data()+8,8);
    return heap.Contains(ptr,1,1)||InRange(rt.main.base(),rt.main.size(),ptr,1);
}
bool NetValid(const NetState& v){
    if(v[0]<=0||v[1]<0||v[2]<=0||v[1]>v[2]||v[2]>1000000||
       (v[3]!=0&&v[3]!=8)||v[7]<-6400||v[7]>6400)return false;
    for(size_t i=4;i<7;++i)if(v[i]<-20000000||v[i]>20000000)return false;
    for(size_t i=8;i<37;++i)if(v[i]<-1||v[i]>0xffffff)return false;
    const bool noGear=v[57]==-1&&v[58]==-1&&v[59]==-1;
    if(!noGear&&(v[57]<0||v[57]>3||v[58]<0||v[58]>1||v[59]<0||v[59]>1))return false;
    for(size_t i=37;i<57;++i)if(v[i]<-2)return false;
    for(size_t i=60;i<68;++i)if(v[i]!=-1&&!MirrorableEffect(v[i]))return false;
    if(v[68]<-1||v[68]>0xffffff||v[108]<-1||v[108]>0xffffff||v[109]<-1||v[109]>28)return false;
    if((v[108]<0)!=(v[109]<0))return false;
    if(v[69]!=-1&&!NetLooks(v))return false;
    if(v[110]!=-1&&(v[110]<0||v[110]>0xffff||(v[110]&255)>19||((v[110]>>8)>7&&(v[110]>>8)!=255)))return false;
    if(v[111]<-1||v[111]>0xffffff||v[112]<-1||v[112]>28||(v[111]<0)!=(v[112]<0))return false;
    for(int base:{113,118}){
        if(v[base]==-1){for(int j=1;j<5;++j)if(v[base+j]!=-1)return false;continue;}
        if(v[base]<0||v[base+1]<1||v[base+1]>120000||v[base]>v[base+1]+250||v[base+2]<-1||v[base+2]>4000||v[base+3]<2||v[base+3]>9||v[base+4]<0)return false;
        if(v[base==113?108:111]<0)return false;
    }
    return true;
}
bool BuildNet(const Runtime& rt,const Heap& heap,const World& w,uint32_t map,NetState& v,NetHints& hints){
    if(!w.local||!map){netSampleStatus="aguardando mapa/jogador";return false;}
    // Reading a source pose does not require the target's physics-write flag.
    // Match the independent Runtime reader's validated spatial chain.
    Pose pose{};
    const auto component=Component(heap,w.local);
    const auto transform=heap.Read<uintptr_t>(component+0x20);
    if(!component||!heap.Contains(transform,0x20)){
        netSampleStatus="transform local indisponível";return false;
    }
    pose.rotation=heap.Read<std::array<float,4>>(transform);
    pose.position=heap.Read<std::array<float,4>>(transform+0x10);
    for(float value:pose.rotation)if(!std::isfinite(value)){netSampleStatus="rotação inválida";return false;}
    for(float value:pose.position)if(!std::isfinite(value)){netSampleStatus="posição inválida";return false;}
    if(Component(heap,w.local)!=component||heap.Read<uintptr_t>(component+0x20)!=transform){
        netSampleStatus="transição de transform";return false;
    }
    auto hp=heap.Read<std::array<int32_t,2>>(w.local+0x388);
    v.fill(-1);v[0]=int32_t(map);v[1]=hp[0];v[2]=hp[1];v[3]=heap.Read<int32_t>(w.local+0xac);
    for(int k=0;k<3;++k){if(std::abs(pose.position[k])>20000.f)return false;v[4+k]=int32_t(std::round(pose.position[k]*1000.f));}
    v[7]=int32_t(std::round(std::remainder(pose.rotation[1],6.28318530718f)*1000.f));
    auto sc=Component(heap,w.local),ss=Slots(heap,sc);
    if(ss){
        hints[0]=0;
        for(int i=0;i<29;++i){
            const int id=heap.Read<int32_t>(ss+size_t(i)*0xa8);
            if(id<0||id>0xffffff)continue;
            v[8+i]=id;
            if(SlotLoops(heap,ss,i))hints[0]|=1<<i;
        }
    }
    const int behavior=Locomotion(rt,heap,sc);
    if(behavior>=0&&behavior<=0xffffff)v[68]=behavior;
    if(sc&&ss){
        auto read=[&](uint64_t p,void* out,size_t n){if(!heap.Contains(p,n,1))return false;memcpy(out,reinterpret_cast<const void*>(p),n);return true;};
        auto ids=player_reader::ReadAnimationIds(sc,heap.base,heap.size,read);
        auto controller=Controller(heap,w.local);
        static uintptr_t previousActor=0;
        static std::array<Timeline,2> previous{};
        static std::array<Clock::time_point,2> previousAt{};
        static std::array<float,2> rates{-1.f,-1.f};
        static std::array<network_animation::InstanceId,2> instances{};
        const auto sampleAt=Clock::now();
        if(previousActor!=w.local){
            previousActor=w.local;previous={};previousAt={};rates.fill(-1.f);
            for(auto& instance:instances)instance.ResetTracks();
        }
        for(int layer=0;layer<2;++layer){
            const int idWord=layer==0?108:111,base=layer==0?113:118;
            if(!controller)continue;
            auto h=heap.Read<std::array<uint32_t,2>>(controller+0x78-layer*8);
            if(h[1]>28||heap.Read<uint32_t>(ss+h[1]*0xa8)!=h[0])continue;
            const auto t=ReadTimeline(heap,sc,int(h[1]));
            const int resolved=t.id>=0?t.id:ids[1-layer];
            if(resolved<0||resolved>0xffffff)continue;
            v[idWord]=resolved;v[idWord+1]=int32_t(h[1]);
            // A queued request may still point at the previous track until
            // the native consumer advances. Do not publish that combination.
            if(t.id!=resolved||(!t.loop&&t.id!=int32_t(h[0])&&heap.Read<uint8_t>(ss+h[1]*0xa8+0xa1)))continue;
            const auto& old=previous[layer];
            const float dt=std::chrono::duration<float>(sampleAt-previousAt[layer]).count();
            float rate=-1;
            const int logical=instances[layer].Observe(t.id,t.slot,t.token,t.state,t.time,t.loop);
            if(old.id==t.id&&old.token==logical&&dt>=.015f&&dt<=.25f){
                float delta=t.time-old.time;
                if(t.loop&&delta<-.05f)delta+=t.duration;
                if(delta>=-.005f&&delta/dt<=4.f){
                    const float measured=std::max(0.f,delta/dt);
                    rate=rates[layer]<0?measured:(rates[layer]*.6f+measured*.4f);
                }
            }
            previous[layer]=t;previous[layer].token=logical;previousAt[layer]=sampleAt;rates[layer]=rate;
            v[base]=int32_t(std::round(t.time*1000.f));v[base+1]=std::max(1,int(std::round(t.duration*1000.f)));
            v[base+2]=rate<0?-1:int32_t(std::round(rate*1000.f));v[base+3]=t.state*2+int(t.loop);v[base+4]=logical;
        }
    }
    const auto profile=heap.Read<uintptr_t>(w.dataManager+0x10),equip=heap.Read<uintptr_t>(w.local+0x7d8);
    // Equipment is optional. Missing appearance must never suppress position,
    // HP, map or animation snapshots. -2 is unknown, not an empty gear slot.
    std::fill(v.begin()+37,v.begin()+57,-2);
    alignas(16) EquipmentPacket packet{};
    if(heap.Contains(profile,kProfileStride)&&heap.Contains(equip,0x80)&&
       Call<int>(rt,kExportEquipment,profile,packet.data())){
        const auto hair=heap.Read<uint8_t>(profile+0x145),color=heap.Read<uint8_t>(profile+0x146);
        if(hair<=19)v[110]=int32_t(hair)|(int32_t(color<=7?color:255)<<8);
        v[69]=int32_t(std::to_integer<uint8_t>(packet[4]))|(int32_t(std::to_integer<uint8_t>(packet[5]))<<8);
        memcpy(v.data()+70,packet.data()+0x60,20);
        const auto face=heap.Read<FaceData>(profile+0x4a0);
        memcpy(v.data()+75,face.data(),face.size());
        if(!NetLooks(v)){v[69]=-1;std::fill(v.begin()+70,v.begin()+108,-1);}
        const auto selectors=heap.Read<std::array<int32_t,3>>(equip+8);
        if(selectors[0]>=0&&selectors[0]<=3&&selectors[1]>=0&&selectors[1]<=1&&selectors[2]>=0&&selectors[2]<=1){
            memcpy(v.data()+37,packet.data()+8,20*sizeof(int32_t));
            for(size_t i=37;i<57;++i)if(v[i]<-1)v[i]=-2;
            std::copy(selectors.begin(),selectors.end(),v.begin()+57);
        }
    }
    auto effects=Effects(heap,heap.Read<uintptr_t>(w.local+0x248));
    if(effects){size_t n=60;for(const auto& x:*effects){if(n>=68)break;v[n++]=x.id;}}
    if(!NetValid(v)){
        netSampleStatus="estado principal inválido (HP/corpo/posição)";
        return false;
    }
    netSampleStatus=v[57]<0?"válido · equipamento pendente":"válido";
    ++netSamples;
    return true;
}
bool Owned(const Heap& heap,const World& w,const Instance& a){
    return a.entity&&a.manager==w.manager&&a.slot>0&&a.slot<kSlotCount&&a.entity!=w.local&&
        w.Slot(heap,a.slot)==a.entity&&heap.Contains(a.entity,0xa00)&&
        heap.Read<int32_t>(a.entity+0x500)==a.key&&heap.Read<uintptr_t>(a.entity+0x508)==a.profile;
}
void RetireRemote(const Runtime& rt,const Heap& heap,const World& w,size_t index,NetActor& n){
    auto& a=n.actor;
    remoteLease[index]=0;
    if(a.entity){
        if(!w.manager)return;
        if(Owned(heap,w,a)){if(!RemoveActor(rt,heap,w,a,false))return;}
        else if(a.manager==w.manager&&w.Slot(heap,a.slot)==a.entity)return;
        else if(a.manager==w.manager)ReleaseProfile(rt,heap,w,a);
    }
    remoteSlots[index]=0;remoteComponents[index]=0;remoteTicks[index]=0;remoteLastTick[index]=0;
    const auto generation=n.generation;
    const auto triggers=n.triggers;
    n=NetActor{};
    n.generation=generation;
    n.triggers=triggers;
}
Pose NetPose(const NetState& v,Clock::time_point now){
    Pose p{now};p.position={v[4]/1000.f,v[5]/1000.f,v[6]/1000.f,1.f};
    p.rotation={0.f,v[7]/1000.f,0.f,0.f};return p;
}
std::optional<join_landing::Point> JoinHint(const NetInput& host,const Pose& pose){
    join_landing::Point point{0.f,0.f,0.f,1.f};
    for(int i=0;i<3;++i){
        const int value=host.hints[i+1];
        if(value< -20000000||value>20000000)return {};
        point[i]=value/1000.f;
    }
    if(!join_landing::NearHost(pose.position,point))return {};
    return point;
}
std::optional<join_landing::Point> FindJoinLanding(const Runtime& rt,const Heap& heap,const Pose& host,
                                                   std::optional<join_landing::Point> hint={},bool* resident=nullptr){
    // World collision ray used by native environment checks; it returns
    // the first hit position and normal in the same coordinates as the actor.
    constexpr uint64_t physicsRoot=0x22d5500,castRay=0x3f6bb8;
    const auto physics=Root(rt,physicsRoot);
    if(!heap.Contains(physics,0x28)||!TextTarget(rt,rt.main.Addr(castRay)))return {};
    const auto query=heap.Read<uintptr_t>(physics+0x20);
    if(!heap.Contains(query,0x10))return {};
    const auto world=heap.Read<uintptr_t>(query+8);
    if(!heap.Contains(world,0xc8))return {};
    const auto broadphase=heap.Read<uintptr_t>(world+0x88);
    if(!heap.Contains(broadphase,8))return {};
    const auto vtable=heap.Read<uintptr_t>(broadphase);
    if(!InRange(rt.main.base(),rt.main.size(),vtable,8))return {};
    const auto filter=heap.Read<uintptr_t>(world+0xc0);
    if(filter&&!heap.Contains(filter,0x38))return {};
    const auto cast=[&](const join_landing::Point& from,const join_landing::Point& to)
        -> std::optional<join_landing::Hit> {
        alignas(16) auto start=from;
        alignas(16) join_landing::Point delta{to[0]-from[0],to[1]-from[1],to[2]-from[2],0.f};
        alignas(16) join_landing::Hit hit{};
        if(!(Call<uint64_t>(rt,castRay,query,uint32_t(0x28),start.data(),delta.data(),
                           hit.position.data(),hit.normal.data(),static_cast<float*>(nullptr))&1))return {};
        // A malformed hit rules out the candidate, even on a clearance ray.
        if(!std::isfinite(hit.position[1])||!std::isfinite(hit.normal[1]))
            return join_landing::Hit{from,{}};
        return hit;
    };
    if(resident){
        const auto ground=cast(join_landing::Raised(host.position,.8f),join_landing::Raised(host.position,-.9f));
        *resident=ground&&ground->normal[1]>=.70f;
    }
    if(hint)if(auto checked=join_landing::Check(host.position,*hint,cast))return checked;
    return join_landing::Find(host.position,host.rotation[1],cast);
}
void PublishHostLanding(const Runtime& rt,const Heap& heap,const World& w,const NetState& state,NetHints& hints,Clock::time_point now){
    static uintptr_t actor=0;
    static int32_t map=0;
    static Clock::time_point next{};
    static std::optional<join_landing::Point> cached;
    static join_landing::Point origin{};
    if(!netHosting.load()||state[1]<=0||resetStage.load()!=0||resetPending.load()){
        actor=0;cached.reset();return;
    }
    const auto host=NetPose(state,now);
    if(actor!=w.local||map!=state[0]||now>=next){
        actor=w.local;map=state[0];next=now+std::chrono::milliseconds(350);
        cached=FindJoinLanding(rt,heap,host);
        origin=host.position;
    }
    if(!cached||join_landing::HorizontalDistanceSquared(host.position,origin)>.45f*.45f||
       std::abs(host.position[1]-origin[1])>.20f||!join_landing::NearHost(host.position,*cached))return;
    for(int i=0;i<3;++i)hints[i+1]=int32_t(std::round((*cached)[i]*1000.f));
}
void NetAppearance(const Runtime& rt,const Heap& heap,const World& w,NetActor& n,const NetState& v){
    if(v[57]<0||v[58]<0||v[59]<0)return;
    auto& a=n.actor;auto lp=heap.Read<uintptr_t>(w.dataManager+0x10);
    auto le=heap.Read<uintptr_t>(w.local+0x7d8),eq=heap.Read<uintptr_t>(a.entity+0x7d8);
    if(!heap.Contains(lp,kProfileStride)||lp==a.profile||!heap.Contains(le,0x80)||!heap.Contains(eq,0x80)||le==eq)return;
    auto linked=heap.Read<uintptr_t>(a.profile+0x360);
    if(linked&&(!heap.Contains(linked,0x8a)||linked==heap.Read<uintptr_t>(lp+0x360)||linked==le))return;
    for(const auto& other:remote){
        if(other.actor.entity==a.entity||!Owned(heap,w,other.actor))continue;
        if(eq==heap.Read<uintptr_t>(other.actor.entity+0x7d8)||
           (linked&&linked==heap.Read<uintptr_t>(other.actor.profile+0x360)))return;
    }
    if(Owned(heap,w,active)&&(eq==heap.Read<uintptr_t>(active.entity+0x7d8)||
       (linked&&linked==heap.Read<uintptr_t>(active.profile+0x360))))return;
    std::array<int32_t,20> requested{};std::copy_n(v.begin()+37,20,requested.begin());
    std::array<int32_t,39> looks{};std::copy_n(v.begin()+69,39,looks.begin());
    std::array<int32_t,3> selectors{v[57],v[58],v[59]};
    if(n.appearance&&requested==n.gear&&selectors==n.selectors&&looks==n.appearanceWords&&n.hair==v[110]&&a.lastBody==v[3])return;
    alignas(16) EquipmentPacket target{};
    if(!Call<int>(rt,kExportEquipment,a.profile,target.data()))return;
    std::array<int32_t,20> desired{};memcpy(desired.data(),target.data()+8,sizeof(desired));
    // Resolve against the receiving game's own parameter tables, not its
    // local character's inventory. Unknown samples retain the previous value.
    for(size_t i=0;i<20;++i){
        const int id=requested[i];if(id==-2||i==12)continue;
        if(id==desired[i]||KnownGear(rt,heap,i,id))desired[i]=id;
        else {LOGW("PlayerMimic","P2P gear rejected slot=%zu id=%d",i,id);desired[i]=i<4?900000:-1;}
    }
    if(NetLooks(v)){
        target[4]=std::byte(v[69]&0xff);target[5]=std::byte((v[69]>>8)&0xff);
        memcpy(target.data()+0x60,v.data()+70,20);
    }
    if(v[110]>=0){
        desired[12]=Call<int32_t>(rt,0x4b58b4,uint32_t(v[110]&255),uint32_t(std::to_integer<uint8_t>(target[4])));
    }
    uintptr_t refresh=0;memcpy(&refresh,reinterpret_cast<const void*>(rt.main.Addr(kPlayerVtable+0x140)),8);
    if(!TextTarget(rt,refresh))return;
    memcpy(target.data(),&a.key,4);memcpy(target.data()+8,desired.data(),sizeof(desired));
    const auto oldBody=heap.Read<int32_t>(a.profile+0xa4);
    Write(a.profile+0xa4,v[3]);
    if(!Call<int>(rt,kImportEquipment,a.profile,target.data())){Write(a.profile+0xa4,oldBody);return;}
    if(NetLooks(v)){
        alignas(16) FaceData face{};memcpy(face.data(),v.data()+75,face.size());
        Call(rt,kCopyFace,a.profile,face.data());
    }
    if(v[110]>=0){Write(a.profile+0x145,uint8_t(v[110]&255));if((v[110]>>8)!=255)Write(a.profile+0x146,uint8_t(v[110]>>8));}
    Write(a.profile+0x2e8,selectors);
    Call(rt,kCopyActorEquipment,eq,a.profile);Write(a.entity+0xac,v[3]);
    arch::GuestCall<void>(reinterpret_cast<const void*>(refresh),a.entity);
    n.gear=requested;n.selectors=selectors;n.appearanceWords=looks;n.hair=v[110];n.appearance=true;a.lastBody=v[3];
    // Do not replay every clip just because equipment or appearance changed.
    // NetAnimation detects an actual replacement of the slot controller.
    LOGI("PlayerMimic","P2P appearance applied key=%d face=%d",a.key,int(NetLooks(v)));
}
void NetEffects(const Runtime& rt,const Heap& heap,NetActor& n,const NetState& v){
    auto& a=n.actor;auto mgr=heap.Read<uintptr_t>(a.entity+0x248);
    if(!Effects(heap,mgr))return;
    auto desired=[&](int id){return std::find(v.begin()+60,v.begin()+68,id)!=v.begin()+68;};
    for(auto it=a.appliedEffects.begin();it!=a.appliedEffects.end();){
        auto list=Effects(heap,mgr);if(!list)return;
        auto node=std::find_if(list->begin(),list->end(),[&](const auto& x){return x.id==it->id&&x.node==it->node;});
        if(node==list->end()){it=a.appliedEffects.erase(it);continue;}
        if(desired(it->id)){++it;continue;}
        Call(rt,kEffectRemove,mgr,node->node,1);it=a.appliedEffects.erase(it);
    }
    auto& rejects=a.rejectedEffects;
    rejects.erase(std::remove_if(rejects.begin(),rejects.end(),[&](int id){return !desired(id);}),rejects.end());
    for(size_t k=60;k<68;++k){
        int id=v[k];if(id<0||!MirrorableEffect(id)||std::find(rejects.begin(),rejects.end(),id)!=rejects.end())continue;
        auto list=Effects(heap,mgr);if(!list)return;
        if(std::any_of(list->begin(),list->end(),[&](const auto& x){return x.id==id;}))continue;
        Call(rt,kEffectApply,a.entity,id,0);
        auto after=Effects(heap,mgr);if(!after)return;
        auto added=std::find_if(after->begin(),after->end(),[&](const auto& x){return x.id==id;});
        if(added!=after->end())a.appliedEffects.push_back({id,added->node});else rejects.push_back(id);
    }
}
// Timeline correction uses only the native clock field confirmed by 9c6fc/9c708.
// The 5c clock scalar is blend weight, NOT speed. Estimate source speed from
// consecutive actual samples and converge phase without touching blend weights.
std::atomic<unsigned> netPhaseCorrections{0},netAnimRestarts{0},netAnimSuppressed{0},netAnimSlotChanges{0};
[[maybe_unused]] void ReconcileTimeline(const Heap& heap,const World& w,NetActor& n,uintptr_t dc,const NetState& v,int layer,Clock::time_point now,Clock::time_point sampled){
    const int base=layer==0?113:118,idWord=layer==0?108:111;
    if(v[base]<0||v[idWord]<0)return;
    const auto t=ReadTimeline(heap,dc,v[idWord+1]);
    if(t.id!=v[idWord]||!t.clock||t.state>=3||v[base+3]/2>=3)return;
    const float sourceDuration=v[base+1]/1000.f;
    if(std::abs(sourceDuration-t.duration)>.025f||t.loop!=bool(v[base+3]&1))return;
    const float rate=v[base+2]>=0?v[base+2]/1000.f:1.f;
    const float elapsed=std::chrono::duration<float>(now-sampled).count();
    if(elapsed>.25f)return; // do not hold a live clip against a stale network frame
    const float age=std::clamp(elapsed,0.f,.15f);
    float target=v[base]/1000.f+age*rate;
    if(t.loop)target=std::fmod(target,t.duration);else target=std::clamp(target,0.f,t.duration);
    float error=target-t.time;
    if(t.loop)error=std::remainder(error,t.duration);
    const bool newClip=n.clockToken[layer]!=v[base+4];
    if(std::abs(error)<.045f){n.clockToken[layer]=v[base+4];return;}
    // Never write a clock owned by the local actor or another mimic.
    const auto aliases=[&](uintptr_t entity){
        const auto comp=Component(heap,entity),slots=Slots(heap,comp);
        const auto dstPool=heap.Read<uintptr_t>(dc+0x10);
        if(!slots)return false;
        if(comp==dc||heap.Read<uintptr_t>(comp+0x10)==dstPool)return true;
        for(int k=0;k<29;++k){auto p=ReadTimeline(heap,comp,k);if(p.clock&&p.clock==t.clock)return true;}
        return false;
    };
    if(aliases(w.local)||(active.entity&&active.entity!=n.actor.entity&&aliases(active.entity)))return;
    for(const auto& other:remote)if(other.actor.entity&&other.actor.entity!=n.actor.entity&&aliases(other.actor.entity))return;
    const float next=network_animation::PhaseStep(t.time,t.duration,error,t.loop,newClip);
    n.clockToken[layer]=v[base+4];
    if(std::abs(next-t.time)>.0005f){Write(t.clock+0x14,next);++netPhaseCorrections;}
}
void NetAnimation(const Runtime& rt,const Heap& heap,const World& w,size_t index,NetActor& n,const NetInput& input,Clock::time_point now){
    const auto& v=input.state;
    const auto sampled=input.at;
    auto& a=n.actor;auto sc=Component(heap,w.local),dc=Component(heap,a.entity);
    auto ss=Slots(heap,sc),ds=Slots(heap,dc),dp=SlotPool(heap,ds);
    if(!ss||!ds||ss==ds||!dp||sc==dc)return;
    if(ds==updateMimicSlots.load())return;
    for(size_t other=0;other<kNetPeers;++other)if(other!=index&&ds==remoteSlots[other].load())return;
    if(remoteSlots[index].load()!=ds){
        remoteLease[index]=0;remoteTicks[index]=0;remoteLastTick[index]=0;
        for(auto& wanted:remoteWanted[index])wanted=-1;
        for(auto& loop:remoteWantedLoop[index])loop=false;
        remoteComponents[index]=dc;
        remoteSlots[index]=ds;
        n.clips.fill(-1);n.failedClip.fill(-1);n.clipRetry={};
        n.layerId.fill(-1);n.layerSlot.fill(-1);n.layerMissing={};n.layerLoop={};
        n.clockToken.fill(-1);n.tokenRetry={};
        n.failedTrigger.fill(-1);n.triggerRetry={};n.playingTriggers={};
        n.stableSlots={};n.layerCandidate={};n.lastAnimSample={};n.nextAnim={};n.lastManualSourceTick=0;
    }
    // Only the frame thread writes to the independently owned native slots.
    const auto submitClip=[&](int id,int slot,int layer,bool pair,bool loop,Clock::time_point deadline=Clock::time_point{}){
        if(id>=0&&!Call<int>(rt,kAnimationKeyValid,dp,id))return false;
        uintptr_t wrapper=0;
        const auto vt=heap.Read<uintptr_t>(dc);
        if(InRange(rt.main.base(),rt.main.size(),vt,0x48))
            memcpy(&wrapper,reinterpret_cast<const void*>(vt+0x40),8);
        struct Guard{bool old=networkPlay;Guard(){networkPlay=true;}~Guard(){networkPlay=old;}} guard;
        auto command=[&](int s){
            return id>=0&&wrapper==rt.main.Addr(kComponentPlay)?
                Call<uint64_t>(rt,kComponentPlay,dc,id,s,int(loop),0,0.1f):
                Call<uint64_t>(rt,kNativePlay,ds,id,s,int(loop),0,0.1f,0.f);
        };
        const auto recordSlot=[&](int s){
            n.clips[s]=id;n.clipLoop[s]=loop;remoteWantedLoop[index][s]=loop&&id>=0;remoteWanted[index][s]=id;
            n.playingTriggers[s]=deadline==Clock::time_point{}?NetActor::PlayingTrigger{}:NetActor::PlayingTrigger{id,id,deadline};
        };
        auto handle=command(slot);
        if(uint32_t(handle>>32)>28||int32_t(handle)!=id)return false;
        recordSlot(slot);
        if(layer>=0){
            const auto ctl=Controller(heap,a.entity);
            if(ctl&&heap.Read<uintptr_t>(ctl+8)==dc)Write(ctl+(layer==0?0x78:0x70),handle);
        }
        if(pair&&slot==0){
            auto paired=command(14);
            if(uint32_t(paired>>32)<=28&&int32_t(paired)==id)recordSlot(14);
        }
        return true;
    };
    if(now>=n.nextAnim&&sampled!=n.lastAnimSample&&now-sampled<=std::chrono::milliseconds(300)){
        n.nextAnim=now+std::chrono::milliseconds(35);n.lastAnimSample=sampled;
        const auto requestLoops=[&](int id,int slot){
            // The behavior/locomotion fallback is persistent, even when
            // the clip clock or asset metadata is temporarily unavailable.
            if(id>=0&&id==v[68])return true;
            if(input.hints[0]>=0&&v[8+slot]==id)
                return (uint32_t(input.hints[0])&(1u<<slot))!=0;
            if(n.layerLoop[0]&&n.layerId[0]==id&&n.layerSlot[0]==slot)return true;
            return AssetLoops(rt,heap,heap.Read<uintptr_t>(dc+0x10),id);
        };
        // Learn both resolved and requested IDs before any fallback executes.
        // A pending/requested ID can differ from the resolved clip ID.
        auto& triggerIds=remoteTriggerIds[index];
        const auto isTrigger=[&](int base){
            if(v[base]<0||(v[base+3]&1))return false;
            const int iw=base==113?108:111,slot=v[iw+1];
            // Only override inconsistent clock metadata when the lower
            // layer is explicitly the currently requested locomotion.
            if(base==113&&slot>=0&&slot<=28&&v[68]>=0&&
                (v[iw]==v[68]||v[8+slot]==v[68])&&input.hints[0]>=0&&
                (uint32_t(input.hints[0])&(1u<<slot)))return false;
            return true;
        };
        for(int l=0;l<2;++l){
            const int iw=l==0?108:111,base=l==0?113:118,other=l==0?111:108,otherBase=l==0?118:113;
            if(!isTrigger(base))continue;
            triggerIds.Remember(v[iw]);
            const int requested=v[8+v[iw+1]];
            const int persistent=v[otherBase]>=0&&!isTrigger(otherBase)?v[other]:-1;
            if(requested!=v[68]&&requested!=persistent)triggerIds.Remember(requested);
        }
        remoteLease[index]=TickStamp()+400;
        std::array<bool,29> reserved{};reserved[0]=true;
        const bool sourceBodyPair=v[8]>=0&&v[8]==v[22]&&
            (input.hints[0]<0||((input.hints[0]^(input.hints[0]>>14))&1)==0);
        const bool sharedTrigger=sourceBodyPair&&isTrigger(113)&&isTrigger(118)&&v[109]==0&&v[112]==14&&v[108]==v[111];
        const bool splitUpperTrigger=!sharedTrigger&&isTrigger(118)&&v[112]==14&&v[121]/2<3;
        const bool independentUpper=v[112]==14&&v[111]>=0&&!sharedTrigger&&
            (!sourceBodyPair||v[111]!=v[108]||isTrigger(118)!=isTrigger(113));
        unsigned budget=6;
        const auto releaseLoop=[&](int slot){
            const int id=n.clips[slot];
            if(!budget||id<0||!n.clipLoop[slot]||remoteWanted[index][slot].load()!=id||
               heap.Read<int32_t>(ds+size_t(slot)*0xa8)!=id)return;
            --budget;
            submitClip(-1,slot,-1,false,false);
        };
        for(int l=0;l<2;++l){
            const int iw=l==0?108:111,base=l==0?113:118;
            int id=v[iw],slot=v[iw+1];
            const bool timed=id>=0&&slot>=0&&v[base]>=0;
            const bool sourceTrigger=isTrigger(base);
            // Reaching the end of a repeating clip does not clear its bool.
            const bool ending=timed&&sourceTrigger&&v[base+3]/2>=3;
            bool loop=timed&&!sourceTrigger;
            auto& ledger=n.triggers[l];
            if(sourceTrigger){
                const int token=v[base+4];
                const bool expired=ending||v[base]>=v[base+1]-35;
                const bool duplicate=ledger.Seen(token)||(l==1&&sharedTrigger);
                if(expired||duplicate){
                    if(!ledger.Seen(token)){
                        ledger.Consume(token);
                        if(expired)++netTriggersExpired;
                    }
                    if(duplicate)++netTriggersIgnored;
                }else{
                    const bool upperOnFreePairSlot=slot==14&&splitUpperTrigger;
                    const bool slotAvailable=l==0||(slot!=n.layerSlot[0]&&(!reserved[slot]||upperOnFreePairSlot));
                    if(slotAvailable&&budget&&(n.failedTrigger[l]!=token||now>=n.triggerRetry[l])){
                        const auto deadline=now+std::chrono::milliseconds(v[base+1]+250);
                        const auto record=ds+size_t(slot)*0xa8;
                        const int requested=heap.Read<int32_t>(record);
                        const auto current=ReadTimeline(heap,dc,slot);
                        // A raw fallback may already have started this action before
                        // its first timed sample. Adopt only that untracked playback.
                        const bool matches=requested==id||(requested==v[8+slot]&&triggerIds.Contains(requested));
                        const bool adopt=n.playingTriggers[slot].id<0&&requested>=0&&n.clips[slot]==requested&&matches&&
                            ((current.id==id&&current.state<3&&!current.loop)||
                             (heap.Read<uint8_t>(record+0xa1)&&!SlotLoops(heap,ds,slot)));
                        if(!adopt)--budget;
                        if(adopt||submitClip(id,slot,l,l==0&&slot==0&&sourceBodyPair&&!independentUpper&&!splitUpperTrigger,false,deadline)){
                            if(adopt){
                                n.playingTriggers[slot]={id,requested,deadline};
                                remoteWantedLoop[index][slot]=false;
                                n.clipLoop[slot]=false;
                                remoteWanted[index][slot]=requested;
                                const auto ctl=Controller(heap,a.entity);
                                if(ctl&&heap.Read<uintptr_t>(ctl+8)==dc)
                                    Write(ctl+(l==0?0x78:0x70),uint64_t(uint32_t(requested))|(uint64_t(uint32_t(slot))<<32));
                            }
                            else ++netAnimRestarts;
                            ledger.Consume(token);++netTriggersPlayed;
                            if(n.layerSlot[l]>=0&&n.layerSlot[l]!=slot)remoteWanted[index][n.layerSlot[l]]=-1;
                            n.layerId[l]=id;n.layerSlot[l]=slot;n.layerLoop[l]=false;
                            n.layerCandidate[l]={};n.layerMissing[l]={};
                        }else{
                            n.failedTrigger[l]=token;
                            n.triggerRetry[l]=now+std::chrono::milliseconds(150);
                        }
                    }
                }
                reserved[slot]=true;
                if(l==0&&slot==0&&sourceBodyPair&&!independentUpper&&!splitUpperTrigger)reserved[14]=true;
                if(n.layerSlot[l]>=0)reserved[n.layerSlot[l]]=true;
                if(l!=0||!ending)continue;
            }
            // Locomotion/behavior is a persistent state, not a trigger. It
            // remains authoritative when the optional clip clock is missing.
            bool fallback=!timed;
            const bool resolvedOneShot=!timed&&slot>=0&&id>=0&&v[8+slot]==id&&!requestLoops(id,slot);
            if(l==0&&(!timed||ending)&&!resolvedOneShot){
                if(v[68]>=0&&(!timed||v[68]!=id)&&(!triggerIds.Contains(v[68])||requestLoops(v[68],0))&&Call<int>(rt,kAnimationKeyValid,dp,v[68])){id=v[68];slot=0;fallback=true;}
                else if(ending)continue;
                else if(id<0&&v[8]>=0&&(!triggerIds.Contains(v[8])||requestLoops(v[8],0))){id=v[8];slot=0;}
            }
            if(id<0||slot<0||slot>28){
                const int previous=n.layerSlot[l];
                if(previous>=0){
                    if(l==1&&n.layerCandidate[l].Observe(-1)&&v[8+previous]!=n.layerId[l]&&previous!=n.layerSlot[0]){
                        releaseLoop(previous);
                        n.layerId[l]=n.layerSlot[l]=-1;n.layerLoop[l]=false;
                    }else reserved[previous]=true;
                }
                continue;
            }
            if(l==1&&(reserved[slot]||slot==n.layerSlot[0]))continue;
            reserved[slot]=true;
            if(n.layerSlot[l]>=0)reserved[n.layerSlot[l]]=true;
            if(fallback)loop=requestLoops(id,slot);
            if(fallback&&!loop&&triggerIds.Contains(id)){++netTriggersIgnored;continue;}
            const bool pair=l==0&&slot==0&&!independentUpper&&!splitUpperTrigger&&(loop||sourceBodyPair);
            if(pair)reserved[14]=true;
            const auto actual=ReadTimeline(heap,dc,slot);
            const auto record=ds+size_t(slot)*0xa8;
            const bool requestMatches=heap.Read<int32_t>(record)==id&&SlotLoops(heap,ds,slot)==loop;
            const bool pending=requestMatches&&heap.Read<uint8_t>(record+0xa1)!=0;
            // A requested key may resolve to a different native asset ID.
            // Do not continually restart a healthy loop just for that alias.
            const bool live=actual.id>=0&&actual.state<3&&actual.loop==loop&&
                (actual.id==id||(loop&&requestMatches));
            const bool same=n.layerId[l]==id&&n.layerSlot[l]==slot&&n.layerLoop[l]==loop;
            const bool stable=n.layerCandidate[l].Observe(id);
            if(same){
                // Validate the actual track, not merely a cached track key.
                const auto trackKey=heap.Read<uint32_t>(record+4);
                const auto manager=heap.Read<uintptr_t>(ds+0x1310);
                const auto track=(trackKey&0xffff)<=5&&heap.Contains(manager,0x38)?
                    heap.Read<uintptr_t>(manager+8+(trackKey&0xffff)*8):0;
                const bool unresolvedTrack=requestMatches&&actual.id<0&&
                    (loop?(heap.Contains(track,0x180)&&heap.Read<uint32_t>(track)==trackKey):
                          (trackKey&0xffff)<=5);
                if(live||pending||unresolvedTrack){n.layerMissing[l]={};++netAnimSuppressed;}
                else if(loop){
                    if(n.layerMissing[l]==Clock::time_point{})n.layerMissing[l]=now;
                    // Recover only persistent states. A one-shot that has
                    // ended or is momentarily unreadable must never replay.
                    if(budget&&now>=n.tokenRetry[l]&&now-n.layerMissing[l]>=std::chrono::milliseconds(120)){
                        n.tokenRetry[l]=now+std::chrono::milliseconds(350);
                        if(submitClip(id,slot,l,pair,true)){--budget;++netLoopRecoveries;n.layerMissing[l]={};}
                    }
                }
                continue;
            }
            if(!stable&&n.layerId[l]>=0)continue;
            if(!budget||now<n.tokenRetry[l])continue;
            n.tokenRetry[l]=now+std::chrono::milliseconds(150);
            // A matching cached ID alone is not evidence of playback.
            const bool adopt=live||pending;
            if(adopt||submitClip(id,slot,l,pair,loop)){
                if(!adopt){--budget;++netAnimRestarts;}
                else {n.clips[slot]=id;n.clipLoop[slot]=loop;remoteWantedLoop[index][slot]=loop;remoteWanted[index][slot]=id;
                    const auto ctl=Controller(heap,a.entity);
                    if(ctl&&heap.Read<uintptr_t>(ctl+8)==dc)
                        Write(ctl+(l==0?0x78:0x70),uint64_t(uint32_t(id))|(uint64_t(uint32_t(slot))<<32));
                    if(pair&&heap.Read<int32_t>(ds+14*0xa8)==id){n.clips[14]=id;n.clipLoop[14]=loop;remoteWantedLoop[index][14]=loop;remoteWanted[index][14]=id;}}
                if(n.layerSlot[l]>=0&&n.layerSlot[l]!=slot)remoteWanted[index][n.layerSlot[l]]=-1;
                n.layerId[l]=id;n.layerSlot[l]=slot;
                n.layerLoop[l]=loop;n.layerMissing[l]={};
            }
        }
        // Slot 0/14 and resolved body layers have exactly one writer.
        // Auxiliary requests are edge-triggered; never reissue a stable ID.
        for(int slot=0;slot<29;++slot){
            if(reserved[slot]){n.stableSlots[slot]={};continue;}
            const int id=v[8+slot];
            const bool stable=n.stableSlots[slot].Observe(id);
            if(!stable||!budget)continue;
            if(id<0){
                // Stable absence releases an owned repeating slot. Native
                // one-shots can finish without receiving a stop command.
                releaseLoop(slot);
                remoteWanted[index][slot]=-1;n.clips[slot]=-1;continue;
            }
            const bool loop=requestLoops(id,slot);
            if(!loop&&triggerIds.Contains(id)){n.stableSlots[slot]={};continue;}
            const bool cached=id==n.clips[slot]&&n.clipLoop[slot]==loop;
            if(cached&&!loop)continue;
            if(n.failedClip[slot]==id&&now<n.clipRetry[slot])continue;
            const auto current=ReadTimeline(heap,dc,slot);
            const auto record=ds+size_t(slot)*0xa8;
            const bool requested=heap.Read<int32_t>(record)==id&&SlotLoops(heap,ds,slot)==loop;
            if(cached&&loop){
                if(requested&&(heap.Read<uint8_t>(record+0xa1)||
                    (current.id>=0&&current.state<3&&current.loop)))continue;
                if(requested&&current.id<0&&(heap.Read<uint32_t>(record+4)&0xffff)<=5)continue;
                if(now<n.clipRetry[slot])continue;
                n.clipRetry[slot]=now+std::chrono::milliseconds(350);
            }
            if(current.id>=0&&current.state<3&&current.loop==loop&&
                (current.id==id||(loop&&requested))){n.clips[slot]=id;n.clipLoop[slot]=loop;remoteWantedLoop[index][slot]=loop;remoteWanted[index][slot]=id;continue;}
            --budget;
            if(submitClip(id,slot,-1,false,loop)){++netAnimSlotChanges;if(cached&&loop)++netLoopRecoveries;}
            else{n.failedClip[slot]=id;n.clipRetry[slot]=now+std::chrono::milliseconds(500);}
        }
        // Normally the native clip ends on its own. If the destination started
        // a looping variant, stop only the matching slot we explicitly played.
        for(int slot=0;slot<29;++slot){
            auto& trigger=n.playingTriggers[slot];
            if(trigger.id<0||now<trigger.deadline)continue;
            const auto record=ds+size_t(slot)*0xa8;
            if(heap.Read<int32_t>(record)!=trigger.requested){trigger={};continue;}
            const auto current=ReadTimeline(heap,dc,slot);
            if(current.id!=trigger.id)continue;
            if(!current.loop||current.state>=3){trigger={};continue;}
            if(budget){
                --budget;
                const int requested=trigger.requested;
                if(submitClip(-1,slot,-1,false,false)||heap.Read<int32_t>(record)!=requested){
                    trigger={};n.clips[slot]=-1;remoteWanted[index][slot]=-1;++netTriggerLoopsStopped;
                }
            }
        }
    }
    const auto stamp=TickStamp(),lastTick=remoteLastTick[index].load();
    if(!updateHook.load()||(lastTick>0&&stamp-lastTick<250)||now-a.spawned<std::chrono::milliseconds(500)||now<a.nextManual)return;
    auto vt=heap.Read<uintptr_t>(dc);
    if(!heap.Contains(dc,0x1a0)||!InRange(rt.main.base(),rt.main.size(),vt,0x100))return;
    uintptr_t update=0,play=0;memcpy(&update,reinterpret_cast<const void*>(vt+0xf8),8);memcpy(&play,reinterpret_cast<const void*>(vt+0x40),8);
    if(update!=rt.main.Addr(kUpdateComponent)||play!=rt.main.Addr(kComponentPlay))return;
    auto pool=heap.Read<uintptr_t>(dc+0x10),mgr=heap.Read<uintptr_t>(ds+0x1310);
    if(!heap.Contains(pool,0xb4)||pool==heap.Read<uintptr_t>(sc+0x10)||!heap.Contains(mgr,0x38)||
        mgr==heap.Read<uintptr_t>(ss+0x1310)||!heap.Contains(heap.Read<uintptr_t>(pool+0x18),8)||
        !heap.Contains(heap.Read<uintptr_t>(pool+0x20),0x48))return;
    auto lt=lastLocalTick.load();float step=nativeStep.load();
    if(lt<=0||stamp-lt>100||lt==n.lastManualSourceTick||!std::isfinite(step)||step<=0||step>2.f)return;
    n.lastManualSourceTick=lt;a.nextManual=now+std::chrono::milliseconds(16);
    remoteManual=true;Call(rt,kUpdateComponent,dc,step);remoteManual=false;++netManualUpdates;
}
// Native debug "RepolicateObjActInfo by event flg" and script callback 2006AC
// both use 3CBDD8. Resolve the block through the same map table; never accept
// addresses or block indices from the network. No raw flag writes.
bool RebuildLocalObjAct(const Runtime& rt,const Heap& heap,uint32_t map){
    const auto info=Root(rt,world_sync::kWorldInfo),manager=Root(rt,world_sync::kObjAct);
    if(!heap.Contains(info,0x10)||!heap.Contains(manager,0x30)||
       !TextTarget(rt,rt.main.Addr(world_sync::kBlockIndex))||
       !TextTarget(rt,rt.main.Addr(world_sync::kObjectRebuildCandidate)))return false;
    const auto table=heap.Read<uintptr_t>(info+8);
    if(!heap.Contains(table,0x18))return false;
    const int areas=heap.Read<int32_t>(table+8);
    if(areas<=0||areas>64||!heap.Contains(heap.Read<uintptr_t>(table+0x10),size_t(areas)*0x40))return false;
    const int count=heap.Read<int32_t>(manager+0x20);
    const auto blocks=heap.Read<uintptr_t>(manager+0x28);
    if(count<=0||count>256||!heap.Contains(blocks,size_t(count)*0x58))return false;
    alignas(8) uint32_t mapArg[2]={map,0};
    const int index=Call<int32_t>(rt,world_sync::kBlockIndex,table,mapArg);
    if(index<0||index>=count)return false;
    const auto block=blocks+size_t(index)*0x58;
    const auto descriptor=heap.Read<uintptr_t>(block);
    if(!heap.Contains(descriptor,0x28)||heap.Read<uint32_t>(descriptor+0x20)!=uint32_t(index))return false;
    const auto area=heap.Read<uintptr_t>(descriptor+0x18);
    if(!heap.Contains(area,0xc,4)||heap.Read<uint8_t>(area+0xb)!=uint8_t(map>>24)||
       heap.Read<uint32_t>(descriptor+0x24)!=((map>>16)&255))return false;
    const int entries=heap.Read<int32_t>(block+0x20);
    const auto data=heap.Read<uintptr_t>(block+0x18);
    objEntries=entries;
    if(!world_sync::ValidBlock(index,count,entries)|| (entries&&!heap.Contains(data,size_t(entries)*0xf0)))return false;
    for(int i=0;i<entries;++i){
        const auto e=data+size_t(i)*0xf0;
        if(heap.Read<int32_t>(e)!=index||heap.Read<int32_t>(e+8)!=i)return false;
        const int state=heap.Read<int32_t>(e+0x20);
        if(state<0||state>4)return false;
        const auto controller=heap.Read<uintptr_t>(e+0x48);
        if(controller&&!heap.Contains(controller,8))return false;
    }
    if(!entries){objResult=2;return true;}
    // Native callback selects the existing local flags; it does not import the host save.
    const auto result=Call<uint32_t>(rt,world_sync::kObjectRebuildCandidate,manager,uint64_t(index));
    objResult=(result&1)?1:-2;
    return (result&1)!=0;
}
// Object storage is independent of ObjAct. Native constructor 3CFE0C,
// destruction condition 111864 and EMEVD restoration 143F94 identify the
// physical object's HP, param row, destroy bit and native restore entry.
// Only anonymous, previously observed intact props are eligible. No arbitrary
// object flags are written, and no permanent/script-linked objects are targeted.
struct PropBlock {
    uintptr_t manager=0,block=0,data=0,descriptor=0;
    unsigned index=0;
    int count=0;
};
struct PropIdentity {uintptr_t param=0;uint32_t handle=0;};
struct PropTracker {
    PropBlock block{};
    uint32_t map=0;
    unsigned generation=0;
    std::vector<PropIdentity> intact;
    std::vector<uint8_t> excluded;
    size_t cursor=0;
    Clock::time_point nextScan{};
};
PropTracker props; // guest frame thread only
bool SamePropBlock(const PropBlock& a,const PropBlock& b){
    return a.manager==b.manager&&a.block==b.block&&a.data==b.data&&a.descriptor==b.descriptor&&a.index==b.index&&a.count==b.count;
}
std::optional<PropBlock> ReadPropBlock(const Runtime& rt,const Heap& heap,uint32_t map){
    const auto manager=Root(rt,world_sync::kObjects);
    if(!heap.Contains(manager,0x30))return {};
    const int n=heap.Read<int32_t>(manager+0x20);
    const auto blocks=heap.Read<uintptr_t>(manager+0x28);
    if(n<=0||n>256||!heap.Contains(blocks,size_t(n)*0x168))return {};
    std::optional<PropBlock> found;
    for(int i=0;i<n;++i){
        const auto b=blocks+size_t(i)*0x168;
        const auto descriptor=heap.Read<uintptr_t>(b+8);
        if(!heap.Contains(descriptor,0xc,4)||heap.Read<uint32_t>(descriptor+8)!=map)continue;
        const int count=heap.Read<int32_t>(b+0x48);
        const auto data=heap.Read<uintptr_t>(b+0x50);
        if(found||heap.Read<uint8_t>(b+0x164)!=1||count<0||count>world_sync::kMaxMapObjects||
           (count&&!heap.Contains(data,size_t(count)*0x110)))return {};
        found=PropBlock{manager,b,data,descriptor,static_cast<unsigned>(i),count};
    }
    return found;
}
uintptr_t FindMapObject(const Runtime& rt,const Heap& heap,const PropBlock& block,int32_t id){
    const int count=heap.Read<int32_t>(block.block+0x78);
    const auto entries=heap.Read<uintptr_t>(block.block+0x80);
    if(count<=0||count>world_sync::kMaxMapObjects||!heap.Contains(entries,size_t(count)*8,4))return 0;
    int first=0,last=count;
    while(first<last){
        const int middle=first+(last-first)/2;
        if(heap.Read<int32_t>(entries+size_t(middle)*8)<id)first=middle+1;
        else last=middle;
    }
    const auto entry=entries+size_t(first)*8;
    if(first>=count||heap.Read<int32_t>(entry)!=id||
       (first+1<count&&heap.Read<int32_t>(entry+8)==id))return 0;
    const auto handle=heap.Read<uint32_t>(entry+4);
    const unsigned index=handle&0xfffff;
    if(index>=static_cast<unsigned>(block.count)||!world_sync::ValidObjectHandle(handle,block.index,index))return 0;
    const auto object=block.data+size_t(index)*0x110;
    if(heap.Read<uintptr_t>(object)!=rt.main.Addr(world_sync::kObjectVtable)||heap.Read<uint32_t>(object+8)!=handle)return 0;
    return object;
}
uintptr_t FindGateActivation(const Runtime& rt,const Heap& heap,uintptr_t lever){
    if(!lever)return 0;
    const int index=heap.Read<int8_t>(lever+0x1b);
    const auto manager=Root(rt,world_sync::kObjAct);
    if(!heap.Contains(manager,0x30))return 0;
    const int count=heap.Read<int32_t>(manager+0x20);
    const auto blocks=heap.Read<uintptr_t>(manager+0x28);
    if(index<0||index>=count||count>256||!heap.Contains(blocks,size_t(count)*0x58))return 0;
    const auto block=blocks+size_t(index)*0x58;
    const auto desc=heap.Read<uintptr_t>(block);
    if(!heap.Contains(desc,0x28)||heap.Read<uint32_t>(desc+0x20)!=uint32_t(index)||
       heap.Read<uint32_t>(desc+0x24)!=1)return 0;
    const auto area=heap.Read<uintptr_t>(desc+0x18);
    if(!heap.Contains(area,0xc,4)||heap.Read<uint8_t>(area+0xb)!=0x0a)return 0;
    const auto data=heap.Read<uintptr_t>(block+0x18);
    const int size=heap.Read<int32_t>(block+0x20);
    if(!world_sync::ValidBlock(index,count,size)||size==0||!heap.Contains(data,size_t(size)*0xf0))return 0;
    const auto handle=heap.Read<uint32_t>(lever+8);
    uintptr_t match=0;
    for(int i=0;i<size;++i){
        const auto entry=data+size_t(i)*0xf0;
        if(heap.Read<uint32_t>(entry+0x1c)!=handle)continue;
        if(match||heap.Read<int32_t>(entry)!=index||heap.Read<int32_t>(entry+8)!=i||
           !heap.Contains(heap.Read<uintptr_t>(entry+0x48),8))return 0;
        match=entry;
    }
    return match;
}
bool CanCloseWorldGate(const Heap& heap,uintptr_t actor,uintptr_t object){
    Pose pose{};
    if(!ReadPose(heap,actor,pose))return false;
    // 3CFE0C -> 3CEC84 constructs the 3x4 MSB placement transform.
    const std::array<float,3> anchor{heap.Read<float>(object+0x8c),heap.Read<float>(object+0x9c),heap.Read<float>(object+0xac)};
    float distance=0;
    for(int i=0;i<3;++i){
        if(!std::isfinite(anchor[i])||std::abs(anchor[i])>20000.f)return false;
        const float d=anchor[i]-pose.position[i];
        distance+=d*d;
    }
    return distance>=4.f*4.f;
}
struct GateOverride {
    uintptr_t object=0,pool=0,lever=0,activation=0;
    int animation=-1,revision=0;
    unsigned retries=0;
    bool changed=false,disabledLever=false;
};
GateOverride gateOverride; // guest frame thread only
void TickWorldGate(const Runtime& rt,const Heap& heap,const World& w,std::optional<uint32_t> map,Clock::time_point now){
    using namespace world_sync;
    static Clock::time_point next{};
    static unsigned scope=0;
    const bool enabled=netEnabled.load();
    if(!enabled&&!gateOverrideActive.load())return;
    const unsigned currentScope=gateScope.load();
    if(currentScope!=scope){scope=currentScope;next={};gateApplied=0;}
    if(!map||!w.manager)return;
    if(*map!=uint32_t(kBurghMap)){
        if(gateOverrideActive.load()&&now>=next){
            next=now+std::chrono::milliseconds(200);
            // Adjacent blocks can stay loaded after the player crosses a map
            // boundary. Keep the original pose while this instance survives.
            const auto block=ReadPropBlock(rt,heap,kBurghMap);
            const auto object=block?FindMapObject(rt,heap,*block,kGateObject):0;
            if(object!=gateOverride.object||heap.Read<uintptr_t>(object+0xc8)!=gateOverride.pool){
                gateOverride={};gateOverrideActive=false;
            }
        }
        gateLocalPhase=-1;gateLocalStatus=0;gateApplied=0;
        return;
    }
    const auto ctx=Root(rt,kEventGate);
    if(!heap.Contains(ctx,0xd2a)||heap.Read<uint8_t>(ctx+9)||heap.Read<uint8_t>(ctx+0xd20)||
       heap.Read<uint8_t>(ctx+0xd29)||heap.Read<int32_t>(w.manager+0x544)!=0||resetPending.load()){
        gateLocalStatus=1;return;
    }
    if(now<next)return;
    next=now+std::chrono::milliseconds(55);

    WorldGateCommand command{};
    {
        std::unique_lock lock(gateMutex,std::try_to_lock);
        if(!lock)return;
        command=gateCommand;
    }
    const bool hosting=enabled&&netHosting.load();
    const bool hasTarget=enabled&&!hosting&&command.revision>0&&now-command.received<=std::chrono::seconds(6);
    if(!hosting&&!hasTarget&&!gateOverrideActive.load())return;

    const auto block=ReadPropBlock(rt,heap,*map);
    const auto object=block?FindMapObject(rt,heap,*block,kGateObject):0;
    const auto pool=object?heap.Read<uintptr_t>(object+0xc8):0;
    if(!object||!heap.Contains(pool,0x74)||!heap.Contains(heap.Read<uintptr_t>(pool+0x10),0x10)||
       !heap.Contains(heap.Read<uintptr_t>(object+0xb8),8)){
        gateLocalPhase=-1;gateLocalStatus=2;gateApplied=0;return;
    }
    if(gateOverride.object&&(gateOverride.object!=object||gateOverride.pool!=pool)){
        gateOverride={};gateOverrideActive=false;gateApplied=0;
    }
    const int requested=heap.Read<int32_t>(object+0x50);
    const auto key=heap.Read<uint32_t>(object+0x54);
    const auto track=ReadClipTimeline(heap,pool,key);
    const bool tracked=track.id==requested&&requested>=0&&!track.loop&&track.duration>=.001f;
    const bool nativeFinished=key!=UINT32_MAX&&heap.Read<int32_t>(object+0x70)==0&&
        (heap.Read<uint32_t>(object+0x44)&0x80000);
    const bool atEnd=(tracked&&track.time>=track.duration-.036f)||nativeFinished;
    GatePhase phase=GatePhase::Unknown;
    if(requested==kGateClosedAnimation&&atEnd)phase=GatePhase::Closed;
    else if(requested==kGateOpenAnimation&&(tracked||nativeFinished))phase=atEnd?GatePhase::Open:GatePhase::Opening;
    gateLocalPhase=int32_t(phase);

    if(hosting&&!gateOverrideActive.load()){
        gateLocalStatus=phase==GatePhase::Unknown?2:3;
        if(phase==GatePhase::Unknown)return;
        const int duration=phase==GatePhase::Opening?int(std::round(track.duration*1000.f)):0;
        const int elapsed=duration?int(std::round(track.time*1000.f)):0;
        if(!ValidGate(kBurghMap,kGateEvent,1,int32_t(phase),elapsed,duration))return;
        std::unique_lock lock(gateMutex,std::try_to_lock);
        if(lock){gateHostSample={int32_t(phase),elapsed,duration};gateHostAt=now;}
        return;
    }

    if(!gateOverride.object&&phase!=GatePhase::Unknown&&hasTarget){
        gateOverride.object=object;gateOverride.pool=pool;gateOverride.animation=requested;
        gateOverrideActive=true;
    }
    if(!gateOverride.object)return;
    const auto lever=FindMapObject(rt,heap,*block,kGateLever);
    const auto activation=FindGateActivation(rt,heap,lever);
    const auto setLever=[&](bool enable){
        const uint64_t target=enable?0x137050:0x1370d8;
        const auto event=Root(rt,0x22bed90);
        if(!activation||!heap.Contains(event,0x10)||!TextTarget(rt,rt.main.Addr(target)))return false;
        return (Call<uint32_t>(rt,target,event,kGateLever,-1,UINT32_MAX)&1)!=0;
    };
    const auto apply=[&](int animation,bool end,float elapsed){
        if(!TextTarget(rt,rt.main.Addr(kObjectAnimation))||!TextTarget(rt,rt.main.Addr(0x3d0f30))||
           !TextTarget(rt,rt.main.Addr(kObjectTime))||!Call<int>(rt,kAnimationKeyValid,pool,animation))return false;
        if(requested!=animation||!tracked){
            Call(rt,kObjectAnimation,object,animation);
            gateOverride.changed=true;
        }
        const auto clip=ReadClipTimeline(heap,pool,heap.Read<uint32_t>(object+0x54));
        if(clip.id!=animation||clip.loop)return false;
        if(end)Call(rt,0x3d0f30,object);
        else if(elapsed>clip.time+.065f)Call(rt,kObjectTime,elapsed,object);
        gateOverride.changed=true;
        ++gateNativeRequests;
        next=now+std::chrono::milliseconds(160);
        return true;
    };
    if(!hasTarget){
        gateApplied=0;
        if(gateOverride.changed){
            const bool alreadyRestored=atEnd&&requested==gateOverride.animation;
            if(!alreadyRestored){
                gateLocalStatus=6;
                if(gateOverride.animation==kGateClosedAnimation&&!CanCloseWorldGate(heap,w.local,object))return;
                apply(gateOverride.animation,true,0.f);
                return;
            }
        }
        if(gateOverride.disabledLever&&activation==gateOverride.activation&&lever==gateOverride.lever&&
           heap.Read<int32_t>(activation+0x20)==4&&!setLever(true)){gateLocalStatus=6;return;}
        gateOverride={};gateOverrideActive=false;gateLocalStatus=0;
        return;
    }

    if(activation&&heap.Read<int32_t>(activation+0x20)==1&&setLever(false)){
        gateOverride.lever=lever;gateOverride.activation=activation;gateOverride.disabledLever=true;
    }
    if(gateOverride.revision!=command.revision){
        gateOverride.revision=command.revision;gateOverride.retries=0;
    }
    const bool reached=GateReached(command.phase,phase);
    if(reached){
        gateOverride.retries=0;
        gateLocalStatus=5;gateApplied=command.revision;return;
    }
    gateLocalStatus=4;
    gateApplied=0;
    const bool close=command.phase==GatePhase::Closed;
    if(close&&!CanCloseWorldGate(heap,w.local,object)){gateLocalStatus=7;return;}
    if(gateOverride.retries>=4){gateLocalStatus=8;return;}
    ++gateOverride.retries;
    const float elapsed=command.elapsed/1000.f;
    // Refreshes of an opening snapshot never restart a clip already playing.
    // A new revision selects the final pose once the host has finished.
    apply(close?kGateClosedAnimation:kGateOpenAnimation,command.phase!=GatePhase::Opening,elapsed);
}
// The sorted entity-id table contains script-addressable objects. ObjAct
// entries contain the native handle. Exclude both even if ObjectParam is breakable.
bool ReadPropExclusions(const Runtime& rt,const Heap& heap,const PropBlock& b,uint32_t map,std::vector<uint8_t>& out){
    out.assign(static_cast<size_t>(b.count),0);
    const int ids=heap.Read<int32_t>(b.block+0x78);
    const auto table=heap.Read<uintptr_t>(b.block+0x80);
    if(ids<0||ids>world_sync::kMaxMapObjects||(ids&&!heap.Contains(table,size_t(ids)*8,4)))return false;
    for(int i=0;i<ids;++i){
        const auto e=table+size_t(i)*8;
        const int id=heap.Read<int32_t>(e);
        const auto handle=heap.Read<uint32_t>(e+4);
        if(handle==0xffffffffu)continue; // native duplicate/invalid table entry
        const auto ix=handle&0xfffff;
        if(!world_sync::ValidObjectHandle(handle,b.index,ix)||ix>=out.size())return false;
        if(id>=0)out[ix]=1;
    }
    const auto manager=Root(rt,world_sync::kObjAct);
    if(!heap.Contains(manager,0x30))return false;
    const int n=heap.Read<int32_t>(manager+0x20);
    const auto blocks=heap.Read<uintptr_t>(manager+0x28);
    if(n<=0||n>256||!heap.Contains(blocks,size_t(n)*0x58))return false;
    bool found=false;
    for(int i=0;i<n;++i){
        const auto block=blocks+size_t(i)*0x58;
        const auto desc=heap.Read<uintptr_t>(block);
        if(!heap.Contains(desc,0x28))continue;
        const auto area=heap.Read<uintptr_t>(desc+0x18);
        if(!heap.Contains(area,0xc,4)||heap.Read<uint8_t>(area+0xb)!=uint8_t(map>>24)||
           heap.Read<uint32_t>(desc+0x24)!=((map>>16)&255))continue;
        if(found||heap.Read<uint32_t>(desc+0x20)!=uint32_t(i))return false;
        found=true;
        const int count=heap.Read<int32_t>(block+0x20);
        const auto entries=heap.Read<uintptr_t>(block+0x18);
        if(!world_sync::ValidBlock(i,n,count)||(count&&!heap.Contains(entries,size_t(count)*0xf0)))return false;
        for(int k=0;k<count;++k){
            const auto e=entries+size_t(k)*0xf0;
            if(heap.Read<int32_t>(e)!=i||heap.Read<int32_t>(e+8)!=k)return false;
            const auto handle=heap.Read<uint32_t>(e+0x1c);
            if(handle==0xffffffffu)continue;
            if(((handle>>20)&255)==b.index){
                const auto ix=handle&0xfffff;
                if(ix>=out.size())return false;
                out[ix]=1;
            }
        }
    }
    return found;
}
std::optional<PropIdentity> ReadPhysicalProp(const Runtime& rt,const Heap& heap,const PropBlock& b,size_t index){
    if(index>=static_cast<size_t>(b.count))return {};
    const auto o=b.data+index*0x110;
    if(heap.Read<uintptr_t>(o)!=rt.main.Addr(world_sync::kObjectVtable))return {};
    const auto handle=heap.Read<uint32_t>(o+8);
    if(!world_sync::ValidObjectHandle(handle,b.index,static_cast<unsigned>(index)))return {};
    const auto param=heap.Read<uintptr_t>(o+0x20);
    if(!heap.Contains(param,0xb,2))return {};
    const auto flags=heap.Read<uint32_t>(o+0x44);
    if(!world_sync::PhysicalProp(heap.Read<int16_t>(param),heap.Read<uint8_t>(param+9),heap.Read<uint8_t>(param+0xa),flags))return {};
    // Don't touch pre-existing broken-piece data, or an object being initialized.
    if(heap.Read<uintptr_t>(o+0xe8)||heap.Read<int32_t>(o+0x70)!=0)return {};
    const auto controller=heap.Read<uintptr_t>(o+0xb0),physics=heap.Read<uintptr_t>(o+0xb8);
    if(!heap.Contains(controller,8)||!heap.Contains(physics,8))return {};
    const auto extra=heap.Read<uintptr_t>(o+0xf0);
    if(extra&&!heap.Contains(extra,1,1))return {};
    return PropIdentity{param,handle};
}
void ClearProps(){
    props={};propsQueued=false;propsLoaded=-1;propsTracked=0;propsEligible=0;
}
void ObserveProps(const Runtime& rt,const Heap& heap,uint32_t map,Clock::time_point now){
    const auto generation=resetGeneration.load();
    if(props.generation!=generation||props.map!=map){ClearProps();props.generation=generation;props.map=map;}
    if(now<props.nextScan||propsQueued.load())return;
    props.nextScan=now+std::chrono::seconds(1);
    const auto b=ReadPropBlock(rt,heap,map);
    if(!b){props.block={};props.intact.clear();props.excluded.clear();propsLoaded=-1;propsTracked=0;propsEligible=0;return;}
    if(!SamePropBlock(*b,props.block)){props.block=*b;props.intact.assign(b->count,{});}
    propsLoaded=b->count;
    if(!ReadPropExclusions(rt,heap,*b,map,props.excluded)){props.intact.clear();props.block={};propsTracked=0;propsEligible=0;propsResult=-1;return;}
    int eligible=0,tracked=0;
    for(size_t i=0;i<props.intact.size();++i){
        if(props.excluded[i]){props.intact[i]={};continue;}
        auto candidate=ReadPhysicalProp(rt,heap,*b,i);
        if(!candidate)continue;
        ++eligible;
        const auto o=b->data+i*0x110;
        const auto flags=heap.Read<uint32_t>(o+0x44);
        if(heap.Read<int16_t>(o+0x42)>0&&!(flags&world_sync::kDestroyedObject)&&
           (flags&0x300)==0x100)props.intact[i]=*candidate;
        if(props.intact[i].param==candidate->param&&props.intact[i].handle==candidate->handle)++tracked;
    }
    propsEligible=eligible;propsTracked=tracked;
}
void BeginPropsRestore(const Runtime& rt,const Heap& heap,uint32_t map){
    propsResult=0;
    const auto b=ReadPropBlock(rt,heap,map);
    if(!b||props.map!=map||props.generation!=resetGeneration.load()||!SamePropBlock(*b,props.block)||
       props.intact.size()!=static_cast<size_t>(b->count)||!ReadPropExclusions(rt,heap,*b,map,props.excluded)||
       !TextTarget(rt,rt.main.Addr(world_sync::kRestoreObject))){
        propsResult=-1;return;
    }
    props.cursor=0;propsQueued=true;
}
bool TickPropsRestore(const Runtime& rt,const Heap& heap,const World& w,std::optional<uint32_t> map){
    if(!propsQueued.load())return false;
    if(!map||*map!=props.map||props.generation!=resetGeneration.load()||heap.Read<int32_t>(w.local+0x388)<=0){
        propsQueued=false;propsResult=-3;return false;
    }
    const auto b=ReadPropBlock(rt,heap,*map);
    if(!b||!SamePropBlock(*b,props.block)){propsQueued=false;propsResult=-3;return false;}
    unsigned calls=0,scanned=0;
    while(props.cursor<props.intact.size()&&calls<world_sync::kPropsPerFrame&&scanned<512){
        const size_t i=props.cursor++;++scanned;
        if(props.excluded[i]||!props.intact[i].param)continue;
        const auto o=b->data+i*0x110;
        if(!world_sync::BrokenProp(heap.Read<int16_t>(o+0x42),heap.Read<uint32_t>(o+0x44)))continue;
        const auto candidate=ReadPhysicalProp(rt,heap,*b,i);
        if(!candidate||candidate->param!=props.intact[i].param||candidate->handle!=props.intact[i].handle){
            ++propsRejected;continue;
        }
        // The actual EMEVD restoration path, not manual HP/flag writes.
        Call(rt,world_sync::kRestoreObject,o);
        ++calls;++propsRequested;
        if(heap.Read<int16_t>(o+0x42)>0&&!(heap.Read<uint32_t>(o+0x44)&world_sync::kDestroyedObject))++propsVerified;
        else ++propsRejected;
    }
    if(props.cursor==props.intact.size()){propsQueued=false;propsResult=1;}
    return propsQueued.load();
}
// Restore only the living local slot. Never invoke the bonfire menu, warp,
// checkpoint setter, or full player initialization. Use the personal
// checkpoint's existing kindling tier, not the host's and not a fixed 20.
bool RecoverRestCharacter(const Runtime& rt,const Heap& heap,const World& w){
    characterRecoveryResult=-1;characterRefill=0;
    characterHpBefore=characterHpAfter=characterHpMax=-1;
    if(!heap.Contains(w.local,0x7e0)||w.Slot(heap,0)!=w.local||
       heap.Read<uintptr_t>(w.local)!=rt.main.Addr(kPlayerVtable)||
       !world_sync::RestCharacterType(heap.Read<uint32_t>(w.local+0xac)))return false;
    const int hp=heap.Read<int32_t>(w.local+0x388),maxHp=heap.Read<int32_t>(w.local+0x38c);
    const int max2=heap.Read<int32_t>(w.local+0x394),max3=heap.Read<int32_t>(w.local+0x39c);
    characterHpBefore=hp;characterHpMax=maxHp;
    if(!world_sync::ValidRestResources(hp,maxHp,max2,max3))return false;
    if(!heap.Contains(w.dataManager,0x18)||!heap.Contains(heap.Read<uintptr_t>(w.dataManager+0x10),kProfileStride)||
       !heap.Contains(heap.Read<uintptr_t>(w.local+0x248),8))return false;
    for(auto fn:{world_sync::kRecoverCharacter,world_sync::kSetHealth,world_sync::kSetResource2,world_sync::kSetResource3})
        if(!TextTarget(rt,rt.main.Addr(fn)))return false;
    int refill=0;
    const auto ctx=Root(rt,world_sync::kEventGate);
    const auto bonfires=Root(rt,world_sync::kBonfireTable);
    if(heap.Contains(ctx,0xb18)&&heap.Contains(bonfires,0xb80)&&
       TextTarget(rt,rt.main.Addr(world_sync::kBonfireRefill))){
        const int checkpoint=heap.Read<int32_t>(ctx+0xb14);
        const auto list=heap.Read<uintptr_t>(bonfires+0xb78);
        if(checkpoint>1000&&heap.Contains(list,0x38)){
            const auto first=heap.Read<uintptr_t>(list+0x30);
            if(first==list+0x28||heap.Contains(first,0x18)){
                const int tier=Call<int32_t>(rt,world_sync::kBonfireRefill,checkpoint-1000);
                if(world_sync::ValidRefill(tier))refill=tier;
            }
        }
    }
    characterRefill=refill;
    // Mirror 308290's resource setters and the original rest helper. A
    // missing bonfire tier means no goods refill; spells/rest effects still run.
    Call(rt,world_sync::kSetHealth,w.local,maxHp);
    Call(rt,world_sync::kSetResource2,w.local,max2);
    Call(rt,world_sync::kSetResource3,w.local,max3);
    Call<uint32_t>(rt,world_sync::kRecoverCharacter,w.local,static_cast<uint32_t>(refill));
    const int after=heap.Read<int32_t>(w.local+0x388),afterMax=heap.Read<int32_t>(w.local+0x38c);
    characterHpAfter=after;characterHpMax=afterMax;
    const bool hpOk=after>0&&after==afterMax;
    characterRecoveryResult=hpOk?(refill>0?1:2):-2;
    return hpOk;
}
// Runs on the already build-gated guest frame hook. Reconcile only after a
// completed remote/native cycle, on the same map and manager.
bool TickWorldReset(const Runtime& rt,const Heap& heap,const World& w,std::optional<uint32_t> map,Clock::time_point now){
    static unsigned generation=0,mask=0;
    static uintptr_t manager=0;
    static int previous=-1;
    static uint32_t cycleMap=0;
    static bool activeCycle=false;
    static Clock::time_point lastReset{},pendingSince{},rebuildAt{};
    if(generation!=resetGeneration.load()||manager!=w.manager){
        generation=resetGeneration.load();manager=w.manager;previous=-1;
        lastReset={};pendingSince={};rebuildAt={};activeCycle=false;mask=0;cycleMap=0;
        rebuildQueued=false;ClearProps();resetTrace=0;resetGate=-1;objResult=0;objEntries=-1;
    }
    if(!heap.Contains(w.manager+0x544,4,4)){resetStage=-1;return false;}
    auto pending=resetPending.load();
    const auto consumePending=[&]{
        auto expected=pending;
        pending=0;
        return expected&&resetPending.compare_exchange_strong(expected,0);
    };
    if(pending&&pending!=kUnscopedReset&&map&&pending!=*map){
        if(consumePending())++resetDropped;
        pending=0;
    }
    const int stage=heap.Read<int32_t>(w.manager+0x544);
    if(stage<0||stage>5){resetStage=-1;previous=-1;return false;}
    resetStage=stage;
    if(previous==0&&stage>0){
        ++resetLocal;lastReset=now;
        activeCycle=true;mask=0;cycleMap=map.value_or(0);
        resetGate=-1;objResult=0;objEntries=-1;rebuildQueued=false;propsQueued=false;
        if(map&&consumePending())++resetApplied;
    }
    if(stage>0&&activeCycle){
        mask=world_sync::StageMask(mask,stage);resetTrace=mask;
        const auto gate=Root(rt,world_sync::kEventGate);
        if(heap.Contains(gate,0xd2a)){
            int blocked=(heap.Read<uint8_t>(gate+0xd20)||heap.Read<uint8_t>(gate+0xd29))?1:0;
            if(resetGate.load()!=1)resetGate=blocked;
        }
    }
    if(stage==0&&previous>0&&activeCycle){
        mask=world_sync::StageMask(mask,0);resetTrace=mask;++resetCompleted;
        activeCycle=false;
        if(cycleMap&&map&&*map==cycleMap){
            rebuildQueued=true;rebuildAt=now+std::chrono::milliseconds(250);
        }else{objResult=-3;++objRejected;}
    }
    previous=stage;
    if(pending){
        if(pendingSince==Clock::time_point{})pendingSince=now;
        if(now-pendingSince>std::chrono::seconds(10)){
            if(consumePending())++resetDropped;
        }else if(map&&(stage>0||(lastReset!=Clock::time_point{}&&now-lastReset<std::chrono::seconds(1)))){
            if(consumePending())++resetApplied;
        }else if(map&&heap.Read<int32_t>(w.local+0x388)>0&&
                 TextTarget(rt,rt.main.Addr(world_sync::kRequestReset))){
            if(consumePending()){
                Call(rt,world_sync::kRequestReset,w.manager);
                const int after=heap.Read<int32_t>(w.manager+0x544);
                if(after>0&&after<=5){
                    previous=after;resetStage=after;lastReset=now;++resetApplied;
                    activeCycle=true;mask=world_sync::StageMask(0,after);resetTrace=mask;
                    cycleMap=*map;resetGate=-1;objResult=0;objEntries=-1;rebuildQueued=false;propsQueued=false;
                    // Only the remote-generated request needs synthetic recovery.
                    // The originating player already used the normal rest path.
                    if(RecoverRestCharacter(rt,heap,w))++characterRecovered;
                    else ++characterRecoveryFailed;
                    pendingSince={};return true;
                }
                ++resetDropped;
            }
        }
    }
    if(!resetPending.load())pendingSince={};
    if(rebuildQueued.load()&&stage==0&&now>=rebuildAt){
        if(!map||*map!=cycleMap||heap.Read<int32_t>(w.local+0x388)<=0){
            rebuildQueued=false;objResult=-3;++objRejected;
        }else{
            const auto flags=Root(rt,world_sync::kFlags);
            if(!heap.Contains(flags,0x225)||heap.Read<uint8_t>(flags+0x224)!=1){
                rebuildQueued=false;objResult=-3;++objRejected;
            }else{
                rebuildQueued=false;
                if(RebuildLocalObjAct(rt,heap,*map)){
                    ++objRebuilt;BeginPropsRestore(rt,heap,*map);
                }else{if(objResult.load()==0)objResult=-1;++objRejected;propsResult=-1;}
            }
        }
    }
    if(stage==0&&!rebuildQueued.load()&&propsQueued.load())TickPropsRestore(rt,heap,w,map);
    if(stage==0&&!rebuildQueued.load()&&!propsQueued.load()&&map)ObserveProps(rt,heap,*map,now);
    return stage>0||rebuildQueued.load()||propsQueued.load();
}
void ObserveWorld(const Runtime& rt,const Heap& heap,const World& w,uint32_t map,Clock::time_point now){
    static Clock::time_point next{};
    if(now<next)return;
    next=now+std::chrono::milliseconds(500);
    world_sync::Probe p{};p[0]=static_cast<int32_t>(map);p[4]=p[5]=-1;
    const auto flags=Root(rt,world_sync::kFlags);
    if(heap.Contains(flags,0x225)&&heap.Read<uint8_t>(flags+0x224)==1){
        const auto a=heap.Read<uintptr_t>(flags),b=heap.Read<uintptr_t>(flags+8);
        const auto na=heap.Read<uint64_t>(flags+0x10),nb=heap.Read<uint64_t>(flags+0x18);
        if(na&&na<=1048576&&nb<=1048576&&heap.Contains(a,na,4)&&(!nb||heap.Contains(b,nb,4))){
            p[1]=1;p[2]=static_cast<int32_t>(na);p[3]=static_cast<int32_t>(nb);
        }
    }
    if(heap.Contains(w.manager+0x544,4,4)){
        const auto stage=heap.Read<int32_t>(w.manager+0x544);
        if(stage>=0&&stage<=5)p[4]=stage;
    }
    const auto fire=Root(rt,world_sync::kBonfireContext);
    if(heap.Contains(fire,0xc4d)){
        const auto state=heap.Read<uint8_t>(fire+0xc4c);
        if(state<=1)p[5]=state;
    }
    const auto objects=Root(rt,world_sync::kObjects),objact=Root(rt,world_sync::kObjAct);
    p[6]=heap.Contains(objects,0x30)?1:0;p[7]=heap.Contains(objact,0x30)?1:0;
    std::unique_lock lock(worldProbeMutex,std::try_to_lock);
    if(lock){worldProbe=p;worldProbeAt=world_sync::Valid(p)?now:Clock::time_point{};}
}
// Each native placement pass reads the transition pose and uses it for
// both the avatar and the streaming region. Keep supplying the landing
// while this admission owns the load, including repeated native passes.
void JoinLoadPlacement(uintptr_t load){
    const auto& rt=GetRuntime();
    Heap heap;
    const int token=joinLoadToken.load();
    const auto destination=joinSpawnTo.load();
    const auto ctx=Root(rt,world_sync::kEventGate);
    if(joinWarpActive.load()&&token>0&&heap.Contains(load,0x68)&&
       heap.Read<uint32_t>(load+0x54)==destination&&
       heap.Contains(ctx,0xd2a)&&TextTarget(rt,rt.main.Addr(0x35db6c))&&TextTarget(rt,rt.main.Addr(0x35db98))){
        Pose landing;
        {std::lock_guard lock(joinLandingMutex);landing=joinLoadLanding;}
        NetInput host;
        {std::lock_guard lock(netMutex);if(joinSpawnToken==token)host=netInputs[0];}
        const auto now=Clock::now();
        if(host.generation>0&&host.state[1]>0&&uint32_t(host.state[0])==destination&&
           now-host.at<=std::chrono::milliseconds(350)){
            const auto live=NetPose(host.state,now);
            if(auto hint=JoinHint(host,live)){
                landing.position=*hint;landing.rotation=live.rotation;
                // A later loader pass may run without a fresh peer packet.
                // Retain the last validated pose rather than reverting to the initial hint.
                std::lock_guard lock(joinLandingMutex);
                if(joinWarpActive.load()&&joinLoadToken.load()==token)joinLoadLanding=landing;
            }
        }
        if(joinWarpActive.load()&&joinLoadToken.load()==token){
            alignas(16) auto pos=landing.position;
            alignas(16) auto rot=landing.rotation;
            Call(rt,0x35db6c,pos.data());
            Call(rt,0x35db98,rot.data());
            if(joinLoadPlacedToken.exchange(token)!=token)++joinLoadPlacements;
        }
    }
    Call(rt,0x6bd850,load);
}
bool JoinSetLocalPose(const Runtime& rt,const Heap& heap,const World& w,const std::array<float,4>& position,const std::array<float,4>& rotation){
    if(!heap.Contains(w.local,0x7e0)||w.Slot(heap,0)!=w.local||
       heap.Read<uintptr_t>(w.local)!=rt.main.Addr(kPlayerVtable))return false;
    uintptr_t finish=0;
    memcpy(&finish,reinterpret_cast<const void*>(rt.main.Addr(kPlayerVtable+0x78)),8);
    if(!TextTarget(rt,finish)||!TextTarget(rt,rt.main.Addr(0x2e1038))||
       !TextTarget(rt,rt.main.Addr(0x2d32e4))||
       !TextTarget(rt,rt.main.Addr(kSetPosition))||!TextTarget(rt,rt.main.Addr(kSetRotation)))return false;
    const auto attachment=heap.Read<uintptr_t>(w.local+0x288);
    if(attachment&&!heap.Contains(attachment,0x28))return false;
    alignas(16) auto pos=position;
    alignas(16) auto rot=rotation;
    Call(rt,0x2e1038,w.local);
    // Set the actor teleport caches as well as the live collision proxy.
    Call(rt,0x2d32e4,w.local,pos.data(),rot.data());
    Call(rt,kSetPosition,w.local,pos.data());
    arch::GuestCall<void>(reinterpret_cast<const void*>(finish),w.local);
    return true;
}
float JoinDistanceSquared(const std::array<float,4>& a,const std::array<float,4>& b){
    float d=0;for(int i=0;i<3;++i){const float x=a[i]-b[i];d+=x*x;}return d;
}
void JoinPositionReport(const std::array<float,4>& target,const std::array<float,4>& actual){
    auto mm=[](float v){return int32_t(std::clamp(v,-100000.f,100000.f)*1000.f);};
    for(int i=0;i<3;++i){joinTargetMm[i]=mm(target[i]);joinActualMm[i]=mm(actual[i]);}
    joinErrorMm=mm(std::sqrt(JoinDistanceSquared(target,actual)));
}
// Guest-frame-only one-shot local relocation. The first logical peer is
// reserved for the authenticated session host by MultiplayerClient.
// Preflight follows the native warp dispatcher, not the mimic graphics writer.
bool JoinWarpContext(const Runtime& rt,const Heap& heap,const World& w){
    const auto ctx=Root(rt,world_sync::kEventGate);
    const auto event=Root(rt,world_sync::kWarpEventContext);
    const char* why="pronto";
    if(!heap.Contains(ctx,0xd2a))why="contexto de transição ausente";
    else if(!heap.Contains(event,0x10))why="contexto EMEVD ausente";
    else if(heap.Read<uint8_t>(ctx+9))why="transição nativa já ativa";
    else if(heap.Read<uint8_t>(ctx+0xb70))why="WarpPlayer bloqueado pelo jogo";
    else if(heap.Read<uint8_t>(ctx+0xd20)||heap.Read<uint8_t>(ctx+0xd29))why="eventos em reconstrução";
    else if(!heap.Contains(w.dataManager,0x18)||
            !heap.Contains(heap.Read<uintptr_t>(w.dataManager+0x10),kProfileStride))why="ficha local ausente";
    else if(!TextTarget(rt,rt.main.Addr(world_sync::kWarpCandidate))||
            !TextTarget(rt,rt.main.Addr(world_sync::kWarpCommit)))why="função nativa não validada";
    else if(heap.Read<uint32_t>(ctx+0xc)!=0xffffffffu)why="outro destino nativo pendente";
    joinWarpGate=why;
    return std::strcmp(why,"pronto")==0;
}
void TickJoinSpawn(const Runtime& rt,const Heap& heap,const World& w,
                   std::optional<uint32_t> map,const NetInput& host,int32_t token,Clock::time_point now){
    static int32_t consumed=0,checking=0,waitingToken=0,warping=0;
    static Clock::time_point waitingSince{},warpSince{},readySince{},positionSince{},stableSince{},nextProbe{};
    static std::array<float,4> target{};
    static unsigned retries=0;
    static uint32_t destination=0;
    static uintptr_t readyActor=0,verifiedActor=0;
    static bool pendingObserved=false,loaderObserved=false;
    ++joinFrames;joinTokenSeen=token;
    const auto warpCtx=Root(rt,world_sync::kEventGate);
    if(heap.Contains(warpCtx,0x18)){
        joinPendingMap=heap.Read<uint32_t>(warpCtx+0xc);
        joinPendingRegion=heap.Read<int32_t>(warpCtx+0x10);
        joinWarpFlag=heap.Read<uint8_t>(warpCtx+9);
    }else{joinPendingMap=0xffffffffu;joinPendingRegion=-1;joinWarpFlag=-1;}
    const bool fresh=host.generation>0&&now-host.at<=std::chrono::milliseconds(350)&&host.state[1]>0;
    const bool localReady=w.manager&&heap.Contains(w.local,0x7e0)&&w.Slot(heap,0)==w.local&&
       heap.Read<uintptr_t>(w.local)==rt.main.Addr(kPlayerVtable)&&heap.Read<int32_t>(w.local+0x388)>0;
    const auto live=NetPose(host.state,now);
    const auto hint=fresh?JoinHint(host,live):std::nullopt;
    Pose actual{};
    const bool readable=localReady&&ReadPose(heap,w.local,actual);
    const auto stopWarp=[&]{
        warping=0;joinLoadToken=0;joinWarpActive=false;readySince={};readyActor=0;
    };
    const auto selectLanding=[&](bool* resident=nullptr) -> std::optional<join_landing::Point> {
        if(now<nextProbe)return {};
        nextProbe=now+std::chrono::milliseconds(180);
        const auto preferred=readable&&join_landing::NearHost(live.position,actual.position)?
            std::optional(actual.position):hint;
        return FindJoinLanding(rt,heap,live,preferred,resident);
    };
    const auto place=[&](const join_landing::Point& landing){
        target=landing;
        JoinPositionReport(target,actual.position);
        if(!JoinSetLocalPose(rt,heap,w,target,live.rotation))return false;
        ++joinSpawnAttempts;
        return true;
    };

    if(warping){
        if(joinPendingMap.load()==destination)pendingObserved=true;
        if(!loaderObserved&&pendingObserved&&joinPendingMap.load()==0xffffffffu&&joinWarpFlag.load()>=0){
            loaderObserved=true;++joinWarpConsumed;
        }
        if((token>0&&token!=warping)||!netEnabled.load()||now-warpSince>std::chrono::seconds(60)){
            joinSpawnStatus=loaderObserved?"warp: chegada segura não confirmada":"warp: transição não confirmada";
            stopWarp();return;
        }
        if(fresh&&uint32_t(host.state[0])!=destination){
            stopWarp();joinSpawnStatus="warp: host mudou de mapa; entre novamente";return;
        }
        if(!map||*map!=destination||!readable||
           (!loaderObserved&&joinLoadPlacedToken.load()!=warping)){
            readySince={};readyActor=0;joinSpawnStatus="warp: aguardando carregamento do mapa";return;
        }
        if(!fresh||!heap.Contains(warpCtx,0xd2a)||joinWarpFlag.load()!=0||joinPendingMap.load()!=0xffffffffu||
           heap.Read<uint8_t>(warpCtx+0xd20)||heap.Read<uint8_t>(warpCtx+0xd29)||
           heap.Read<int32_t>(w.manager+0x544)!=0){
            readySince={};readyActor=0;joinSpawnStatus="warp: aguardando física e eventos";return;
        }
        if(readyActor!=w.local||readySince==Clock::time_point{}){
            readyActor=w.local;readySince=now;return;
        }
        if(now-readySince<std::chrono::milliseconds(650))return;
        const auto landing=selectLanding();
        if(!landing){joinSpawnStatus="warp: buscando chão livre perto do host";return;}
        // A valid native landing can be adopted. A default, overlapping, or
        // displaced spawn must go through the same guarded local placement.
        target=*landing;
        JoinPositionReport(target,actual.position);
        if((JoinDistanceSquared(actual.position,target)>.40f*.40f||
            !join_landing::NearHost(live.position,actual.position))&&!place(*landing)){
            joinSpawnStatus="posição final: rotina nativa indisponível";return;
        }
        checking=warping;stopWarp();++joinWarpArrived;
        verifiedActor=w.local;retries=0;positionSince=now;stableSince={};
        joinSpawnStatus="verificando ponto de chegada";return;
    }

    if(checking&&token!=checking)checking=0;
    if(checking){
        if(now-positionSince>std::chrono::seconds(12)){
            checking=0;joinSpawnStatus="posição final não confirmada";return;
        }
        if(!map||*map!=destination||!readable||!fresh||uint32_t(host.state[0])!=destination||
           resetStage.load()!=0||resetPending.load()||!heap.Contains(warpCtx,0xd2a)||
           joinWarpFlag.load()!=0||joinPendingMap.load()!=0xffffffffu||
           heap.Read<uint8_t>(warpCtx+0xd20)||heap.Read<uint8_t>(warpCtx+0xd29)){
            stableSince={};return;
        }
        if(verifiedActor!=w.local){verifiedActor=w.local;stableSince={};}
        JoinPositionReport(target,actual.position);
        const float error=JoinDistanceSquared(actual.position,target);
        const bool separated=join_landing::NearHost(live.position,actual.position);
        if(separated&&error<=.85f*.85f){
            if(stableSince==Clock::time_point{})stableSince=now;
            // Native streaming can still replace the initial pose after its first update.
            if(now-stableSince>=std::chrono::milliseconds(1800)){
                checking=0;++joinSpawnVerified;joinSpawnStatus="chegada confirmada perto do host";
            }
            return;
        }
        stableSince={};
        const bool overlapping=join_landing::HorizontalDistanceSquared(live.position,actual.position)<1.f&&
            std::abs(live.position[1]-actual.position[1])<.75f;
        // Do not pull a player back merely for moving away from the exact target
        // while still within the safe host vicinity. Recover a displaced spawn only.
        if(retries<4&&now-positionSince>=std::chrono::milliseconds(550)*(retries+1)&&
           (overlapping||(!separated&&error>2.25f))){
            if(auto landing=selectLanding();landing&&place(*landing)){
                ++retries;++joinPositionRetries;stableSince={};
                joinSpawnStatus="corrigindo deslocamento após a chegada";
            }
        }
        return;
    }

    if(token<=0){joinSpawnStatus="aguardando token de entrada (somente aliados)";return;}
    if(token==consumed)return;
    if(waitingToken!=token){waitingToken=token;waitingSince=now;nextProbe={};}
    if(now-waitingSince>std::chrono::seconds(30)){
        consumed=token;joinSpawnStatus="entrada expirada sem ponto seguro";return;
    }
    if(!map||resetStage.load()!=0||resetPending.load()||!readable){
        joinSpawnStatus="aguardando mundo e jogador estáveis";return;
    }
    if(!fresh){joinSpawnStatus="aguardando posição atual do host";return;}
    destination=uint32_t(host.state[0]);joinSpawnFrom=*map;joinSpawnTo=destination;
    if(*map==destination){
        if(now<nextProbe)return;
        bool resident=false;
        if(auto landing=selectLanding(&resident)){
            target=*landing;
            if((JoinDistanceSquared(actual.position,target)>.40f*.40f||
                !join_landing::NearHost(live.position,actual.position))&&!place(*landing)){
                joinSpawnStatus="posição final: rotina nativa indisponível";return;
            }
            consumed=checking=token;verifiedActor=w.local;retries=0;positionSince=now;stableSince={};
            joinSpawnStatus="verificando ponto de chegada";return;
        }
        // A distant part of the same map may not have collision streamed.
        // Use the native load path only when the host validated a landing.
        if(resident||!hint){joinSpawnStatus="aguardando chão livre perto do host";return;}
    }
    if(!world_sync::SupportedJoinWarpMap(destination)){
        consumed=token;joinSpawnStatus="warp: mapa não suportado";return;
    }
    if(!hint){joinSpawnStatus="warp: aguardando ponto seguro validado pelo host";return;}
    if(!joinLoadHook.load()){joinSpawnStatus="warp: colocação nativa indisponível";return;}
    if(!JoinWarpContext(rt,heap,w)){joinSpawnStatus=joinWarpGate.load();return;}

    {
        std::lock_guard lock(joinLandingMutex);
        joinLoadLanding=live;joinLoadLanding.position=*hint;
    }
    consumed=warping=token;warpSince=now;readySince={};readyActor=0;
    joinLoadToken=token;joinWarpActive=true;++joinWarpRequests;pendingObserved=false;loaderObserved=false;
    joinSpawnStatus="warp solicitado ao ponto seguro; aguardando carregamento";
    const auto event=Root(rt,world_sync::kWarpEventContext);
    LOGI("PlayerMimic","join warp token=%d from=%08x to=%08x landing=%.2f %.2f %.2f",
         token,*map,destination,(*hint)[0],(*hint)[1],(*hint)[2]);
    Call<uint64_t>(rt,world_sync::kWarpCandidate,heap.Read<uintptr_t>(event+8),
        int32_t(destination>>24),uint32_t((destination>>16)&255),uint32_t(0),uint32_t(0),int32_t(-1));
    if(heap.Contains(warpCtx,0x18))pendingObserved=heap.Read<uint32_t>(warpCtx+0xc)==destination;
}
void TickNetwork(const Runtime& rt){
    const auto now=Clock::now();
    static Clock::time_point nextSample{},nextMap{},nextSpawn{};
    static std::optional<uint32_t> map;
    static uintptr_t lastWorld=0;
    if(!netEnabled.load()&&!netCount.load()&&!joinWarpActive.load()&&!gateOverrideActive.load())return;
    Heap heap;auto w=ReadWorld(rt,heap);
    // During a join warp, do not run rest reconstruction or touch remote
    // actors against a world that is being unloaded. The admission state
    // survives a missing manager and gets the freshest host snapshot.
    if(joinWarpActive.load()){
        NetInput host{};int32_t admission=0;
        {std::unique_lock lock(netMutex,std::try_to_lock);if(!lock)return;
         host=netInputs[0];admission=netEnabled.load()?joinSpawnToken:0;netLocalAt={};}
        map=w.manager?player_reader::ReadMimicMap(rt,heap.base,heap.size):std::optional<uint32_t>{};
        netMap=map.value_or(0);
        TickJoinSpawn(rt,heap,w,map,host,admission,now);
        if(!joinWarpActive.load()){lastWorld=0;nextMap={};nextSample={};}
        return;
    }
    if(!w.manager){map.reset();lastWorld=0;netMap=0;resetStage=-1;netSampleStatus="gerenciador local indisponível";std::unique_lock lock(netMutex,std::try_to_lock);if(lock)netLocalAt={};return;}
    if(lastWorld!=w.manager){lastWorld=w.manager;map.reset();nextMap={};}
    if(now>=nextMap){nextMap=now+std::chrono::milliseconds(100);map=player_reader::ReadMimicMap(rt,heap.base,heap.size);netMap=map.value_or(0);}
    bool enabled=netEnabled.load();
    if(enabled&&map)ObserveWorld(rt,heap,w,*map,now);
    const bool resetting=enabled&&TickWorldReset(rt,heap,w,map,now);
    if(enabled&&now>=nextSample){
        if(nextSample==Clock::time_point{}||now-nextSample>kPoseInterval*3)nextSample=now;
        nextSample+=kPoseInterval;NetState v{};NetHints hints=kEmptyHints;
        if(!map)netSampleStatus="mapa local indisponível";
        const bool ok=map&&BuildNet(rt,heap,w,*map,v,hints);
        if(ok)PublishHostLanding(rt,heap,w,v,hints,now);
        std::unique_lock lock(netMutex,std::try_to_lock);if(lock){if(ok){netLocal=v;netLocalHints=hints;netLocalAt=now;}else netLocalAt={};}
    }
    // Do not create or reposition mimics while native world reconstruction is active.
    if(resetting)return;
    std::array<NetInput,kNetPeers> input{};
    int32_t admission=0;
    {std::unique_lock lock(netMutex,std::try_to_lock);if(!lock)return;input=netInputs;admission=joinSpawnToken;}
    const auto attemptsBefore=joinSpawnAttempts.load();
    if(enabled)TickJoinSpawn(rt,heap,w,map,input[0],admission,now);
    // A position request may change native world ownership. Re-read the
    // world on the next frame instead of using the pre-relocation pointers.
    if(joinWarpActive.load()||joinSpawnAttempts.load()!=attemptsBefore)return;
    TickWorldGate(rt,heap,w,map,now);
    unsigned count=0;
    for(size_t index=0;index<kNetPeers;++index){
        auto& n=remote[index];auto& a=n.actor;auto& in=input[index];auto& v=in.state;
        netPeerMap[index]=in.generation>0?uint32_t(v[0]):0;
        const bool fresh=enabled&&in.generation>0&&now-in.at<std::chrono::milliseconds(1500)&&map&&uint32_t(v[0])==*map&&v[1]>0&&heap.Read<int32_t>(w.local+0x388)>0;
        if(!enabled||in.generation<=0)netPeerStatus[index]="sem snapshot";
        else if(!map)netPeerStatus[index]="mapa local indisponível";
        else if(uint32_t(v[0])!=*map)netPeerStatus[index]="mapa diferente";
        else if(now-in.at>=std::chrono::milliseconds(1500))netPeerStatus[index]="snapshot expirado";
        else if(v[1]<=0||heap.Read<int32_t>(w.local+0x388)<=0)netPeerStatus[index]="aguardando HP positivo";
        else if(a.entity&&Owned(heap,w,a))netPeerStatus[index]="registrado";
        else if(!netPeerStatus[index].load()||now>=n.retry)netPeerStatus[index]="aguardando spawn";
        // An unreadable map can be a transient load; suspend writes, but
        // still remove expired or disconnected actors if ownership is proven.
        if(!map&&enabled&&in.generation>0&&now-in.at<std::chrono::milliseconds(1500)&&Owned(heap,w,a)){
            ++count;n.history.clear();n.lastPose={};continue;
        }
        if(a.entity&&(!Owned(heap,w,a)||a.spawned==Clock::time_point{}||!fresh||n.generation!=in.generation||a.local!=w.local||a.map!=*map)){
            RetireRemote(rt,heap,w,index,n);if(a.entity){++count;continue;}
        }
        if(!fresh)continue;
        if(!a.entity){
            if(now<nextSpawn||now<n.retry)continue;
            n.retry=now+std::chrono::seconds(2);nextSpawn=now+std::chrono::milliseconds(350);
            MimicSource source;source.mapId=uint32_t(v[0]);source.hp=std::array<int32_t,2>{v[1],v[2]};
            source.bodyType=v[3];source.position=std::array<float,3>{v[4]/1000.f,v[5]/1000.f,v[6]/1000.f};
            // The first network actor may reuse the offline-proven native
            // key, only if it is unclaimed. Others retain independent keys.
            int32_t key=32760+int32_t(index);
            if(index==0&&!active.entity&&!pending.load()){
                bool used=false;
                for(size_t k=0;k<kSlotCount;++k){
                    auto entity=w.Slot(heap,k);
                    if(entity&&heap.Read<int32_t>(entity+0x500)==kCharacterKey)used=true;
                }
                if(!used&&w.profiles)for(size_t k=0;k<5;++k)
                    if(heap.Read<int32_t>(w.profiles+k*kProfileStride+0x10)==kCharacterKey)used=true;
                if(!used)key=kCharacterKey;
            }
            ++netSpawnAttempts;
            LOGI("PlayerMimic","P2P spawn attempt slot=%zu map=%u key=%d hp=%d",index,uint32_t(v[0]),key,v[1]);
            Spawn(rt,heap,w,source,a,key,false,&v);
            netPeerStatus[index]=spawnFailure;
            if(!a.entity||a.spawned==Clock::time_point{}){
                LOGW("PlayerMimic","P2P spawn failed slot=%zu reason=%s",index,spawnFailure);
                if(a.entity)++count;
                continue;
            }
            ++netSpawnSuccess;
            if(n.generation!=in.generation){n.triggers={};remoteTriggerIds[index].Clear();}
            n.generation=in.generation;n.clips.fill(-1);n.failedClip.fill(-1);n.clipRetry={};n.history.clear();n.appearance=false;
            LOGI("PlayerMimic","P2P spawn index=%zu generation=%d",index,n.generation);
        }
        ++count;
        if(!Owned(heap,w,a)||a.spawned==Clock::time_point{}||now-a.spawned<std::chrono::milliseconds(500))continue;
        if(n.history.empty()||n.history.back().time!=in.at){n.history.push_back(NetPose(v,in.at));while(n.history.size()>16)n.history.pop_front();}
        auto when=now-std::chrono::milliseconds(110);
        while(n.history.size()>1&&n.history[1].time<=when)n.history.pop_front();
        auto target=n.history.front();
        if(n.history.size()>1){
            const auto& b=n.history[1];float span=std::chrono::duration<float>(b.time-target.time).count();
            float f=span>0?std::clamp(std::chrono::duration<float>(when-target.time).count()/span,0.f,1.f):0.f;
            for(int k=0;k<3;++k)target.position[k]+=(b.position[k]-target.position[k])*f;
            target.rotation[1]+=std::remainder(b.rotation[1]-target.rotation[1],6.28318530718f)*f;
        }
        Pose actual{};
        if(ReadPose(heap,a.entity,actual)){
            float dt=n.lastPose==Clock::time_point{}?1.f/60.f:std::clamp(std::chrono::duration<float>(now-n.lastPose).count(),0.f,.1f);
            n.lastPose=now;float alpha=std::clamp(dt*18.f,0.f,1.f);
            for(int k=0;k<3;++k)target.position[k]=actual.position[k]+(target.position[k]-actual.position[k])*alpha;
            target.rotation[1]=actual.rotation[1]+std::remainder(target.rotation[1]-actual.rotation[1],6.28318530718f)*alpha;
            alignas(16) auto pos=target.position;alignas(16) auto rot=target.rotation;
            Call(rt,kSetPosition,a.entity,pos.data());Call(rt,kSetRotation,a.entity,rot.data());
        }
        if(now>=a.nextSample){
            a.nextSample=now+kSampleInterval;std::array<int32_t,2> hp{v[1],v[2]};
            if(heap.Read<std::array<int32_t,2>>(a.profile+0x14)!=hp)Write(a.profile+0x14,hp);
            if(heap.Read<int32_t>(a.entity+0x38c)!=hp[1])Write(a.entity+0x38c,hp[1]);
            if(heap.Read<int32_t>(a.entity+0x388)!=hp[0])Call(rt,kSetHp,a.entity,hp[0]);
        }
        if(now>=n.nextAppearance){n.nextAppearance=now+std::chrono::milliseconds(500);NetAppearance(rt,heap,w,n,v);NetEffects(rt,heap,n,v);}
        NetAnimation(rt,heap,w,index,n,in,now);
    }
    netCount=count;
}
void FrameCall(uintptr_t object, float step) {
    const Runtime& runtime = GetRuntime();
    Call(runtime, kOriginalFrameCall, object, step);
    Tick(runtime);
    TickNetwork(runtime);
    const auto now=Clock::now();
    static Clock::time_point nextAnimationDiagnostic{};
    if(now>=nextAnimationDiagnostic){
        nextAnimationDiagnostic=now+std::chrono::milliseconds(50);
        Heap heap;
        const auto world=ReadWorld(runtime,heap);
        const auto component=Component(heap,world.local);
        const auto ss=Slots(heap,component);
        if(updateLocalSlots.exchange(ss)!=ss){localTicks=0;lastLocalTick=0;}
        const auto localProbe=ProbeTrack(heap,component);
        localTrack.store(localProbe.key);localTrackId.store(localProbe.id);localTrackTime.store(localProbe.time);localTrackFlags.store(localProbe.flags);
        auto read=[&](uint64_t address,void* out,size_t size){
            if(!heap.Contains(address,size,1))return false;
            memcpy(out,reinterpret_cast<const void*>(address),size);return true;
        };
        const int32_t native=Locomotion(runtime,heap,component);
        const int32_t requested=RequestedId(heap,component);
        sourceRequest.store(requested);
        player_reader::PublishLocomotion(component,native,requested);
        const auto ids=player_reader::ReadAnimationIds(component,heap.base,heap.size,read);
        sourceAnim.store(ids[1]>=0?ids[1]:native);
        if(world.manager && hasInstance.load() && active.entity &&
            world.manager==active.manager && world.Slot(heap,active.slot)==active.entity &&
            heap.Read<int32_t>(active.entity+0x500)==kCharacterKey &&
            heap.Read<uintptr_t>(active.entity+0x508)==active.profile){
            const auto target=Component(heap,active.entity);
            const auto targetIds=player_reader::ReadAnimationIds(target,heap.base,heap.size,read);
            targetAnim.store(targetIds[1]>=0?targetIds[1]:Locomotion(runtime,heap,target));
            targetRequest.store(RequestedId(heap,target));
            const auto ds=Slots(heap,target);
            if(updateMimicSlots.exchange(ds)!=ds){lastMimicTick=0;}
            const auto probe=ProbeTrack(heap,target);
            mimicTrack.store(probe.key);mimicTrackId.store(probe.id);mimicTrackTime.store(probe.time);mimicTrackFlags.store(probe.flags);
            if(now>=active.nextGraphLog){
                active.nextGraphLog=now+std::chrono::seconds(2);
                LOGI("PlayerMimic","graph source ticks=%llu id=%d track=%d time=%.3f flags=%x; mimic native=%llu manual=%llu id=%d track=%d time=%.3f flags=%x repeat=%llu",
                  (unsigned long long)localTicks.load(),localProbe.id,localProbe.key,localProbe.time,localProbe.flags,
                  (unsigned long long)mimicTicks.load(),(unsigned long long)manualTicks.load(),probe.id,probe.key,probe.time,probe.flags,(unsigned long long)suppressedRepeats.load());
            }
        }else {
            targetAnim.store(-1);targetRequest.store(-1);animationResources.store(0);
            updateMimicSlots.store(0);mimicTrack.store(-1);mimicTrackId.store(-1);mimicTrackTime.store(-1);mimicTrackFlags.store(0);
        }
    }
    if(now>=nextHealth) {
        nextHealth=now+std::chrono::milliseconds(200);
        Heap heap;
        auto world=ReadWorld(runtime,heap);
        localHealth.store(PackHealth(heap,world.local),std::memory_order_release);
        // active belongs to the frame thread; check its identity again after Tick.
        const bool valid=world.manager && active.entity && active.manager==world.manager &&
            active.local==world.local && world.Slot(heap,active.slot)==active.entity &&
            active.entity!=world.local && heap.Read<int32_t>(active.entity+0x500)==kCharacterKey &&
            heap.Read<uintptr_t>(active.entity+0x508)==active.profile;
        mimicHealth.store(valid?PackHealth(heap,active.entity):0,std::memory_order_release);
    }
}
} // namespace

void Install(Runtime& runtime) {
    if (runtime.main_nso.build_id_hex != player_reader::kSwitch100BuildId) {
        status = "Build ID incompatível";
        LOGW("PlayerMimic", "unsupported build: %s", runtime.main_nso.build_id_hex.c_str());
        return;
    }
    if (runtime.config.dry_run || !arch::CanExecuteGuest()) {
        status = "execução guest indisponível";
        return;
    }
    if (!runtime.config.game_hooks) {
        status = "hooks do jogo desativados";
        return;
    }
    std::string error;
    installed = runtime.main.HookCall(kFrameCall, 0x9400eeab, reinterpret_cast<const void*>(&FrameCall), &error);
    if (installed) {
        status = "desativado";
        LOGI("PlayerMimic", "frame hook installed for supported Switch 1.0.0");
        uint64_t placementSite=0;unsigned matches=0;
        for(uint64_t pc=0x6bf5f8;pc<0x6bf7b8;pc+=4){
            if(!TextTarget(runtime,runtime.main.Addr(pc)))break;
            uint32_t op=0;memcpy(&op,reinterpret_cast<const void*>(runtime.main.Addr(pc)),4);
            const uint32_t expected=0x94000000u|(uint32_t((int64_t(0x6bd850)-int64_t(pc))/4)&0x03ffffffu);
            if(op==expected){placementSite=pc;++matches;}
        }
        if(matches==1){
            const uint32_t expected=0x94000000u|(uint32_t((int64_t(0x6bd850)-int64_t(placementSite))/4)&0x03ffffffu);
            std::string why;joinLoadHook=runtime.main.HookCall(placementSite,expected,reinterpret_cast<const void*>(&JoinLoadPlacement),&why);
            LOGI("PlayerMimic","join native placement hook=%d %s",int(joinLoadHook.load()),why.c_str());
        }
        // Exact Switch 1.0.0 BL sites to main+97388, including gameplay state
        // controllers that bypass the event dispatcher. One shared veneer.
        constexpr uint64_t sites[]={
            0x29b350,0x29b370,0x29b4ec,0x29b50c,0x29b558,0x29b578,0x29b6ec,0x29b70c,0x29b870,0x29b890,0x29b8cc,0x29b8ec,
            0x2a5200,0x2a5460,0x2b1dac,0x2b1dd0,0x2b1ec0,0x2b1ee0,0x2b225c,0x2b2280,0x2b2348,0x2b2368,0x2b3050,0x2b3074,
            0x2c5020,0x2c5044,0x2c5370,0x2c5390,0x2c5544,0x2c5564,0x2c58fc,0x2c591c,0x2c5c94,0x2c5cb4,0x2c5e74,0x2c5e94,
            0x2c6040,0x2c6060,0x2c75d0,0x2c75f4,0x2c7618,0x2c77bc,0x2c77e4,0x2c78a4,0x2c78cc,0x2c7c50,0x2c7c74,0x2c7c98,0x2c7cbc,
            0x2c81c8,0x2c81ec,0x2c8288,0x2c82b0,0x2c8374,0x2c839c,0x2c8d40,0x2c8d64,0x2c8e00,0x2c8e28,0x2c8e70,0x2c8e98,
            0x2c9248,0x2c926c,0x2c9308,0x2c9330,0x2c937c,0x2c93a4,0x2c9968,0x2c998c,0x2c9ae4,0x2c9b08,0x2c9b2c,0x2c9b54,
            0x2c9c80,0x2c9ca4,0x2c9d40,0x2c9d68,0x2c9db0,0x2c9dd8,0x2cb230,0x2cb254,0x2cb2f0,0x2cb318,0x2cb3a0,0x2cb3c8};
        for(uint64_t pc:sites){
            const uint32_t expected=0x94000000u|(uint32_t((int64_t(kNativePlay)-int64_t(pc))/4)&0x03ffffffu);
            std::string why;
            if(runtime.main.HookCall(pc,expected,reinterpret_cast<const void*>(&NativePlayHook),&why))++animationHooks;
            else LOGW("PlayerMimic","animation hook main+%llx: %s",static_cast<unsigned long long>(pc),why.c_str());
        }
        auto extra=[&](uint64_t pc,uint64_t target,const void* callback,std::atomic<unsigned>& counter){
            const uint32_t expected=0x94000000u|(uint32_t((int64_t(target)-int64_t(pc))/4)&0x03ffffffu);
            std::string why;
            if(runtime.main.HookCall(pc,expected,callback,&why))++counter;
            else LOGW("PlayerMimic","extra animation hook main+%llx: %s",static_cast<unsigned long long>(pc),why.c_str());
        };
        // Hook the wrapper call, NOT its internal BL, so its post-play flags
        // are preserved on both the source and destination.
        extra(0x2a52ac,kNativePlaySimple,reinterpret_cast<const void*>(&NativeSimpleHook),animationSimpleHooks);
        for(uint64_t pc:{0x2a5398ull,0x2cb400ull,0x2cb440ull})
            extra(pc,kNativePlayOverlay,reinterpret_cast<const void*>(&NativeOverlayHook),animationOverlayHooks);
        {
            std::string why;
            const uint32_t expected=0x94000000u|(uint32_t((int64_t(kConsumeSlots)-int64_t(kConsumeCallsite))/4)&0x03ffffffu);
            updateHook=runtime.main.HookCall(kConsumeCallsite,expected,reinterpret_cast<const void*>(&ConsumeSlotsHook),&why);
            LOGI("PlayerMimic","animation consumer hook=%d %s",int(updateHook.load()),why.c_str());
        }
        LOGI("PlayerMimic","native animation hooks installed: %u/89 (normal=%u simple=%u overlay=%u)",
            animationHooks.load()+animationSimpleHooks.load()+animationOverlayHooks.load(),
            animationHooks.load(),animationSimpleHooks.load(),animationOverlayHooks.load());
    } else {
        status = "falha ao instalar hook de frame · consultar log PlayerMimic";
        LOGW("PlayerMimic", "frame hook: %s", error.c_str());
    }
}

void SetWanted(bool enabled) {
    if (!installed) return;
    std::lock_guard lock(mutex);
    wanted = enabled;
    if (!enabled) ClearAnimation();
    request.reset();
    pending = enabled || hasInstance;
    status = enabled ? (hasInstance ? "ativo · registrado na tabela do jogo" : "aguardando amostra local")
                     : (hasInstance ? "retirada solicitada" : "desativado");
}

void SubmitLocal(const MimicSource& source) {
    if (!installed || !pending || !source.mapId || !source.position || !source.bodyType || !source.hp ||
        (*source.bodyType != 0 && *source.bodyType != 8) || (*source.hp)[0] <= 0) return;
    for (const auto coordinate : *source.position)
        if (!std::isfinite(coordinate)) return;
    std::lock_guard lock(mutex);
    if (wanted && pending) request = Request{source, Clock::now()};
}

void SetFollow(bool enabled) { followMovement.store(enabled); }
uint64_t Health(bool mimic) { return mimic?mimicHealth.load():localHealth.load(); }
bool HasMimic() { return hasInstance.load(); }
bool ValidateNetworkState(const int32_t* words,size_t count){
    if(!words||count!=kNetWords)return false;
    NetState v{};std::copy_n(words,kNetWords,v.begin());return NetValid(v);
}
std::string NetworkStatus(){
    std::string out=std::string("P2P runtime: ")+(netEnabled.load()?"ativo":"desativado")+
        " · entidades "+std::to_string(netCount.load())+"/5 · estados inválidos "+std::to_string(netRejected.load())+
        "\nP2P aquisição: "+netSampleStatus.load()+" · mapa "+std::to_string(netMap.load())+
        " · amostras "+std::to_string(netSamples.load())+" · recebidos JNI "+std::to_string(netAccepted.load())+
        "\nP2P spawn: "+std::to_string(netSpawnSuccess.load())+"/"+std::to_string(netSpawnAttempts.load())+
        "\nP2P animação · correções de fase "+std::to_string(netPhaseCorrections.load())+" · novas instâncias "+std::to_string(netAnimRestarts.load())+
        "\nAnimação v3 · replays evitados "+std::to_string(netAnimSuppressed.load())+" · mudanças de slots "+std::to_string(netAnimSlotChanges.load())+
        "\nAnimação v4 · replays nativos evitados "+std::to_string(netNativeSuppressed.load())+
        " · recuperação de loops "+std::to_string(netLoopRecoveries.load())+" · ticks fallback "+std::to_string(netManualUpdates.load())+
        "\nTriggers · executados "+std::to_string(netTriggersPlayed.load())+" · duplicados evitados "+std::to_string(netTriggersIgnored.load())+
        " · expirados "+std::to_string(netTriggersExpired.load())+" · loops encerrados "+std::to_string(netTriggerLoopsStopped.load());
    out+="\nSpawn inicial · "+std::string(joinSpawnStatus.load())+" · mapa "+std::to_string(joinSpawnFrom.load())+" → "+std::to_string(joinSpawnTo.load())+
        " · pedidos "+std::to_string(joinSpawnAttempts.load())+" · confirmados "+std::to_string(joinSpawnVerified.load())+
        "\nWarp inicial · pedidos "+std::to_string(joinWarpRequests.load())+" · mapas confirmados "+std::to_string(joinWarpArrived.load())+" · carregando "+(joinWarpActive.load()?"sim":"não")+
        "\nWarp v2 · token "+std::to_string(joinTokenSeen.load())+" · ticks "+std::to_string(joinFrames.load())+
        " · gate "+joinWarpGate.load()+" · pendente "+std::to_string(joinPendingMap.load())+
        " · região "+std::to_string(joinPendingRegion.load())+" · flag "+std::to_string(joinWarpFlag.load())+
        " · consumidos "+std::to_string(joinWarpConsumed.load())+
        "\nWarp v3 · hook nativo "+std::string(joinLoadHook.load()?"ON":"OFF")+" · posições no loader "+std::to_string(joinLoadPlacements.load())+
        " · correções "+std::to_string(joinPositionRetries.load())+" · erro da posição mm "+std::to_string(joinErrorMm.load());
    out+="\nWarp v3 XYZ mm · ponto de chegada";
    for(auto& v:joinTargetMm)out+=" "+std::to_string(v.load());
    out+=" · local";
    for(auto& v:joinActualMm)out+=" "+std::to_string(v.load());
    for(size_t i=0;i<kNetPeers;++i){
        auto map=netPeerMap[i].load();auto why=netPeerStatus[i].load();
        if(map)out+="\nP2P vaga "+std::to_string(i)+" · mapa "+std::to_string(map)+" · "+(why?why:"aguardando");
    }
    return out;
}
void SetNetwork(bool enabled){
    if(!enabled){
        netHosting=false;
        std::lock_guard lock(gateMutex);
        gateCommand={};gateHostAt={};++gateScope;
    }
    const bool old=netEnabled.exchange(enabled);if(old!=enabled){++resetGeneration;resetPending=false;resetStage=-1;rebuildQueued=false;propsQueued=false;}if(!enabled){{std::lock_guard lock(netMutex);netInputs={};joinSpawnToken=0;netLocalAt={};netSampleStatus="desativado";}{std::lock_guard lock(worldProbeMutex);worldProbeAt={};worldProbe={};}}
}
void RequestWorldReset(uint32_t map){
    if(installed&&netEnabled.load()&&(map==0||map<=0x63636363))resetPending=map?map:kUnscopedReset;
}
std::vector<int32_t> WorldResetStatus(){
    return {static_cast<int32_t>(resetLocal.load()),static_cast<int32_t>(resetApplied.load()),
            static_cast<int32_t>(resetDropped.load()),resetStage.load(),resetPending.load()?1:0,
            static_cast<int32_t>(resetTrace.load()),resetGate.load(),static_cast<int32_t>(resetCompleted.load()),
            static_cast<int32_t>(objRebuilt.load()),static_cast<int32_t>(objRejected.load()),objResult.load(),objEntries.load(),
            propsLoaded.load(),propsEligible.load(),propsTracked.load(),static_cast<int32_t>(propsRequested.load()),
            static_cast<int32_t>(propsVerified.load()),static_cast<int32_t>(propsRejected.load()),propsResult.load(),propsQueued.load()?1:0,
            static_cast<int32_t>(characterRecovered.load()),static_cast<int32_t>(characterRecoveryFailed.load()),
            characterRecoveryResult.load(),characterRefill.load(),characterHpBefore.load(),characterHpAfter.load(),characterHpMax.load()};
}
std::vector<int32_t> WorldGateStatus(){
    std::lock_guard lock(gateMutex);
    const bool host=netHosting.load()&&netMap.load()==uint32_t(world_sync::kBurghMap)&&
        gateHostAt!=Clock::time_point{}&&Clock::now()-gateHostAt<=std::chrono::milliseconds(350);
    return {host?gateHostSample[0]:-1,host?gateHostSample[1]:0,host?gateHostSample[2]:0,
            gateApplied.load(),gateLocalPhase.load(),gateLocalStatus.load(),int32_t(gateNativeRequests.load())};
}
void WorldGateSubmit(const int32_t* words,size_t count){
    if(!installed||!netEnabled.load())return;
    std::lock_guard lock(gateMutex);
    if(!netEnabled.load()||netHosting.load())return;
    if(!words&&count==0){gateCommand={};++gateScope;return;}
    if(!words||count!=6||
       !world_sync::ValidGate(words[0],words[1],words[2],words[3],words[4],words[5]))return;
    if(words[2]<gateCommand.revision||
       (words[2]==gateCommand.revision&&int32_t(gateCommand.phase)!=words[3]))return;
    gateCommand={words[2],words[4],words[5],world_sync::GatePhase(words[3]),Clock::now()};
}
std::vector<int32_t> WorldProbe(){
    if(!installed||!netEnabled.load())return {};
    std::lock_guard lock(worldProbeMutex);
    if(worldProbeAt==Clock::time_point{}||Clock::now()-worldProbeAt>std::chrono::milliseconds(1200)||
       static_cast<uint32_t>(worldProbe[0])!=netMap.load())return {};
    return {worldProbe.begin(),worldProbe.end()};
}
std::vector<int32_t> NetworkLocal(){
    if(!installed||!netEnabled.load())return {};
    std::lock_guard lock(netMutex);
    if(netLocalAt==Clock::time_point{}||Clock::now()-netLocalAt>std::chrono::milliseconds(250))return {};
    std::vector<int32_t> snapshot;
    snapshot.reserve(kNetWords+kNetworkHintWords);
    snapshot.insert(snapshot.end(),netLocal.begin(),netLocal.end());
    snapshot.insert(snapshot.end(),netLocalHints.begin(),netLocalHints.end());
    return snapshot;
}
void NetworkSubmit(const int32_t* words,size_t count){
    const bool extended=count==kNetworkFrameWords;
    if(!words||!installed||!netEnabled.load()||
       (!extended&&count!=kNetworkLegacyFrameWords&&count!=kNetworkLegacyFrameWords+1))return;
    std::lock_guard lock(netMutex);if(!netEnabled.load())return;
    const size_t stride=kNetWords+3+(extended?kNetworkHintWords:0);
    const size_t payload=kNetPeers*stride;
    joinSpawnToken=count>payload?std::max(0,words[payload]):0;
    netHosting=extended&&words[payload+1]==1;
    const auto now=Clock::now();
    for(size_t i=0;i<kNetPeers;++i){
        const auto* p=words+i*stride;
        if(p[0]<=0){netInputs[i]={};continue;}
        NetState v{};std::copy_n(p+3,kNetWords,v.begin());
        auto& old=netInputs[i];
        if(p[1]<=0||p[2]<0||p[2]>1200||!NetValid(v)){
            ++netRejected;
            if(old.generation!=p[0])old={};
            continue;
        }
        if(old.generation==p[0]&&old.sequence>=p[1])continue;
        NetHints hints=kEmptyHints;
        if(extended){
            std::copy_n(p+3+kNetWords,kNetworkHintWords,hints.begin());
            if(hints[0]<0||hints[0]>0x1fffffff)hints[0]=-1;
        }
        old={p[0],p[1],v,now-std::chrono::milliseconds(p[2]),hints};++netAccepted;
    }
}
const char* Status() { return status.load(); }
std::string AnimationStatus() {
    auto label=[](int32_t id){return id>=0?std::to_string(id):std::string("—");};
    return "Hooks de animação: "+std::to_string(animationHooks.load()+animationSimpleHooks.load()+animationOverlayHooks.load())+"/89"+
        " · eventos "+std::to_string(animationCaptured.load())+
        " · aplicados "+std::to_string(animationReplayed.load())+
        " · recusados "+std::to_string(animationSkipped.load())+
        "\nAnimação observada · jogador: "+label(sourceAnim.load())+
        " · Mimic: "+label(targetAnim.load())+
        "\nAnimação solicitada (slot 0) · jogador: "+label(sourceRequest.load())+" · Mimic: "+label(targetRequest.load())+
        "\nRecursos animação · máscara: "+std::to_string(animationResources.load())+
        "/15 · recusas de recurso: "+std::to_string(resourceRejected.load())+
        "\nTick de animação · hook: "+std::string(updateHook.load()?"ON":"OFF")+
        " · jogador: "+std::to_string(localTicks.load())+" · Mimic nativo: "+std::to_string(mimicTicks.load())+
        " · manual: "+std::to_string(manualTicks.load())+
        "\nClipe real · jogador: "+label(localTrackId.load())+" · Mimic: "+label(mimicTrackId.load())+
        "\nPista · jogador: "+label(localTrack.load())+" · Mimic: "+label(mimicTrack.load())+
        "\nTempo de clipe · jogador: "+std::to_string(localTrackTime.load())+" · Mimic: "+std::to_string(mimicTrackTime.load())+
        "\nFlags pista · jogador: "+std::to_string(localTrackFlags.load())+" · Mimic: "+std::to_string(mimicTrackFlags.load())+
        " · repetições evitadas: "+std::to_string(suppressedRepeats.load())+
        "\nPlayers P2P nativos: "+std::to_string(netCount.load())+" · estados inválidos: "+std::to_string(netRejected.load());
}
} // namespace dsr::player_mimic

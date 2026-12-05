#include "runtime/player_mimic.h"
#include "runtime/ground_items/ground_item_sync.h"
#include "runtime/mimic_invasion.h"
#include "runtime/mimic_invasion_runtime.h"
#include "runtime/mimic_combat_runtime.h"
#include "runtime/invasion_rewards.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <vector>
#include <utility>
#include <mutex>
#include <optional>
#include <sstream>

#include "arch/arch.h"
#include "common/log.h"
#include "hle/os/heap.h"
#include "hle/fs.h"
#include "runtime/player_reader.h"
#include "runtime/join_landing.h"
#include "runtime/world_sync.h"
#include "runtime/world_registry.h"
#include "runtime/world_session_isolation.h"
#include "runtime/world_reconcile.h"
#include "runtime/mimic_animation/animation_controller.h"
#include "runtime/hybrid_animation/observer.h"
#include "runtime/hybrid_animation/native_trial.h"
#include "runtime/mimic_death/death_controller.h"
#include "runtime/mimic_death/death_resolver.h"
#include "runtime/native_clip_timeline.h"
#include "runtime/runtime.h"

namespace dsr::player_mimic {
namespace {
using namespace runtime_access;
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
constexpr auto kSampleInterval = std::chrono::milliseconds(50);
constexpr auto kPoseInterval = std::chrono::nanoseconds(1000000000 / 18);
constexpr uint64_t kSetHp = 0x2cf8cc;
std::atomic<uint64_t> localHealth{0}, mimicHealth{0};
Clock::time_point nextHealth{};
constexpr int32_t kCharacterKey = 32766; // legacy online fallback
constexpr int32_t kOfflineBotKey = 32765;
constexpr size_t kSlotCount = 6, kSlotStride = 0x38, kProfileStride = 0x640;

std::atomic<bool> installed{false}, pending{false};
std::atomic<const char*> status{"indisponível para este executável"};
std::mutex mutex;
bool wanted = false;
bool wantedInvader=false; // mutex
std::atomic<bool> replayBotAttacks{false};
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
    combat::Stats savedCombat{};
    bool setCombat=false;
    std::array<std::byte, 0x58> savedEquipIndices{};
    std::array<std::byte, 0x6c> savedEquipValues{};
    bool setEquipment = false;
    Clock::time_point spawned{};
    unsigned observations = 0;
    uintptr_t local = 0;
    uint32_t map = 0;
    int32_t key = kCharacterKey;
    Clock::time_point nextSample{}, nextSlow{}, nextReport{}, nextWorld{}, nextCombat{};
    bool worldValid = false;
    Clock::time_point nextPose{}, lastPoseFrame{};
    std::optional<Pose> desiredPose;
    animation::LocalState animation;
    death::DeathState death;
    std::array<int32_t,2> lastHealth{-1,-1};
    std::deque<Pose> poses;
    bool following = false;
    combat::Packet spawnCombat{};
    struct OwnedEffect { int32_t id; uintptr_t node; };
    std::vector<OwnedEffect> appliedEffects;
    std::vector<int32_t> rejectedEffects;
    std::array<int32_t, 19> lastEquipment{};
    int32_t lastBody = -1;
    bool haveEquipment = false;
    invasion::Role role=invasion::Role::Offline;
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
    combat::Packet combatAttack{};
    invasion::Role role=invasion::Role::Offline;
};
struct NetActor {
    Instance actor;
    int32_t generation=0;
    Clock::time_point retry{},nextAppearance{},nextGrip{},lastPose{};
    std::array<int32_t,20> gear{};
    std::array<int32_t,3> selectors{};
    std::deque<Pose> history;
    bool appearance=false;
    std::array<int32_t,39> appearanceWords{};
    int32_t hair=-1;
    animation::RemoteState animation;
};
std::array<NetActor,kNetPeers> remote;
std::mutex netMutex;
std::array<NetInput,kNetPeers> netInputs{};
NetState netLocal{};
NetHints netLocalHints=kEmptyHints;
constexpr int32_t kUnknownCheckpoint=INT32_MIN;
int32_t netLocalCheckpoint=kUnknownCheckpoint,netHostCheckpoint=kUnknownCheckpoint; // netMutex
static_assert(kNetworkCombatWords==combat::kWords);
combat::Packet netLocalCombat{};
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
std::atomic<bool> joinLoadHook{false},joinResolveHook{false};
std::atomic<unsigned> joinResolvePlacements{0},returnResolvePlacements{0};
std::atomic<int32_t> joinWarpTargetEntity{-1},joinLastMimicEntity{-1};
std::atomic<unsigned> joinMimicRequests{0},joinMimicNativeMatches{0},joinMimicFallbacks{0};
std::atomic<int32_t> joinLoadToken{0},joinLoadPlacedToken{0},joinErrorMm{-1};
std::mutex joinLandingMutex;
Pose joinLoadLanding{},joinMimicReference{};
// Client-only return anchor: independent of network snapshots and transport resets.
// State: 0 idle, 1 awaiting capture, 2 isolated, 3 return queued, 4 native load,
// 5 restart required (guest world memory must never reach the personal save).
std::mutex clientReturnMutex,clientReturnLandingMutex;
std::atomic<int32_t> clientReturnStage{0};
std::atomic<int32_t> clientPersonalCheckpoint{kUnknownCheckpoint},clientSessionCheckpoint{kUnknownCheckpoint};
std::atomic<unsigned> clientCheckpointWrites{0};
std::atomic<uint32_t> clientReturnMap{0};
std::atomic<const char*> clientReturnStatus{"inativo"};
Pose clientReturnPose{};
std::atomic<bool> clientReturnLoadPlaced{false};
Clock::time_point clientReturnSince{},clientReturnReadySince{};
unsigned clientReturnCorrections=0;
uintptr_t clientReturnReadyActor=0;
std::atomic<unsigned> joinLoadPlacements{0},joinPositionRetries{0};
std::array<std::atomic<int32_t>,3> joinTargetMm{},joinActualMm{};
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
auto& netLocalRole=invasion::localRole;
std::atomic<bool> invasionRosterBlocked{false},offlineInvaderPresent{false},bonfireRestHook{false};
std::atomic<unsigned> bonfireRestDenied{0},bonfireRemoteDenied{0};
bool InvasionRestBlocked(){
    return invasion::RestBlocked(netEnabled.load()?netLocalRole.load():invasion::Role::Offline,
        invasionRosterBlocked.load()?1u:0u,offlineInvaderPresent.load());
}
// Exact Switch 1.0.0 case 0x36 call to native body getter, before recovery
// and world reset. Return the denied native type ONLY at this call site.
uint32_t BonfireRestBody(uintptr_t actor){
    const auto& rt=GetRuntime();
    const auto nativeBody=Call<uint32_t>(rt,0x2d32c0,actor);
    const bool blocked=InvasionRestBlocked();
    if(blocked)++bonfireRestDenied;
    return invasion::RestBody(nativeBody,blocked);
}
std::array<std::atomic<invasion::Role>,kNetPeers> netPeerRole{};
const char* spawnFailure="nenhum"; // guest frame thread only
// The runtime log is unbuffered; the last begin without a matching end identifies the failing stage.
void Trace(const char* stage) { LOGI("PlayerMimic", "%s", stage); }

uintptr_t Root(const Runtime& runtime, uint64_t offset) {
    uintptr_t value;
    memcpy(&value, reinterpret_cast<const void*>(runtime.main.Addr(offset)), sizeof(value));
    return value;
}


 // Switch 1.0.0 EMEVD DisplayBanner -> main+0x580e58.
 // JNI only submits a bounded request; the guest frame hook owns the native call.
constexpr uint64_t kVictoryBannerFn=0x580e58,kVictoryUiRoot=0x2309678;
std::mutex victoryBannerMutex;
int32_t victoryBannerSequence=0,victoryBannerId=0,victoryBannerState=-1;
Clock::time_point victoryBannerDeadline{},victoryBannerHold{};
bool VictoryBannerBlocksReturn(){
    std::lock_guard lock(victoryBannerMutex);
    const auto now=Clock::now();
    return (victoryBannerState==0&&now<victoryBannerDeadline)||now<victoryBannerHold;
}
void TickVictoryBanner(const Runtime& rt){
    std::lock_guard lock(victoryBannerMutex);
    if(victoryBannerState!=0)return;
    const auto now=Clock::now();
    if(now>=victoryBannerDeadline){
        victoryBannerState=-1;
        LOGW("VictoryBanner","native UI unavailable; request expired");
        return;
    }
    if(rt.main_nso.build_id_hex!=player_reader::kSwitch100BuildId||
       !TextTarget(rt,rt.main.Addr(kVictoryBannerFn))){
        victoryBannerState=-1;return;
    }
    if(joinWarpActive.load()||clientReturnStage.load()==4)return;
    Heap heap;
    const auto live=ReadLivePlayerTable(rt,heap);
    if(!live||!heap.Contains(live.manager,0x548)||heap.Read<int32_t>(live.manager+0x544)!=0)return;
    const auto ui=Root(rt,kVictoryUiRoot);
    if(!heap.Contains(ui,0x11a8)||!heap.Contains(heap.Read<uintptr_t>(ui+0xab0),0x28))return;
    // Native routine would close a modal if this predicate is false.
    uint8_t modal=0;
    memcpy(&modal,reinterpret_cast<const void*>(rt.main.Addr(0x23050f8)),1);
    if(modal||heap.Read<int32_t>(ui+0x74)!=0)return;
    const auto head=heap.Read<int32_t>(ui+0xfd0),tail=heap.Read<int32_t>(ui+0xfd4);
    if(head<0||head>=18||tail<0||tail>=18||head!=tail)return;
    for(int i=0;i<18;++i)if(heap.Read<int32_t>(ui+0xf88+4*i)!=0)return;
    const auto id=victoryBannerId;
    const auto result=Call<uint64_t>(rt,kVictoryBannerFn,id);
    victoryBannerState=result==1?1:-1;
    if(victoryBannerState==1)victoryBannerHold=now+std::chrono::milliseconds(4500);
    LOGI("VictoryBanner","native banner %d queued=%d",id,int(victoryBannerState==1));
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

bool OwnsCombatProfile(const Heap& heap,const World& world,const Instance& actor) {
    return actor.profileIndex>=0&&actor.profileIndex<5&&world.manager==actor.manager&&
        world.profiles==actor.profileBase&&world.flags==actor.flags&&
        heap.Contains(world.dataManager,0xd0)&&heap.Contains(world.flags,5,1)&&
        heap.Contains(world.profiles,5*kProfileStride)&&
        actor.profile==world.profiles+size_t(actor.profileIndex)*kProfileStride&&
        actor.profile!=heap.Read<uintptr_t>(world.dataManager+0x10)&&
        actor.profile!=heap.Read<uintptr_t>(world.local+0x508)&&
        heap.Read<uint8_t>(actor.flags+actor.profileIndex)==1&&
        heap.Read<int32_t>(actor.profile+0x10)==actor.key;
}
void ApplyCombat(const Heap& heap,const World& world,Instance& actor,const combat::Packet& packet) {
    combat::Stats stats{};
    if(!combat::GetStats(packet,stats)||!OwnsCombatProfile(heap,world,actor))return;
    if(combat::ReadStats(heap,actor.profile)==stats)return;
    actor.setCombat=true;
    combat::WriteStats(actor.profile,stats);
    ++combat::statWrites;
}
void ReleaseProfile(const Runtime& runtime, const Heap& heap, const World& world, const Instance& actor) {
    if (!world.manager||!world.local||!world.dataManager||actor.profileIndex<0||actor.profileIndex>=5||
        !heap.Contains(actor.profile,kProfileStride)||actor.profile!=world.profiles+size_t(actor.profileIndex)*kProfileStride||
        actor.profile==heap.Read<uintptr_t>(world.local+0x508)||actor.profile==heap.Read<uintptr_t>(world.dataManager+0x10)||
        world.profiles != actor.profileBase || world.flags != actor.flags ||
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
    if(actor.setCombat&&OwnsCombatProfile(heap,world,actor))combat::WriteStats(actor.profile,actor.savedCombat);
    Call(runtime, kReleaseProfile, actor.profileIndex);
    Write(actor.profile + 0x10, actor.savedKey);
    Write(actor.profile + 0xa4, actor.savedBody);
    Write(world.dataManager + 0xc8 + actor.profileIndex, actor.savedProfileState);
}

bool RemoveActor(const Runtime& rt,const Heap& heap,const World& w,Instance& a,bool offline){
    const auto target=w.Slot(heap,a.slot);
    if(a.manager!=w.manager||a.slot==0||target!=a.entity||target==w.local||
        a.profile==heap.Read<uintptr_t>(w.local+0x508)||!heap.Contains(target,0x510)||
        heap.Read<int32_t>(target+0x500)!=a.key||heap.Read<uintptr_t>(target+0x508)!=a.profile)return false;
    if(offline)combat::SuspendOffline();
    Call(rt,kRemove,w.manager,target);
    if(w.Slot(heap,a.slot)==target)return false;
    combat::authority::ClearTerminal(target);
    if(offline){death::ClearDeath(-1);animation::ClearAnimation();}
    ReleaseProfile(rt,heap,w,a);a={};
    if(offline){hasInstance=false;offlineInvaderPresent=false;}
    return true;
}
bool Remove(const Runtime& rt,const Heap& heap,const World& w){return RemoveActor(rt,heap,w,active,true);}

void Spawn(const Runtime& runtime, const Heap& heap, const World& world, const MimicSource& source,Instance& destination=active,int32_t key=kCharacterKey,bool offline=true,const NetState* snapshot=nullptr,const combat::Packet* combatSnapshot=nullptr,invasion::Role role=invasion::Role::Offline) {
    const int32_t body=invasion::EffectiveBody(role,*source.bodyType);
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
    actor.role=role;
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
    actor.savedCombat = combat::ReadStats(heap,actor.profile);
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
    Write(actor.profile + 0xa4, body);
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
    // Offline mirror uses the same packet schema and native calculation as
    // remote peers, but samples directly from the local character.
    combat::Packet offlineCombat{};
    if(offline){
        offlineCombat=combat::ReadLocal(runtime,heap,world.local,heap.Read<uintptr_t>(world.local+0x508));
        ApplyCombat(heap,world,actor,offlineCombat);
    }else if(combatSnapshot)ApplyCombat(heap,world,actor,*combatSnapshot);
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
    actor.entity = Call<uintptr_t>(runtime, kCreate, world.manager + 0x30, body,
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
    combat::authority::ClearTerminal(actor.entity);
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
    Write(actor.entity + 0xac, body);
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
    if(offline)offlineInvaderPresent=destination.role==invasion::Role::Invader;
    if(offline){
        destination.spawnCombat=offlineCombat;
        combat::BindOffline(destination.entity,destination.profile,offlineCombat,destination.spawned,destination.manager,destination.slot,destination.role,destination.key);
    }
    destination.observations = 0;
    destination.local = world.local;
    destination.map = *source.mapId;
    destination.lastBody = body;
    if(role==invasion::Role::Invader) LOGI("PlayerMimic", "invader visual probe: requested=%d entity=%d profile=%d (team unverified)",body,heap.Read<int32_t>(actor.entity+0xac),heap.Read<int32_t>(actor.profile+0xa4));
    destination.lastEquipment = heap.Read<std::array<int32_t, 19>>(localEquip + 8);
    destination.haveEquipment = true;
    if(offline){
        animation::ResetLocalDiagnostics();
    }
    const auto finalHP = heap.Read<std::array<int32_t, 2>>(actor.entity + 0x388);
    LOGI("PlayerMimic", "10 spawn registered: slot=%zu key=%d hp=%d/%d graphics=%08x",
         slot, key, finalHP[0], finalHP[1], heap.Read<uint32_t>(actor.entity + 0x138));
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
    const auto sourceBody=heap.Read<int32_t>(world.local+0xac);
    if (!invasion::SourceBodyValid(sourceBody)) return;
    const auto body=invasion::EffectiveBody(active.role,sourceBody);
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
void TickOfflineBot(const Runtime& runtime,const Heap& heap,const World& world) {
    const auto now=Clock::now();
    if(active.spawned==Clock::time_point{})return;
    if(heap.Read<int32_t>(active.entity+0x388)<=0||combat::authority::MarkedTerminal(heap,active.entity)||active.death.since!=Clock::time_point{}){
        if(active.death.since==Clock::time_point{}){
            active.death.since=now;
            animation::ClearAnimation();
            animation::ResetLocalHistory(active.animation,true);
            LOGI("PlayerMimic","offline death begin key=%d",active.key);
        }
        // Keep the native actor registered until its one-shot finishes.
        // The regular attack replay and state updates are terminally stopped.
        status=active.death.completed?"bot offline · morte concluída · aguardando despawn":"bot offline · animação de morte";
        if(death::TickDeath(runtime,heap,world.local,active.entity,active.death,now)){
            wanted=false;
            const bool played=active.death.completed;
            const bool removed=Remove(runtime,heap,world);
            pending=!removed;
            status=removed?(played?"bot offline · morte concluída":"bot offline · retirada após ciclo de morte"):"bot offline · retirada pendente";
        }
        return;
    }
    if(now-active.spawned<std::chrono::milliseconds(500))return;
    const bool attacks=replayBotAttacks.load();
    if(active.following!=attacks){
        active.following=attacks;
        animation::ClearAnimation();
        animation::ResetLocalHistory(active.animation,true);
    }
    // Refresh only the bot binding lifetime, never the player's attributes.
    // The imported inventory has no native index, so retain the bot's own
    // spawn-time durability packet for the verified combat resolver.
    if(now>=active.nextCombat){
        active.nextCombat=now+std::chrono::milliseconds(100);
        combat::BindOffline(active.entity,active.profile,active.spawnCombat,now,active.manager,active.slot,active.role,active.key);
    }
    // Remember the live base clip so death observation cannot confuse it
    // with the subsequent native one-shot.
    active.death.priorId=death::CurrentBaseClip(heap,active.entity);
    if(attacks&&heap.Read<int32_t>(world.local+0x388)>0)
        animation::ReplayLocalAttacks(runtime,heap,world.local,active.entity,active.animation,active.spawned,now);
    else if(attacks)animation::ClearAnimation();
    // No pose, HP, equipment, effects or locomotion copying after spawn.
    if(now>=active.nextReport){
        active.nextReport=now+std::chrono::seconds(2);
        const auto hp=heap.Read<std::array<int32_t,2>>(active.entity+0x388);
        LOGI("PlayerMimic","offline bot key=%d hp=%d/%d attacks=%d",active.key,hp[0],hp[1],int(attacks));
    }
    status=attacks?"bot offline · repetir ataques ON":"bot offline · independente";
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
        combat::SuspendOffline();
        if (wanted && !active.entity) status = "aguardando mundo e tabela de jogadores";
        if (active.entity) { animation::ClearAnimation(); active.poses.clear(); active.desiredPose.reset(); active.nextPose={}; active.lastPoseFrame={}; animation::ResetLocalHistory(active.animation); active.worldValid=false; active.nextWorld={}; }
        return;
    }

    if (active.entity) {
        if (world.manager != active.manager || active.slot==0 || active.entity==world.local ||
            active.profile==heap.Read<uintptr_t>(world.local+0x508)||world.Slot(heap, active.slot) != active.entity ||
            heap.Read<int32_t>(active.entity + 0x500) != active.key ||
            heap.Read<uintptr_t>(active.entity + 0x508) != active.profile) {
            combat::SuspendOffline();
            animation::ClearAnimation();death::ClearDeath(-1);
            ReleaseProfile(runtime, heap, world, active);
            active = {};
            hasInstance = false;
            offlineInvaderPresent=false;
            wanted = false;
            pending = false;
            status = "entidade liberada pelo jogo";
        } else if (!wanted && pending) {
            const bool removed = Remove(runtime, heap, world);
            pending = false;
            status = removed ? "removido · vaga liberada" : "remoção sem confirmação";
        } else if (active.local != world.local) {
            animation::ClearAnimation();
            active.poses.clear();
            wanted=false;
            pending=false;
            const bool removed=Remove(runtime,heap,world);
            status=removed?"bot removido · mudança de jogador":"bot suspenso · entidade indisponível";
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
                    combat::SuspendOffline();
                    animation::ClearAnimation();
                    active.poses.clear(); active.desiredPose.reset(); active.nextPose={}; active.lastPoseFrame={}; animation::ResetLocalHistory(active.animation);
                    status="espelhamento suspenso · transição de mapa";
                    if (map && *map!=active.map) {
                        wanted=false;
                        const bool removed=Remove(runtime,heap,world);
                        status=removed?"removido · mudança de mapa":"espelhamento suspenso · mudança de mapa";
                    }
                }
            }
            if (active.entity && wanted && active.worldValid) TickOfflineBot(runtime,heap,world);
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
    if(wantedInvader && netEnabled.load()){status="teste invasor: saia da sessão P2P";return;}
    Spawn(runtime, heap, world, captured.source,active,kOfflineBotKey,true,nullptr,nullptr,wantedInvader?invasion::Role::Invader:invasion::Role::Offline);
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
    v.fill(-1);v[0]=int32_t(map);v[1]=hp[0];v[2]=hp[1];v[3]=invasion::SourceBody(heap,w.manager,w.local);
    for(int k=0;k<3;++k){if(std::abs(pose.position[k])>20000.f)return false;v[4+k]=int32_t(std::round(pose.position[k]*1000.f));}
    v[7]=int32_t(std::round(std::remainder(pose.rotation[1],6.28318530718f)*1000.f));
    animation::CaptureSnapshot(rt,heap,w.local,v,hints);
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
        a.profile&&a.profile!=heap.Read<uintptr_t>(w.local+0x508)&&
        w.Slot(heap,a.slot)==a.entity&&heap.Contains(a.entity,0xa00)&&
        heap.Read<int32_t>(a.entity+0x500)==a.key&&heap.Read<uintptr_t>(a.entity+0x508)==a.profile;
}
void RetireRemote(const Runtime& rt,const Heap& heap,const World& w,size_t index,NetActor& n){
    auto& a=n.actor;
    combat::Suspend(index);
    animation::SuspendRemote(index);
    death::ClearDeath(int(index));
    if(a.entity){
        if(!w.manager)return;
        if(a.entity==w.local||a.profile==heap.Read<uintptr_t>(w.local+0x508)){a={};}
        else if(Owned(heap,w,a)){if(!RemoveActor(rt,heap,w,a,false))return;}
        else if(a.manager==w.manager&&w.Slot(heap,a.slot)==a.entity)return;
        else if(a.manager==w.manager)ReleaseProfile(rt,heap,w,a);
    }
    animation::DetachRemote(index);
    const auto generation=n.generation;
    auto retained=animation::PreserveOnRetirement(n.animation);
    n=NetActor{};
    n.generation=generation;
    n.animation=std::move(retained);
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
    const auto body=invasion::EffectiveBody(a.role,v[3]);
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
    if(n.appearance&&requested==n.gear&&selectors==n.selectors&&looks==n.appearanceWords&&n.hair==v[110]&&a.lastBody==body)return;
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
    Write(a.profile+0xa4,body);
    if(!Call<int>(rt,kImportEquipment,a.profile,target.data())){Write(a.profile+0xa4,oldBody);return;}
    if(NetLooks(v)){
        alignas(16) FaceData face{};memcpy(face.data(),v.data()+75,face.size());
        Call(rt,kCopyFace,a.profile,face.data());
    }
    if(v[110]>=0){Write(a.profile+0x145,uint8_t(v[110]&255));if((v[110]>>8)!=255)Write(a.profile+0x146,uint8_t(v[110]>>8));}
    Write(a.profile+0x2e8,selectors);
    Call(rt,kCopyActorEquipment,eq,a.profile);Write(a.entity+0xac,body);
    arch::GuestCall<void>(reinterpret_cast<const void*>(refresh),a.entity);
    n.gear=requested;n.selectors=selectors;n.appearanceWords=looks;n.hair=v[110];n.appearance=true;a.lastBody=body;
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
// World V3 proved that a uniquely validated ready=0 block may hold live objects.
std::optional<PropBlock> ReadLiveBlock(const Runtime& rt,const Heap& heap,uint32_t map);
// Do not assume the native script ID table is sorted. Validate uniqueness,
// handle/block/index and the actual object's VTable for the live path.
uintptr_t FindLiveMapObject(const Runtime& rt,const Heap& heap,const PropBlock& block,int32_t id){
    if(id<=0||!heap.Contains(block.block,0x168)||heap.Read<int32_t>(block.block+0x48)!=block.count||
       heap.Read<uintptr_t>(block.block+0x50)!=block.data||
       block.count<=0||block.count>world_sync::kMaxMapObjects||
       !heap.Contains(block.data,size_t(block.count)*0x110))return 0;
    const int count=heap.Read<int32_t>(block.block+0x78);
    const auto entries=heap.Read<uintptr_t>(block.block+0x80);
    if(count<=0||count>world_sync::kMaxMapObjects||!heap.Contains(entries,size_t(count)*8,4))return 0;
    uintptr_t match=0;uint32_t matchedHandle=0;
    for(int i=0;i<count;++i){
        const auto e=entries+size_t(i)*8;
        if(heap.Read<int32_t>(e)!=id)continue;
        if(match)return 0;
        const auto handle=heap.Read<uint32_t>(e+4);
        const auto ix=handle&0xfffff;
        if(ix>=unsigned(block.count)||!world_sync::ValidObjectHandle(handle,block.index,ix))return 0;
        const auto object=block.data+size_t(ix)*0x110;
        if(heap.Read<uintptr_t>(object)!=rt.main.Addr(world_sync::kObjectVtable)||heap.Read<uint32_t>(object+8)!=handle)return 0;
        match=object;matchedHandle=handle;
    }
    if(match)for(int i=0;i<count;++i){
        const auto e=entries+size_t(i)*8;
        if(heap.Read<uint32_t>(e+4)==matchedHandle&&heap.Read<int32_t>(e)!=id)return 0;
    }
    return match;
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
            const auto block=ReadLiveBlock(rt,heap,kBurghMap);
            const auto object=block?FindLiveMapObject(rt,heap,*block,kGateObject):0;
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
    const bool hasTarget=enabled&&!hosting&&world_isolation::NativeWorldWritesAuthorized()&&command.revision>0&&now-command.received<=std::chrono::seconds(6);
    if(!hosting&&!hasTarget&&!gateOverrideActive.load())return;

    const auto block=ReadLiveBlock(rt,heap,*map);
    const auto object=block?FindLiveMapObject(rt,heap,*block,kGateObject):0;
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
    const auto lever=FindLiveMapObject(rt,heap,*block,kGateLever);
    const auto activation=FindGateActivation(rt,heap,lever);
    const auto setLever=[&](bool enable){
        const uint64_t target=enable?0x137050:0x1370d8;
        const auto event=Root(rt,0x22bed90);
        if(!activation||!heap.Contains(event,0x10)||!TextTarget(rt,rt.main.Addr(target)))return false;
        return (Call<uint32_t>(rt,target,event,kGateLever,-1,UINT32_MAX)&1)!=0;
    };
    const auto apply=[&](int animation,bool end,float elapsed){
        if(!TextTarget(rt,rt.main.Addr(kObjectAnimation))||!TextTarget(rt,rt.main.Addr(0x3d0f30))||
           !TextTarget(rt,rt.main.Addr(kObjectTime))||
           !world_isolation::NativeWorldWritesAuthorized()||
           !TextTarget(rt,rt.main.Addr(world_isolation::kResourceAvailable))||
           !(Call<uint32_t>(rt,world_isolation::kResourceAvailable,pool,animation)&1u))return false;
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
    if(InvasionRestBlocked()&&resetPending.exchange(0))++bonfireRemoteDenied;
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
                if(InvasionRestBlocked()){++bonfireRemoteDenied;return stage>0;}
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
// Validate a candidate EMEVD character ID against the original character
// resolver. A profile key is not automatically a map entity ID.
int32_t HostWarpEntity(const Runtime& rt,const Heap& heap,const World& w,const NetInput& host,uint32_t map,Pose& pose){
    const auto& n=remote[0];const auto& a=n.actor;
    if(netHosting.load()||n.generation!=host.generation||a.map!=map||
       !Owned(heap,w,a)||a.spawned==Clock::time_point{}||
       heap.Read<int32_t>(a.entity+0x388)<=0||!ReadPose(heap,a.entity,pose)||
       !TextTarget(rt,rt.main.Addr(0x12381c)))return -1;
    const auto event=Root(rt,world_sync::kWarpEventContext);
    if(!heap.Contains(event,0x10))return -1;
    const std::array<int32_t,3> ids{10000+int32_t(a.slot),a.key,heap.Read<int32_t>(a.entity+0xb4)};
    for(const auto id:ids){
        if(id<=10000)continue;
        if(Call<uintptr_t>(rt,0x12381c,event,id,uintptr_t(0),static_cast<uint32_t*>(nullptr))==a.entity)
            return id;
    }
    return -1;
}
// The native WarpPlayer resolver looks up a static map record (type 4),
// not a runtime actor. Expose the host's validated landing as a virtual
// destination only for our own transition. Keep the same immutable pose
// throughout loading so the avatar and streaming region agree; the final
// live-host correction remains a separate, collision-checked operation.
bool ResolveOwnedWarpLanding(uint32_t map,Pose& landing,bool& returning,int32_t& token){
    returning=false;token=0;
    if(clientReturnStage.load()==4&&map==clientReturnMap.load()){
        std::lock_guard lock(clientReturnLandingMutex);
        if(clientReturnStage.load()!=4||map!=clientReturnMap.load())return false;
        landing=clientReturnPose;returning=true;return true;
    }
    const int32_t admission=joinLoadToken.load();
    if(!joinWarpActive.load()||!netEnabled.load()||admission<=0||map!=joinSpawnTo.load())return false;
    std::lock_guard lock(joinLandingMutex);
    if(!joinWarpActive.load()||!netEnabled.load()||joinLoadToken.load()!=admission||map!=joinSpawnTo.load())return false;
    landing=joinLoadLanding;token=admission;return true;
}
// main+34f1ec resolves the destination into two 16-byte vectors; only
// loader call sites in main+6c0cec are intercepted. Ordinary game warps
// and unrelated explicit native entity IDs always use the original resolver.
bool JoinResolveDestination(uintptr_t manager,void* position,void* rotation,
                            uint64_t mode,int32_t entity,const uint32_t* map){
    const auto& rt=GetRuntime();
    if(joinResolveHook.load()&&mode==1&&map&&position&&rotation){
        Pose landing{};bool returning=false;int32_t token=0;
        if(ResolveOwnedWarpLanding(*map,landing,returning,token)&&
           entity==(returning?-1:joinWarpTargetEntity.load())){
            if(!returning&&entity!=-1){
                alignas(16) std::array<float,4> nativePos{},nativeRot{};
                const bool native=Call<bool>(rt,0x34f1ec,manager,nativePos.data(),nativeRot.data(),mode,entity,map);
                Pose mimic{};
                {std::lock_guard lock(joinLandingMutex);mimic=joinMimicReference;}
                float actorError=0.f,landingError=0.f;
                bool finite=true;
                for(size_t i=0;i<3;++i){
                    finite=finite&&std::isfinite(nativePos[i])&&std::isfinite(nativeRot[i]);
                    const float a=nativePos[i]-mimic.position[i],b=nativePos[i]-landing.position[i];
                    actorError+=a*a;landingError+=b*b;
                }
                if(native&&finite&&actorError<=.75f*.75f)++joinMimicNativeMatches;
                // A native result must also be near the collision-checked
                // landing. Never spawn inside the host or at a static fallback.
                if(!(native&&finite&&landingError<=.20f*.20f))++joinMimicFallbacks;
                LOGI("PlayerMimic","warp mimic id=%d native=%d actorError=%.3f landingError=%.3f",
                     entity,int(native),actorError,landingError);
            }
            memcpy(position,landing.position.data(),sizeof(landing.position));
            memcpy(rotation,landing.rotation.data(),sizeof(landing.rotation));
            if(returning)++returnResolvePlacements;else ++joinResolvePlacements;
            return true;
        }
    }
    return Call<bool>(rt,0x34f1ec,manager,position,rotation,mode,entity,map);
}
// Preserve the same anchor on subsequent native placement passes; the
// original routine applies the pose to both player and streaming region.
void JoinLoadPlacement(uintptr_t load){
    const auto& rt=GetRuntime();
    Heap heap;
    if(heap.Contains(load,0x68)&&
       TextTarget(rt,rt.main.Addr(0x35db6c))&&TextTarget(rt,rt.main.Addr(0x35db98))){
        Pose landing{};bool returning=false;int32_t token=0;
        if(ResolveOwnedWarpLanding(heap.Read<uint32_t>(load+0x54),landing,returning,token)&&
           heap.Read<int32_t>(load+0x50)==(returning?-1:joinWarpTargetEntity.load())){
            alignas(16) auto pos=landing.position;
            alignas(16) auto rot=landing.rotation;
            Call(rt,0x35db6c,pos.data());
            Call(rt,0x35db98,rot.data());
            if(returning)clientReturnLoadPlaced=true;
            else if(joinLoadPlacedToken.exchange(token)!=token)++joinLoadPlacements;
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
// All reads, native warp requests and final placement occur on the guest
// frame thread; the JNI lobby thread only changes the lifecycle state.
// Native SetPlayerRespawnPoint stores the checkpoint at event gate +b14;
// save serialization reads the same field. -1 is a genuine unset checkpoint.
bool ValidCheckpoint(int32_t id){
    return id==-1||(id>=1000000&&id<2000000);
}
int32_t ReadCheckpoint(const Runtime& rt,const Heap& heap){
    const auto ctx=Root(rt,world_sync::kEventGate);
    if(!heap.Contains(ctx,0xb18))return kUnknownCheckpoint;
    const auto id=heap.Read<int32_t>(ctx+0xb14);
    return ValidCheckpoint(id)?id:kUnknownCheckpoint;
}
bool SetCheckpoint(const Runtime& rt,const Heap& heap,int32_t id){
    if(!ValidCheckpoint(id)||ReadCheckpoint(rt,heap)==kUnknownCheckpoint||
       !TextTarget(rt,rt.main.Addr(0x35cab4)))return false;
    if(ReadCheckpoint(rt,heap)!=id)Call(rt,0x35cab4,id);
    return ReadCheckpoint(rt,heap)==id;
}
void SyncAdmissionCheckpoint(const Runtime& rt,const Heap& heap,const World& w,
                             const NetInput& host,int32_t checkpoint,Clock::time_point now,bool afterWarp=false){
    if(!netEnabled.load()||netHosting.load()||host.role!=invasion::Role::Host||
       host.generation<=0||now-host.at>std::chrono::milliseconds(350))return;
    std::unique_lock lock(clientReturnMutex,std::try_to_lock);
    if(!lock||clientReturnStage.load()!=2||hle::fs::TemporarySavePath().empty())return;
    const auto ctx=Root(rt,world_sync::kEventGate);
    if(!heap.Contains(ctx,0xd2a)||heap.Read<uint8_t>(ctx+9)||
       heap.Read<uint32_t>(ctx+0xc)!=0xffffffffu||heap.Read<uint8_t>(ctx+0xd20)||heap.Read<uint8_t>(ctx+0xd29)||
       !heap.Contains(w.manager,0x548)||heap.Read<int32_t>(w.manager+0x544)!=0||
       !heap.Contains(w.local,0x510)||w.Slot(heap,0)!=w.local||
       heap.Read<uintptr_t>(w.local)!=rt.main.Addr(kPlayerVtable)||heap.Read<int32_t>(w.local+0x388)<=0)return;
    const int32_t previous=clientSessionCheckpoint.load();
    if(!afterWarp&&previous!=kUnknownCheckpoint)return;
    const int32_t target=previous==kUnknownCheckpoint?checkpoint:previous;
    if(!ValidCheckpoint(target))return;
    if(SetCheckpoint(rt,heap,target)){
        clientSessionCheckpoint=target;++clientCheckpointWrites;
        LOGI("PlayerMimic","session checkpoint host=%d personal=%d afterWarp=%d",target,clientPersonalCheckpoint.load(),int(afterWarp));
    }
}
void TickClientReturn(const Runtime& rt){
    if(clientReturnStage.load()==0||clientReturnStage.load()==2||clientReturnStage.load()==5)return;
    std::unique_lock lock(clientReturnMutex,std::try_to_lock);
    if(!lock)return;
    const int stage=clientReturnStage.load();
    if(stage==0||stage==2||stage==5)return;
    if(stage==3&&(VictoryBannerBlocksReturn()||rewards::BlocksReturn()))return;
    const auto now=Clock::now();
    const auto finish=[&](const char* why){
        clientReturnStatus=why;clientReturnReadySince={};clientReturnReadyActor=0;
        clientReturnStage=hle::fs::TemporarySavePath().empty()?0:5;
        LOGI("PlayerMimic","client return map=%08x: %s; stage=%d",clientReturnMap.load(),why,clientReturnStage.load());
    };
    if(stage>=3){
        if(clientReturnSince==Clock::time_point{})clientReturnSince=now;
        if(now-clientReturnSince>std::chrono::seconds(75)){
            finish("retorno: tempo limite sem confirmação");return;
        }
    }
    // Let the normal admission and replica cleanup finish before a new load,
    // but do not block future room admission forever on a stale replica count.
    if(stage==3&&(netEnabled.load()||joinWarpActive.load()||netCount.load())){
        clientReturnStatus="retorno: aguardando encerramento da sessão";return;
    }
    Heap heap;const auto w=ReadWorld(rt,heap);
    const auto map=w.manager?player_reader::ReadMimicMap(rt,heap.base,heap.size):std::optional<uint32_t>{};
    const auto ctx=Root(rt,world_sync::kEventGate);
    Pose actual{};
    const bool ready=map&&w.manager&&heap.Contains(w.manager,0x548)&&
        heap.Read<int32_t>(w.manager+0x544)==0&&heap.Contains(w.local,0x7e0)&&
        w.Slot(heap,0)==w.local&&heap.Read<uintptr_t>(w.local)==rt.main.Addr(kPlayerVtable)&&
        heap.Read<int32_t>(w.local+0x388)>0&&ReadPose(heap,w.local,actual)&&
        heap.Contains(ctx,0xd2a)&&heap.Read<uint8_t>(ctx+9)==0&&
        heap.Read<uint32_t>(ctx+0xc)==0xffffffffu&&!heap.Read<uint8_t>(ctx+0xd20)&&
        !heap.Read<uint8_t>(ctx+0xd29);
    if(stage==1){
        if(!ready)return;
        if(!world_sync::SupportedJoinWarpMap(*map)){
            finish("retorno indisponível: mapa original não suportado");return;
        }
        const auto personalCheckpoint=ReadCheckpoint(rt,heap);
        if(personalCheckpoint==kUnknownCheckpoint){finish("entrada bloqueada: fogueira pessoal indisponível");return;}
        if(!hle::fs::BeginTemporarySave()){
            finish("entrada bloqueada: falha ao preparar save temporário");return;
        }
        clientPersonalCheckpoint=personalCheckpoint;clientSessionCheckpoint=kUnknownCheckpoint;
        {std::lock_guard poseLock(clientReturnLandingMutex);clientReturnPose=actual;}
        clientReturnMap=*map;clientReturnStatus="origem registrada; save temporário ativo";clientReturnStage=2;
        LOGI("PlayerMimic","client return captured map=%08x xyz=%.3f %.3f %.3f",
             *map,actual.position[0],actual.position[1],actual.position[2]);
        return;
    }
    if(!ready){
        // A defeated or unloaded client cannot reliably execute a living
        // actor warp. The isolated process reload still restores the
        // personal save, without waiting for a respawn in the visited world.
        if(stage>=3&&((w.local&&heap.Contains(w.local,0x510)&&heap.Read<int32_t>(w.local+0x388)<=0)||
           now-clientReturnSince>std::chrono::seconds(12))){
            finish("retorno: recarga do save pessoal sem warp");return;
        }
        clientReturnReadySince={};clientReturnReadyActor=0;
        clientReturnStatus="retorno: aguardando mapa e jogador estáveis";return;
    }
    Pose anchor;
    {std::lock_guard poseLock(clientReturnLandingMutex);anchor=clientReturnPose;}
    const auto destination=clientReturnMap.load();
    if(stage==3){
        if(!SetCheckpoint(rt,heap,clientPersonalCheckpoint.load())){clientReturnStatus="retorno: aguardando fogueira pessoal";return;}
        // No load is necessary if the player never left the original spot.
        if(*map==destination&&JoinDistanceSquared(actual.position,anchor.position)<=.10f*.10f){
            if(JoinSetLocalPose(rt,heap,w,anchor.position,anchor.rotation))finish("retorno confirmado na origem");
            return;
        }
        if(!joinLoadHook.load()){finish("retorno indisponível: hook de colocação nativa");return;}
        if(!JoinWarpContext(rt,heap,w)){clientReturnStatus=joinWarpGate.load();return;}
        clientReturnLoadPlaced=false;clientReturnReadySince={};clientReturnReadyActor=0;clientReturnCorrections=0;
        clientReturnStage=4;clientReturnStatus="retorno: warp nativo solicitado";
        const auto event=Root(rt,world_sync::kWarpEventContext);
        Call<uint64_t>(rt,world_sync::kWarpCandidate,heap.Read<uintptr_t>(event+8),
            int32_t(destination>>24),uint32_t((destination>>16)&255),uint32_t(0),uint32_t(0),int32_t(-1));
        return;
    }
    // Require the loader to have consumed our exact pose, not a default
    // spawn or a stale local transform from the map we just left.
    if(stage!=4||*map!=destination||!clientReturnLoadPlaced.load()){
        clientReturnReadySince={};clientReturnReadyActor=0;return;
    }
    if(clientReturnReadyActor!=w.local||clientReturnReadySince==Clock::time_point{}){
        clientReturnReadyActor=w.local;clientReturnReadySince=now;return;
    }
    if(now-clientReturnReadySince<std::chrono::milliseconds(650))return;
    if(JoinDistanceSquared(actual.position,anchor.position)<=.35f*.35f){
        if(!SetCheckpoint(rt,heap,clientPersonalCheckpoint.load()))return;
        finish("retorno confirmado na origem");return;
    }
    if(clientReturnCorrections<2&&JoinSetLocalPose(rt,heap,w,anchor.position,anchor.rotation)){
        ++clientReturnCorrections;clientReturnReadySince=now;
        clientReturnStatus="retorno: verificando posição final";
    }else finish("retorno: posição final não confirmada");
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
        warping=0;joinLoadToken=0;joinWarpActive=false;joinWarpTargetEntity=-1;readySince={};readyActor=0;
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
    Pose mimicReference{};
    int32_t mimicTarget=-1;
    std::optional<join_landing::Point> warpLanding=hint;
    if(*map==destination&&joinResolveHook.load()&&joinLoadHook.load()&&
       world_sync::SupportedJoinWarpMap(destination)){
        mimicTarget=HostWarpEntity(rt,heap,w,host,destination,mimicReference);
        if(mimicTarget<0&&now-waitingSince<std::chrono::seconds(2)){
            // Let TickNetwork register the first peer before testing the
            // real character ID; do not consume the admission prematurely.
            joinSpawnStatus="warp: aguardando registro nativo do mimic host";return;
        }
        if(mimicTarget>=0){
            if(auto checked=FindJoinLanding(rt,heap,live,hint))warpLanding=checked;
            if(!warpLanding)mimicTarget=-1;
        }
    }
    if(*map==destination&&mimicTarget<0){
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
    if(!warpLanding){joinSpawnStatus="warp: aguardando ponto seguro validado pelo host";return;}
    if(!joinLoadHook.load()){joinSpawnStatus="warp: colocação nativa indisponível";return;}
    if(!JoinWarpContext(rt,heap,w)){joinSpawnStatus=joinWarpGate.load();return;}

    {
        std::lock_guard lock(joinLandingMutex);
        joinLoadLanding=live;joinLoadLanding.position=*warpLanding;joinMimicReference=mimicReference;
    }
    consumed=warping=token;warpSince=now;readySince={};readyActor=0;
    joinWarpTargetEntity=mimicTarget;
    joinLastMimicEntity=mimicTarget;
    if(mimicTarget>=0)++joinMimicRequests;
    joinLoadToken=token;joinWarpActive=true;++joinWarpRequests;pendingObserved=false;loaderObserved=false;
    joinSpawnStatus=mimicTarget>=0?"warp nativo solicitado ao mimic host":"warp solicitado ao ponto seguro; aguardando carregamento";
    const auto event=Root(rt,world_sync::kWarpEventContext);
    LOGI("PlayerMimic","join warp token=%d from=%08x to=%08x entity=%d landing=%.2f %.2f %.2f",
         token,*map,destination,mimicTarget,(*warpLanding)[0],(*warpLanding)[1],(*warpLanding)[2]);
    Call<uint64_t>(rt,world_sync::kWarpCandidate,heap.Read<uintptr_t>(event+8),
        int32_t(destination>>24),uint32_t((destination>>16)&255),uint32_t(0),uint32_t(0),mimicTarget);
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
        combat::Reset();
        NetInput host{};int32_t admission=0,checkpoint=kUnknownCheckpoint;
        {std::unique_lock lock(netMutex,std::try_to_lock);if(!lock)return;
         host=netInputs[0];checkpoint=netHostCheckpoint;admission=netEnabled.load()?joinSpawnToken:0;netLocalAt={};}
        map=w.manager?player_reader::ReadMimicMap(rt,heap.base,heap.size):std::optional<uint32_t>{};
        netMap=map.value_or(0);
        TickJoinSpawn(rt,heap,w,map,host,admission,now);
        if(!joinWarpActive.load()){
            Heap loadedHeap;const auto loaded=ReadWorld(rt,loadedHeap);
            if(map&&*map==joinSpawnTo.load())SyncAdmissionCheckpoint(rt,loadedHeap,loaded,host,checkpoint,now,true);
            lastWorld=0;nextMap={};nextSample={};
        }
        return;
    }
    if(!w.manager){for(size_t i=0;i<kNetPeers;++i)animation::DetachRemote(i);combat::Reset();map.reset();lastWorld=0;netMap=0;resetStage=-1;netSampleStatus="gerenciador local indisponível";std::unique_lock lock(netMutex,std::try_to_lock);if(lock)netLocalAt={};return;}
    if(lastWorld!=w.manager){for(size_t i=0;i<kNetPeers;++i)animation::DetachRemote(i);combat::Reset();lastWorld=w.manager;map.reset();nextMap={};}
    if(now>=nextMap){nextMap=now+std::chrono::milliseconds(100);map=player_reader::ReadMimicMap(rt,heap.base,heap.size);netMap=map.value_or(0);}
    bool enabled=netEnabled.load();
    if(!enabled||!map)combat::Reset();
    if(enabled&&map)ObserveWorld(rt,heap,w,*map,now);
    const bool resetting=enabled&&TickWorldReset(rt,heap,w,map,now);
    // Only the guest frame thread may mutate the current local player's HP.
    if(enabled&&map&&!resetting){
        for(const auto& hit:combat::TakePvp()){
            if(!netEnabled.load()||hit.map!=int32_t(*map)||now-hit.at>std::chrono::milliseconds(1500)||
               !heap.Contains(w.local,0x510)||heap.Read<uintptr_t>(w.local)!=rt.main.Addr(kPlayerVtable)){
                ++combat::pvpDiscarded;continue;
            }
            combat::Binding b{};
            {std::lock_guard lock(combat::combatMutex);b=combat::targets[size_t(hit.slot)];}
            if(b.generation!=hit.generation||b.map!=hit.map||!combat::authority::FreshBinding(b)||
               !combat::authority::Registered(rt,heap,b,w.manager,w.entries,w.local,false)||
               invasion::DecideHit(b.role,netLocalRole.load(),invasion::Target::Player,true,false)!=invasion::HitDecision::Authorize){
                ++combat::pvpDiscarded;continue;
            }
            const auto hp=heap.Read<std::array<int32_t,2>>(w.local+0x388);
            if(hp[0]<=0||hp[0]>hp[1]||hp[1]>10000000){++combat::pvpDiscarded;continue;}
            Call(rt,kSetHp,w.local,std::max(0,hp[0]-hit.damage));
            if(heap.Read<int32_t>(w.local+0x388)<hp[0])++combat::pvpApplied;
            else ++combat::pvpDiscarded;
        }
    }
    if(enabled&&now>=nextSample){
        if(nextSample==Clock::time_point{}||now-nextSample>kPoseInterval*3)nextSample=now;
        nextSample+=kPoseInterval;NetState v{};NetHints hints=kEmptyHints;
        if(!map)netSampleStatus="mapa local indisponível";
        const bool ok=map&&BuildNet(rt,heap,w,*map,v,hints);
        const auto attack=ok&&!resetting?combat::ReadLocal(rt,heap,w.local,heap.Read<uintptr_t>(w.local+0x508)):combat::Packet{};
        if(ok)PublishHostLanding(rt,heap,w,v,hints,now);
        std::unique_lock lock(netMutex,std::try_to_lock);if(lock){if(ok){netLocal=v;netLocalHints=hints;netLocalCombat=attack;netLocalCheckpoint=netHosting.load()?ReadCheckpoint(rt,heap):kUnknownCheckpoint;netLocalAt=now;}else netLocalAt={};}
    }
    // Do not create or reposition mimics while native world reconstruction is active.
    if(resetting){combat::Reset();return;}
    std::array<NetInput,kNetPeers> input{};
    int32_t admission=0,checkpoint=kUnknownCheckpoint;
    {std::unique_lock lock(netMutex,std::try_to_lock);if(!lock)return;input=netInputs;admission=joinSpawnToken;checkpoint=netHostCheckpoint;}
    if(enabled&&map)SyncAdmissionCheckpoint(rt,heap,w,input[0],checkpoint,now);
    const auto attemptsBefore=joinSpawnAttempts.load();
    if(enabled)TickJoinSpawn(rt,heap,w,map,input[0],admission,now);
    // A position request may change native world ownership. Re-read the
    // world on the next frame instead of using the pre-relocation pointers.
    if(joinWarpActive.load()||joinSpawnAttempts.load()!=attemptsBefore){combat::Reset();return;}
    TickWorldGate(rt,heap,w,map,now);
    unsigned count=0;
    for(size_t index=0;index<kNetPeers;++index){
        auto& n=remote[index];auto& a=n.actor;auto& in=input[index];auto& v=in.state;
        netPeerMap[index]=in.generation>0?uint32_t(v[0]):0;
        netPeerRole[index]=in.role;
        const bool sameSample=enabled&&in.generation>0&&now-in.at<std::chrono::milliseconds(1500)&&
            map&&uint32_t(v[0])==*map;
        const bool fresh=sameSample&&v[1]>0&&heap.Read<int32_t>(w.local+0x388)>0;
        const bool sameActor=enabled&&map&&Owned(heap,w,a)&&a.spawned!=Clock::time_point{}&&
            a.local==w.local&&a.map==*map&&(in.generation<=0||n.generation==in.generation);
        // A confirmed zero-HP snapshot is terminal for this instance, not an
        // ordinary stale/dead snapshot to be immediately removed or healed.
        const bool confirmedDeath=sameActor&&sameSample&&a.role==in.role&&v[1]==0;
        if(sameActor&&(confirmedDeath||a.death.since!=Clock::time_point{})){
            combat::Suspend(index);
            animation::SuspendRemote(index);
            if(a.death.since==Clock::time_point{}){
                a.death.since=now;
                death::ArmFatalTrace(heap,a.entity,a.slot);
                // Use the same native HP setter as a real character. Only
                // touch the validated replica, not the local character.
                // Only the replica is staged; the remote owner's zero HP
                // remains authoritative. Avoid turning off its graph early.
                if(heap.Read<int32_t>(a.entity+0x388)>1)Call(rt,kSetHp,a.entity,1);
                LOGI("PlayerMimic","remote death begin index=%zu generation=%d",index,n.generation);
            }
            netPeerStatus[index]=a.death.completed?"morte concluída · aguardando despawn":"animação de morte";
            if(!Owned(heap,w,a)){RetireRemote(rt,heap,w,index,n);continue;}
            const auto* deathSnapshot=confirmedDeath?&v:nullptr;
            if(death::TickDeath(rt,heap,w.local,a.entity,a.death,now,int(index),deathSnapshot,in.at)){
                const bool played=a.death.completed;
                RetireRemote(rt,heap,w,index,n);
                if(a.entity)++count;
                else netPeerStatus[index]=played?"morte concluída":"retirado após ciclo de morte";
            }else ++count;
            continue;
        }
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
            combat::Suspend(index);animation::SuspendRemote(index);++count;n.history.clear();n.lastPose={};continue;
        }
        if(a.entity&&(!Owned(heap,w,a)||a.spawned==Clock::time_point{}||!fresh||n.generation!=in.generation||a.role!=in.role||a.local!=w.local||a.map!=*map)){
            RetireRemote(rt,heap,w,index,n);if(a.entity){++count;continue;}
        }
        if(!fresh){combat::Suspend(index);continue;}
        if(a.entity){
            const auto fatalAt=combat::authority::TerminalAt(heap,a.entity);
            if(fatalAt!=Clock::time_point{}){
                // Await the victim's authoritative zero snapshot. A rejected
                // or lost receipt must not strand an otherwise living peer.
                if(now-fatalAt<std::chrono::milliseconds(1200)){animation::SuspendRemote(index);++count;continue;}
                combat::authority::ClearTerminal(a.entity);
            }
        }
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
            Spawn(rt,heap,w,source,a,key,false,&v,&in.combatAttack,in.role);
            netPeerStatus[index]=spawnFailure;
            if(!a.entity||a.spawned==Clock::time_point{}){
                LOGW("PlayerMimic","P2P spawn failed slot=%zu reason=%s",index,spawnFailure);
                if(a.entity)++count;
                continue;
            }
            ++netSpawnSuccess;
            animation::StartRemote(index,n.animation,n.generation!=in.generation);
            n.generation=in.generation;n.history.clear();n.appearance=false;
            LOGI("PlayerMimic","P2P spawn index=%zu generation=%d",index,n.generation);
        }
        ++count;
        if(!Owned(heap,w,a)||a.spawned==Clock::time_point{}||now-a.spawned<std::chrono::milliseconds(500)){combat::Suspend(index);continue;}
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
        const bool sampleDue=now>=a.nextSample;
        if(sampleDue){
            a.nextSample=now+kSampleInterval;std::array<int32_t,2> hp{v[1],v[2]};
            if(heap.Read<std::array<int32_t,2>>(a.profile+0x14)!=hp)Write(a.profile+0x14,hp);
            if(heap.Read<int32_t>(a.entity+0x38c)!=hp[1])Write(a.entity+0x38c,hp[1]);
            if(heap.Read<int32_t>(a.entity+0x388)!=hp[0])Call(rt,kSetHp,a.entity,hp[0]);
        }
        const bool appearanceDue=now>=n.nextAppearance;
        const bool gripDue=n.appearance&&v[57]>=0&&v[57]!=n.selectors[0]&&now>=n.nextGrip;
        // Handedness is an animation prerequisite; refresh changed selectors
        // before playback instead of waiting for the next appearance sweep.
        if(appearanceDue||gripDue){
            n.nextGrip=now+std::chrono::milliseconds(100);
            NetAppearance(rt,heap,w,n,v);
        }
        if(appearanceDue){n.nextAppearance=now+std::chrono::milliseconds(500);NetEffects(rt,heap,n,v);}
        if(sampleDue||appearanceDue||gripDue)ApplyCombat(heap,w,a,in.combatAttack);
        if(!Owned(heap,w,a)){combat::Suspend(index);animation::SuspendRemote(index);continue;}
        // Owned validates the registered entity/profile; ApplyCombat keeps
        // its separate, stricter permission to modify profile attributes.
        combat::Bind(index,a.entity,a.profile,in.combatAttack,in.at,a.key,a.manager,a.slot,in.generation,int32_t(*map),a.role);
        a.death.priorId=v[108]>=0?v[108]:death::CurrentBaseClip(heap,a.entity);
        animation::TickRemote(rt,heap,w.local,a.entity,a.spawned,index,n.animation,v,in.hints,in.at,Clock::now());
    }
    netCount=count;
}
// Developer-only observer; frame thread owns samples, UI receives value-only text.
// Candidate state transitions are observations, not proof of EMEVD execution.
std::atomic<bool> worldDiagEnabled{false};
std::atomic<unsigned> worldDiagEpoch{0};
std::mutex worldDiagMutex;
std::string worldDiagReport;
std::vector<int32_t> worldDiagNetworkSample;
Clock::time_point worldDiagAt{};
struct WorldDiagEntry {
    uint32_t handle=UINT32_MAX;
    int state=-1, kickEvent=-1, type=-1, flag=-1, kick=-1, change=-1;
};
void TickWorldDiagnostics(const Runtime& rt,Clock::time_point now){
    static unsigned epoch=0;
    static Clock::time_point next{};
    static uint32_t previousMap=0;
    static uintptr_t previousData=0,previousObjects=0,previousTable=0;
    static int previousActBlock=-1,previousObjectBlock=-1;
    static int previousCount=-1,previousIdCount=-1;
    static size_t idCursor=0,actCursor=0,objectCursor=0;
    static unsigned samples=0,actChanges=0,animationChanges=0;
    static std::vector<int32_t> ids,animations;
    static std::vector<uint8_t> verifiedObjects;
    static std::vector<WorldDiagEntry> entries;
    static std::deque<std::string> recent;
    const unsigned scope=worldDiagEpoch.load();
    if(scope!=epoch){
        epoch=scope;next={};previousMap=0;previousData=previousObjects=previousTable=0;
        previousCount=previousIdCount=previousActBlock=previousObjectBlock=-1;idCursor=actCursor=objectCursor=0;
        samples=actChanges=animationChanges=0;ids.clear();animations.clear();verifiedObjects.clear();entries.clear();recent.clear();
    }
    if(!worldDiagEnabled.load()||now<next)return;
    next=now+std::chrono::milliseconds(100);
    std::string hacReport;
    std::vector<int32_t> networkSample;
    auto publish=[&](const std::string& s){
        std::unique_lock lock(worldDiagMutex,std::try_to_lock);
        if(lock&&scope==worldDiagEpoch.load()&&worldDiagEnabled.load()){
            worldDiagReport=hacReport+"\n"+s;worldDiagAt=now;
            worldDiagNetworkSample=std::move(networkSample);
        }
    };
    auto note=[&](std::string s){
        if(recent.size()>=32)recent.pop_front();
        const auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
        recent.push_back("["+std::to_string(ms)+" ms] "+std::move(s));
    };
    Heap heap;const auto w=ReadWorld(rt,heap);
    const auto map=w.manager?player_reader::ReadMimicMap(rt,heap.base,heap.size):std::optional<uint32_t>{};
    const bool stable=map&&w.manager&&!joinWarpActive.load()&&heap.Read<int32_t>(w.manager+0x544)==0;
    static hybrid_animation::Observer hac;
    std::array<hybrid_animation::Actor,2+kNetPeers> actors{};
    if(stable){
        actors[0]={w.local,0,0};
        if(Owned(heap,w,active))actors[1]={active.entity,active.key,0};
        for(size_t i=0;i<kNetPeers;++i){
            const auto& peer=remote[i];
            if(netEnabled.load()&&Owned(heap,w,peer.actor))
                actors[i+2]={peer.actor.entity,peer.actor.key,peer.generation};
        }
    }
    hacReport=hac.Sample(rt,heap,actors,scope,stable?*map:0);
    const bool eligible=stable&&!netEnabled.load()&&netCount.load()==0&&actors[1].address&&
        active.role==invasion::Role::Offline&&active.worldValid&&!replayBotAttacks.load()&&
        active.death.since==Clock::time_point{}&&!combat::authority::MarkedTerminal(heap,active.entity)&&
        heap.Read<int32_t>(active.entity+0x388)>0&&heap.Read<int32_t>(w.local+0x388)>0;
    hacReport+="\n"+hybrid_animation::Trial(rt,heap,actors[0],actors[1],scope,stable?*map:0,eligible,now);
    if(!stable){
        previousMap=0;publish("World Research · aguardando mapa estável / reset concluído");return;
    }
    auto block=ReadPropBlock(rt,heap,*map);
    const bool strictBlock=block.has_value();
    // Diagnostic-only fallback: observe candidate storage when the presumed
    // readiness byte is zero. Never pass this fallback to mutation paths.
    std::optional<PropBlock> diagnosticCandidate;
    std::ostringstream objectEvidence;
    if(!block){
        const auto om=Root(rt,world_sync::kObjects);
        if(!heap.Contains(om,0x30))objectEvidence<<"manager indisponível";
        else {
            const int n=heap.Read<int32_t>(om+0x20);
            const auto base=heap.Read<uintptr_t>(om+0x28);
            objectEvidence<<"blocos declarados "<<n;
            if(n<=0||n>256||!heap.Contains(base,size_t(n)*0x168))objectEvidence<<" · tabela recusada";
            else {
                int matches=0,descriptors=0,shown=0;
                for(int i=0;i<n;++i){
                    const auto b=base+size_t(i)*0x168;
                    const auto d=heap.Read<uintptr_t>(b+8);
                    if(!heap.Contains(d,0xc,4))continue;
                    ++descriptors;
                    const auto candidate=heap.Read<uint32_t>(d+8);
                    const int c=heap.Read<int32_t>(b+0x48);
                    const auto data=heap.Read<uintptr_t>(b+0x50);
                    const int ready=heap.Read<uint8_t>(b+0x164);
                    const bool bounds=c>=0&&c<=world_sync::kMaxMapObjects&&(!c||heap.Contains(data,size_t(c)*0x110));
                    if(candidate==*map){
                        ++matches;
                        objectEvidence<<" · match #"<<i<<" ready="<<ready<<" count="<<c<<" bounds="<<bounds;
                        if(ready==0&&c>0&&bounds)
                            diagnosticCandidate=PropBlock{om,b,data,d,static_cast<unsigned>(i),c};
                    }else if(shown<6){
                        ++shown;
                        objectEvidence<<" · #"<<i<<" map=0x"<<std::hex<<candidate<<std::dec<<" ready="<<ready<<" count="<<c;
                    }
                }
                objectEvidence<<" · descritores "<<descriptors<<" · matches "<<matches;
                if(matches==1&&diagnosticCandidate&&
                   Root(rt,world_sync::kObjects)==om&&heap.Read<uintptr_t>(om+0x28)==base&&
                   heap.Read<int32_t>(om+0x20)==n&&
                   heap.Read<uintptr_t>(diagnosticCandidate->block+8)==diagnosticCandidate->descriptor&&
                   heap.Read<uint32_t>(diagnosticCandidate->descriptor+8)==*map&&
                   heap.Read<int32_t>(diagnosticCandidate->block+0x48)==diagnosticCandidate->count&&
                   heap.Read<uintptr_t>(diagnosticCandidate->block+0x50)==diagnosticCandidate->data)
                    block=diagnosticCandidate;
            }
        }
    }
    const auto flags=Root(rt,world_sync::kFlags);
    bool flagBanks=false;
    if(heap.Contains(flags,0x225)&&heap.Read<uint8_t>(flags+0x224)==1){
        const auto a=heap.Read<uintptr_t>(flags),b=heap.Read<uintptr_t>(flags+8);
        const auto na=heap.Read<uint64_t>(flags+0x10),nb=heap.Read<uint64_t>(flags+0x18);
        flagBanks=na&&na<=1048576&&nb<=1048576&&heap.Contains(a,na,4)&&(!nb||heap.Contains(b,nb,4));
    }
    const auto event=Root(rt,world_sync::kEventManager);
    const auto manager=Root(rt,world_sync::kObjAct);
    int count=-1;uintptr_t data=0;int blockIndex=-1;
    if(heap.Contains(manager,0x30)){
        const int n=heap.Read<int32_t>(manager+0x20);
        const auto blocks=heap.Read<uintptr_t>(manager+0x28);
        if(n>0&&n<=256&&heap.Contains(blocks,size_t(n)*0x58)){
            for(int i=0;i<n;++i){
                const auto b=blocks+size_t(i)*0x58,desc=heap.Read<uintptr_t>(b);
                if(!heap.Contains(desc,0x28))continue;
                const auto area=heap.Read<uintptr_t>(desc+0x18);
                if(!heap.Contains(area,0xc,4)||heap.Read<uint8_t>(area+0xb)!=uint8_t(*map>>24)||
                   heap.Read<uint32_t>(desc+0x24)!=((*map>>16)&255))continue;
                const int c=heap.Read<int32_t>(b+0x20);const auto d=heap.Read<uintptr_t>(b+0x18);
                if(blockIndex!=-1||heap.Read<uint32_t>(desc+0x20)!=uint32_t(i)||
                   !world_sync::ValidBlock(i,n,c)||(c&&!heap.Contains(d,size_t(c)*0xf0))){
                    count=-1;data=0;blockIndex=-1;break;
                }
                blockIndex=i;count=c;data=d;
            }
        }
    }
    const bool changedMap=previousMap!=*map;
    if(changedMap)recent.clear();
    // ObjAct has its own lifetime and must not depend on object storage.
    if(changedMap||previousData!=data||previousCount!=count||previousActBlock!=blockIndex){
        previousData=data;previousCount=count;previousActBlock=blockIndex;actCursor=0;
        entries.assign(count>0?size_t(count):0,WorldDiagEntry{});
    }
    const int objectCount=block?block->count:0;
    const int objectBlock=block?int(block->index):-1;
    const uintptr_t objectData=block?block->data:0;
    const int idCount=block?heap.Read<int32_t>(block->block+0x78):-1;
    const auto table=block?heap.Read<uintptr_t>(block->block+0x80):uintptr_t(0);
    const bool tableValid=block&&idCount>=0&&idCount<=world_sync::kMaxMapObjects&&(!idCount||heap.Contains(table,size_t(idCount)*8,4));
    if(changedMap||previousObjects!=objectData||previousObjectBlock!=objectBlock||previousTable!=table||
       previousIdCount!=idCount||ids.size()!=size_t(objectCount)){
        previousObjects=objectData;previousObjectBlock=objectBlock;previousTable=table;
        previousIdCount=idCount;idCursor=objectCursor=0;
        ids.assign(size_t(objectCount),-1);animations.assign(size_t(objectCount),INT32_MIN);
        verifiedObjects.assign(size_t(objectCount),0);
    }
    previousMap=*map;
    const auto validObject=[&](unsigned ix){
        if(!block||ix>=static_cast<unsigned>(block->count))return uintptr_t(0);
        const auto o=block->data+size_t(ix)*0x110;
        const auto handle=heap.Read<uint32_t>(o+8);
        return heap.Read<uintptr_t>(o)==rt.main.Addr(world_sync::kObjectVtable)&&
               world_sync::ValidObjectHandle(handle,block->index,ix)?o:uintptr_t(0);
    };
    if(tableValid){
        for(unsigned budget=0;budget<128&&idCursor<size_t(idCount);++budget,++idCursor){
            const auto e=table+idCursor*8;
            const auto handle=heap.Read<uint32_t>(e+4);const auto ix=handle&0xfffff;
            if(ix<ids.size()&&world_sync::ValidObjectHandle(handle,block->index,ix)){
                const int id=heap.Read<int32_t>(e);
                const auto o=validObject(ix);
                if(id>=0&&o&&heap.Read<uint32_t>(o+8)==handle){
                    if(ids[ix]==-1)ids[ix]=id;
                    else if(ids[ix]!=id)ids[ix]=-2; // conflicting IDs are not resolved
                }
            }
        }
    }
    auto objectLabel=[&](unsigned ix){return ix<ids.size()&&ids[ix]>=0?"entity "+std::to_string(ids[ix]):"índice local "+std::to_string(ix);};
    for(unsigned budget=0;budget<64&&budget<entries.size();++budget){
        const size_t k=actCursor++%entries.size();const auto e=data+k*0xf0;
        auto& old=entries[k];
        if(heap.Read<int32_t>(e)!=blockIndex||heap.Read<int32_t>(e+8)!=int(k)){old={};continue;}
        const int state=heap.Read<int32_t>(e+0x20);const auto handle=heap.Read<uint32_t>(e+0x1c);
        if(state<0||state>4||handle==UINT32_MAX){old={};continue;}
        if(old.handle==handle&&old.state>=0&&old.state!=state){
            const auto ix=handle&0xfffff;
            const auto o=validObject(ix);
            const bool resolved=o&&ids[ix]>=0&&heap.Read<uint32_t>(o+8)==handle;
            const auto label=resolved?objectLabel(ix):"handle local "+std::to_string(handle);
            ++actChanges;note("ObjAct #"+std::to_string(k)+" · "+label+" · "+std::to_string(old.state)+" -> "+std::to_string(state));
        }
        const int eventId=heap.Read<int32_t>(e+0xc);
        const int kick=heap.Read<uint8_t>(e+0x30),change=heap.Read<uint8_t>(e+0x31);
        const auto controller=heap.Read<uintptr_t>(e+0x48);
        int type=-1,flag=-1;
        if(heap.Contains(controller,0x18)){
            const auto vt=heap.Read<uintptr_t>(controller);
            if(vt==rt.main.Addr(0x1b07380))type=0;
            else if(heap.Contains(controller,0x20)){
                if(vt==rt.main.Addr(0x1b07430))type=1;
                else if(vt==rt.main.Addr(0x1b074e0))type=2;
                if(type>0)flag=heap.Read<int32_t>(controller+0x18);
            }
        }
        if(old.handle==handle&&old.state>=0&&(old.kick!=kick||old.change!=change))
            note("ObjAct #"+std::to_string(k)+" · KickEventID "+std::to_string(eventId)+
                 " · Kick "+std::to_string(kick)+" · Change "+std::to_string(change));
        old={handle,state,eventId,type,flag,kick,change};
    }
    // Validate each storage slot before reading its animation field. Prefer
    // ObjAct-linked objects every sample, then scan the remaining slots.
    auto observeObject=[&](unsigned ix){
        const auto o=validObject(ix);
        if(!o){verifiedObjects[ix]=0;animations[ix]=INT32_MIN;return;}
        verifiedObjects[ix]=1;
        const int requested=heap.Read<int32_t>(o+0x50);
        if(requested < -1 || requested > 10000000){animations[ix]=INT32_MIN;return;}
        if(animations[ix]!=INT32_MIN&&animations[ix]!=requested){
            ++animationChanges;note("Objeto "+objectLabel(ix)+" · anim solicitada "+std::to_string(animations[ix])+" -> "+std::to_string(requested));
        }
        animations[ix]=requested;
    };
    unsigned linked=0,linkedSampled=0;
    if(block){
        // At most 64 verified associations per tick; raw handles stay local.
        for(size_t i=0;i<entries.size()&&linkedSampled<64;++i){
            const auto& e=entries[(actCursor+i)%entries.size()];
            const unsigned ix=e.handle&0xfffff;
            if(e.state<0||ix>=ids.size()||!world_sync::ValidObjectHandle(e.handle,block->index,ix))continue;
            const auto o=validObject(ix);
            if(!o||heap.Read<uint32_t>(o+8)!=e.handle)continue;
            ++linkedSampled;observeObject(ix);
        }
        for(unsigned budget=0;budget<64&&budget<ids.size();++budget)
            observeObject(unsigned(objectCursor++%ids.size()));
        for(const auto& e:entries){
            const unsigned ix=e.handle&0xfffff;
            if(e.state>=0&&ix<verifiedObjects.size()&&verifiedObjects[ix]&&world_sync::ValidObjectHandle(e.handle,block->index,ix))++linked;
        }
    }
    ++samples;
    unsigned known=0,validActs=0,verified=0;
    std::array<unsigned,5> states{};
    for(size_t i=0;i<ids.size();++i){if(verifiedObjects[i]){++verified;if(ids[i]>=0)++known;}}
    for(const auto& e:entries)if(e.state>=0&&e.state<=4){++validActs;++states[size_t(e.state)];}
    std::ostringstream out;
    out<<"World Research v4 · observação / comparação online · mapa 0x"<<std::hex<<*map<<std::dec<<" · amostras "<<samples;
    out<<"\nFlags: "<<(flagBanks?"bancos legíveis":"indisponíveis")<<" · EventManager: "<<(heap.Contains(event,0x10)?"ponteiro legível (candidato)":"indisponível");
    out<<"\nObjetos: "<<(block?std::to_string(block->count):"indisponível")
       <<" · slots verificados "<<verified<<" · IDs resolvidos "<<known<<" / "<<(tableValid?idCount:-1);
    if(!strictBlock)out<<"\nObject block · "<<(block?"fallback somente leitura · ":"recusado · ")<<objectEvidence.str();
    out<<"\nObjAct vínculos com objetos verificados: "<<linked<<" · amostrados neste tick "<<linkedSampled;
    out<<"\nObjAct: "<<validActs<<" / "<<count<<" · bloco "<<blockIndex<<" · estados 0/1/2/3/4:";
    for(auto value:states)out<<" "<<value;
    out<<"\nTransições observadas · ObjAct "<<actChanges<<" · animações solicitadas "<<animationChanges;
    out<<"\nEndereços em text (não executados): flags R/W "<<TextTarget(rt,rt.main.Addr(world_sync::kFlagRead))<<"/"<<TextTarget(rt,rt.main.Addr(world_sync::kFlagWrite))
       <<" · anim/tempo "<<TextTarget(rt,rt.main.Addr(world_sync::kObjectAnimation))<<"/"<<TextTarget(rt,rt.main.Addr(world_sync::kObjectTime))
       <<" · rebuild "<<TextTarget(rt,rt.main.Addr(world_sync::kObjectRebuildCandidate));
    // Identity candidates are never local indices or pointers. Build a
    // complete snapshot for small blocks; never advertise a partial table.
    std::vector<world_registry::Row> candidates;
    unsigned unknown=0;
    if(block&&tableValid&&idCursor==size_t(idCount)&&entries.size()<=world_registry::kMaxRows){
        for(size_t i=0;i<entries.size();++i){
            const auto& e=entries[i];
            const auto ix=e.handle&0xfffff;
            if(e.state<0||ix>=ids.size()||ids[ix]<=0||
               !world_sync::ValidObjectHandle(e.handle,block->index,ix)){++unknown;continue;}
            const auto object=validObject(ix);
            if(!object||heap.Read<uint32_t>(object+8)!=e.handle){++unknown;continue;}
            const world_registry::Row row{ids[ix],e.kickEvent,e.type,e.flag,e.state,
                heap.Read<int32_t>(object+0x50),-1,-1,int32_t(i),-1};
            if(!world_registry::Valid(row)){++unknown;continue;}
            candidates.push_back(row);
            out<<"\nObjAct #"<<i<<" · entity "<<row.entity<<" · KickEventID "<<row.event
               <<" · tipo "<<row.type<<" · flag "<<row.flag<<" · "<<world_registry::StateName(row.state)
               <<" · anim solicitada "<<row.animation;
        }
        // All occurrences of an ambiguous identity are discarded.
        const auto unique=world_registry::Unique(candidates);
        const auto ambiguous=candidates.size()-unique.size();
        out<<"\nRegistry · únicas "<<unique.size()<<" · ambíguas "<<ambiguous<<" · não resolvidas "<<unknown;
        if(!unique.empty())networkSample=world_registry::Encode(*map,unique);
    }else out<<"\nRegistry · aguardando catálogo / limite de 64 ativações por snapshot";
    out<<"\nDispatcher ObjAct/EMEVD: não instrumentado; sem chamadas ou escritas novas.";
    out<<"\nIdentidades de rede são candidatas; comparação não comprova causalidade ou aplicação física.";
    for(const auto& line:recent)out<<"\n"<<line;
    publish(out.str());
}
// Live world bridge is independent of the developer observer and runs on
// the guest frame thread. Only native object-animation entrypoints are used.
// The EMEVD dispatcher, ObjAct state writers and flag writers remain untouched.
std::mutex liveWorldMutex;
std::vector<int32_t> liveWorldSample;
world_isolation::SessionOverlay liveWorldOverlay;
Clock::time_point liveWorldSampleAt{};
std::atomic<unsigned> liveWorldApplied{0},liveWorldSkipped{0},liveWorldRestored{0};
std::atomic<int> liveWorldStatus{0};
std::atomic<int> liveWorldActCount{-1},liveWorldLinks{0},liveWorldUnsafe{0},liveWorldRows{0},liveWorldTimelines{0},liveWorldAcquireReason{0};
std::atomic<unsigned> liveWorldNear{0},liveWorldNoTimeline{0};
std::atomic<int> liveWorldObjectIDs{0},liveWorldScriptOnly{0},liveWorldPending{0},liveWorldConverged{0},liveWorldMissing{0};
std::atomic<unsigned> liveWorldRx{0},liveWorldRejectedRole{0},liveWorldRejectedDecode{0};
std::atomic<int> liveWorldResource{0},liveWorldResourceDuration{0},liveWorldNoHostTimeline{0},liveWorldIdentityMissing{0},liveWorldLogicDiff{0},liveWorldUnsafeTarget{0},liveWorldBlockedIsolation{0};
std::atomic<int> isolationMode{-1},isolationShared{0},isolationTemp{0},isolationPersonal{0},isolationInvalid{0},isolationValid{0};
std::atomic<int> liveWorldObjActCandidates{0},liveWorldEmevdCandidate{0};
std::mutex liveReadReportMutex;
std::string liveReadReport;
std::atomic<unsigned> liveReadPeak{0},liveReadTransitions{0};
std::atomic<unsigned> liveReadSamples{0};
std::atomic<unsigned> liveFlagKnown{0},liveFlagUnknown{0},liveCompareMatched{0},liveCompareMissing{0},liveCompareFlags{0},liveCompareVisual{0},liveCompareUnknownVisual{0},liveCompareUnknownFlag{0};
std::atomic<int> liveWorldCursorsStart{-1},liveWorldCursorsEnd{-1};

// Mirror 11E4D8 and 11E834, but only for a flag associated with an
// identified type-1/2 ObjAct in the current map. No guest calls or writes.
// 3589BC/350D20 resolve the descriptor group's native map ordinal.
int ReadAssociatedFlag(const Runtime& rt,const Heap& heap,uint32_t map,int flag){
    if(flag<0)return -1;
    const uint32_t f=uint32_t(flag),area=f/100000%100,sub=f/10000%10;
    if(area!=(map>>24)||sub!=((map>>16)&255)||area==99)return -1;
    const auto wm=Root(rt,0x22cf7a8);
    if(!heap.Contains(wm,0x18))return -1;
    const auto maps=heap.Read<uintptr_t>(wm+0x10);
    if(!heap.Contains(maps,0x18))return -1;
    const int n=heap.Read<int32_t>(maps+8);const auto table=heap.Read<uintptr_t>(maps+0x10);
    if(n<=0||n>256||!heap.Contains(table,size_t(n)*0x40))return -1;
    int ordinal=-1;
    for(int i=0;i<n;++i){
        const auto a=table+size_t(i)*0x40;
        if(heap.Read<uint8_t>(a+0xb)!=area)continue;
        const int count=heap.Read<int32_t>(a+0x20);const auto desc=heap.Read<uintptr_t>(a+0x28);
        if(count<=0||count>256||!heap.Contains(desc,size_t(count)*0x68))return -1;
        for(int j=0;j<count;++j){
            const auto d=desc+size_t(j)*0x68;
            const auto id=heap.Read<uint32_t>(d+8);
            if((id>>24)!=area||((id>>16)&255)!=sub)continue;
            const int ix=heap.Read<int32_t>(d+0x20);
            if(ordinal!=-1||ix<0||ix>=256)return -1;
            ordinal=ix;
        }
    }
    if(ordinal<0)return -1;
    const auto m=Root(rt,world_sync::kFlags);
    if(!heap.Contains(m,0x225)||heap.Read<uint8_t>(m+0x224)!=1)return -1;
    const auto active=heap.Read<uintptr_t>(m+0x218);
    const int mode=heap.Read<int32_t>(m+0x220);
    if(!((mode==0&&active==m+0x28)||(mode==1&&active==m+0x120)))return -1;
    const auto header=active+size_t(f/10000000%10)*0x18;
    const auto descriptors=heap.Read<uintptr_t>(header);const auto groups=heap.Read<uint32_t>(header+8);
    if(groups==0||groups>1024||unsigned(ordinal+1)>=groups||!heap.Contains(descriptors,size_t(groups)*0xa8))return -1;
    const auto entry=descriptors+size_t(ordinal+1)*0xa8+size_t(f/1000%10)*0x10;
    const auto bytes=heap.Read<uintptr_t>(entry);
    const world_isolation::Banks banks{heap.Read<uintptr_t>(m),heap.Read<uintptr_t>(m+8),heap.Read<uint64_t>(m+0x10),heap.Read<uint64_t>(m+0x18)};
    if(heap.Read<uint64_t>(entry+8)!=128||banks.Classify(bytes,128)==world_isolation::Region::Invalid||!heap.Contains(bytes,128,4))return -1;
    if(Root(rt,world_sync::kFlags)!=m||heap.Read<uintptr_t>(m+0x218)!=active)return -1;
    return int((heap.Read<uint32_t>(bytes+size_t((f%1000)/32)*4)>>(31-((f%1000)%32)))&1u);
}


void AuditWorldBanks(const Runtime& rt,const Heap& heap){
    const auto m=Root(rt,world_sync::kFlags);
    world_isolation::Audit result;
    if(heap.Contains(m,0x225)&&heap.Read<uint8_t>(m+0x224)==1){
        const world_isolation::Banks banks{heap.Read<uintptr_t>(m),heap.Read<uintptr_t>(m+8),heap.Read<uint64_t>(m+0x10),heap.Read<uint64_t>(m+0x18)};
        const auto active=heap.Read<uintptr_t>(m+0x218);const int mode=heap.Read<int32_t>(m+0x220);
        result.mode=((mode==0&&active==m+0x28)||(mode==1&&active==m+0x120))?mode:-1;
        if(banks.Valid()&&heap.Contains(banks.personal,banks.personalSize,4)&&heap.Contains(banks.temporary,banks.temporarySize,4)){
            for(int bank=0;bank<2;++bank)for(int c=0;c<10;++c){
                const auto header=m+(bank?0x120:0x28)+c*0x18;
                const auto table=heap.Read<uintptr_t>(header);const auto count=heap.Read<uint32_t>(header+8);
                if(!count)continue;
                if(count>1024||!heap.Contains(table,size_t(count)*0xa8)){++result.invalid;continue;}
                for(unsigned i=0;i<count;++i)for(unsigned j=0;j<10;++j){
                    const auto desc=table+size_t(i)*0xa8+j*0x10;
                    const auto p=heap.Read<uintptr_t>(desc);const auto n=heap.Read<uint64_t>(desc+8);
                    if(n!=0x80){++result.invalid;continue;}
                    const auto region=banks.Classify(p,n);
                    if(region==world_isolation::Region::Personal){if(bank)++result.shared;else ++result.personal;}
                    else if(region==world_isolation::Region::Temporary){if(bank)++result.temporary;else ++result.invalid;}
                    else ++result.invalid;
                }
            }
            result.valid=result.mode>=0&&result.invalid==0&&result.personal>0&&result.temporary>0&&
              Root(rt,world_sync::kFlags)==m&&heap.Read<uintptr_t>(m+0x218)==active&&heap.Read<int32_t>(m+0x220)==mode&&
              heap.Read<uintptr_t>(m)==banks.personal&&heap.Read<uintptr_t>(m+8)==banks.temporary;
        }
    }
    isolationMode=result.mode;isolationShared=result.shared;isolationTemp=result.temporary;
    isolationPersonal=result.personal;isolationInvalid=result.invalid;isolationValid=result.valid?1:0;
}

struct LiveObject {
    world_registry::Row row;
    uintptr_t object,pool;
    bool safe=false;
};
struct LiveOverride {
    uint32_t map;
    int32_t entity,animation,elapsed,duration;
    uintptr_t object,pool;
    int32_t lastTarget=-1;
    unsigned attempts=0,restoreAttempts=0;
    Clock::time_point retryAfter{};
};
std::vector<LiveOverride> liveOverrides; // frame thread only
std::optional<PropBlock> ReadLiveBlock(const Runtime& rt,const Heap& heap,uint32_t map){
    auto strict=ReadPropBlock(rt,heap,map);
    if(strict)return strict;
    // V3 demonstrated ready=0 is compatible with valid storage. This separate
    // live path requires exact unique map, bounded storage, stable context
    // and per-object identity/animation/physics validation before calls.
    const auto manager=Root(rt,world_sync::kObjects);
    if(!heap.Contains(manager,0x30))return {};
    const int n=heap.Read<int32_t>(manager+0x20);
    const auto table=heap.Read<uintptr_t>(manager+0x28);
    if(n<=0||n>256||!heap.Contains(table,size_t(n)*0x168))return {};
    std::optional<PropBlock> result;
    for(int i=0;i<n;++i){
        const auto b=table+size_t(i)*0x168,d=heap.Read<uintptr_t>(b+8);
        if(!heap.Contains(d,0xc,4)||heap.Read<uint32_t>(d+8)!=map)continue;
        const int count=heap.Read<int32_t>(b+0x48);
        const auto data=heap.Read<uintptr_t>(b+0x50);
        if(result||heap.Read<uint8_t>(b+0x164)!=0||count<=0||count>world_sync::kMaxMapObjects||
           !heap.Contains(data,size_t(count)*0x110))return {};
        result=PropBlock{manager,b,data,d,unsigned(i),count};
    }
    if(!result||Root(rt,world_sync::kObjects)!=manager||heap.Read<uintptr_t>(manager+0x28)!=table||
       heap.Read<int32_t>(manager+0x20)!=n||heap.Read<uintptr_t>(result->block+8)!=result->descriptor||
       heap.Read<uint32_t>(result->descriptor+8)!=map||heap.Read<uintptr_t>(result->block+0x50)!=result->data||
       heap.Read<int32_t>(result->block+0x48)!=result->count)return {};
    return result;
}
// Failure reasons are local diagnostics only. Reading a clip has no
// dependency on physics, block readiness or the resource-manager pointer.
bool LiveTimeline(const Heap& heap,uintptr_t object,uintptr_t pool,int& anim,int& elapsed,int& duration,int* reason=nullptr){
    auto fail=[&](int r){if(reason)*reason=r;return false;};
    if(reason)*reason=0;
    anim=heap.Read<int32_t>(object+0x50);elapsed=duration=-1;
    if(anim<0||anim>10000000)return fail(1);
    if(!heap.Contains(pool,0x74))return fail(2);
    const auto key=heap.Read<uint32_t>(object+0x54);
    if(key==UINT32_MAX)return fail(3);
    auto t=ReadClipTimeline(heap,pool,key);
    if(t.id<0)return fail(4);
    // 8CC6C translates a requested animation to a resource ID by adding one
    // of the four positive bases at pool+0x64..0x70. 8D310 uses this ID.
    bool matching=t.id==anim;
    for(unsigned i=0;!matching&&i<4;++i){
        const int base=heap.Read<int32_t>(pool+0x64+i*4);
        matching=base>0&&int64_t(base)+anim==t.id;
    }
    if(!matching)return fail(5);
    if(t.loop)return fail(6);
    if(!std::isfinite(t.time)||!std::isfinite(t.duration)||
       t.duration<.001f||t.duration>120.f||t.time<0.f||t.time>t.duration+.25f)return fail(7);
    duration=std::max(1,int(std::round(t.duration*1000.f)));
    elapsed=std::clamp(int(std::round(t.time*1000.f)),0,duration);
    if(heap.Read<int32_t>(object+0x70)==0&&(heap.Read<uint32_t>(object+0x44)&0x80000))elapsed=duration;
    return true;
}
// Read-only equivalent of the resource search in 8D110 -> 8CC6C /
// 8C960 -> 9BAD8 -> 9E554. Refuse corrupt or oversized chains instead
// of invoking the guest with incompletely validated internal pointers.
struct WorldResource { bool available=false; int id=-1; float duration=-1; };
WorldResource ProbeWorldResource(const Heap& heap,uintptr_t pool,int requested){
    if(requested<0||requested>10000000||!heap.Contains(pool,0x74))return {};
    const auto manager=heap.Read<uintptr_t>(pool+0x10);
    if(!heap.Contains(manager,0x10))return {};
    const int count=heap.Read<int32_t>(manager);
    const auto wrappers=heap.Read<uintptr_t>(manager+8);
    if(count<=0||count>64||!heap.Contains(wrappers,size_t(count)*8))return {};
    // Cache each validated list once, then search in the original order.
    std::vector<std::pair<uintptr_t,int>> tables;
    int budget=8192;
    for(int i=count-1;i>=0;--i){
        const auto wrap=heap.Read<uintptr_t>(wrappers+size_t(i)*8);
        if(!wrap)continue;
        if(!heap.Contains(wrap,8))return {};
        const auto entry=heap.Read<uintptr_t>(wrap);
        if(!entry)continue;
        if(!heap.Contains(entry,0x58))return {};
        const auto holder=heap.Read<uintptr_t>(entry+0x50);
        if(!heap.Contains(holder,0x38))return {};
        const int n=heap.Read<int32_t>(holder+0x28);
        const auto table=heap.Read<uintptr_t>(holder+0x30);
        if(n<0||n>budget||(n&&!heap.Contains(table,size_t(n)*8)))return {};
        budget-=n;if(n)tables.emplace_back(table,n);
    }
    auto find=[&](int id)->WorldResource{
        for(const auto& table:tables)for(int i=0;i<table.second;++i){
            const auto e=heap.Read<uintptr_t>(table.first+size_t(i)*8);
            if(!e)continue;
            if(!heap.Contains(e,0x10))return {};
            if(heap.Read<int32_t>(e)!=id)continue;
            const auto resource=heap.Read<uintptr_t>(e+8);
            if(!resource)break; // 9E554 returns the first matching entry in this list
            if(!heap.Contains(resource,0x28))return {};
            const auto clip=heap.Read<uintptr_t>(resource+0x20);
            const float duration=heap.Contains(clip,0x1c,4)?heap.Read<float>(clip+0x18):-1.f;
            return {true,id,std::isfinite(duration)&&duration>0&&duration<=120.f?duration:-1.f};
        }
        return {};
    };
    // 8CC6C tries offsets 3..0, then the untranslated request.
    for(int i=3;i>=0;--i){
        const int base=heap.Read<int32_t>(pool+0x64+i*4);
        if(base<=0||int64_t(base)+requested>INT32_MAX)continue;
        auto result=find(base+requested);if(result.available)return result;
    }
    return find(requested);
}
std::vector<LiveObject> ReadLiveObjects(const Runtime& rt,const Heap& heap,const PropBlock& block,uint32_t map){
    std::vector<LiveObject> out;
    liveWorldActCount=-1;liveWorldLinks=0;liveWorldUnsafe=0;liveWorldRows=0;liveWorldTimelines=0;liveWorldAcquireReason=1;
    liveWorldObjectIDs=0;liveWorldScriptOnly=0;liveWorldResource=0;liveWorldResourceDuration=0;liveWorldObjActCandidates=0;
    // Object and ObjAct storage are independent. The native ID table is
    // the primary catalog, even if the map has no readable ObjAct block.
    const int ids=heap.Read<int32_t>(block.block+0x78);
    const auto table=heap.Read<uintptr_t>(block.block+0x80);
    if(ids<=0||ids>world_sync::kMaxMapObjects||!heap.Contains(table,size_t(ids)*8,4)){liveWorldAcquireReason=3;return out;}
    std::vector<std::pair<uint32_t,int32_t>> byHandle;
    std::vector<int32_t> byID;
    byHandle.reserve(size_t(ids));byID.reserve(size_t(ids));
    for(int i=0;i<ids;++i){
        const auto entry=table+size_t(i)*8;
        const auto handle=heap.Read<uint32_t>(entry+4);
        const int id=heap.Read<int32_t>(entry);
        if(id<=0)continue;
        // Include every positive ID when detecting aliases, even if its handle is invalid.
        byID.push_back(id);
        const auto ix=handle&0xfffff;
        if(ix>=unsigned(block.count)||!world_sync::ValidObjectHandle(handle,block.index,ix))continue;
        const auto object=block.data+size_t(ix)*0x110;
        if(heap.Read<uintptr_t>(object)==rt.main.Addr(world_sync::kObjectVtable)&&heap.Read<uint32_t>(object+8)==handle)
            byHandle.emplace_back(handle,id);
    }
    std::sort(byHandle.begin(),byHandle.end());std::sort(byID.begin(),byID.end());
    const auto uniqueID=[&](int id){const auto range=std::equal_range(byID.begin(),byID.end(),id);return range.second-range.first==1;};
    const auto resolve=[&](uint32_t handle)->int32_t{
        const auto it=std::lower_bound(byHandle.begin(),byHandle.end(),std::make_pair(handle,INT32_MIN));
        if(it==byHandle.end()||it->first!=handle||(it+1!=byHandle.end()&&(it+1)->first==handle)||!uniqueID(it->second))return -1;
        return it->second;
    };
    // Observe all uniquely identified objects (including the separately
    // handled gate) locally. Never promote incomplete physics to write-safe.
    struct Observation {int entity,anim;uint32_t key;};
    static std::vector<Observation> previous;
    static std::deque<std::string> history;
    static uint32_t lastMap=0;
    static uintptr_t lastData=0;
    static unsigned lastEpoch=0;
    static bool lastOnline=false;
    if(lastMap!=map||lastData!=block.data||lastEpoch!=worldDiagEpoch.load()||lastOnline!=netEnabled.load()){
        lastMap=map;lastData=block.data;lastEpoch=worldDiagEpoch.load();lastOnline=netEnabled.load();
        previous.clear();history.clear();liveReadPeak=0;liveReadTransitions=0;liveReadSamples=0;
    }
    std::vector<Observation> observations;
    std::array<unsigned,8> timelineReasons{};
    unsigned uninitialized=0,paramNull=0,paramOutside=0,physicsNull=0,physicsOutside=0;
    unsigned poolNull=0,poolOutside=0,resourcePoolReady=0,observedTimelines=0,resources=0,durations=0,excludedGate=0;
    unsigned actController=0,actUnknown=0,actBadRow=0,actExcluded=0,actDuplicates=0,actRows=0,flagKnown=0,flagUnknown=0;
    liveWorldCursorsStart=heap.Read<int32_t>(block.block+0x154);
    liveWorldCursorsEnd=heap.Read<int32_t>(block.block+0x158);
    std::vector<std::pair<int,int>> flagCache;
    struct ClipObservation {uintptr_t pool;uint32_t key;int anim,elapsed,duration,reason;};
    std::vector<std::pair<uint32_t,ClipObservation>> clipCache;
    clipCache.reserve(byHandle.size());
    const auto add=[&](uint32_t handle,int entity,int event,int type,int flag,int state,bool scriptOnly,int activation){
        if(entity<=0||resolve(handle)!=entity)return;
        const bool gate=map==uint32_t(world_sync::kBurghMap)&&(entity==world_sync::kGateObject||entity==world_sync::kGateLever);
        const auto object=block.data+size_t(handle&0xfffff)*0x110;
        const auto param=heap.Read<uintptr_t>(object+0x20);
        const bool paramValid=heap.Contains(param,0xb,2);
        const auto objectFlags=heap.Read<uint32_t>(object+0x44);
        const bool destructible=(paramValid&&(heap.Read<uint8_t>(param+9)&2))||(objectFlags&world_sync::kDestroyedObject);
        const auto pool=heap.Read<uintptr_t>(object+0xc8),physics=heap.Read<uintptr_t>(object+0xb8);
        const bool initialized=heap.Read<uint8_t>(block.block+0x164)==1||(objectFlags&0x200000)!=0;
        const bool safe=initialized&&paramValid&&heap.Contains(physics,8);
        int anim=heap.Read<int32_t>(object+0x50),elapsed=-1,duration=-1,reason=0;
        // All pointers are independently checked by the readers. No call
        // into guest code, no modification of the authorization predicate.
        const auto key=heap.Read<uint32_t>(object+0x54);
        if(!destructible){
            // Physical rows are visited first in handle order. Reuse the
            // exact clip observation for all of that mechanism's ObjActs.
            if(scriptOnly){
                LiveTimeline(heap,object,pool,anim,elapsed,duration,&reason);
                if(heap.Read<uint32_t>(object+0x54)!=key||heap.Read<int32_t>(object+0x50)!=anim||
                   heap.Read<uintptr_t>(object+0xc8)!=pool){anim=heap.Read<int32_t>(object+0x50);elapsed=duration=-1;reason=4;}
                clipCache.emplace_back(handle,ClipObservation{pool,key,anim,elapsed,duration,reason});
            }else{
                const auto cached=std::lower_bound(clipCache.begin(),clipCache.end(),handle,[](const auto& p,uint32_t h){return p.first<h;});
                if(cached==clipCache.end()||cached->first!=handle||cached->second.pool!=pool||
                   cached->second.key!=key||cached->second.anim!=anim){elapsed=duration=-1;reason=4;}
                else{anim=cached->second.anim;elapsed=cached->second.elapsed;duration=cached->second.duration;reason=cached->second.reason;}
            }
        }
        if(scriptOnly){
            if(!initialized)++uninitialized;
            if(!param)++paramNull;else if(!paramValid)++paramOutside;
            if(!physics)++physicsNull;else if(!heap.Contains(physics,8))++physicsOutside;
            if(!pool)++poolNull;else if(!heap.Contains(pool,0x74))++poolOutside;
            if(gate)++excludedGate;
            if(!destructible){
                ++timelineReasons[size_t(reason)];
                if(duration>0)++observedTimelines;
                if(heap.Contains(pool,0x74)&&heap.Contains(heap.Read<uintptr_t>(pool+0x10),0x10))++resourcePoolReady;
                auto resource=ProbeWorldResource(heap,pool,anim);
                if(resource.available)++resources;if(resource.duration>0)++durations;
                observations.push_back({entity,anim,key});
                const auto old=std::lower_bound(previous.begin(),previous.end(),entity,[](const Observation& a,int id){return a.entity<id;});
                if(old!=previous.end()&&old->entity==entity&&(old->anim!=anim||old->key!=key)){
                    ++liveReadTransitions;
                    if(history.size()>=8)history.pop_front();
                    history.push_back(std::to_string(entity)+": anim "+std::to_string(old->anim)+"->"+std::to_string(anim)+
                      " key "+std::to_string(old->key)+"->"+std::to_string(key));
                }
            }
        }
        // Keep V4 transport exclusions and write safety exactly as before.
        if(destructible||(scriptOnly&&!paramValid)){if(!scriptOnly)++actExcluded;return;}
        if(!safe)++liveWorldUnsafe;
        int bit=-1;
        if(!scriptOnly&&(type==1||type==2)&&flag>=0){
            auto cached=std::find_if(flagCache.begin(),flagCache.end(),[&](const auto& p){return p.first==flag;});
            if(cached!=flagCache.end())bit=cached->second;
            else{bit=ReadAssociatedFlag(rt,heap,map,flag);flagCache.emplace_back(flag,bit);}
            if(bit<0)++flagUnknown;else ++flagKnown;
        }
        world_registry::Row row{entity,event,type,flag,state,anim,elapsed,duration,activation,bit};
        if(world_registry::Valid(row)){
            out.push_back({row,object,pool,safe});if(scriptOnly)++liveWorldScriptOnly;
            if(!scriptOnly&&safe)++liveWorldObjActCandidates;
        }else if(!scriptOnly)++actBadRow;
    };
    // Independently acquire all valid native activation identities.
    const auto manager=Root(rt,world_sync::kObjAct);
    uintptr_t data=0;int count=0,index=-1;
    if(heap.Contains(manager,0x30)){
        const int n=heap.Read<int32_t>(manager+0x20);
        const auto blocks=heap.Read<uintptr_t>(manager+0x28);
        if(n>0&&n<=256&&heap.Contains(blocks,size_t(n)*0x58)){
            for(int i=0;i<n;++i){
                const auto b=blocks+size_t(i)*0x58,d=heap.Read<uintptr_t>(b);
                if(!heap.Contains(d,0x28))continue;
                const auto area=heap.Read<uintptr_t>(d+0x18);
                if(!heap.Contains(area,0xc,4)||heap.Read<uint8_t>(area+0xb)!=uint8_t(map>>24)||
                   heap.Read<uint32_t>(d+0x24)!=((map>>16)&255))continue;
                const int c=heap.Read<int32_t>(b+0x20);const auto p=heap.Read<uintptr_t>(b+0x18);
                if(index!=-1||heap.Read<uint32_t>(d+0x20)!=uint32_t(i)||!world_sync::ValidBlock(i,n,c)||
                   (c&&!heap.Contains(p,size_t(c)*0xf0))){index=-1;data=0;count=0;break;}
                index=i;count=c;data=p;
            }
        }
    }
    liveWorldActCount=index<0?-1:count;
    // Do not infer logical controller state from the object-only identity.
    // Always add this physical identity for script-addressable objects,
    // independent of the availability of ObjAct on the peer.
    for(const auto& entry:byHandle){
        if(resolve(entry.first)!=entry.second)continue;
        ++liveWorldObjectIDs;
        add(entry.first,entry.second,-1,world_registry::kObjectOnly,-1,0,true,-1);
    }
    for(int i=0;i<count;++i){
        const auto e=data+size_t(i)*0xf0;
        if(heap.Read<int32_t>(e)!=index||heap.Read<int32_t>(e+8)!=i)continue;
        const auto handle=heap.Read<uint32_t>(e+0x1c);
        const int entity=resolve(handle);
        if(entity<=0)continue;
        ++liveWorldLinks;
        const auto ctrl=heap.Read<uintptr_t>(e+0x48);
        if(!heap.Contains(ctrl,0x18)){++actController;continue;}
        const auto vt=heap.Read<uintptr_t>(ctrl);
        int type=-1,flag=-1;
        if(vt==rt.main.Addr(0x1b07380))type=0;
        else if(heap.Contains(ctrl,0x20)){
            if(vt==rt.main.Addr(0x1b07430))type=1;
            else if(vt==rt.main.Addr(0x1b074e0))type=2;
            if(type>0)flag=heap.Read<int32_t>(ctrl+0x18);
        }
        if(type<0){++actUnknown;continue;}
        add(handle,entity,heap.Read<int32_t>(e+0xc),type,flag,heap.Read<int32_t>(e+0x20),false,i);
    }
    std::sort(out.begin(),out.end(),[](const auto& l,const auto& r){return world_registry::Key(l.row)<world_registry::Key(r.row);});
    std::vector<LiveObject> unique;
    for(size_t i=0;i<out.size();){
        size_t j=i+1;while(j<out.size()&&world_registry::Key(out[i].row)==world_registry::Key(out[j].row))++j;
        if(j==i+1){
            unique.push_back(out[i]);
            if(out[i].row.type!=world_registry::kObjectOnly)++actRows;
        }else if(out[i].row.type!=world_registry::kObjectOnly)actDuplicates+=unsigned(j-i);
        i=j;
    }
    // Refuse a changed or oversized catalog instead of pretending a prefix
    // represents the entire map.
    if(heap.Read<int32_t>(block.block+0x78)!=ids||heap.Read<uintptr_t>(block.block+0x80)!=table||
       heap.Read<uintptr_t>(block.block+0x50)!=block.data||heap.Read<int32_t>(block.block+0x48)!=block.count){
        liveWorldAcquireReason=3;return {};
    }
    std::sort(observations.begin(),observations.end(),[](const auto& a,const auto& b){return a.entity<b.entity;});
    previous=std::move(observations);
    ++liveReadSamples;
    liveReadPeak=std::max(liveReadPeak.load(),observedTimelines);
    liveWorldResource=int(resources);liveWorldResourceDuration=int(durations);
    liveFlagKnown=flagKnown;liveFlagUnknown=flagUnknown;
    std::ostringstream evidence;
    evidence<<"\nWorld Read V4.1 · amostras "<<liveReadSamples.load()<<" · bloco ready "<<unsigned(heap.Read<uint8_t>(block.block+0x164))
        <<" · inicialização pendente "<<uninitialized<<" · param nulo/fora "<<paramNull<<"/"<<paramOutside
        <<" · física nula/fora "<<physicsNull<<"/"<<physicsOutside<<" · pool nulo/fora "<<poolNull<<"/"<<poolOutside;
    evidence<<"\nWorld Clips · atual "<<observedTimelines<<" · pico "<<liveReadPeak.load()
        <<" · sem pedido "<<timelineReasons[1]<<" · sem pool "<<timelineReasons[2]<<" · sem key "<<timelineReasons[3]
        <<" · clip inválido "<<timelineReasons[4]<<" · ID divergente "<<timelineReasons[5]
        <<" · loop "<<timelineReasons[6]<<" · tempo inválido "<<timelineReasons[7]<<" · gestor recursos "<<resourcePoolReady
        <<" · portão/alavanca observados "<<excludedGate
        <<" · cursores init "<<liveWorldCursorsStart.load()<<"/"<<liveWorldCursorsEnd.load();
    evidence<<"\nWorld ObjAct filtro · controller ilegível "<<actController<<" · tipo desconhecido "<<actUnknown
        <<" · registro inválido "<<actBadRow<<" · excluídos "<<actExcluded<<" · duplicados "<<actDuplicates<<" · publicados "<<actRows
        <<" · flags conhecidas/desconhecidas "<<flagKnown<<"/"<<flagUnknown;
    evidence<<"\nWorld Changes · alterações de pedido/key "<<liveReadTransitions.load();
    for(const auto& change:history)evidence<<"\n  "<<change;
    {std::lock_guard lock(liveReadReportMutex);liveReadReport=evidence.str();}
    liveWorldRows=int(unique.size());liveWorldTimelines=int(std::count_if(unique.begin(),unique.end(),[](const auto& o){return o.row.duration>0;}));
    if(unique.size()>world_registry::kMaxRows){liveWorldAcquireReason=7;return {};}
    liveWorldAcquireReason=unique.empty()?5:0;
    return unique;
}
bool ApplyLiveAnimation(const Runtime& rt,const Heap& heap,const World& w,const PropBlock& block,
                        const LiveObject& o,int animation,int elapsed,int duration){
    using namespace world_sync;
    if(!world_isolation::NativeWorldWritesAuthorized()||animation<0||duration<=0||elapsed<0||elapsed>duration||
       !o.safe||FindLiveMapObject(rt,heap,block,o.row.entity)!=o.object||
       (heap.Read<uint8_t>(block.block+0x164)!=1&&!(heap.Read<uint32_t>(o.object+0x44)&0x200000))||
       !heap.Contains(heap.Read<uintptr_t>(o.object+0x20),0xb,2)||
       (heap.Read<uint8_t>(heap.Read<uintptr_t>(o.object+0x20)+9)&2)||
       (heap.Read<uint32_t>(o.object+0x44)&world_sync::kDestroyedObject)||
       heap.Read<uintptr_t>(o.object+0xc8)!=o.pool||
       !heap.Contains(o.pool,0x74)||!heap.Contains(heap.Read<uintptr_t>(o.pool+0x10),0x10)||
       !heap.Contains(heap.Read<uintptr_t>(o.object+0xb8),8)||
       !CanCloseWorldGate(heap,w.local,o.object)||
       !TextTarget(rt,rt.main.Addr(kObjectAnimation))||!TextTarget(rt,rt.main.Addr(kObjectTime))||
       !TextTarget(rt,rt.main.Addr(0x3d0f30)))return false;
    const auto resource=ProbeWorldResource(heap,o.pool,animation);
    if(!resource.available||resource.duration<=0||std::abs(int(std::round(resource.duration*1000.f))-duration)>250)return false;
    int current,time,total;
    const bool tracked=LiveTimeline(heap,o.object,o.pool,current,time,total);
    if(current!=animation||!tracked){
        Call(rt,kObjectAnimation,o.object,animation);
        if(!LiveTimeline(heap,o.object,o.pool,current,time,total)||current!=animation)return false;
    }
    if(std::abs(total-duration)>250)return false;
    if(elapsed>=duration-36){
        if(time<total-36)Call(rt,0x3d0f30,o.object);
    }else if(elapsed>time+100){
        Call(rt,kObjectTime,elapsed/1000.f,o.object);
    }
    int verified,verifiedTime,verifiedDuration;
    return LiveTimeline(heap,o.object,o.pool,verified,verifiedTime,verifiedDuration)&&verified==animation&&
           (elapsed<duration-36?verifiedTime+150>=elapsed:verifiedTime>=verifiedDuration-100);
}
void TickLiveWorld(const Runtime& rt,Clock::time_point now){
    static Clock::time_point next{};
    static unsigned observedReset=0;
    const bool online=netEnabled.load();
    const bool hosting=online&&netHosting.load();
    const bool ally=online&&!hosting&&netLocalRole.load()==invasion::Role::Ally;
    if(!online&&!worldDiagEnabled.load()&&liveOverrides.empty()){liveWorldStatus=0;liveWorldPending=0;liveWorldConverged=0;liveWorldMissing=0;return;}
    if(now<next)return;
    next=now+std::chrono::milliseconds(100);
    Heap heap;const auto w=ReadWorld(rt,heap);
    const auto map=w.manager?player_reader::ReadMimicMap(rt,heap.base,heap.size):std::optional<uint32_t>{};
    const auto ctx=Root(rt,world_sync::kEventGate);
    static Clock::time_point nextAudit{};
    if(now>=nextAudit){nextAudit=now+std::chrono::seconds(1);AuditWorldBanks(rt,heap);
        liveWorldEmevdCandidate=heap.Contains(Root(rt,world_sync::kEventManager),0x10)&&
            TextTarget(rt,rt.main.Addr(world_isolation::kEmevdReceive))&&TextTarget(rt,rt.main.Addr(world_isolation::kEmevdDispatch));}
    const auto cycle=resetCompleted.load();
    if(cycle!=observedReset){observedReset=cycle;liveOverrides.clear();
        std::lock_guard lock(liveWorldMutex);liveWorldOverlay.Clear();liveWorldSample.clear();liveWorldSampleAt={};
    }
    if(!map||!w.local||!w.manager||joinWarpActive.load()||resetPending.load()||
       resetStage.load()>0||heap.Read<int32_t>(w.manager+0x544)!=0||
       !heap.Contains(ctx,0xd2a)||heap.Read<uint8_t>(ctx+9)||heap.Read<uint8_t>(ctx+0xd20)||heap.Read<uint8_t>(ctx+0xd29)){
        {std::lock_guard lock(liveWorldMutex);liveWorldSample.clear();liveWorldSampleAt={};}
        liveWorldStatus=1;return;
    }
    const auto block=ReadLiveBlock(rt,heap,*map);
    if(!block){
        {std::lock_guard lock(liveWorldMutex);liveWorldSample.clear();liveWorldSampleAt={};}
        liveWorldStatus=2;liveWorldRows=0;liveWorldTimelines=0;return;
    }
    const auto objects=ReadLiveObjects(rt,heap,*block,*map);
    std::vector<world_registry::Row> rows,target;
    for(const auto& o:objects)rows.push_back(o.row);
    bool fresh=false;
    {
        std::unique_lock lock(liveWorldMutex,std::try_to_lock);
        if(!lock)return;
        liveWorldSample=!online||rows.empty()?std::vector<int32_t>{}:world_registry::Encode(*map,world_registry::Unique(rows));liveWorldSampleAt=now;
        fresh=ally&&liveWorldOverlay.Fresh(*map,now);
        if(fresh)target=liveWorldOverlay.rows;
    }
    if(objects.empty()){liveWorldStatus=6;liveWorldPending=0;liveWorldConverged=0;liveWorldMissing=0;return;}
    // Restore only the original object instance and its saved timeline.
    // Never apply a stale pointer after map reconstruction.
    unsigned calls=0;
    for(auto it=liveOverrides.begin();it!=liveOverrides.end();){
        // Never retain a guest pointer across a map transition. The previous
        // instance cannot be safely restored once its map is unloaded.
        if(it->map!=*map){it=liveOverrides.erase(it);continue;}
        const auto object=std::find_if(objects.begin(),objects.end(),[&](const auto& o){return o.row.entity==it->entity;});
        if(object==objects.end()){++it;continue;}
        if(object->object!=it->object||object->pool!=it->pool){it=liveOverrides.erase(it);continue;}
        // Incomplete snapshots or temporary packet loss must not undo the
        // shared mechanism while the player is still an ally.
        if(ally){it->restoreAttempts=0;++it;continue;}
        if(calls>=2||it->restoreAttempts>=4||!CanCloseWorldGate(heap,w.local,object->object)){++it;continue;}
        ++it->restoreAttempts;++calls;
        if(ApplyLiveAnimation(rt,heap,w,*block,*object,it->animation,it->elapsed,it->duration)){
            ++liveWorldRestored;it=liveOverrides.erase(it);
        }else ++it;
    }
    if(!fresh){liveCompareMatched=0;liveCompareMissing=0;liveCompareFlags=0;liveCompareVisual=0;liveCompareUnknownVisual=0;liveCompareUnknownFlag=0;liveWorldPending=0;liveWorldConverged=0;liveWorldMissing=0;liveWorldNoHostTimeline=0;liveWorldIdentityMissing=0;liveWorldLogicDiff=0;liveWorldUnsafeTarget=0;liveWorldBlockedIsolation=0;liveWorldStatus=objects.empty()?6:hosting?3:ally?4:!online?9:0;return;}
    const auto comparison=world_reconcile::Compare(rows,target);
    liveCompareMatched=comparison.matched;liveCompareMissing=comparison.missing;
    liveCompareFlags=comparison.flag;liveCompareVisual=comparison.visual;
    liveCompareUnknownVisual=comparison.unknownVisual;liveCompareUnknownFlag=comparison.unknownFlag;
    // V4 dry-run: identity and logical state are independent of playback.
    // No native mechanism writes until save isolation is proven in gameplay.
    int pending=0,converged=0,missing=0,noHost=0,noIdentity=0,logicDiff=0,unsafe=0,blocked=0;unsigned noLocal=0;
    for(size_t i=0;i<target.size();){
        size_t j=i+1;while(j<target.size()&&target[j].entity==target[i].entity)++j;
        bool anyIdentity=false,anySafe=false,logical=false,visual=false,hostTrack=false,localTrack=false,conflict=false,missingIdentity=false;
        const world_registry::Row* ref=nullptr;
        for(size_t k=i;k<j;++k){
            const auto& r=target[k];
            if(r.duration>0){
                hostTrack=true;
                if(ref&&(ref->animation!=r.animation||std::abs(ref->duration-r.duration)>250||std::abs(ref->elapsed-r.elapsed)>150))conflict=true;
                if(!ref)ref=&r;
            }
            const auto key=world_registry::Key(r);
            const auto found=std::lower_bound(objects.begin(),objects.end(),key,[](const LiveObject& o,const auto& v){return world_registry::Key(o.row)<v;});
            if(found==objects.end()||world_registry::Key(found->row)!=key){missingIdentity=true;continue;}
            anyIdentity=true;anySafe|=found->safe;
            if(r.type!=world_registry::kObjectOnly&&(found->row.state!=r.state||
                (r.flagState>=0&&found->row.flagState>=0&&r.flagState!=found->row.flagState)))logical=true;
            if(found->row.duration>0)localTrack=true;
            if(found->row.animation!=r.animation||(r.duration>0&&(found->row.duration<=0||
               std::abs(found->row.duration-r.duration)>250||std::abs(found->row.elapsed-r.elapsed)>150)))visual=true;
        }
        if(!hostTrack)++noHost;if(!localTrack)++noLocal;if(logical)++logicDiff;
        if(!anyIdentity||missingIdentity){++missing;++noIdentity;}
        else if(conflict){++missing;++unsafe;}
        else if(logical||visual){++pending;++blocked;if(!anySafe)++unsafe;}
        else if(hostTrack&&localTrack)++converged;
        else ++missing;
        i=j;
    }
    liveWorldPending=pending;liveWorldConverged=converged;liveWorldMissing=missing;
    liveWorldNoHostTimeline=noHost;liveWorldIdentityMissing=noIdentity;liveWorldLogicDiff=logicDiff;
    liveWorldUnsafeTarget=unsafe;liveWorldBlockedIsolation=blocked;liveWorldNoTimeline=noLocal;liveWorldStatus=8;

}
void FrameCall(uintptr_t object, float step) {
    const Runtime& runtime = GetRuntime();
    Call(runtime, kOriginalFrameCall, object, step);
    Tick(runtime);
    if(netEnabled.load()||invasion::HasLocalVisual()){
        Heap heap;const auto w=ReadWorld(runtime,heap);
        invasion::TickLocalVisual(runtime,heap,w.manager,w.local,netEnabled.load()&&netLocalRole.load()==invasion::Role::Invader);
    }
    TickVictoryBanner(runtime);
    rewards::Tick(runtime,joinWarpActive.load()||clientReturnStage.load()==4);
    TickClientReturn(runtime);
    // Do not run network/world writes before capturing the original position,
    // or against the world being reconstructed by a return warp.
    if(clientReturnStage.load()!=1&&clientReturnStage.load()!=4)TickNetwork(runtime);
    if(clientReturnStage.load()!=1&&clientReturnStage.load()!=4&&ground_items::NeedsTick()){ Heap heap; const auto w=ReadWorld(runtime,heap); ground_items::Tick(runtime,w.local,netEnabled.load()&&!joinWarpActive.load()&&resetStage.load()<=0); }
    const auto now=Clock::now();
    if(clientReturnStage.load()!=1&&clientReturnStage.load()!=4)TickLiveWorld(runtime,now);
    if(worldDiagEnabled.load())TickWorldDiagnostics(runtime,now);
    static Clock::time_point nextAnimationDiagnostic{};
    if(now>=nextAnimationDiagnostic){
        nextAnimationDiagnostic=now+std::chrono::milliseconds(50);
        Heap heap;
        const auto world=ReadWorld(runtime,heap);
        const bool valid=world.manager && hasInstance.load() && active.entity &&
            world.manager==active.manager && active.slot>0 && active.entity!=world.local &&
            active.profile!=heap.Read<uintptr_t>(world.local+0x508)&&world.Slot(heap,active.slot)==active.entity &&
            heap.Read<int32_t>(active.entity+0x500)==active.key &&
            heap.Read<uintptr_t>(active.entity+0x508)==active.profile;
        animation::Diagnose(runtime,heap,world.local,valid?active.entity:0,active.animation,now);
        death::ObserveLocal(heap,world.local);
    }
    if(now>=nextHealth) {
        nextHealth=now+std::chrono::milliseconds(200);
        Heap heap;
        auto world=ReadWorld(runtime,heap);
        localHealth.store(PackHealth(heap,world.local),std::memory_order_release);
        // active belongs to the frame thread; check its identity again after Tick.
        const bool valid=world.manager && active.entity && active.manager==world.manager &&
            active.local==world.local && world.Slot(heap,active.slot)==active.entity &&
            active.entity!=world.local && heap.Read<int32_t>(active.entity+0x500)==active.key &&
            heap.Read<uintptr_t>(active.entity+0x508)==active.profile;
        auto displayed=valid?PackHealth(heap,active.entity):0;
        if(valid&&(active.death.since!=Clock::time_point{}||combat::authority::MarkedTerminal(heap,active.entity)))
            displayed&=0xffffffff00000000ull;
        mimicHealth.store(displayed,std::memory_order_release);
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
        rewards::Install(runtime);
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
        std::vector<uint64_t> resolverSites;
        for(uint64_t pc=0x6c0cec;pc<0x6c1098;pc+=4){
            if(!TextTarget(runtime,runtime.main.Addr(pc)))break;
            uint32_t op=0;memcpy(&op,reinterpret_cast<const void*>(runtime.main.Addr(pc)),4);
            const uint32_t expected=0x94000000u|(uint32_t((int64_t(0x34f1ec)-int64_t(pc))/4)&0x03ffffffu);
            if(op==expected)resolverSites.push_back(pc);
        }
        // Ghidra identifies three resolver branches. If the loaded image
        // differs, do not activate the virtual destination implementation.
        bool resolverOk=resolverSites.size()==3;
        if(resolverOk)for(const uint64_t pc:resolverSites){
            const uint32_t expected=0x94000000u|(uint32_t((int64_t(0x34f1ec)-int64_t(pc))/4)&0x03ffffffu);
            std::string why;
            const bool hooked=runtime.main.HookCall(pc,expected,reinterpret_cast<const void*>(&JoinResolveDestination),&why);
            resolverOk=resolverOk&&hooked;
            LOGI("PlayerMimic","warp resolver site=%llx hook=%d %s",static_cast<unsigned long long>(pc),int(hooked),why.c_str());
        }
        joinResolveHook=resolverOk;
        LOGI("PlayerMimic","warp virtual destination hook=%d sites=%zu",int(resolverOk),resolverSites.size());
        std::string restError;
        bonfireRestHook=runtime.main.HookCall(0x1861b8,0x94053442,reinterpret_cast<const void*>(&BonfireRestBody),&restError);
        LOGI("PlayerMimic","invasion bonfire gate hook=%d %s",int(bonfireRestHook.load()),restError.c_str());
        animation::InstallHooks(runtime);
    death::InstallResolver(runtime);
        combat::Install(runtime);
        ground_items::Install(runtime);
    } else {
        status = "falha ao instalar hook de frame · consultar log PlayerMimic";
        LOGW("PlayerMimic", "frame hook: %s", error.c_str());
    }
}

void SetWanted(bool enabled,bool invader) {
    if (!installed) return;
    std::lock_guard lock(mutex);
    if(enabled && netEnabled.load()){status="teste offline: saia da sessão P2P e aguarde a retirada das réplicas";return;}
    wanted = enabled;
    wantedInvader=enabled && invader;
    if (!enabled) {combat::SuspendOffline();animation::ClearAnimation();}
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

void SetReplayAttacks(bool enabled) { replayBotAttacks.store(enabled); }
uint64_t Health(bool mimic) { return mimic?mimicHealth.load():localHealth.load(); }
bool HasMimic() { return hasInstance.load(); }
bool ValidateNetworkState(const int32_t* words,size_t count){
    if(!words||count!=kNetWords)return false;
    NetState v{};std::copy_n(words,kNetWords,v.begin());return NetValid(v);
}
std::vector<int32_t> CombatReceipts(){return combat::HostReceipts();}
std::vector<int32_t> PvpReceipts(){return combat::PvpReceipts();}
bool PvpSubmit(int32_t slot,int32_t generation,int32_t map,int32_t damage){return installed&&combat::QueuePvp(slot,generation,map,damage);}
void SetWorldDiagnostics(bool enabled){
    if(worldDiagEnabled.exchange(enabled)!=enabled)++worldDiagEpoch;
    if(!enabled)hybrid_animation::CancelTrial();
    if(!enabled){std::lock_guard lock(worldDiagMutex);worldDiagReport.clear();worldDiagNetworkSample.clear();worldDiagAt={};}
}
void RequestHacTrial(){if(installed.load()&&worldDiagEnabled.load()&&!netEnabled.load())hybrid_animation::ArmTrial(worldDiagEpoch.load());}
std::vector<int32_t> WorldRegistrySample(){
    if(!installed.load()||!netEnabled.load())return {};
    std::lock_guard lock(liveWorldMutex);
    if(liveWorldSampleAt==Clock::time_point{}||Clock::now()-liveWorldSampleAt>std::chrono::milliseconds(500))return {};
    return liveWorldSample;
}
int WorldRegistrySubmit(const int32_t* words,size_t count){
    std::lock_guard lock(liveWorldMutex);
    if(!words&&!count){liveWorldOverlay.Clear();return 0;}
    if(!installed.load()||!netEnabled.load()||netHosting.load()||netLocalRole.load()!=invasion::Role::Ally){++liveWorldRejectedRole;return -1;}
    uint32_t map=0;std::vector<world_registry::Row> rows;
    if(!world_registry::Decode(words,count,map,rows)){++liveWorldRejectedDecode;return -2;}
    const auto now=Clock::now();
    // Recheck the native map under the same lock used by frame acquisition:
    // Java readiness can be obsolete by the time JNI is called.
    if(!world_isolation::MatchingSample(liveWorldSample,liveWorldSampleAt,map,now)){
        liveWorldOverlay.Clear();return 0;
    }
    // A heartbeat refreshes a still-valid overlay without incrementing the
    // number of distinct received catalogs.
    if(liveWorldOverlay.RefreshIfSame(map,rows,now))return 1;
    if(!liveWorldOverlay.Install(map,std::move(rows),now)){++liveWorldRejectedDecode;return -2;}
    ++liveWorldRx;return 1;
}
std::string WorldDiagnostics(){
    if(!installed.load())return "World Research · hook de frame indisponível / Build ID não suportado";
    if(!worldDiagEnabled.load())return "World Research · pausado";
    std::lock_guard lock(worldDiagMutex);
    if(worldDiagAt==Clock::time_point{}||Clock::now()-worldDiagAt>std::chrono::seconds(2))return "World Research · aguardando amostra recente";
    return worldDiagReport;
}
std::string NetworkStatus(){
    std::string out=std::string("Runtime Mimic revision: DEATH-CRITICAL-10\nP2P runtime: ")+(netEnabled.load()?"ativo":"desativado")+
        " · entidades "+std::to_string(netCount.load())+"/5 · estados inválidos "+std::to_string(netRejected.load())+
        "\nP2P aquisição: "+netSampleStatus.load()+" · mapa "+std::to_string(netMap.load())+
        " · amostras "+std::to_string(netSamples.load())+" · recebidos JNI "+std::to_string(netAccepted.load())+
        "\nP2P spawn: "+std::to_string(netSpawnSuccess.load())+"/"+std::to_string(netSpawnAttempts.load())+
        animation::NetworkStatus();
    out+="\n"+combat::StatusLine()+"\n"+death::DeathStatus();
    out+="\nWorld Live · status "+std::to_string(liveWorldStatus.load())+
        " · aplicações verificadas "+std::to_string(liveWorldApplied.load())+
        " · recusadas "+std::to_string(liveWorldSkipped.load())+
        " · restaurações "+std::to_string(liveWorldRestored.load())+
        "\nWorld Live V4 · ObjAct "+std::to_string(liveWorldActCount.load())+
        " · vínculos "+std::to_string(liveWorldLinks.load())+" · sem segurança física "+std::to_string(liveWorldUnsafe.load())+
        " · catálogo "+std::to_string(liveWorldRows.load())+" · timelines "+std::to_string(liveWorldTimelines.load())+
        " · etapa aquisição "+std::to_string(liveWorldAcquireReason.load())+
        " · bloqueios proximidade "+std::to_string(liveWorldNear.load())+" · sem timeline local "+std::to_string(liveWorldNoTimeline.load())+
        "\nWorld Catalog · IDs "+std::to_string(liveWorldObjectIDs.load())+" · físicos "+std::to_string(liveWorldScriptOnly.load())+
        " · snapshots completos RX "+std::to_string(liveWorldRx.load())+" · mecanismos pendentes "+std::to_string(liveWorldPending.load())+
        " · convergentes visuais "+std::to_string(liveWorldConverged.load())+" · indisponíveis "+std::to_string(liveWorldMissing.load())+
        "\nWorld V4 · recursos "+std::to_string(liveWorldResource.load())+" · duração por recurso "+std::to_string(liveWorldResourceDuration.load())+" · sem timeline host "+std::to_string(liveWorldNoHostTimeline.load())+
        " · identidade ausente "+std::to_string(liveWorldIdentityMissing.load())+" · lógica divergente "+std::to_string(liveWorldLogicDiff.load())+
        " · inseguro/conflito "+std::to_string(liveWorldUnsafeTarget.load())+" · escritas bloqueadas "+std::to_string(liveWorldBlockedIsolation.load())+
        " · JNI papel "+std::to_string(liveWorldRejectedRole.load())+" · formato "+std::to_string(liveWorldRejectedDecode.load())+
        "\nWorld Isolation · auditoria "+std::to_string(isolationValid.load())+" · modo "+std::to_string(isolationMode.load())+
        " · regiões pessoais "+std::to_string(isolationPersonal.load())+" · temporárias "+std::to_string(isolationTemp.load())+
        " · compartilhadas "+std::to_string(isolationShared.load())+" · inválidas "+std::to_string(isolationInvalid.load())+
        "\nWorld Native Bridge · ObjAct candidatos "+std::to_string(liveWorldObjActCandidates.load())+" · EMEVD candidato "+std::to_string(liveWorldEmevdCandidate.load())+
        " · execução desativada (isolamento ainda não validado)"+
        "\nWorld Initial/Reconcile · identidades "+std::to_string(liveCompareMatched.load())+
        " · ausentes "+std::to_string(liveCompareMissing.load())+" · flags divergentes "+std::to_string(liveCompareFlags.load())+
        " · visual divergente "+std::to_string(liveCompareVisual.load())+" · visual desconhecido "+std::to_string(liveCompareUnknownVisual.load())+
        " · flags desconhecidas "+std::to_string(liveCompareUnknownFlag.load());
    if(netEnabled.load()||worldDiagEnabled.load()){
        std::lock_guard lock(liveReadReportMutex);out+=liveReadReport;
    }
    out+="\nInvasion · papel local "+std::string(invasion::Name(netLocalRole.load()))+" · "+invasion::LocalVisualStatus()+" · facção nativa não validada";
    out+="\nFogueira · "+std::string(InvasionRestBlocked()?"bloqueada por invasão":"liberada")+" · hook "+(bonfireRestHook.load()?"ON":"OFF")+" · tentativas negadas "+std::to_string(bonfireRestDenied.load())+" · resets remotos negados "+std::to_string(bonfireRemoteDenied.load());
    out+="\nSpawn inicial · "+std::string(joinSpawnStatus.load())+" · mapa "+std::to_string(joinSpawnFrom.load())+" → "+std::to_string(joinSpawnTo.load())+
        " · pedidos "+std::to_string(joinSpawnAttempts.load())+" · confirmados "+std::to_string(joinSpawnVerified.load())+
        "\nWarp inicial · pedidos "+std::to_string(joinWarpRequests.load())+" · mapas confirmados "+std::to_string(joinWarpArrived.load())+" · carregando "+(joinWarpActive.load()?"sim":"não")+
        "\nWarp v2 · token "+std::to_string(joinTokenSeen.load())+" · ticks "+std::to_string(joinFrames.load())+
        " · gate "+joinWarpGate.load()+" · pendente "+std::to_string(joinPendingMap.load())+
        " · região "+std::to_string(joinPendingRegion.load())+" · flag "+std::to_string(joinWarpFlag.load())+
        " · consumidos "+std::to_string(joinWarpConsumed.load())+
        "\nWarp v3 · hook nativo "+std::string(joinLoadHook.load()?"ON":"OFF")+" · posições no loader "+std::to_string(joinLoadPlacements.load())+
        " · correções "+std::to_string(joinPositionRetries.load())+" · erro da posição mm "+std::to_string(joinErrorMm.load());
    out+="\nWarp v4 · destino virtual "+std::string(joinResolveHook.load()?"ON":"fallback")+
        " · resoluções de entrada "+std::to_string(joinResolvePlacements.load())+
        " · resoluções de retorno "+std::to_string(returnResolvePlacements.load());
    out+="\nWarp V5 · mimic ID "+std::to_string(joinLastMimicEntity.load())+
        " · pedidos "+std::to_string(joinMimicRequests.load())+
        " · correspondências nativas "+std::to_string(joinMimicNativeMatches.load())+
        " · fallbacks "+std::to_string(joinMimicFallbacks.load());
    out+="\nRetorno client · "+std::string(clientReturnStatus.load())+" · mapa original "+std::to_string(clientReturnMap.load())+
        " · etapa "+std::to_string(clientReturnStage.load());
    out+="\nFogueira de sessão · pessoal "+std::to_string(clientPersonalCheckpoint.load())+" · host aplicado "+std::to_string(clientSessionCheckpoint.load())+" · sincronizações "+std::to_string(clientCheckpointWrites.load());
    {const auto path=hle::fs::TemporarySavePath();out+="\nSave temporário · "+(path.empty()?std::string("inativo"):path);}
    if(clientReturnStage.load()==5)out+=" · aguardando recarga segura do save pessoal";
    out+="\nWarp v3 XYZ mm · ponto de chegada";
    for(auto& v:joinTargetMm)out+=" "+std::to_string(v.load());
    out+=" · local";
    for(auto& v:joinActualMm)out+=" "+std::to_string(v.load());
    for(size_t i=0;i<kNetPeers;++i){
        auto map=netPeerMap[i].load();auto why=netPeerStatus[i].load();
        if(map)out+="\nP2P vaga "+std::to_string(i)+" · mapa "+std::to_string(map)+" · papel "+invasion::Name(netPeerRole[i].load())+" · "+(why?why:"aguardando");
    }
    return out;
}
std::vector<int32_t> InvasionReward(int32_t action,int32_t token,int32_t souls,int32_t humanity,int32_t resin){
    return rewards::Control(action,token,souls,humanity,resin);
}
int32_t VictoryBanner(int32_t action){
    std::lock_guard lock(victoryBannerMutex);
    if(action<0)return action==-victoryBannerSequence?victoryBannerState:-1;
    if((action!=5&&action!=7)||!installed.load()||victoryBannerState==0||
       Clock::now()<victoryBannerHold)return -1;
    if(victoryBannerSequence==INT32_MAX)victoryBannerSequence=0;
    ++victoryBannerSequence;
    victoryBannerId=action;victoryBannerState=0;
    victoryBannerDeadline=Clock::now()+std::chrono::seconds(2);
    return victoryBannerSequence;
}
int32_t ClientReturn(int32_t action){
    if(action<0)return clientReturnStage.load();
    std::lock_guard lock(clientReturnMutex);
    const int stage=clientReturnStage.load();
    if(action==1&&stage==0){
        clientPersonalCheckpoint=kUnknownCheckpoint;clientSessionCheckpoint=kUnknownCheckpoint;
        clientReturnMap=0;clientReturnSince={};clientReturnReadySince={};clientReturnReadyActor=0;
        clientReturnStatus="aguardando posição local anterior à entrada";
        clientReturnStage=1;
    }else if(action==2&&stage==2){
        clientReturnSince={};clientReturnStatus="retorno solicitado";clientReturnStage=3;
    }else if(action==0&&(stage==1||stage==2)){
        // A modified in-memory checkpoint must never be rebound to the personal save.
        const bool restored=hle::fs::CancelTemporarySave();
        clientReturnStatus=restored?"entrada cancelada":"reinício necessário: save temporário protegido";
        clientReturnStage=restored?0:5;
    }else if(action==2&&stage==1){
        clientReturnStatus="sem origem válida; nenhum warp";
        clientReturnStage=0;
    }
    return clientReturnStage.load();
}
void SetNetwork(bool enabled){
    if(!enabled){
        netHosting=false;
        netLocalRole=invasion::Role::Offline;
        std::lock_guard lock(gateMutex);
        gateCommand={};gateHostAt={};++gateScope;
    }
    if(!enabled){
        WorldRegistrySubmit(nullptr,0);
        std::lock_guard lock(liveWorldMutex);liveWorldSample.clear();liveWorldSampleAt={};
    }
    if(!enabled)combat::Reset();
    const bool old=netEnabled.exchange(enabled);if(old!=enabled){++resetGeneration;resetPending=false;resetStage=-1;rebuildQueued=false;propsQueued=false;}if(!enabled){{std::lock_guard lock(netMutex);netInputs={};joinSpawnToken=0;netHostCheckpoint=kUnknownCheckpoint;netLocalCheckpoint=kUnknownCheckpoint;netLocalAt={};netSampleStatus="desativado";}{std::lock_guard lock(worldProbeMutex);worldProbeAt={};worldProbe={};}}
}
void SetInvasionRoster(bool blocked){
    invasionRosterBlocked=blocked;
    if(blocked&&resetPending.exchange(0))++bonfireRemoteDenied;
}
void RequestWorldReset(uint32_t map){
    if(InvasionRestBlocked()){++bonfireRemoteDenied;return;}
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
    snapshot.reserve(kNetWords+kNetworkHintWords+kNetworkCombatWords);
    snapshot.insert(snapshot.end(),netLocal.begin(),netLocal.end());
    snapshot.insert(snapshot.end(),netLocalHints.begin(),netLocalHints.end());
    snapshot.insert(snapshot.end(),netLocalCombat.begin(),netLocalCombat.end());
    snapshot.push_back(netLocalCheckpoint);
    return snapshot;
}
void NetworkSubmit(const int32_t* words,size_t count){
    const bool withCheckpoint=count==kNetworkRoleFrameWords+1;
    const bool withRoles=withCheckpoint||count==kNetworkRoleFrameWords;
    const bool withCombat=withRoles||count==kNetworkCombatFrameWords;
    const bool oldCombat=count==kNetworkOldCombatFrameWords;
    const bool extended=withCombat||oldCombat||count==kNetworkFrameWords;
    if(!words||!installed||!netEnabled.load()||
       (!extended&&count!=kNetworkLegacyFrameWords&&count!=kNetworkLegacyFrameWords+1))return;
    std::lock_guard lock(netMutex);if(!netEnabled.load())return;
    const size_t stride=kNetWords+3+(extended?kNetworkHintWords:0)+(withCombat?kNetworkCombatWords:oldCombat?5:0);
    const size_t payload=kNetPeers*stride;
    if(withRoles && !invasion::SessionRole(words[payload+2]))return;
    netLocalRole=withRoles?static_cast<invasion::Role>(words[payload+2]):invasion::Role::Offline;
    joinSpawnToken=count>payload?std::max(0,words[payload]):0;
    const bool hosting=extended&&words[payload+1]==1;
    netHostCheckpoint=withCheckpoint&&!hosting&&words[payload+3]==int32_t(invasion::Role::Host)&&
        ValidCheckpoint(words[payload+3+kNetPeers])?words[payload+3+kNetPeers]:kUnknownCheckpoint;
    if(netHosting.exchange(hosting)!=hosting)combat::Reset();
    const auto now=Clock::now();
    for(size_t i=0;i<kNetPeers;++i){
        const auto* p=words+i*stride;
        if(p[0]<=0){netInputs[i]={};continue;}
        NetState v{};std::copy_n(p+3,kNetWords,v.begin());
        auto& old=netInputs[i];
        const int32_t rawRole=withRoles?words[payload+3+i]:0;
        if(withRoles && !invasion::SessionRole(rawRole)){old={};++netRejected;continue;}
        const auto role=static_cast<invasion::Role>(rawRole);
        if(p[1]<=0||p[2]<0||p[2]>1200||!NetValid(v)){
            ++netRejected;
            if(old.generation!=p[0])old={};
            continue;
        }
        if(old.generation==p[0]&&old.sequence>=p[1]){
            if(old.sequence==p[1])old.role=role;
            continue;
        }
        NetHints hints=kEmptyHints;
        if(extended){
            std::copy_n(p+3+kNetWords,kNetworkHintWords,hints.begin());
            if(hints[0]<0||hints[0]>0x1fffffff)hints[0]=-1;
        }
        combat::Packet attack{};
        if(withCombat){
            std::copy_n(p+3+kNetWords+kNetworkHintWords,kNetworkCombatWords,attack.begin());
            attack=combat::Normalize(attack);
        }
        old={p[0],p[1],v,now-std::chrono::milliseconds(p[2]),hints,attack,role};++netAccepted;
    }
}
const char* Status() { return status.load(); }
std::string AnimationStatus() {
    return animation::LocalStatus()+"\n"+combat::StatusLine()+"\nPlayers P2P nativos: "+std::to_string(netCount.load())+" · estados inválidos: "+std::to_string(netRejected.load());
}
} // namespace dsr::player_mimic

#include "runtime/mimic_animation/animation_native.h"
#include "runtime/mimic_death/death_controller.h"
#include "runtime/mimic_death/death_resolver.h"

namespace dsr::player_mimic::animation {
std::atomic<uintptr_t> animationSource{0};
std::atomic<unsigned> animationHooks{0}, animationReplayed{0}, animationSkipped{0}, animationCaptured{0};
std::atomic<int32_t> sourceAnim{-1}, targetAnim{-1}, sourceRequest{-1}, targetRequest{-1};
std::atomic<unsigned> animationResources{0}, resourceRejected{0};
std::atomic<unsigned> animationSimpleHooks{0}, animationOverlayHooks{0};
std::atomic<uintptr_t> updateLocalSlots{0}, updateMimicSlots{0};
std::atomic<uint64_t> localTicks{0}, mimicTicks{0}, manualTicks{0}, suppressedRepeats{0};
std::atomic<int64_t> lastLocalTick{0}, lastMimicTick{0};
std::atomic<float> nativeStep{0};
std::atomic<int> localTickIntervalMs{17};
std::atomic<bool> updateHook{false};
std::atomic<int32_t> localTrack{-1}, mimicTrack{-1};
std::atomic<int32_t> localTrackId{-1}, mimicTrackId{-1};
std::atomic<float> localTrackTime{-1}, mimicTrackTime{-1};
std::atomic<unsigned> localTrackFlags{0}, mimicTrackFlags{0};
std::mutex animationMutex;
std::deque<AnimationCommand> animationQueue;
std::array<std::atomic<uintptr_t>,kNetPeers> remoteSlots{},remoteComponents{};
std::array<std::atomic<unsigned>,kNetPeers> remoteTicks{};
std::atomic<bool> remoteManual{false};
std::array<std::atomic<int64_t>,kNetPeers> remoteLastTick{},remoteLease{};
std::array<std::atomic<uint32_t>,kNetPeers> remoteProtected{},remoteActionMask{};
std::array<std::array<std::atomic<int32_t>,29>,kNetPeers> remoteWanted{};
std::atomic<unsigned> netNativeSuppressed{0},netManualUpdates{0},netLoopRecoveries{0};
std::atomic<unsigned> netTriggersPlayed{0},netTriggersIgnored{0},netTriggersExpired{0},netTriggerLoopsStopped{0};
std::atomic<unsigned> netTriggerPosesReleased{0},netTriggerReleaseRetries{0},netTriggerClaimsReleased{0};
std::atomic<unsigned> netTriggerContinuations{0},netTriggerHandoffDeferred{0};
std::atomic<unsigned> netUpperPoseRestored{0},netCriticalHandleSamples{0},netCriticalFallbackSamples{0},netCriticalPlayed{0};
std::atomic<int32_t> netLastCriticalId{-1};
std::array<network_animation::TriggerIds,kNetPeers> remoteTriggerIds{};
thread_local bool networkPlay=false;

std::atomic<unsigned> netAnimSamples{0},netAnimFallbackSamples{0},netAnimUnavailable{0},netAnimRejected{0};
std::atomic<unsigned> netPhaseCorrections{0},netAnimRestarts{0},netAnimSuppressed{0},netAnimSlotChanges{0};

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
// Remote player is the sole authority over animation requests on its Mimic.
// While the network lease is valid the native behavior/locomotion controllers
// on the Mimic entity must not decide, replace, interrupt or re-issue plays.
// Only the frame-thread networkPlay path (submitClip) is allowed to write.
// Overlays remain open so cosmetic layers native to the engine can still run.
std::optional<uint64_t> SuppressRemotePlay(uintptr_t slots,int32_t id,int32_t slot,int32_t flag,bool overlay=false){
    if(auto terminal=death::SuppressPlay(slots,slot,overlay))return terminal;
    if(networkPlay||!netEnabled.load()||!slots||slot<0||slot>28||slots==updateLocalSlots.load()||slots==updateMimicSlots.load())return {};
    const auto stamp=std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
    for(size_t i=0;i<kNetPeers;++i){
        if(remoteSlots[i].load()!=slots||remoteLease[i].load()<stamp)continue;

        // A lease may outlive a native allocation during warp or respawn.
        Heap heap;
        const auto& rt=GetRuntime();
        const auto live=ReadLivePlayerTable(rt,heap);
        if(!live||slots==Slots(heap,Component(heap,live.local)))return {};
        const auto component=remoteComponents[i].load();
        bool ownedActor=false;
        if(component&&Slots(heap,component)==slots)
            for(size_t entry=1;entry<6;++entry){
                const auto actor=heap.Read<uintptr_t>(live.entries+entry*0x38);
                if(Component(heap,actor)==component&&IsolatedAnimation(rt,heap,live.local,actor)){
                    ownedActor=true;break;
                }
            }
        if(!ownedActor)return {};
        // Full network authority for this slots table. The remote owns the
        // request state; native controllers are execution-only.
        const uint32_t actionMask=remoteActionMask[i].load();
        const uint32_t protectedMask=remoteProtected[i].load();
        const int wanted=remoteWanted[i][slot].load();
        const bool slotOwned=wanted>=0||(protectedMask&(1u<<slot))!=0||
            network_animation::LoopBlocked(actionMask,slot);

        // Always block a loop request that would resurrect a suspended bool
        // or collide with a one-shot that still owns the slot.
        if((flag&1)&&network_animation::LoopBlocked(actionMask,slot)){
            ++netNativeSuppressed;
            return uint64_t(0x1effffffffull);
        }

        // Cosmetic overlays stay native. Everything else under lease is gated.
        if(overlay)return {};

        // Free slot with no network claim: allow native (e.g. transient effects).
        if(!slotOwned)return {};

        const auto record=slots+size_t(slot)*0xa8;
        if(!heap.Contains(record,0xa8)){
            ++netNativeSuppressed;
            return uint64_t(0x1effffffffull);
        }

        const int currentId=heap.Read<int32_t>(record);
        const bool currentLoop=SlotLoops(heap,slots,slot);
        const bool pending=heap.Read<uint8_t>(record+0xa1)!=0;
        const bool owned=(protectedMask&(1u<<slot))!=0 || wanted>=0;

        // Network wants a specific clip on this slot. Refuse any competing
        // native request (different id, different loop mode, or stop).
        if(wanted>=0){
            if(id!=wanted||bool(flag&1)!=currentLoop||currentId!=wanted){
                // Preserve the live network request; return its real handle
                // so callers that check the result do not treat it as failure.
                if(owned||pending||currentId==wanted){
                    ++netNativeSuppressed;
                    return uint64_t(uint32_t(wanted))|(uint64_t(uint32_t(slot))<<32);
                }
                ++netNativeSuppressed;
                return uint64_t(0x1effffffffull);
            }
            // Identical re-issue of the owned request: swallow it so the
            // native Play path never dirties blend/time (97388 side-effect).
            if(currentLoop){
                if(!(flag&1)){++netNativeSuppressed;return uint64_t(0x1effffffffull);}
                const auto key=heap.Read<uint32_t>(record+4);
                if(!pending){
                    const auto manager=heap.Read<uintptr_t>(slots+0x1310);
                    const auto track=(key&0xffff)<=5&&heap.Contains(manager,0x38)?
                        heap.Read<uintptr_t>(manager+8+(key&0xffff)*8):0;
                    if(!heap.Contains(track,0x180)||heap.Read<uint32_t>(track)!=key||
                       FinishedRemoteTrigger(heap,remoteComponents[i].load(),slots,slot)){
                        // Track really gone — allow network recovery path only.
                        return {};
                    }
                }
            }else{
                if(!pending&&FinishedRemoteTrigger(heap,remoteComponents[i].load(),slots,slot)){
                    ++netNativeSuppressed;return uint64_t(0x1effffffffull);
                }
            }
            ++netNativeSuppressed;
            return uint64_t(uint32_t(id))|(uint64_t(uint32_t(slot))<<32);
        }

        // Protected or action-owned without an explicit wanted (edge during
        // transition): still block native writes.
        ++netNativeSuppressed;
        if(currentId>=0)
            return uint64_t(uint32_t(currentId))|(uint64_t(uint32_t(slot))<<32);
        return uint64_t(0x1effffffffull);
    }
    return {};
}
// Native AAPCS64 signature: x0 slots, w1 id, w2 slot, w3 flag, w4 variant,
// s0 blend, s1 rate. Return value is the native packed 64-bit handle.
uint64_t NativePlayHook(uintptr_t slots,int32_t id,int32_t slot,int32_t flag,int32_t variant,float blend,float rate) {
    if(auto h=SuppressRemotePlay(slots,id,slot,flag)){death::TraceRequest(slots,id,slot,flag,variant,blend,rate,*h,true);return *h;}
    const auto result=Call<uint64_t>(GetRuntime(),kNativePlay,slots,id,slot,flag,variant,blend,rate);
    death::TraceRequest(slots,id,slot,flag,variant,blend,rate,result,false);
    CaptureAnimation(slots,id,slot,flag,variant,blend,rate);
    return result;
}
uint64_t NativeSimpleHook(uintptr_t slots,int32_t id,int32_t slot,int32_t flag) {
    if(auto h=SuppressRemotePlay(slots,id,slot,flag)){death::TraceRequest(slots,id,slot,flag,0,0.f,0.f,*h,true);return *h;}
    const auto result=Call<uint64_t>(GetRuntime(),kNativePlaySimple,slots,id,slot,flag);
    death::TraceRequest(slots,id,slot,flag,0,0.f,0.f,result,false);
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
int32_t RequestedId(const Heap& heap,uintptr_t component,int which) {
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
        const auto stamp=TickStamp(),previous=lastLocalTick.exchange(stamp);
        const auto interval=stamp-previous;
        if(previous>0&&interval>=4&&interval<=100){
            const int old=localTickIntervalMs.load();
            localTickIntervalMs.store((old*3+int(interval)+2)/4);
        }
        nativeStep.store(step);++localTicks;
    }else if(slots && slots==updateMimicSlots.load(std::memory_order_acquire)){
        ++mimicTicks;lastMimicTick.store(TickStamp());
    }else if(slots&&!remoteManual.load()){
        for(size_t i=0;i<kNetPeers;++i)if(slots==remoteSlots[i].load()){++remoteTicks[i];remoteLastTick[i]=TickStamp();break;}
    }
}
void InstallHooks(Runtime& runtime){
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
}
void ResetLocalDiagnostics(){
    animationReplayed=0;animationSkipped=0;animationCaptured=0;resourceRejected=0;
    mimicTicks=0;manualTicks=0;suppressedRepeats=0;lastMimicTick=0;
}
LocalCounters GetLocalCounters(){return {animationHooks.load(),animationReplayed.load(),animationSkipped.load()};}
void Diagnose(const Runtime& runtime,const Heap& heap,uintptr_t local,uintptr_t entity,LocalState& state,Clock::time_point now){
        const auto component=Component(heap,local);
        const auto ss=Slots(heap,component);
        if(updateLocalSlots.exchange(ss)!=ss){localTicks=0;lastLocalTick=0;localTickIntervalMs=17;}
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
        if(entity){
            const auto target=Component(heap,entity);
            const auto targetIds=player_reader::ReadAnimationIds(target,heap.base,heap.size,read);
            targetAnim.store(targetIds[1]>=0?targetIds[1]:Locomotion(runtime,heap,target));
            targetRequest.store(RequestedId(heap,target));
            const auto ds=Slots(heap,target);
            if(updateMimicSlots.exchange(ds)!=ds){lastMimicTick=0;}
            const auto probe=ProbeTrack(heap,target);
            mimicTrack.store(probe.key);mimicTrackId.store(probe.id);mimicTrackTime.store(probe.time);mimicTrackFlags.store(probe.flags);
            if(now>=state.nextGraphLog){
                state.nextGraphLog=now+std::chrono::seconds(2);
                LOGI("PlayerMimic","graph source ticks=%llu id=%d track=%d time=%.3f flags=%x; mimic native=%llu manual=%llu id=%d track=%d time=%.3f flags=%x repeat=%llu",
                  (unsigned long long)localTicks.load(),localProbe.id,localProbe.key,localProbe.time,localProbe.flags,
                  (unsigned long long)mimicTicks.load(),(unsigned long long)manualTicks.load(),probe.id,probe.key,probe.time,probe.flags,(unsigned long long)suppressedRepeats.load());
            }
        }else {
            targetAnim.store(-1);targetRequest.store(-1);animationResources.store(0);
            updateMimicSlots.store(0);mimicTrack.store(-1);mimicTrackId.store(-1);mimicTrackTime.store(-1);mimicTrackFlags.store(0);
        }
}
std::string LocalStatus() {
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
        " · repetições evitadas: "+std::to_string(suppressedRepeats.load());
}
std::string NetworkStatus(){
    return
        "\nP2P animação · amostras "+std::to_string(netAnimSamples.load())+" · fallback "+std::to_string(netAnimFallbackSamples.load())+
        " · grafo indisponível "+std::to_string(netAnimUnavailable.load())+" · comandos recusados "+std::to_string(netAnimRejected.load())+
        "\nP2P animação · correções de fase "+std::to_string(netPhaseCorrections.load())+" · novas instâncias "+std::to_string(netAnimRestarts.load())+
        "\nAnimação v3 · replays evitados "+std::to_string(netAnimSuppressed.load())+" · mudanças de slots "+std::to_string(netAnimSlotChanges.load())+
        "\nAnimação v4 · replays nativos evitados "+std::to_string(netNativeSuppressed.load())+
        " · recuperação de loops "+std::to_string(netLoopRecoveries.load())+" · ticks fallback "+std::to_string(netManualUpdates.load())+
        "\nTriggers · executados "+std::to_string(netTriggersPlayed.load())+" · duplicados evitados "+std::to_string(netTriggersIgnored.load())+
        " · expirados "+std::to_string(netTriggersExpired.load())+" · loops encerrados "+std::to_string(netTriggerLoopsStopped.load())+
        "\nTrigger release · poses liberadas "+std::to_string(netTriggerPosesReleased.load())+
        " · claims liberados "+std::to_string(netTriggerClaimsReleased.load())+
        " · novas tentativas "+std::to_string(netTriggerReleaseRetries.load())+
        "\nHAC action handoff · continuações "+std::to_string(netTriggerContinuations.load())+
        " · liberações adiadas "+std::to_string(netTriggerHandoffDeferred.load())+
        " · poses superiores restauradas "+std::to_string(netUpperPoseRestored.load())+
        "\nHAC críticas · amostras handle "+std::to_string(netCriticalHandleSamples.load())+
        " · amostras slot especial "+std::to_string(netCriticalFallbackSamples.load())+
        " · reproduzidas "+std::to_string(netCriticalPlayed.load())+" · último ID "+std::to_string(netLastCriticalId.load());
}
} // namespace dsr::player_mimic::animation

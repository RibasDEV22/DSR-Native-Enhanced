#pragma once
#include "runtime/mimic_death/death_resolver.h"
// Included after the combat runtime's binding and verified call-site helpers.
// Native authority adapter for offline Mimics and registered remote Mimics
// in each local world. No forced HP writes or global protection overrides.
namespace dsr::player_mimic::combat::authority {
inline constexpr uint64_t kHitProcess=0x2d6b88,kHitApply=0x2d7adc,kSetHp=0x2cf8cc;
inline constexpr uint64_t kNpcVtable=0x1b02148,kPlayerVtable=0x1b02b20;
inline std::atomic<bool> processHook{false},applyHook{false};
inline std::atomic<unsigned> processHits{0},applyHits{0},visualHits{0},hpChanged{0},hpUnchanged{0},otherTargets{0},identityRejected{0};
inline std::atomic<unsigned> invasionBlocked{0},pvpHits{0},pvpHpChanged{0};
inline std::atomic<unsigned> pvpIncoming{0},pvpOutgoing{0},pvpIncomingReduced{0},pvpOutgoingReduced{0},pvpProcessed{0};
inline std::atomic<unsigned> hpHooks{0},setterCalls{0},applySites{0},processSites{0};
inline std::atomic<unsigned> pvpNativeEntries{0},pvpNativeApply{0},pvpPolicyNative{0},pvpRecovery{0},pvpNoHp{0};
inline std::atomic<unsigned> botRawIncoming{0},botRawOutgoing{0};
inline std::atomic<unsigned> hostProcessHits{0},hostApplyHits{0},hostHpChanged{0},hostHpUnchanged{0};
inline std::atomic<unsigned> clientProcessHits{0},clientApplyHits{0},clientHpChanged{0},clientHpUnchanged{0},unboundHits{0};
inline std::atomic<uint32_t> lastMode{0},lastProtect{0},lastWorldProtect{0},lastTargetFlags{0},lastDamageBits{0};
inline std::atomic<int32_t> lastDamage{0},lastBefore{0},lastAfter{0};
inline std::atomic<uint64_t> lastTargetClass{0};
// Logical terminal HP is tracked separately from the temporary presentation
// HP. Only an owned replica may be staged; never stage the actual player.
struct TerminalMark { uintptr_t actor=0,profile=0; int32_t key=0; Clock::time_point at{}; };
inline std::mutex terminalMutex;
inline std::array<TerminalMark,6> terminalMarks{};
inline std::atomic<unsigned> deferredFatal{0};
inline Clock::time_point TerminalAt(const Heap& heap,uintptr_t actor){
    std::lock_guard lock(terminalMutex);
    for(const auto& m:terminalMarks)
        if(m.actor==actor&&actor&&heap.Contains(actor,0x510)&&
           heap.Read<uintptr_t>(actor+0x508)==m.profile&&heap.Read<int32_t>(actor+0x500)==m.key)return m.at;
    return {};
}
inline bool MarkedTerminal(const Heap& heap,uintptr_t actor){return TerminalAt(heap,actor)!=Clock::time_point{};}
inline void ClearTerminal(uintptr_t actor){
    std::lock_guard lock(terminalMutex);
    for(auto& m:terminalMarks)if(m.actor==actor)m={};
}
inline bool StageTerminal(const Heap& heap,const Binding& b){
    const auto& rt=GetRuntime();const auto live=ReadLivePlayerTable(rt,heap);
    if(!live||b.manager!=live.manager||!RegisteredMimic(rt,heap,live,b.actor,b.profile,b.key)||
       !b.actor||b.slot<1||b.slot>5||heap.Read<uintptr_t>(live.entries+b.slot*0x38)!=b.actor||!heap.Contains(b.actor,0x510)||
       heap.Read<uintptr_t>(b.actor+0x508)!=b.profile||heap.Read<int32_t>(b.actor+0x500)!=b.key)return false;
    std::lock_guard lock(terminalMutex);
    auto& mark=terminalMarks[b.slot];
    if(mark.actor!=b.actor||mark.profile!=b.profile||mark.key!=b.key){
        mark={b.actor,b.profile,b.key,Clock::now()};++deferredFatal;
        death::ArmFatalTrace(heap,b.actor,b.slot);
    }
    return true;
}
struct Scope {
    uintptr_t victim=0;
    Scope* parent=nullptr;
    bool setterCalled=false;
    bool deferReplica=false,logicalZero=false;
    Binding replica{};
};
inline thread_local Scope* currentHit=nullptr;
struct ScopedHit {
    Scope scope{};
    explicit ScopedHit(uintptr_t victim):scope{victim,currentHit}{currentHit=&scope;}
    ~ScopedHit(){currentHit=scope.parent;}
    ScopedHit(const ScopedHit&)=delete;
    ScopedHit& operator=(const ScopedHit&)=delete;
};
inline bool Registered(const Runtime& rt,const Heap& heap,const Binding& b,
                       uintptr_t manager,uintptr_t entries,uintptr_t local,bool offline){
    return b.actor&&b.actor!=local&&b.profile&&b.profile!=heap.Read<uintptr_t>(local+0x508)&&b.manager==manager&&b.slot>=1&&b.slot<6&&
       ReservedMimicKey(b.key)&&(!offline||b.key==32765||b.key==32766)&&
       heap.Contains(b.actor,0x510)&&heap.Contains(b.profile,0x640)&&
       heap.Read<uintptr_t>(b.actor)==rt.main.Addr(kPlayerVtable)&&
       heap.Read<uintptr_t>(b.actor+0x508)==b.profile&&
       heap.Read<int32_t>(b.actor+0x500)==b.key&&
       heap.Read<uintptr_t>(entries+b.slot*0x38)==b.actor;
}
inline bool FreshBinding(const Binding& b){
    const auto age=std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-b.at).count();
    return b.at!=Clock::time_point{}&&age>=0&&age<=kMaxAge;
}
inline HitAuthority Eligible(const Runtime& rt,const Heap& heap,uintptr_t victim,uintptr_t attacker,Binding* accepted=nullptr){
    if(!victim||!attacker||victim==attacker)return HitAuthority::None;
    const bool online=netEnabled.load(),offline=offlineBound.load()&&hasInstance.load();
    if(!online&&!offline)return HitAuthority::None;
    if(!heap.Contains(victim,0x4b8)||!heap.Contains(attacker,0x510))return HitAuthority::None;
    uintptr_t manager=0;
    std::memcpy(&manager,reinterpret_cast<const void*>(rt.main.Addr(0x22cf620)),sizeof(manager));
    if(!heap.Contains(manager,0x68)||heap.Read<int32_t>(manager+0x30)!=6)return HitAuthority::None;
    const auto entries=heap.Read<uintptr_t>(manager+0x38);
    const auto local=heap.Read<uintptr_t>(manager+0x60);
    if(!heap.Contains(entries,6*0x38)||!heap.Contains(local,0x510)||
       heap.Read<uintptr_t>(entries)!=local||heap.Read<uintptr_t>(local)!=rt.main.Addr(kPlayerVtable))
        return HitAuthority::None;
    const auto table=heap.Read<uintptr_t>(victim);
    const auto base=rt.main.Addr(0);
    lastTargetClass=table>=base?uint64_t(table-base):0;
    Binding a{},v{};bool aOffline=false,vOffline=false;
    {
        std::lock_guard lock(combatMutex);
        if(offline&&offlineTarget.actor==attacker){a=offlineTarget;aOffline=true;}
        if(offline&&offlineTarget.actor==victim){v=offlineTarget;vOffline=true;}
        if(online)for(const auto& b:targets){
            if(!a.actor&&b.actor==attacker)a=b;
            if(!v.actor&&b.actor==victim)v=b;
        }
    }
    const bool aLocal=attacker==local,vLocal=victim==local;
    const auto localRole=online?invasion::localRole.load():invasion::Role::Host;
    if(!aLocal&&!Registered(rt,heap,a,manager,entries,local,aOffline)){
        if(a.actor)++identityRejected;
        else if(heap.Read<uintptr_t>(attacker)==rt.main.Addr(kPlayerVtable)&&
                ReservedMimicKey(heap.Read<int32_t>(attacker+0x500)))++unboundHits;
        return HitAuthority::None;
    }
    if((!aLocal&&MarkedTerminal(heap,attacker))||(!vLocal&&MarkedTerminal(heap,victim)))return HitAuthority::Blocked;
    const auto aRole=aLocal?localRole:a.role;
    const bool vReplica=!vLocal&&table==rt.main.Addr(kPlayerVtable)&&Registered(rt,heap,v,manager,entries,local,vOffline);
    const auto target=table==rt.main.Addr(kNpcVtable)?invasion::Target::Npc:
                      (vLocal||vReplica)?invasion::Target::Player:invasion::Target::Other;
    const auto vRole=vLocal?localRole:v.role;
    const bool diagnosticPair=(!online)&&(aOffline||vOffline);
    const auto decision=diagnosticPair?
        invasion::DecideOfflineHit(aRole,vRole,target,aOffline,vOffline):
        invasion::DecideHit(aRole,vRole,target,!aLocal,vReplica);
    if(decision==invasion::HitDecision::Block)return HitAuthority::Blocked;
    if(decision!=invasion::HitDecision::Authorize){if(target==invasion::Target::Player)++pvpPolicyNative;if(!aLocal)++otherTargets;return HitAuthority::None;}
    if((!aLocal&&!FreshBinding(a))||(vReplica&&!FreshBinding(v))||
       heap.Read<int32_t>(victim+0x388)<=0)return HitAuthority::None;
    if(accepted){if(!aLocal)*accepted=a;else if(vReplica)*accepted=v;}
    return LocalAuthority(aOffline||vOffline,online,netHosting.load());
}
// Observe player-class contacts even if policy later rejects the binding.
inline bool PlayerContact(const Runtime& rt,const Heap& heap,uintptr_t victim,uintptr_t attacker){
    return victim&&attacker&&victim!=attacker&&heap.Contains(victim,0x510)&&heap.Contains(attacker,0x510)&&
        heap.Read<uintptr_t>(victim)==rt.main.Addr(kPlayerVtable)&&
        heap.Read<uintptr_t>(attacker)==rt.main.Addr(kPlayerVtable);
}
inline void Capture(const Runtime& rt,const Heap& heap,uintptr_t victim,const void* payload,uintptr_t flags){
    lastMode=uint32_t(flags);
    lastProtect=heap.Read<uint32_t>(victim+0x4b0);
    // 0x275 is unaligned; Heap::Read<uint32_t> would silently return zero.
    uint32_t protection=0;std::memcpy(&protection,reinterpret_cast<const void*>(victim+0x275),4);
    lastTargetFlags=protection;
    uint8_t global=0;
    std::memcpy(&global,reinterpret_cast<const void*>(rt.main.Addr(0x22cf662)),1);
    lastWorldProtect=global;
    uint32_t bits=0;std::memcpy(&bits,static_cast<const std::byte*>(payload)+0x18c,4);
    lastDamageBits=bits;
    int32_t value=0;std::memcpy(&value,&bits,4);
    // Native packet serialization reads this word as a signed integer.
    // Retain the raw bits; tolerate float representation for display only.
    if(value<0||value>1000000){
        float v=0;std::memcpy(&v,&bits,4);
        value=std::isfinite(v)&&v>=0.f&&v<=1000000.f?int32_t(v):0;
    }
    lastDamage=value;
}
inline void Process(uintptr_t victim,uintptr_t attacker,void* payload,uintptr_t mode,
                    uintptr_t arg5,uintptr_t arg6,uintptr_t arg7,uintptr_t arg8){
    const auto& rt=GetRuntime();
    const auto original=[&](uintptr_t flags){
        dsr_guest_call8(reinterpret_cast<const void*>(rt.main.Addr(kHitProcess)),
                        victim,attacker,reinterpret_cast<uintptr_t>(payload),
                        flags,arg5,arg6,arg7,arg8);
    };
    Heap heap;
    if(payload&&PlayerContact(rt,heap,victim,attacker))++pvpNativeEntries;
    Binding accepted{};
    const auto authority=payload?Eligible(rt,heap,victim,attacker,&accepted):HitAuthority::None;
    if(authority==HitAuthority::Blocked){++invasionBlocked;return;}
    if(authority==HitAuthority::None){original(mode);return;}
    if(heap.Read<uintptr_t>(victim)==rt.main.Addr(kPlayerVtable))++pvpProcessed;
    if(authority==HitAuthority::Host)++hostProcessHits;
    else if(authority==HitAuthority::Client)++clientProcessHits;
    else ++processHits;
    if(mode&1u)++visualHits;
    // Propagate authority to the entire native hit pipeline, including its
    // reaction/death logic; preserve all other flags and all arguments.
    const bool incomingPvp=authority!=HitAuthority::Offline&&accepted.actor==attacker&&
        heap.Read<uintptr_t>(victim)==rt.main.Addr(kPlayerVtable);
    // Online attacker owns hit detection. The victim's replica simulation
    // can still show reactions but must not apply the same HP loss twice.
    original(incomingPvp?mode|uintptr_t(1):NativeHitMode(mode,authority));
}
inline void Apply(uintptr_t victim,uintptr_t attacker,void* payload,uintptr_t arg4,uintptr_t mode){
    const auto& rt=GetRuntime();
    const auto original=[&](uintptr_t flags){Call(rt,kHitApply,victim,attacker,payload,arg4,flags);};
    Heap heap;
    if(payload&&PlayerContact(rt,heap,victim,attacker)){
        ++pvpNativeApply;
        std::lock_guard lock(combatMutex);
        if(offlineBound.load()&&offlineTarget.actor==attacker)++botRawIncoming;
        if(offlineBound.load()&&offlineTarget.actor==victim)++botRawOutgoing;
    }
    Binding accepted{};
    const auto authority=payload?Eligible(rt,heap,victim,attacker,&accepted):HitAuthority::None;
    if(authority==HitAuthority::Blocked){++invasionBlocked;return;}
    if(authority==HitAuthority::None){original(mode);return;}
    const auto targetTable=heap.Read<uintptr_t>(victim);
    const bool pvp=targetTable==rt.main.Addr(kPlayerVtable);
    // For an authorized player hit the accepted binding is the replica.
    // Its identity tells us which side is local without guessing team flags.
    const bool incoming=pvp&&accepted.actor==attacker;
    if(pvp){++pvpHits;if(incoming)++pvpIncoming;else ++pvpOutgoing;}
    if(authority==HitAuthority::Host)++hostApplyHits;
    else if(authority==HitAuthority::Client)++clientApplyHits;
    else ++applyHits;
    if(mode&1u)++visualHits;
    const int32_t before=heap.Read<int32_t>(victim+0x388);
    Capture(rt,heap,victim,payload,mode);
    // No reinterpretation or threshold can veto a legitimate native hit.
    // Preserve invulnerability and all other native checks. Apply only once.
    ScopedHit hit(victim);
    // Keep a registered replica renderable while its terminal animation
    // plays. Logical damage and outgoing PvP receipts still report zero.
    hit.scope.deferReplica=pvp&&!incoming&&accepted.actor==victim;
    if(hit.scope.deferReplica)hit.scope.replica=accepted;
    original(incoming&&authority!=HitAuthority::Offline?mode|uintptr_t(1):NativeHitMode(mode,authority));
    // A disappearing/recycled target must never be interpreted as zero HP.
    if(!heap.Contains(victim,0x4b8)||heap.Read<uintptr_t>(victim)!=targetTable)return;
    int32_t after=hit.scope.logicalZero?0:heap.Read<int32_t>(victim+0x388);
    if(pvp){
        // Incoming online replicas are presentation-only; the sender's
        // confirmed receipt owns their actual damage. Offline and outgoing
        // online contacts can recover a skipped native HP application.
        const bool owner=authority==HitAuthority::Offline||!incoming;
        int32_t damage=0;std::memcpy(&damage,static_cast<const std::byte*>(payload)+0x18c,4);
        uint32_t targetFlags=0;std::memcpy(&targetFlags,reinterpret_cast<const void*>(victim+0x275),4);
        uint8_t worldFlags=0;std::memcpy(&worldFlags,reinterpret_cast<const void*>(rt.main.Addr(0x22cf662)),1);
        // Revalidate the registered pair after the native call. A native
        // setter (including an unchanged value) is authoritative; do not
        // bypass it. Unknown/nonzero protection words disable recovery.
        const bool valid=owner&&hpHooks.load()==2&&Eligible(rt,heap,victim,attacker)==authority;
        if(invasion::RecoverPlayerHit(valid,hit.scope.setterCalled,before,after,damage,
              heap.Read<uint32_t>(victim+0x4b0),targetFlags,worldFlags)){
            const bool terminal=damage>=before&&hit.scope.deferReplica&&StageTerminal(heap,accepted);
            Call(rt,kSetHp,victim,terminal?1:damage>=before?0:before-damage);
            after=terminal?0:heap.Read<int32_t>(victim+0x388);
            if(after<before)++pvpRecovery;
        }
        if(owner&&after==before)++pvpNoHp;
    }
    lastBefore=before;lastAfter=after;
    if(pvp){
        if(after<before){
            ++pvpHpChanged;
            if(incoming)++pvpIncomingReduced;
            else {++pvpOutgoingReduced;if(authority!=HitAuthority::Offline)RecordPvp(accepted,before,after);}
        }
        return;
    }
    if(authority==HitAuthority::Host){
        if(after<before){++hostHpChanged;RecordHostReceipt(accepted,before,after);}
        else ++hostHpUnchanged;
    }
    else if(authority==HitAuthority::Client){if(after<before)++clientHpChanged;else ++clientHpUnchanged;}
    else if(after<before)++hpChanged;else ++hpUnchanged;
}
inline void ObserveHp(uintptr_t victim,int32_t value){
    const auto& rt=GetRuntime();
    if(currentHit&&currentHit->victim==victim){
        currentHit->setterCalled=true;++setterCalls;
        if(value<=0&&currentHit->deferReplica){
            Heap heap;
            if(StageTerminal(heap,currentHit->replica)){
                currentHit->logicalZero=true;
                value=1;
            }
        }
    }
    Call(rt,kSetHp,victim,value);
}
inline bool Patch(Runtime& rt,uint64_t site,uint64_t target,const void* hook){
    if(!site||!TextTarget(rt,rt.main.Addr(target)))return false;
    const uint32_t expected=0x94000000u|(uint32_t((int64_t(target)-int64_t(site))/4)&0x03ffffffu);
    std::string error;
    const bool ok=rt.main.HookCall(site,expected,hook,&error);
    if(!ok)LOGW("MimicCombat","authority hook at %llx: %s",static_cast<unsigned long long>(site),error.c_str());
    return ok;
}
inline void Install(Runtime& rt){
    // Locate exact direct BL callers of the two verified native hit
    // functions throughout the executable text. Player-target dispatch can
    // originate outside the original NPC-focused caller window.
    // Preserve the same ABI and arguments; Eligible still restricts every
    // change to validated actors. Never patch indirect calls or tail jumps.
    const uint64_t textBegin=rt.main_nso.text.mem_offset;
    const uint64_t textEnd=textBegin+rt.main_nso.text.size;
    for(uint64_t pc=textBegin;pc+4<=textEnd;pc+=4){
        if(!TextTarget(rt,rt.main.Addr(pc)))break;
        uint32_t op=0;std::memcpy(&op,reinterpret_cast<const void*>(rt.main.Addr(pc)),4);
        if((op&0xfc000000u)!=0x94000000u)continue;
        const auto branch=static_cast<int32_t>(op<<6)>>6;
        const int64_t target=int64_t(pc)+int64_t(branch)*4;
        if(target==int64_t(kHitProcess)&&Patch(rt,pc,kHitProcess,reinterpret_cast<const void*>(&Process))){
            processHook=true;++processSites;
        }else if(target==int64_t(kHitApply)&&Patch(rt,pc,kHitApply,reinterpret_cast<const void*>(&Apply))){
            applyHook=true;++applySites;
        }
    }
    // Observe both native HP-setter call sites inside application, not globally.
    for(uint64_t pc=0x2d7adc;pc<0x2d807c;pc+=4){
        if(!TextTarget(rt,rt.main.Addr(pc)))break;
        uint32_t op=0;std::memcpy(&op,reinterpret_cast<const void*>(rt.main.Addr(pc)),4);
        const uint32_t expected=0x94000000u|(uint32_t((int64_t(kSetHp)-int64_t(pc))/4)&0x03ffffffu);
        if(op==expected&&Patch(rt,pc,kSetHp,reinterpret_cast<const void*>(&ObserveHp)))++hpHooks;
    }
    LOGI("MimicCombat","native authority process=%d apply=%d hp observers=%u",int(processHook.load()),int(applyHook.load()),hpHooks.load());
}
inline std::string StatusLine(){
    return "Hit offline · processamento "+std::string(processHook.load()?"ON":"OFF")+
        " ("+std::to_string(processSites.load())+") · aplicação "+std::string(applyHook.load()?"ON":"OFF")+
        " ("+std::to_string(applySites.load())+")"+
        " · entradas "+std::to_string(processHits.load())+" · hits "+std::to_string(applyHits.load())+
        " · modo visual "+std::to_string(visualHits.load())+
        " · setters "+std::to_string(setterCalls.load())+" (hooks "+std::to_string(hpHooks.load())+"/2)"+
        " · HP reduzido "+std::to_string(hpChanged.load())+" · HP inalterado "+std::to_string(hpUnchanged.load())+
        "\nHit online · autoridade "+std::string(netEnabled.load()?(netHosting.load()?"host":"cliente local"):"sem sessão")+
        " · entradas "+std::to_string(hostProcessHits.load())+" · hits "+std::to_string(hostApplyHits.load())+
        " · HP reduzido "+std::to_string(hostHpChanged.load())+" · HP inalterado "+std::to_string(hostHpUnchanged.load())+
        "\nHit cliente · entradas "+std::to_string(clientProcessHits.load())+
        " · hits "+std::to_string(clientApplyHits.load())+
        " · HP reduzido "+std::to_string(clientHpChanged.load())+
        " · HP inalterado "+std::to_string(clientHpUnchanged.load())+
        " · Mimic sem vínculo "+std::to_string(unboundHits.load())+
        "\nInvasion combat · bloqueios "+std::to_string(invasionBlocked.load())+" · PvP "+std::to_string(pvpHits.load())+" · HP reduzido "+std::to_string(pvpHpChanged.load())+
        "\nPvP · processamento "+std::to_string(pvpProcessed.load())+
        " · recebido "+std::to_string(pvpIncoming.load())+" / HP reduzido "+std::to_string(pvpIncomingReduced.load())+
        " · causado "+std::to_string(pvpOutgoing.load())+" / HP reduzido "+std::to_string(pvpOutgoingReduced.load())+
        "\nMimic HP lógico · fatais diferidos "+std::to_string(deferredFatal.load())+
        "\nBot contatos brutos · atacante "+std::to_string(botRawIncoming.load())+
        " · alvo "+std::to_string(botRawOutgoing.load())+
        "\nPvP diagnóstico · contatos "+std::to_string(pvpNativeEntries.load())+
        " · aplicação nativa "+std::to_string(pvpNativeApply.load())+
        " · política nativa "+std::to_string(pvpPolicyNative.load())+
        " · recuperados "+std::to_string(pvpRecovery.load())+
        " · sem HP "+std::to_string(pvpNoHp.load())+
        "\nPvP rede · fila "+std::to_string(pvpQueued.load())+" · aplicados "+std::to_string(pvpApplied.load())+" · descartados "+std::to_string(pvpDiscarded.load())+
        "\nÚltimo dano · "+std::to_string(lastDamage.load())+" · bits "+std::to_string(lastDamageBits.load())+
        " · HP "+std::to_string(lastBefore.load())+" → "+std::to_string(lastAfter.load())+
        " · modo "+std::to_string(lastMode.load())+
        " · flags HP "+std::to_string(lastProtect.load())+" · proteção "+std::to_string(lastTargetFlags.load())+
        " · proteção global "+std::to_string(lastWorldProtect.load())+
        " · classe "+std::to_string(lastTargetClass.load())+
        " · classes não elegíveis "+std::to_string(otherTargets.load())+
        " · identidade recusada "+std::to_string(identityRejected.load());
}
}

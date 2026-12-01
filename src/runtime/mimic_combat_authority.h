#pragma once
// Included after the combat runtime's binding and verified call-site helpers.
// Native authority adapter for offline Mimics and registered remote Mimics
// in each local world. No forced HP writes or global protection overrides.
namespace dsr::player_mimic::combat::authority {
inline constexpr uint64_t kHitProcess=0x2d6b88,kHitApply=0x2d7adc,kSetHp=0x2cf8cc;
inline constexpr uint64_t kNpcVtable=0x1b02148,kPlayerVtable=0x1b02b20;
inline std::atomic<bool> processHook{false},applyHook{false};
inline std::atomic<unsigned> processHits{0},applyHits{0},visualHits{0},hpChanged{0},hpUnchanged{0},otherTargets{0},identityRejected{0};
inline std::atomic<unsigned> hpHooks{0},setterCalls{0},applySites{0},processSites{0};
inline std::atomic<unsigned> hostProcessHits{0},hostApplyHits{0},hostHpChanged{0},hostHpUnchanged{0};
inline std::atomic<unsigned> clientProcessHits{0},clientApplyHits{0},clientHpChanged{0},clientHpUnchanged{0},unboundHits{0};
inline std::atomic<uint32_t> lastMode{0},lastProtect{0},lastWorldProtect{0},lastTargetFlags{0},lastDamageBits{0};
inline std::atomic<int32_t> lastDamage{0},lastBefore{0},lastAfter{0};
inline std::atomic<uint64_t> lastTargetClass{0};
struct Scope {
    uintptr_t victim=0;
    Scope* parent=nullptr;
};
inline thread_local Scope* currentHit=nullptr;
struct ScopedHit {
    Scope scope{};
    explicit ScopedHit(uintptr_t victim):scope{victim,currentHit}{currentHit=&scope;}
    ~ScopedHit(){currentHit=scope.parent;}
    ScopedHit(const ScopedHit&)=delete;
    ScopedHit& operator=(const ScopedHit&)=delete;
};
inline HitAuthority Eligible(const Runtime& rt,const Heap& heap,uintptr_t victim,uintptr_t attacker,Binding* accepted=nullptr){
    if(!victim||!attacker||victim==attacker)return HitAuthority::None;
    const bool online=netEnabled.load();
    if(!online&&!offlineBound.load())return HitAuthority::None;
    Binding b{};
    bool offline=false;
    {
        // Only copy a binding under this lock; never call guest code here.
        // A concurrent session update must not randomly drop a valid hit.
        std::lock_guard lock(combatMutex);
        if(offlineBound.load()&&hasInstance.load()&&offlineTarget.actor==attacker){
            b=offlineTarget;offline=true;
        }else if(online){
            for(const auto& target:targets)if(target.actor==attacker){b=target;break;}
        }
    }
    if(!b.actor){
        if(heap.Contains(attacker,0x510)&&heap.Read<uintptr_t>(attacker)==rt.main.Addr(kPlayerVtable)&&
           ReservedMimicKey(heap.Read<int32_t>(attacker+0x500)))++unboundHits;
        return HitAuthority::None;
    }
    const auto age=std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-b.at).count();
    if(b.at==Clock::time_point{}||age<0||age>kMaxAge||!heap.Contains(attacker,0x510)||
       !heap.Contains(b.profile,0x640)||heap.Read<uintptr_t>(attacker+0x508)!=b.profile||
       heap.Read<int32_t>(attacker+0x500)!=b.key||
       heap.Read<uintptr_t>(attacker)!=rt.main.Addr(kPlayerVtable)||!heap.Contains(victim,0x4b8)){
        ++identityRejected;return HitAuthority::None;
    }
    {
        // Both offline and remote actors must still occupy their exact
        // reserved native slot in the current world.
        uintptr_t manager=0;
        std::memcpy(&manager,reinterpret_cast<const void*>(rt.main.Addr(0x22cf620)),sizeof(manager));
        if((offline?(!offlineBound.load()||!hasInstance.load()||b.key!=32766):!netEnabled.load())||
           manager!=b.manager||!heap.Contains(manager,0x68)||b.slot<1||b.slot>=6||
           !ReservedMimicKey(b.key)||
           heap.Read<int32_t>(manager+0x30)!=6){
            ++identityRejected;return HitAuthority::None;
        }
        const auto entries=heap.Read<uintptr_t>(manager+0x38);
        const auto local=heap.Read<uintptr_t>(manager+0x60);
        if(!heap.Contains(entries,6*0x38)||!heap.Contains(local,0x510)||
           heap.Read<uintptr_t>(entries)!=local||
           heap.Read<uintptr_t>(entries+b.slot*0x38)!=attacker||local==attacker){
            ++identityRejected;return HitAuthority::None;
        }
    }
    const auto table=heap.Read<uintptr_t>(victim);
    const auto base=rt.main.Addr(0);
    lastTargetClass=table>=base?uint64_t(table-base):0;
    // Keep the same NPC-class filter proven in the offline test.
    // Player and remote-player targets are deliberately excluded.
    if(table!=rt.main.Addr(kNpcVtable)){++otherTargets;return HitAuthority::None;}
    if(heap.Read<int32_t>(victim+0x388)<=0)return HitAuthority::None;
    if(accepted)*accepted=b;
    return LocalAuthority(offline,netEnabled.load(),netHosting.load());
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
    const auto authority=payload?Eligible(rt,heap,victim,attacker):HitAuthority::None;
    if(authority==HitAuthority::None){original(mode);return;}
    if(authority==HitAuthority::Host)++hostProcessHits;
    else if(authority==HitAuthority::Client)++clientProcessHits;
    else ++processHits;
    if(mode&1u)++visualHits;
    // Propagate authority to the entire native hit pipeline, including its
    // reaction/death logic; preserve all other flags and all arguments.
    original(NativeHitMode(mode,authority));
}
inline void Apply(uintptr_t victim,uintptr_t attacker,void* payload,uintptr_t arg4,uintptr_t mode){
    const auto& rt=GetRuntime();
    const auto original=[&](uintptr_t flags){Call(rt,kHitApply,victim,attacker,payload,arg4,flags);};
    Heap heap;
    Binding accepted{};
    const auto authority=payload?Eligible(rt,heap,victim,attacker,&accepted):HitAuthority::None;
    if(authority==HitAuthority::None){original(mode);return;}
    if(authority==HitAuthority::Host)++hostApplyHits;
    else if(authority==HitAuthority::Client)++clientApplyHits;
    else ++applyHits;
    if(mode&1u)++visualHits;
    const int32_t before=heap.Read<int32_t>(victim+0x388);
    Capture(rt,heap,victim,payload,mode);
    // No reinterpretation or threshold can veto a legitimate native hit.
    // Preserve invulnerability and all other native checks. Apply only once.
    ScopedHit hit(victim);
    original(NativeHitMode(mode,authority));
    // A disappearing/recycled target must never be interpreted as zero HP.
    if(!heap.Contains(victim,0x4b8)||heap.Read<uintptr_t>(victim)!=rt.main.Addr(kNpcVtable))return;
    const int32_t after=heap.Read<int32_t>(victim+0x388);
    lastBefore=before;lastAfter=after;
    if(authority==HitAuthority::Host){
        if(after<before){++hostHpChanged;RecordHostReceipt(accepted,before,after);}
        else ++hostHpUnchanged;
    }
    else if(authority==HitAuthority::Client){if(after<before)++clientHpChanged;else ++clientHpUnchanged;}
    else if(after<before)++hpChanged;else ++hpUnchanged;
}
inline void ObserveHp(uintptr_t victim,int32_t value){
    const auto& rt=GetRuntime();
    if(currentHit&&currentHit->victim==victim)++setterCalls;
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
    // Only verified BL instructions are patched. Some builds tail-call the
    // processing routine; in that case the apply hook remains the fallback.
    for(uint64_t pc=0x2d6aac;pc<kHitProcess;pc+=4){
        if(!TextTarget(rt,rt.main.Addr(pc)))break;
        uint32_t op=0;std::memcpy(&op,reinterpret_cast<const void*>(rt.main.Addr(pc)),4);
        const uint32_t expected=0x94000000u|(uint32_t((int64_t(kHitProcess)-int64_t(pc))/4)&0x03ffffffu);
        if(op==expected&&Patch(rt,pc,kHitProcess,reinterpret_cast<const void*>(&Process))){processHook=true;++processSites;}
    }
    // Patch every verified direct application call within this known
    // function, instead of disabling all hooks if more than one exists.
    for(uint64_t pc=kHitProcess;pc<0x2d6ea0;pc+=4){
        if(!TextTarget(rt,rt.main.Addr(pc)))break;
        uint32_t op=0;std::memcpy(&op,reinterpret_cast<const void*>(rt.main.Addr(pc)),4);
        const uint32_t expected=0x94000000u|(uint32_t((int64_t(kHitApply)-int64_t(pc))/4)&0x03ffffffu);
        if(op==expected&&Patch(rt,pc,kHitApply,reinterpret_cast<const void*>(&Apply))){applyHook=true;++applySites;}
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

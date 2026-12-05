#include "runtime/ground_items/ground_item_sync.h"
#include "runtime/ground_items/ground_item_policy.h"
#include "runtime/mimic_runtime_access.h"
#include "runtime/world_sync.h"
#include "common/log.h"
#include <atomic>
#include <map>
#include <mutex>
#include <algorithm>
#include <limits>
#include <deque>
#include "runtime/ground_items/native_item_resolver.h"
namespace dsr::ground_items {
namespace {
using namespace player_mimic::runtime_access;
constexpr uint64_t kCreate=0x336c80,kCreateDispatch=0x33bd9c,kPickup=0x339d08,kRemove=0x338d10,kInsert=0x339910,kOverflow=0x33a624;
constexpr int kOffer=1,kAvailable=2,kClaim=3,kReceipt=4,kUncertain=5,kGrantPending=6;
constexpr int kShow=1,kLock=2,kGrant=3,kGone=4,kReject=5;
struct Record {
    int32_t token=0,rev=0,phase=kOffer,command=0;
    uint32_t map=0,handle=0;
    uintptr_t manager=0;
    Drop desired{},bound{};
    std::array<uint32_t,6> accepted{};
    bool replace=false;
};
struct Transfer {
    Drop drop;
    std::array<uint32_t,6> accepted{},remaining{};
    bool invalid=false;
};
thread_local Transfer* transfer=nullptr;
thread_local bool localPickup=false;
std::mutex noticesMu;
std::deque<std::array<int32_t,3>> notices;
std::string nativeMenuTextureNames;
unsigned iconLogCount=0;
void NotifyPickup(uint32_t id,uint32_t quantity){
    if(!quantity||quantity>1000000)return;
    // Resolve on the native pickup thread, not from the Android UI thread.
    const auto& runtime=GetRuntime();
    const auto icon=ResolveNativeItemIcon(runtime,id);
    std::lock_guard lock(noticesMu);
    if(nativeMenuTextureNames.empty()){
        nativeMenuTextureNames=ReadNativeMenuTextureNames(runtime);
        if(!nativeMenuTextureNames.empty())LOGI("ItemResolver","Native menu TPF names: %s",nativeMenuTextureNames.c_str());
    }
    if(iconLogCount<128){++iconLogCount;LOGI("ItemResolver","Native item=%08x iconId=%d",id,icon);}
    if(notices.size()>=128)notices.pop_front();
    notices.push_back({static_cast<int32_t>(id),static_cast<int32_t>(quantity),icon});
}
std::recursive_mutex mu;
std::map<int32_t,Record> records;
std::atomic<int32_t> requested{0};
std::atomic<int32_t> active{0};
int32_t sequence=0;
std::atomic<bool> installed{false};
uint32_t currentMap=0,stableMap=0;
uintptr_t currentManager=0,stableManager=0;
unsigned stable=0;
std::array<float,3> localPos{};
Clock::time_point nextTick{};
unsigned created=0,spawned=0,claims=0,committed=0,removed=0,blocked=0,failures=0,paramRejected=0;
uintptr_t Root(const Runtime& rt,uint64_t off){
    if(off>rt.main.size()||rt.main.size()-off<8)return 0;
    uintptr_t p=0;std::memcpy(&p,reinterpret_cast<const void*>(rt.main.Addr(off)),8);return p;
}
std::optional<Capture> ReadFrame(const Runtime& rt,const Heap& heap){
    auto slot=rt.main.Addr(kManagerSlot);
    return ReadDrops(slot,heap.base,heap.size,[&](uint64_t a,void* dst,size_t n){
        if((a==slot&&n==8)||heap.Contains(a,n,1)){std::memcpy(dst,reinterpret_cast<const void*>(a),n);return true;}
        return false;
    });
}
bool Near(const Drop& d,float range){
    float sum=0;for(size_t i=0;i<3;++i){float delta=d.position[i]-localPos[i];sum+=delta*delta;}
    return std::isfinite(sum)&&sum<=range*range;
}
const Drop* Find(const Capture& c,uint32_t handle){
    for(const auto& d:c.drops)if(d.handle==handle)return &d;return nullptr;
}
bool Matches(const Capture& c,const Record& r,uintptr_t manager){
    auto d=Find(c,r.handle);return r.handle&&r.manager==manager&&d&&d->address==r.bound.address&&SameItems(*d,r.bound);
}
bool ValidateParams(const Runtime& rt,const Heap& heap,const Drop& d){
    // Same parameter lookups and trade restrictions as native discard 33a624.
    for(size_t i=0;i<d.count;++i){
        const auto& item=d.items[i];const uint32_t cat=item.id>>28,id=item.id&0xfffffff;
        alignas(16) std::array<uint8_t,48> param{};
        auto set=[&](size_t p,int32_t v){std::memcpy(param.data()+p,&v,4);};
        set(0,-1);set(16,-1);set(24,-1);
        uint64_t fn=0;
        if(cat==0||cat==1){
            const uint64_t init=cat==0?0x5ff74c:0x5fc6a0;
            if(!TextTarget(rt,rt.main.Addr(init)))return false;
            Call(rt,init,param.data()+24,int32_t(-1));
            fn=cat==0?0x5fd588:0x5fac00;
        }else if(cat==2)fn=0x5f2d40;
        else if(cat==4)fn=0x5f8c10;
        if(!fn||!TextTarget(rt,rt.main.Addr(fn)))return false;
        Call(rt,fn,param.data(),id);
        uintptr_t p=At<uintptr_t>(param.data(),8);
        const size_t off=cat==0?260:cat==1?222:cat==2?60:70;
        const unsigned bit=cat==0?0:cat==1?6:cat==2?2:4;
        if(!heap.Contains(p,off+1,1)||(heap.Read<uint8_t>(p+off)&(1u<<bit)))return false;
    }
    return true;
}
bool RemoveBinding(const Runtime& rt,const Heap& heap,Record& r,uintptr_t manager){
    if(!r.handle)return true;
    auto cap=ReadFrame(rt,heap);if(!cap)return false;
    if(Matches(*cap,r,manager)){
        Call(rt,kRemove,manager,r.handle,uint32_t(1));
        auto after=ReadFrame(rt,heap);if(!after||Find(*after,r.handle)){++failures;return false;}
        ++removed;
    }
    r.handle=0;r.manager=0;return true;
}
bool Make(const Runtime& rt,const Heap& heap,Record& r,uintptr_t manager){
    auto cap=ReadFrame(rt,heap);
    if(!cap||cap->drops.size()>=kLimit||!Near(r.desired,60.f))return false;
    if(!ValidateParams(rt,heap,r.desired)){if(++paramRejected<=12)LOGW("GroundItems","native parameter lookup rejected token=%d",r.token);return false;}
    // Build a local entry field-by-field; never deserialize a native pointer or raw entry from the wire.
    alignas(16) std::array<uint8_t,0x9c> entry{};
    auto put=[&](size_t o,const auto& v){std::memcpy(entry.data()+o,&v,sizeof(v));};
    put(0,uint32_t(1));put(4,int32_t(-1));put(8,int32_t(-1));put(12,int32_t(-1));
    put(0x10,r.desired.position);put(0x20,r.desired.floor);put(0x24,r.desired.radius);
    put(0x28,uint32_t(0x50));put(0x2c,r.desired.count);
    for(size_t i=0;i<r.desired.count;++i)put(0x30+i*16,r.desired.items[i]);
    auto object=Call<uintptr_t>(rt,kCreate,manager,entry.data());
    if(!heap.Contains(object,0x100)){++failures;return false;}
    auto handle=heap.Read<uint32_t>(object+0x20);
    auto after=ReadFrame(rt,heap);auto actual=after?Find(*after,handle):nullptr;
    if(!actual||actual->address!=object||!SameItems(*actual,r.desired)){++failures;
        if(actual&&actual->address==object&&(handle&15)==1)Call(rt,kRemove,manager,handle,uint32_t(1));
        return false;
    }
    r.handle=handle;r.manager=manager;r.bound=*actual;++spawned;return true;
}
int32_t InventoryCount(const Runtime& rt,const Heap& heap,uint32_t category,uint32_t id){
    auto manager=Root(rt,0x22cadc8);
    if(!heap.Contains(manager,0x18))return -1;
    auto data=heap.Read<uintptr_t>(manager+0x10);
    if(!heap.Contains(data,0x410))return -1;
    return Call<int32_t>(rt,0x252e34,data+0x260,category,id);
}
uint32_t InsertHook(uint32_t category,uint32_t id,uint32_t quantity,int32_t property){
    const auto& rt=GetRuntime();Heap heap;
    const auto before=(transfer||localPickup)&&category==0x40000000u?InventoryCount(rt,heap,category,id):-1;
    const auto result=Call<uint32_t>(rt,kInsert,category,id,quantity,property);
    if(transfer&&result==0){
        auto& t=*transfer;bool matched=false;
        if(category==0x40000000u){
            auto after=InventoryCount(rt,heap,category,id);
            if(before<0||after<before||uint32_t(after-before)!=quantity)t.invalid=true;
        }
        for(size_t i=0;i<t.drop.count;++i){
            const auto& item=t.drop.items[i];
            if(item.id==(category|id)&&item.property==property&&quantity&&quantity<=item.quantity-t.accepted[i]-t.remaining[i]){
                t.accepted[i]+=quantity;matched=true;break;
            }
        }
        if(!matched)t.invalid=true;
    }
    if(localPickup&&!transfer&&result==0&&quantity){
        const auto cat=category>>28;
        if(cat==0||cat==1||cat==2||cat==4){
            if(cat!=4)NotifyPickup(category|id,quantity);
            else if(before>=0){
                const auto after=InventoryCount(rt,heap,category,id);
                if(after>before)NotifyPickup(category|id,std::min(quantity,uint32_t(after-before)));
            }
        }
    }
    return result;
}
void OverflowHook(uintptr_t manager,uintptr_t list,uint32_t random,uint32_t mode){
    if(transfer&&list){
        uint32_t n=0;std::memcpy(&n,reinterpret_cast<const void*>(list),4);
        if(n==1){
            Item item{};std::memcpy(&item,reinterpret_cast<const void*>(list+4),16);
            auto& t=*transfer;
            for(size_t i=0;i<t.drop.count;++i){
                const auto& v=t.drop.items[i];
                if(item.id==v.id&&item.property==v.property&&item.quantity&&item.quantity<=v.quantity-t.accepted[i]-t.remaining[i]){
                    t.remaining[i]+=item.quantity;return;
                }
            }
        }
        transfer->invalid=true;
    }
    Call(GetRuntime(),kOverflow,manager,list,random,mode);
}
uintptr_t CreateHook(uintptr_t manager,uintptr_t entry){
    const auto& rt=GetRuntime();
    auto object=Call<uintptr_t>(rt,kCreateDispatch,manager,entry);
    if(!installed.load()||transfer||!requested.load()||!object)return object;
    std::lock_guard lock(mu);
    if(active!=requested.load()||!currentMap||manager!=currentManager||stable<3||records.size()>=kMaxRecords||sequence==INT32_MAX)return object;
    Heap heap;
    if(!heap.Contains(object,0x100))return object;
    uint32_t handle=heap.Read<uint32_t>(object+0x20);
    auto cap=ReadFrame(rt,heap);const auto d=cap?Find(*cap,handle):nullptr;
    if(!d||!(d->flags&0x80)||!(d->flags&0x40)||!Near(*d,12.f))return object;
    Drop decoded{};auto words=Encode(*d);if(!Decode(words.data(),decoded))return object;
    Record r{};r.token=++sequence;r.map=currentMap;r.desired=decoded;r.bound=*d;r.handle=handle;r.manager=manager;
    records.emplace(r.token,r);++created;
    LOGI("GroundItems","offer token=%d map=%08x handle=%x count=%u",r.token,r.map,handle,r.desired.count);
    return object;
}
void PickupHook(uintptr_t manager,uint32_t handle){
    if(installed.load()&&!transfer){
        std::lock_guard lock(mu);
        for(auto& [token,r]:records){
            if(r.handle!=handle||r.manager!=manager)continue;
            Heap heap;auto cap=ReadFrame(GetRuntime(),heap);
            if(cap&&!Matches(*cap,r,manager))continue;
            if(cap&&active==requested.load()&&currentMap==r.map&&r.command==kShow&&r.phase==kAvailable&&Near(r.desired,5.f)){
                r.phase=kClaim;++claims;
                LOGI("GroundItems","claim token=%d rev=%d",token,r.rev);
            }
            ++blocked;return;
        }
    }
    const bool previous=localPickup;
    localPickup=installed.load()&&!transfer;
    Call(GetRuntime(),kPickup,manager,handle);
    localPickup=previous;
}
void Grant(const Runtime& rt,const Heap& heap,Record& r,uintptr_t manager){
    auto cap=ReadFrame(rt,heap);if(!cap||!Matches(*cap,r,manager)||!Near(r.desired,5.f))return;
    // Only a locally initiated, host-authorized request gets this far.
    const auto object=Call<uintptr_t>(rt,0x3397e0,manager,r.handle);
    if(!heap.Contains(object,0x100)||heap.Read<uint32_t>(object+0x20)!=r.handle)return;
    auto flags=heap.Read<uint32_t>(object+0x48);
    if(!(flags&0x40))return;
    Write(object+0x48,flags&~0x80u);
    Transfer t{};t.drop=r.desired;transfer=&t;
    Call(rt,kPickup,manager,r.handle);
    transfer=nullptr;
    auto after=ReadFrame(rt,heap);
    const bool gone=after&&!Find(*after,r.handle);
    if(!gone&&heap.Contains(object,0x100)&&after&&Matches(*after,r,manager))Write(object+0x48,flags);
    if(gone){r.handle=0;r.manager=0;}
    r.accepted=t.accepted;
    if(gone&&!t.invalid&&Balanced(t.drop,t.accepted,t.remaining)){
        r.phase=kReceipt;++committed;
        for(size_t i=0;i<t.drop.count;++i)NotifyPickup(t.drop.items[i].id,t.accepted[i]);
        LOGI("GroundItems","pickup verified token=%d rev=%d accepted=%u",r.token,r.rev,r.accepted[0]);
    }else{
        r.phase=kUncertain;++failures;
        LOGW("GroundItems","pickup uncertain token=%d rev=%d gone=%d balance=%d",r.token,r.rev,int(gone),int(Balanced(t.drop,t.accepted,t.remaining)));
    }
}
bool Hook(Runtime& rt,uint64_t at,uint64_t target,const void* fn){
    const uint32_t expected=0x94000000u|(uint32_t((int64_t(target)-int64_t(at))/4)&0x03ffffffu);
    std::string why;bool ok=rt.main.HookCall(at,expected,fn,&why);
    LOGI("GroundItems","hook %llx %d %s",(unsigned long long)at,int(ok),why.c_str());return ok;
}
}
void Install(Runtime& rt){
    if(rt.main_nso.build_id_hex!=player_reader::kSwitch100BuildId||rt.config.dry_run||!arch::CanExecuteGuest())return;
    bool ok=true;
    for(auto at:{0x114764u,0x1147e4u,0x114864u,0x1149b8u})ok=Hook(rt,at,kPickup,reinterpret_cast<const void*>(&PickupHook))&&ok;
    ok=Hook(rt,0x339c98,kCreateDispatch,reinterpret_cast<const void*>(&CreateHook))&&ok;
    ok=Hook(rt,0x339e90,kInsert,reinterpret_cast<const void*>(&InsertHook))&&ok;
    ok=Hook(rt,0x339f40,kOverflow,reinterpret_cast<const void*>(&OverflowHook))&&ok;
    installed=ok;LOGI("GroundItems","installed=%d",int(ok));
}
void Session(int32_t token){requested=token>0?token:0;}
bool NeedsTick(){return installed.load()&&(requested.load()!=0||active.load()!=0);}
void Tick(const Runtime& rt,uintptr_t local,bool gameplay){
    if(!installed.load())return;
    const auto now=Clock::now();
    std::lock_guard lock(mu);
    if(!active&&!requested.load())return;
    if(now<nextTick)return;
    nextTick=now+std::chrono::milliseconds(75);
    Heap heap;currentMap=0;currentManager=0;
    auto map=player_reader::ReadMimicMap(rt,heap.base,heap.size);
    auto manager=Root(rt,kManagerSlot);
    if(!map||!heap.Contains(manager,0x30)||!heap.Contains(local,0x50)){stable=0;return;}
    auto comp=heap.Read<uintptr_t>(local+0x48);if(!heap.Contains(comp,0x28)){stable=0;return;}
    auto transform=heap.Read<uintptr_t>(comp+0x20);
    if(!heap.Contains(transform,0x20)){stable=0;return;}
    localPos=heap.Read<std::array<float,3>>(transform+0x10);
    for(auto v:localPos)if(!std::isfinite(v)){stable=0;return;}
    if(stableMap!=*map||stableManager!=manager){stableMap=*map;stableManager=manager;stable=0;}
    auto cap=ReadFrame(rt,heap);if(!cap){stable=0;return;}
    if(stable<3){++stable;if(stable<3)return;}
    if(active!=requested.load()){
        for(auto& [token,r]:records)if(r.map==*map&&!RemoveBinding(rt,heap,r,manager))return;
        records.clear();active=requested.load();
        if(!active)return;
    }
    if(!gameplay||!active)return;
    currentMap=*map;currentManager=manager;
    unsigned operations=0;
    for(auto& [token,r]:records){
        if(r.map!=*map)continue;
        if(r.handle&&!Matches(*cap,r,manager)){r.handle=0;r.manager=0;}
        if(r.phase==kOffer&&r.handle){if(auto actual=Find(*cap,r.handle))r.desired.position=actual->position;}
        if(r.command==kGone||r.replace){
            if(r.handle){if(!RemoveBinding(rt,heap,r,manager))continue;++operations;cap=ReadFrame(rt,heap);if(!cap)return;}
            r.replace=false;
            if(r.command==kGone)continue;
        }
        if(r.phase==kReceipt||r.phase==kUncertain||r.command==0)continue;
        if(!r.handle&&operations<2&&Near(r.desired,60.f)){
            if(Make(rt,heap,r,manager)){++operations;cap=ReadFrame(rt,heap);if(!cap)return;}
        }
        if(r.command==kGrant&&r.phase==kGrantPending&&r.handle){
            Grant(rt,heap,r,manager);cap=ReadFrame(rt,heap);if(!cap)return;
        }
        if(operations>=2)break;
    }
}
std::vector<int32_t> Poll(int32_t token){
    std::lock_guard lock(mu);std::vector<int32_t> out;
    if(!installed.load()||token!=active||token!=requested.load())return out;
    for(const auto& [key,r]:records){
        if(r.phase!=kOffer&&r.phase!=kClaim&&r.phase!=kReceipt&&r.phase!=kUncertain)continue;
        out.insert(out.end(),{key,int32_t(r.map),r.rev,r.phase});
        for(auto n:r.accepted)out.push_back(int32_t(n));
        auto data=Encode(r.desired);out.insert(out.end(),data.begin(),data.end());
    }
    return out;
}
bool Submit(int32_t session,const int32_t* w,size_t n){
    if(!w||n!=kCommand||!w[0]||w[0]==INT32_MIN||w[1]<=0||w[2]<=0||w[3]<1||w[3]>5||!world_sync::SupportedJoinWarpMap(uint32_t(w[1])))return false;
    Drop d{};if(!Decode(w+4,d))return false;
    std::lock_guard lock(mu);
    if(!installed.load()||session!=active||session!=requested.load())return false;
    auto it=records.find(w[0]);
    // A host rejection before registration restores the original native drop to ordinary local use.
    if(w[3]==kReject){if(it==records.end()||w[0]<=0||it->second.rev!=0||it->second.phase!=kOffer)return false;records.erase(it);return true;}
    if(it==records.end()){
        if(w[0]>0||records.size()>=kMaxRecords||w[3]==kGrant)return false;
        Record r{};r.token=w[0];r.map=uint32_t(w[1]);r.rev=w[2];r.command=w[3];r.phase=kAvailable;r.desired=d;
        records.emplace(w[0],r);return true;
    }
    auto& r=it->second;
    if(r.map!=uint32_t(w[1])||w[2]<r.rev)return false;
    if(w[2]==r.rev)return r.command==w[3]&&SameContent(r.desired,d);
    if(r.command==kGone)return false;
    if(w[3]==kGrant&&r.phase!=kClaim){r.rev=w[2];r.command=kGrant;r.phase=kUncertain;return false;}
    r.replace=r.handle&&!SameContent(r.bound,d);
    r.desired=d;r.rev=w[2];r.command=w[3];r.accepted={};
    r.phase=w[3]==kGrant?kGrantPending:kAvailable;
    return true;
}
int GrantInvasionGood(const Runtime& rt,uint32_t id,int quantity){
    if(rt.main_nso.build_id_hex!=player_reader::kSwitch100BuildId||
       (id!=500&&id!=311)||quantity<1||quantity>3||
       !TextTarget(rt,rt.main.Addr(kInsert))||!TextTarget(rt,rt.main.Addr(0x252e34)))return 0;
    Heap heap;
    if(!ReadLivePlayerTable(rt,heap))return 0;
    constexpr uint32_t category=0x40000000u;
    const auto before=InventoryCount(rt,heap,category,id);
    if(before<0||before>99)return 0;
    const int n=std::min(quantity,99-before);
    if(n<=0)return 0;
    Call<uint32_t>(rt,kInsert,category,id,uint32_t(n),int32_t(-1));
    const auto after=InventoryCount(rt,heap,category,id);
    if(after<=before||after-before>n)return 0;
    NotifyPickup(category|id,uint32_t(after-before));
    return after-before;
}
std::vector<int32_t> PollPickupNotices(){
    std::lock_guard lock(noticesMu);std::vector<int32_t> out;
    out.reserve(notices.size()*3);
    for(const auto& event:notices)out.insert(out.end(),event.begin(),event.end());
    notices.clear();return out;
}
std::string MenuTextureNames(){
    std::lock_guard lock(noticesMu);return nativeMenuTextureNames;
}
std::string Status(){
    std::lock_guard lock(mu);
    return "Ground Items · hooks "+std::string(installed.load()?"ON":"OFF")+" · sessão "+std::to_string(active)+
        " · mapa "+std::to_string(currentMap)+" · registros "+std::to_string(records.size())+
        " · drops locais "+std::to_string(created)+" · spawns "+std::to_string(spawned)+
        " · pedidos "+std::to_string(claims)+" · coletas verificadas "+std::to_string(committed)+
        " · removidos "+std::to_string(removed)+" · bloqueios "+std::to_string(blocked)+" · falhas "+std::to_string(failures)+" · params recusados "+std::to_string(paramRejected);
}
}

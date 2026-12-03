#include "runtime/mimic_animation/animation_native.h"
#include "runtime/hybrid_animation/critical_capture.h"

namespace dsr::player_mimic::animation {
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

void CaptureSnapshot(const Runtime& rt,const Heap& heap,uintptr_t local,NetState& v,NetHints& hints){
    auto sc=Component(heap,local),ss=Slots(heap,sc);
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
        auto controller=Controller(heap,local);
        static uintptr_t previousActor=0;
        static std::array<Timeline,2> previous{};
        static std::array<Clock::time_point,2> previousAt{};
        static std::array<float,2> rates{-1.f,-1.f};
        static std::array<network_animation::InstanceId,2> instances{};
        const auto sampleAt=Clock::now();
        if(previousActor!=local){
            previousActor=local;previous={};previousAt={};rates.fill(-1.f);
            for(auto& instance:instances)instance.ResetTracks();
        }
        // Resolve both normal layer handles first; special paired actions
        // can use a separate slot while the ordinary handles still advertise
        // locomotion. Prefer the original handles when they already show it.
        std::array<int,2> selected{-1,-1};
        std::array<Timeline,2> tracks{};
        bool normalCritical=false;
        for(int l=0;l<2;++l){
            if(!controller)continue;
            const auto h=heap.Read<std::array<uint32_t,2>>(controller+0x78-l*8);
            if(h[1]>28||heap.Read<uint32_t>(ss+size_t(h[1])*0xa8)!=h[0])continue;
            selected[l]=int(h[1]);tracks[l]=ReadTimeline(heap,sc,selected[l]);
            const auto& t=tracks[l];
            normalCritical|=hybrid_animation::CriticalTrackCandidate(int(h[0]),t.id,t.state,t.loop,
                heap.Read<uint8_t>(ss+size_t(h[1])*0xa8+0xa1)!=0,t.time,t.duration);
        }
        if(!normalCritical){
            int best=-1;Timeline chosen{};
            // Only actual resolved critical tracks qualify. A raw request,
            // HP change, or an old critical ID by itself is insufficient.
            for(int slot=0;slot<29;++slot){
                const auto record=ss+size_t(slot)*0xa8;
                const int request=heap.Read<int32_t>(record);
                if(!hybrid_animation::CriticalClip(request)||heap.Read<uint8_t>(record+0xa1))continue;
                const auto t=ReadTimeline(heap,sc,slot);
                if(!hybrid_animation::CriticalTrackCandidate(request,t.id,t.state,t.loop,false,t.time,t.duration))continue;
                // Prefer the ongoing observed instance, then canonical body
                // slots, then the first verified active special slot.
                if(best<0||(slot==previous[0].slot&&t.id==previous[0].id)||
                    (best!=previous[0].slot&&slot==0)) {best=slot;chosen=t;}
            }
            if(best>=0){
                selected[0]=best;tracks[0]=chosen;
                if(selected[1]==best){selected[1]=-1;tracks[1]={};}
                ++netCriticalFallbackSamples;
            }
        }else ++netCriticalHandleSamples;
        for(int layer=0;layer<2;++layer){
            const int idWord=layer==0?108:111,base=layer==0?113:118;
            if(selected[layer]<0)continue;
            const auto slot=selected[layer];
            const auto request=heap.Read<int32_t>(ss+size_t(slot)*0xa8);
            const auto& t=tracks[layer];
            const int resolved=t.id>=0?t.id:ids[1-layer];
            if(resolved<0||resolved>0xffffff)continue;
            v[idWord]=resolved;v[idWord+1]=slot;
            // A queued request may still point at the previous track until
            // the native consumer advances. Do not publish that combination.
            if(t.id!=resolved||(!t.loop&&t.id!=request&&heap.Read<uint8_t>(ss+size_t(slot)*0xa8+0xa1)))continue;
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
}
} // namespace dsr::player_mimic::animation

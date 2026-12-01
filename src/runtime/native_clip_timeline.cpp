#include "runtime/native_clip_timeline.h"
#include <cmath>

namespace dsr::player_mimic::runtime_access {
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
}

#pragma once
#include "runtime/mimic_runtime_access.h"
#include "runtime/ground_items/ground_item_reader.h"
#include <array>

namespace dsr::ground_items {
// Desktop DS1 layout candidates, NOT verified Switch icon offsets. No guest writes.
// Read only after the existing exact-build pickup hooks confirmed a local insertion.
// Return -1 rather than choosing arbitrarily between different gender icons.
inline int32_t ResolveItemIconCandidate(const Runtime& rt,uint32_t code){
    using namespace player_mimic::runtime_access;
    if(rt.main_nso.build_id_hex!=player_reader::kSwitch100BuildId)return -1;
    Heap heap;
    const uint32_t cat=code>>28,id=code&0xfffffff;
    uint64_t fn=0,init=0;size_t off=0;
    switch(cat){
        case 0:fn=0x5fd588;init=0x5ff74c;off=0xba;break;
        case 1:fn=0x5fac00;init=0x5fc6a0;off=0xa2;break;
        case 2:fn=0x5f2d40;off=0x22;break;
        case 4:fn=0x5f8c10;off=0x2c;break;
        default:return -1;
    }
    if(!TextTarget(rt,rt.main.Addr(fn)))return -1;
    alignas(16) std::array<uint8_t,48> param{};
    int32_t minus=-1;
    for(size_t p:{size_t(0),size_t(16),size_t(24)})std::memcpy(param.data()+p,&minus,4);
    if(init){
        if(!TextTarget(rt,rt.main.Addr(init)))return -1;
        Call(rt,init,param.data()+24,minus);
    }
    Call(rt,fn,param.data(),id);
    const auto row=At<uintptr_t>(param.data(),8);
    if(!heap.Contains(row,off+(cat==1?4:2),1))return -1;
    const auto icon=heap.Read<uint16_t>(row+off);
    if(!icon||icon==0xffff)return -1;
    if(cat==1&&heap.Read<uint16_t>(row+off+2)!=icon)return -1;
    return icon;
}
}

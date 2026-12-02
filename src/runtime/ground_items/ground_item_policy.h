#pragma once
#include "runtime/ground_items/ground_item_reader.h"
#include <bit>
namespace dsr::ground_items {
constexpr size_t kPayload=31,kCommand=4+kPayload,kRow=10+kPayload,kMaxRecords=192;
using Payload=std::array<int32_t,kPayload>;
inline bool Decode(const int32_t* w,Drop& d) {
    d={}; d.handle=1;d.flags=0x50;
    for(size_t i=0;i<4;++i){d.position[i]=std::bit_cast<float>(w[i]);if(!std::isfinite(d.position[i])||std::abs(d.position[i])>20000.f)return false;}
    d.floor=uint32_t(w[4]);d.radius=std::bit_cast<float>(w[5]);
    if(!std::isfinite(d.radius)||d.radius<=0||d.radius>10||w[6]<1||w[6]>6)return false;
    d.count=uint32_t(w[6]);
    for(size_t i=0;i<d.count;++i){
        auto p=w+7+i*4;const uint32_t id=uint32_t(p[0]),cat=id>>28;
        if((cat!=0&&cat!=1&&cat!=2&&cat!=4)||(id&0xfffffff)==0xfffffff||
           p[1]!=-1||p[2]<1||p[2]>9999||p[3]<-1||p[3]>1000000)return false;
        d.items[i]={id,uint32_t(p[1]),uint32_t(p[2]),p[3]};
    }
    return true;
}
inline Payload Encode(const Drop& d){
    Payload w{};for(size_t i=0;i<4;++i)w[i]=std::bit_cast<int32_t>(d.position[i]);
    w[4]=int32_t(d.floor);w[5]=std::bit_cast<int32_t>(d.radius);w[6]=int32_t(d.count);
    for(size_t i=0;i<d.count&&i<6;++i){const auto& v=d.items[i];w[7+i*4]=int32_t(v.id);w[8+i*4]=int32_t(v.auxiliary);w[9+i*4]=int32_t(v.quantity);w[10+i*4]=v.property;}
    return w;
}
inline bool SameItems(const Drop& a,const Drop& b){
    if(a.count!=b.count)return false;
    for(size_t i=0;i<a.count;++i)if(a.items[i].id!=b.items[i].id||a.items[i].quantity!=b.items[i].quantity||a.items[i].property!=b.items[i].property||a.items[i].auxiliary!=b.items[i].auxiliary)return false;
    return true;
}
inline bool SameContent(const Drop& a,const Drop& b){
    if(!SameItems(a,b))return false;
    for(size_t i=0;i<3;++i)if(std::abs(a.position[i]-b.position[i])>0.1f)return false;
    return true;
}
inline bool Balanced(const Drop& d,const std::array<uint32_t,6>& accepted,const std::array<uint32_t,6>& remaining){
    for(size_t i=0;i<6;++i)if(uint64_t(accepted[i])+remaining[i]!=(i<d.count?d.items[i].quantity:0u))return false;
    return true;
}
}

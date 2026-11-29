#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dsr::hle::fs {
// The first 10 BND4 entries hold characters; the eleventh holds system data.
// Each character starts with its 16-byte integrity digest. No save data is changed.
constexpr uint64_t kSlotBytes = 0x60010;
constexpr uint64_t kMaxSaveBytes = 8u << 20;
struct SlotLayout {
    std::array<uint64_t,10> offsets{};
    unsigned count = 0;
};
inline uint32_t SaveU32(const unsigned char* p) {
    return uint32_t(p[0]) | (uint32_t(p[1])<<8) | (uint32_t(p[2])<<16) | (uint32_t(p[3])<<24);
}
inline SlotLayout DecodeSlotLayout(const unsigned char* data,size_t size,uint64_t fileSize) {
    SlotLayout out;
    if(size<0x40 || fileSize>kMaxSaveBytes || std::memcmp(data,"BND4",4)!=0)return out;
    const uint32_t entries=SaveU32(data+0x0c);
    if(!entries || entries>11 || size<0x40+entries*0x20)return out;
    const unsigned count=std::min(entries,10u);
    for(unsigned i=0;i<count;i++){
        const uint64_t b=SaveU32(data+0x40+i*0x20+0x10);
        if(b<0x40+entries*0x20 || b+kSlotBytes>fileSize)return {};
        for(unsigned j=0;j<i;j++)
            if(b<out.offsets[j]+kSlotBytes && out.offsets[j]<b+kSlotBytes)return {};
        out.offsets[i]=b;
    }
    out.count=count;
    return out;
}
// Read only the portions of digests overlapped by a pending write. The callback
// returns false for incomplete/unreadable input. -1 = ambiguous, 0 = no evidence.
template<class Read> int ChangedSlot(const SlotLayout& layout,uint64_t off,const unsigned char* data,size_t size,Read read) {
    if(!layout.count || !size || off>kMaxSaveBytes || size>kMaxSaveBytes-off)return 0;
    const uint64_t end=off+size;
    int found=0;
    for(unsigned i=0;i<layout.count;i++){
        const uint64_t b=layout.offsets[i], lo=std::max(off,b), hi=std::min(end,b+16);
        if(lo>=hi)continue;
        unsigned char old[16];
        const size_t n=static_cast<size_t>(hi-lo);
        if(!read(lo,old,n))return -1;
        if(std::memcmp(old,data+(lo-off),n)==0)continue;
        if(found)return -1;
        found=int(i+1);
    }
    return found;
}
// Reads covering one complete character block may identify a slot transition,
// but never establish identity alone (the title menu can read every slot).
inline int FullReadSlot(const SlotLayout& layout,uint64_t off,size_t size){
    if(!layout.count || off>kMaxSaveBytes || size>kMaxSaveBytes-off)return 0;
    const uint64_t end=off+size;
    int found=0;
    for(unsigned i=0;i<layout.count;i++){
        uint64_t b=layout.offsets[i];
        if(off<b+kSlotBytes && end>b){
            if(found || off>b+16 || end<b+kSlotBytes)return 0;
            found=int(i+1);
        }
    }
    return found;
}
} // namespace dsr::hle::fs

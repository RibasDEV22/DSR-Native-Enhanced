#pragma once
// Experimental Switch 1.0.0 floor-item acquisition. No guest writes/calls.
#include "runtime/player_reader.h"
#include <array>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <optional>
#include <vector>

namespace dsr::ground_items {
inline constexpr uint64_t kManagerSlot = 0x22cf690;
inline constexpr uint32_t kLimit = 30, kEntries = 6;
struct Item { uint32_t id, auxiliary, quantity; int32_t property; };
struct Drop {
    uintptr_t address=0; // Local identity only; never encoded on the network.
    uint32_t handle, flags, count, floor;
    std::array<float,4> position;
    float radius;
    std::array<Item,kEntries> items{};
};
struct Capture { std::vector<Drop> drops; };
using Read = player_reader::ReadBytes;
template<class T> inline T At(const uint8_t* p, size_t offset) {
    T value{}; std::memcpy(&value,p+offset,sizeof(T)); return value;
}
// The main slot itself is checked by the caller. Only bounded, aligned guest heap
// reads are made below. The second complete read rejects inconsistent snapshots;
// this is not a game-thread atomic snapshot.
inline std::optional<Capture> ReadDrops(uint64_t slot, uint64_t heap, uint64_t size, const Read& read) {
    if (!heap || !size || !slot || !read) return std::nullopt;
    auto allowed = [&](uint64_t p,size_t n) {
        return p && p%8==0 && player_reader::InRange(heap,size,p,n);
    };
    struct Raw {
        uint64_t root=0;
        std::array<uint8_t,0x30> manager{};
        std::array<uint64_t,kLimit> addresses{};
        std::array<std::array<uint8_t,0xb0>,kLimit> nodes{};
    };
    auto acquire = [&](Raw& raw, Capture& result) {
        if (!read(slot,&raw.root,8) || !allowed(raw.root,raw.manager.size())
            || !read(raw.root,raw.manager.data(),raw.manager.size())) return false;
        auto n=At<uint32_t>(raw.manager.data(),0x18);
        auto current=At<uint64_t>(raw.manager.data(),0x20);
        auto tail=At<uint64_t>(raw.manager.data(),0x28);
        if (n>kLimit || (n==0 && (current||tail)) || (n && (!current||!tail))) return false;
        uint64_t prev=0;
        for(uint32_t i=0;i<n;++i) {
            if(!allowed(current,0xb0)) return false;
            for(uint32_t j=0;j<i;++j) if(raw.addresses[j]==current) return false;
            raw.addresses[i]=current;
            auto& bytes=raw.nodes[i];
            if(!read(current,bytes.data(),bytes.size()) || At<uint64_t>(bytes.data(),8)!=prev) return false;
            const auto* p=bytes.data();
            Drop d{};d.address=current;
            d.handle=At<uint32_t>(p,0x20); d.flags=At<uint32_t>(p,0x48);
            d.count=At<uint32_t>(p,0x4c); d.floor=At<uint32_t>(p,0x40);
            d.position=At<std::array<float,4>>(p,0x30); d.radius=At<float>(p,0x44);
            if((d.handle&15)!=1 || d.count==0 || d.count>kEntries) return false;
            for(float v:d.position) if(!std::isfinite(v)||std::abs(v)>1000000.f) return false;
            for(uint32_t j=0;j<d.count;++j) {
                d.items[j]=At<Item>(p,0x50+j*16);
                auto cat=d.items[j].id>>28;
                if((cat!=0&&cat!=1&&cat!=2&&cat!=4)||!d.items[j].quantity
                   ||d.items[j].quantity>1000000) return false;
            }
            for(const auto& existing:result.drops) if(existing.handle==d.handle) return false;
            result.drops.push_back(d);
            prev=current; current=At<uint64_t>(p,0);
        }
        return current==0 && prev==tail;
    };
    Raw a{},b{}; Capture first,second;
    if(!acquire(a,first)||!acquire(b,second)||a.root!=b.root||
        a.manager!=b.manager||a.addresses!=b.addresses||a.nodes!=b.nodes) return std::nullopt;
    return first;
}
static_assert(sizeof(Item)==16);
}

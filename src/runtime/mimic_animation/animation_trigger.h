#pragma once
#include <array>
#include <atomic>
#include <cstdint>
namespace dsr::network_animation {
// Tokens increase within a source layer, including across actor replacements.
// Keep a watermark so an older action never becomes playable after eviction.
struct TriggerLedger {
    int consumed=-1;
    bool Seen(int token) const {
        if(consumed<0)return false;
        if(token==consumed)return true;
        constexpr int halfRange=0x3fffffff;
        return token<consumed ? consumed-token<=halfRange : token-consumed>halfRange;
    }
    void Consume(int token) {
        if(token>=0&&!Seen(token))consumed=token;
    }
};
// Shared with the native play hooks. Only the frame thread updates the IDs.
// Store id+1 so zero-initialization also works for native animation ID 0.
class TriggerIds {
public:
    bool Contains(int id) const {
        if(id<0||id>0xffffff)return false;
        for(const auto& entry:entries_)
            if(entry.load(std::memory_order_relaxed)==id+1)return true;
        return false;
    }
    void Remember(int id) {
        if(id>=0&&id<=0xffffff&&!Contains(id))entries_[cursor_++%entries_.size()].store(id+1,std::memory_order_relaxed);
    }
    void Clear() {
        for(auto& entry:entries_)entry.store(0,std::memory_order_relaxed);
        cursor_=0;
    }
private:
    std::array<std::atomic<int>,64> entries_{};
    unsigned cursor_=0;
};
}

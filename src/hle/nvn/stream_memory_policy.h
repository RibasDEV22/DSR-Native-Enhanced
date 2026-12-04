#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <list>
#include <iterator>
#include <unordered_map>
#include <vector>

namespace dsr::hle::nvn::stream_memory {
inline void CopyPadded(uint8_t* dst, const uint8_t* src, size_t bytes, size_t padded) {
    if (bytes) std::memcpy(dst, src, bytes);
    if (padded > bytes) std::memset(dst + bytes, 0, padded - bytes);
}

// Render-thread-owned cache. Only complete converted levels are inserted.
// Count payload bytes, retain recently reused levels, never cache oversize levels.
class TextureLevelCache {
    struct Entry {
        std::vector<uint8_t> data;
        std::list<uint64_t>::iterator position;
    };
    size_t limit_, bytes_ = 0;
    std::list<uint64_t> order_;
    std::unordered_map<uint64_t, Entry> entries_;
    void Touch(Entry& e) { order_.splice(order_.end(), order_, e.position); }
public:
    explicit TextureLevelCache(size_t limit) : limit_(limit) {}
    TextureLevelCache(const TextureLevelCache&) = delete;
    TextureLevelCache& operator=(const TextureLevelCache&) = delete;
    size_t Bytes() const { return bytes_; }
    void Clear() {
        entries_.clear();
        entries_.rehash(0);
        order_.clear();
        bytes_ = 0;
    }
    bool Lookup(uint64_t key, uint8_t* out, size_t bytes) {
        auto it = entries_.find(key);
        if (it == entries_.end() || it->second.data.size() != bytes) return false;
        std::memcpy(out, it->second.data.data(), bytes);
        Touch(it->second);
        return true;
    }
    void Store(uint64_t key, const uint8_t* data, size_t bytes) {
        if (!key || !bytes || bytes > limit_) return;
        auto old = entries_.find(key);
        if (old != entries_.end()) {
            if (old->second.data.size() == bytes) { Touch(old->second); return; }
            bytes_ -= old->second.data.size();
            order_.erase(old->second.position);
            entries_.erase(old);
        }
        while (bytes > limit_ - bytes_ && !order_.empty()) {
            auto victim = entries_.find(order_.front());
            bytes_ -= victim->second.data.size();
            entries_.erase(victim);
            order_.pop_front();
        }
        order_.push_back(key);
        entries_.emplace(key, Entry{std::vector<uint8_t>(data, data + bytes), std::prev(order_.end())});
        bytes_ += bytes;
    }
};
}

#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <functional>
#include <string>

namespace dsr {
struct Runtime;
namespace player_reader {
// Shared exact NSO identity for Phase 3A acquisition and Phase 3B local spawn.
inline constexpr char kSwitch100BuildId[] = "5a797a3a5da6c4f3468cb7c84e4dde6300000000000000000000000000000000";
static_assert(sizeof(kSwitch100BuildId) == 65, "NSO Build ID must contain 64 hex digits");
// Lifecycle is owned by the thread executing nnMain. Sample only on a diagnostics worker.
void Attach(const Runtime& runtime, const char* version);
void Detach();
enum class FieldStatus { Waiting, Unavailable, Invalid, Available };
enum class Field { Entity, X, Y, Z, Rotation, Hp, MaxHp, Animation, AnimationState,
                   Progress, Speed, Equipment, Body, Buffs, Debuffs, Map, Count };
struct Reading {
    FieldStatus status = FieldStatus::Waiting;
    std::string value;
};
// Values copied out of the guest for the local PlayerMimic diagnostic.
struct MimicSource {
    struct Equipment {
        int32_t grip, leftActive, rightActive;
        std::array<int32_t, 2> leftWeapons, rightWeapons;
        std::array<int32_t, 4> armor; // Head, chest, hands, legs.
    };
    std::optional<uint32_t> mapId;
    std::optional<std::array<float, 3>> position;
    std::optional<int32_t> bodyType;
    std::optional<std::array<int32_t, 2>> hp;
    std::optional<Equipment> equipment;
};
struct Snapshot {
    MimicSource mimic;
    std::array<Reading, static_cast<size_t>(Field::Count)> player;
    std::string error;
    bool running = false;
    std::string report;
    std::string mapping;
};
Snapshot Sample(bool includeMimicDraft = false);
std::optional<uint32_t> ReadMimicMap(const Runtime& runtime, uintptr_t heapBase, size_t heapSize);
// Experimental 1.0.0 mapping. Caller must validate the root slot against the loaded
// module; all subsequent reads are restricted to the committed guest heap.
using ReadBytes = std::function<bool(uint64_t, void*, size_t)>;
// Frame-thread native locomotion fallback, published by value for diagnostics only.
void PublishLocomotion(uintptr_t component,int32_t id,int32_t requested=-1);
std::array<int32_t,2> ReadAnimationIds(uint64_t component,uint64_t heapBase,uint64_t heapSize,const ReadBytes& read);
void ReadMappedPlayer(uint64_t managerSlot, uint64_t heapBase, uint64_t heapSize,
                      const ReadBytes& read, Snapshot& snapshot);

inline bool InRange(uint64_t start, uint64_t size, uint64_t address, uint64_t bytes) {
    return bytes && address >= start && address - start < size && bytes <= size - (address - start);
}
// Research evidence only: a direct page-relative load into x0 immediately before the HP code site.
std::optional<uint64_t> GlobalArgument(uint64_t pc, uint32_t adrp, uint32_t ldr);
}
}

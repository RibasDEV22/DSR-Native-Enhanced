#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace dsr {
struct Runtime;
namespace player_reader {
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
struct Snapshot {
    std::array<Reading, static_cast<size_t>(Field::Count)> player;
    std::string error;
    bool running = false;
    std::string report;
};
Snapshot Sample();

inline bool InRange(uint64_t start, uint64_t size, uint64_t address, uint64_t bytes) {
    return bytes && address >= start && address - start < size && bytes <= size - (address - start);
}
// Research evidence only: a direct page-relative load into x0 immediately before the HP code site.
std::optional<uint64_t> GlobalArgument(uint64_t pc, uint32_t adrp, uint32_t ldr);
}
}

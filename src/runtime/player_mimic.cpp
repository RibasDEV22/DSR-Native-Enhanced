#include "runtime/player_mimic.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <optional>

#include "arch/arch.h"
#include "common/log.h"
#include "hle/os/heap.h"
#include "runtime/player_reader.h"
#include "runtime/runtime.h"

namespace dsr::player_mimic {
namespace {
using Clock = std::chrono::steady_clock;
using player_reader::InRange;
using player_reader::MimicSource;

// Exact base Switch NSO. The launcher patches the loaded image at startup.
constexpr uint64_t kFrameCall = 0x66c9d4, kOriginalFrameCall = 0x6a8480;
constexpr uint64_t kCharacterManager = 0x22cf620, kPlayerDataManager = 0x22cadc8;
constexpr uint64_t kCreate = 0x2ecbfc, kRemove = 0x3225c8;
constexpr uint64_t kEmptyIdentity = 0x917204, kDestroyIdentity = 0x91734c;
constexpr uint64_t kFindProfile = 0x260a54;
constexpr uint64_t kReserveProfile = 0x260ab8, kReleaseProfile = 0x260af0;
constexpr uint64_t kSetPosition = 0x2a5014, kBindCharacter = 0x30dc1c;
constexpr uint64_t kPlayerVtable = 0x1b02b20;
constexpr int32_t kCharacterKey = 32766;
constexpr size_t kSlotCount = 6, kSlotStride = 0x38, kProfileStride = 0x640;

std::atomic<bool> installed{false}, pending{false}, hasInstance{false};
std::atomic<const char*> status{"indisponível para este executável"};
std::mutex mutex;
bool wanted = false;
struct Request { MimicSource source; Clock::time_point sampled; };
std::optional<Request> request;

struct Instance {
    uintptr_t manager = 0, entity = 0, profileBase = 0, flags = 0, profile = 0;
    size_t slot = 0;
    int profileIndex = -1;
    int32_t savedKey = -1, savedBody = 0;
    uint8_t savedProfileState = 0;
    std::array<int32_t, 19> savedEquipment{};
    bool setEquipment = false;
};
Instance active; // Only accessed at the guest frame call.

struct Heap {
    uintptr_t base = 0;
    size_t size = 0;
    Heap() { hle::os::GuestHeapRange(&base, &size); }

    bool Contains(uintptr_t address, size_t bytes, size_t alignment = 8) const {
        return base && address % alignment == 0 && InRange(base, size, address, bytes);
    }
    template<class T> T Read(uintptr_t address) const {
        T result{};
        if (Contains(address, sizeof(T), alignof(T))) memcpy(&result, reinterpret_cast<const void*>(address), sizeof(T));
        return result;
    }
};

template<class Result = void, class... Args>
Result Call(const Runtime& runtime, uint64_t offset, Args... args) {
    return arch::GuestCall<Result>(reinterpret_cast<const void*>(runtime.main.Addr(offset)), args...);
}

template<class T>
void Write(uintptr_t address, const T& value) {
    memcpy(reinterpret_cast<void*>(address), &value, sizeof(value));
}

uintptr_t Root(const Runtime& runtime, uint64_t offset) {
    uintptr_t value;
    memcpy(&value, reinterpret_cast<const void*>(runtime.main.Addr(offset)), sizeof(value));
    return value;
}

struct World {
    uintptr_t manager = 0, local = 0, entries = 0, profiles = 0, flags = 0, dataManager = 0;
    uintptr_t Slot(const Heap& heap, size_t i) const { return heap.Read<uintptr_t>(entries + i * kSlotStride); }
};

World ReadWorld(const Runtime& runtime, const Heap& heap) {
    World world;
    world.manager = Root(runtime, kCharacterManager);
    if (!heap.Contains(world.manager, 0x1e18) || heap.Read<int32_t>(world.manager + 0x30) != kSlotCount)
        return {};
    world.local = heap.Read<uintptr_t>(world.manager + 0x60);
    world.entries = heap.Read<uintptr_t>(world.manager + 0x38);
    if (!heap.Contains(world.entries, kSlotCount * kSlotStride) ||
        !heap.Contains(world.local, 0x7e0) || world.Slot(heap, 0) != world.local)
        return {};
    world.dataManager = Root(runtime, kPlayerDataManager);
    if (heap.Contains(world.dataManager, 0xd0)) {
        world.profiles = heap.Read<uintptr_t>(world.dataManager + 0x18);
        world.flags = heap.Read<uintptr_t>(world.dataManager + 0x28);
        if (!heap.Contains(world.profiles, 5 * kProfileStride) || !heap.Contains(world.flags, 5, 1)) {
            world.profiles = 0;
            world.flags = 0;
        }
    }
    return world;
}

void ReleaseProfile(const Runtime& runtime, const Heap& heap, const World& world, const Instance& actor) {
    if (world.profiles != actor.profileBase || world.flags != actor.flags ||
        heap.Read<uint8_t>(actor.flags + actor.profileIndex) != 1 ||
        heap.Read<int32_t>(actor.profile + 0x10) != kCharacterKey)
        return;
    Call(runtime, kReleaseProfile, actor.profileIndex);
    Write(actor.profile + 0x10, actor.savedKey);
    Write(actor.profile + 0xa4, actor.savedBody);
    Write(world.dataManager + 0xc8 + actor.profileIndex, actor.savedProfileState);
    if (actor.setEquipment) Write(actor.profile + 0x2e8, actor.savedEquipment);
}

bool Remove(const Runtime& runtime, const Heap& heap, const World& world) {
    const auto target = world.Slot(heap, active.slot);
    if (active.manager != world.manager || target != active.entity ||
        target == world.local || !heap.Contains(target, 0x510) ||
        heap.Read<int32_t>(target + 0x500) != kCharacterKey ||
        heap.Read<uintptr_t>(target + 0x508) != active.profile)
        return false;
    Call(runtime, kRemove, world.manager, target);
    if (world.Slot(heap, active.slot) == target) return false;
    ReleaseProfile(runtime, heap, world, active);
    active = {};
    hasInstance = false;
    return true;
}

void StageEquipment(const MimicSource::Equipment& e, const Instance& actor) {
    // main+27f168 fills the entity equipment cache from these same profile words.
    auto values = actor.savedEquipment;
    if (e.grip >= 0 && e.grip <= 3) values[0] = e.grip;
    if (e.leftActive == 0 || e.leftActive == 1) values[1] = e.leftActive;
    if (e.rightActive == 0 || e.rightActive == 1) values[2] = e.rightActive;
    values[7] = e.leftWeapons[0];
    values[9] = e.leftWeapons[1];
    values[8] = e.rightWeapons[0];
    values[10] = e.rightWeapons[1];
    std::copy(e.armor.begin(), e.armor.end(), values.begin() + 15);
    Write(actor.profile + 0x2e8, values);
}

void Spawn(const Runtime& runtime, const Heap& heap, const World& world, const MimicSource& source) {
    if (!world.profiles || !world.flags || !heap.Contains(heap.Read<uintptr_t>(world.manager + 8), 0x1c)) {
        status = "fichas do jogo ainda indisponíveis";
        return;
    }
    size_t slot = 1;
    while (slot < kSlotCount && world.Slot(heap, slot)) ++slot;
    if (slot == kSlotCount) {
        status = "sem vaga de jogador";
        return;
    }
    for (size_t i = 0; i < kSlotCount; ++i) {
        const auto entity = world.Slot(heap, i);
        if (entity && (!heap.Contains(entity, 0x510) || heap.Read<int32_t>(entity + 0x500) == kCharacterKey)) {
            status = "registro de jogador inválido ou chave ocupada";
            return;
        }
    }
    const auto localProfile = heap.Read<uintptr_t>(world.dataManager + 0x10);
    if (!heap.Contains(localProfile, kProfileStride)) {
        status = "referência da ficha local indisponível";
        return;
    }
    // The native resolver walks its auxiliary list after visiting the five multiplayer profiles.
    // Reserve a distinct key before entering the constructor so it resolves our initialized sheet.
    if (heap.Read<int32_t>(localProfile + 0x10) == kCharacterKey) {
        status = "chave de diagnóstico ocupada na ficha local";
        return;
    }
    for (size_t i = 0; i < 5; ++i) {
        if (heap.Read<int32_t>(world.profiles + i * kProfileStride + 0x10) == kCharacterKey) {
            status = "chave de diagnóstico já consta em uma ficha";
            return;
        }
    }
    const int index = Call<int>(runtime, kFindProfile);
    if (index < 0 || index >= 5 || heap.Read<uint8_t>(world.flags + index) != 0) {
        status = "sem ficha livre";
        return;
    }
    Instance actor{world.manager, 0, world.profiles, world.flags, world.profiles + index * kProfileStride, slot, index};
    if (actor.profile == localProfile) {
        status = "ficha reservada coincide com a ficha local";
        return;
    }
    actor.savedKey = heap.Read<int32_t>(actor.profile + 0x10);
    actor.savedBody = heap.Read<int32_t>(actor.profile + 0xa4);
    actor.savedProfileState = heap.Read<uint8_t>(world.dataManager + 0xc8 + index);
    actor.setEquipment = source.equipment.has_value();
    Call(runtime, kReserveProfile, index);
    Write(actor.profile + 0x10, kCharacterKey);
    Write(actor.profile + 0xa4, *source.bodyType);
    if (actor.setEquipment) {
        actor.savedEquipment = heap.Read<std::array<int32_t, 19>>(actor.profile + 0x2e8);
        StageEquipment(*source.equipment, actor);
    }

    // Use the native empty identity object. The debug actor is owned by this bridge.
    alignas(16) std::array<std::byte, 0x30> identity{};
    Call(runtime, kEmptyIdentity, identity.data());
    status = "pedido recebido · inicializando entidade";
    LOGI("PlayerMimic", "spawn begin: slot=%zu sheet=%d map=%08x", slot, index, *source.mapId);
    actor.entity = Call<uintptr_t>(runtime, kCreate, world.manager + 0x30, *source.bodyType,
                                    kCharacterKey, identity.data());
    Call(runtime, kDestroyIdentity, identity.data());
    if (!actor.entity) {
        ReleaseProfile(runtime, heap, world, actor);
        status = "criação recusada pelo jogo";
        return;
    }
    if (actor.entity == world.local || actor.entity != world.Slot(heap, slot) ||
        !heap.Contains(actor.entity, 0xa00) ||
        heap.Read<int32_t>(actor.entity + 0x500) != kCharacterKey ||
        heap.Read<uintptr_t>(actor.entity + 0x508) != actor.profile) {
        status = "entidade retornada sem registro confirmado";
        LOGW("PlayerMimic", "spawn returned unexpected native registration");
        return;
    }
    active = actor;
    hasInstance = true;
    if (heap.Read<uintptr_t>(actor.entity) != runtime.main.Addr(kPlayerVtable)) {
        Remove(runtime, heap, world);
        status = "tipo nativo inesperado";
        return;
    }

    const auto binder = heap.Read<uintptr_t>(world.manager + 0x1e10);
    if (binder) Call(runtime, kBindCharacter, actor.entity, binder);
    Write(actor.entity + 0xac, *source.bodyType);
    if (source.hp) Write(actor.entity + 0x388, *source.hp);

    const auto component = heap.Read<uintptr_t>(actor.entity + 0x48);
    const auto transform = heap.Read<uintptr_t>(component + 0x20);
    if (!heap.Contains(component, 0x28) || !heap.Contains(transform, 0x1f0) ||
        !heap.Read<uintptr_t>(transform + 0x38)) {
        Remove(runtime, heap, world);
        status = "personagem sem transform pronto";
        return;
    }
    auto xyz = *source.position;
    alignas(16) std::array<float, 4> position{xyz[0] + 0.75f, xyz[1], xyz[2], 1.0f};
    Call(runtime, kSetPosition, component, position.data());
    status = "ativo · registrado na tabela do jogo";
    LOGI("PlayerMimic", "spawn registered: slot=%zu key=%d", slot, kCharacterKey);
}

void Tick(const Runtime& runtime) {
    if (!pending.load(std::memory_order_acquire) && !hasInstance.load(std::memory_order_acquire)) return;
    std::unique_lock lock(mutex, std::try_to_lock);
    if (!lock) return;
    if (!pending && !active.entity) return;
    if (wanted && !request && !active.entity) return;
    Heap heap;
    const World world = ReadWorld(runtime, heap);
    if (!world.manager) {
        if (wanted && !active.entity) status = "aguardando mundo e tabela de jogadores";
        return;
    }

    if (active.entity) {
        if (world.manager != active.manager || world.Slot(heap, active.slot) != active.entity ||
            heap.Read<int32_t>(active.entity + 0x500) != kCharacterKey ||
            heap.Read<uintptr_t>(active.entity + 0x508) != active.profile) {
            ReleaseProfile(runtime, heap, world, active);
            active = {};
            hasInstance = false;
            wanted = false;
            pending = false;
            status = "entidade liberada pelo jogo";
        } else if (!wanted && pending) {
            const bool removed = Remove(runtime, heap, world);
            pending = false;
            status = removed ? "removido · vaga liberada" : "remoção sem confirmação";
        }
        return;
    }

    if (!wanted) { pending = false; return; }
    const Request captured = *request;
    request.reset();
    if (Clock::now() - captured.sampled > std::chrono::seconds(1) ||
        player_reader::ReadMimicMap(runtime, heap.base, heap.size) != captured.source.mapId) {
        status = "aguardando amostra recente no mapa atual";
        return;
    }
    pending = false;
    wanted = false;
    Spawn(runtime, heap, world, captured.source);
    wanted = active.entity != 0;
}

void FrameCall(uintptr_t object, float step) {
    const Runtime& runtime = GetRuntime();
    Call(runtime, kOriginalFrameCall, object, step);
    Tick(runtime);
}
} // namespace

void Install(Runtime& runtime) {
    if (runtime.main_nso.build_id_hex != player_reader::kSwitch100BuildId) {
        status = "Build ID incompatível";
        LOGW("PlayerMimic", "unsupported build: %s", runtime.main_nso.build_id_hex.c_str());
        return;
    }
    if (runtime.config.dry_run || !arch::CanExecuteGuest()) {
        status = "execução guest indisponível";
        return;
    }
    if (!runtime.config.game_hooks) {
        status = "hooks do jogo desativados";
        return;
    }
    std::string error;
    installed = runtime.main.HookCall(kFrameCall, 0x9400eeab, reinterpret_cast<const void*>(&FrameCall), &error);
    if (installed) {
        status = "desativado";
        LOGI("PlayerMimic", "frame hook installed for supported Switch 1.0.0");
    } else {
        status = "falha ao instalar hook de frame · consultar log PlayerMimic";
        LOGW("PlayerMimic", "frame hook: %s", error.c_str());
    }
}

void SetWanted(bool enabled) {
    if (!installed) return;
    std::lock_guard lock(mutex);
    wanted = enabled;
    request.reset();
    pending = enabled || hasInstance;
    status = enabled ? (hasInstance ? "ativo · registrado na tabela do jogo" : "aguardando amostra local")
                     : (hasInstance ? "retirada solicitada" : "desativado");
}

void SubmitLocal(const MimicSource& source) {
    if (!installed || !pending || !source.mapId || !source.position || !source.bodyType || !source.hp ||
        (*source.bodyType != 0 && *source.bodyType != 8) || (*source.hp)[0] <= 0) return;
    for (const auto coordinate : *source.position)
        if (!std::isfinite(coordinate)) return;
    std::lock_guard lock(mutex);
    if (wanted && pending) request = Request{source, Clock::now()};
}

const char* Status() { return status.load(); }
} // namespace dsr::player_mimic

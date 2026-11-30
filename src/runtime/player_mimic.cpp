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
constexpr uint64_t kFindProfile = 0x260a54, kResolveProfile = 0x260898;
constexpr uint64_t kReserveProfile = 0x260ab8, kReleaseProfile = 0x260af0;
constexpr uint64_t kSetPosition = 0x2d33d4, kBindCharacter = 0x30dc1c;
constexpr uint64_t kPlayerVtable = 0x1b02b20;
// Native spawn caller main+6c4624 dispatches vtable+0x88 with the HG writer
// and a world graphics handle. The subsequent model setup reuses entity+0x138.
constexpr uint64_t kWorldMapManager = 0x22cf7a8, kGraphicsRoot = 0x2317588;
constexpr uint64_t kGraphicsBind = 0x300d74;
// Native packet 0x0a export/import (20 equipment IDs, gender and appearance scalars).
constexpr uint64_t kExportEquipment = 0x269580, kImportEquipment = 0x269730;
constexpr uint64_t kCopyFace = 0x2697e8, kCopyActorEquipment = 0x27f168;
using EquipmentPacket = std::array<std::byte, 0x78>;
using FaceData = std::array<std::byte, 0x84>;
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
    EquipmentPacket savedEquipment{};
    FaceData savedFace{};
    std::array<int32_t, 2> savedHP{};
    std::array<std::byte, 0x58> savedEquipIndices{};
    std::array<std::byte, 0x6c> savedEquipValues{};
    bool setEquipment = false;
    Clock::time_point spawned{};
    unsigned observations = 0;
};
Instance active; // Only accessed at the guest frame call.

// The runtime log is unbuffered; the last begin without a matching end identifies the failing stage.
void Trace(const char* stage) { LOGI("PlayerMimic", "%s", stage); }

bool TextTarget(const Runtime& rt, uintptr_t address) {
    return InRange(rt.main.Addr(rt.main_nso.text.mem_offset), rt.main_nso.text.size, address, 4) && address % 4 == 0;
}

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

struct GraphicsContext { uintptr_t writer; uint32_t handle; };

std::optional<GraphicsContext> ReadGraphicsContext(const Runtime& rt, const Heap& heap, uint32_t expectedMap) {
    const auto manager = Root(rt, kWorldMapManager);
    if (!heap.Contains(manager, 0x2c)) return {};
    const auto table = heap.Read<uintptr_t>(manager + 0x10);
    const auto index = heap.Read<int32_t>(manager + 0x28);
    if (!heap.Contains(table, 0x28)) return {};
    const auto count = heap.Read<int32_t>(table + 0x18);
    const auto entries = heap.Read<uintptr_t>(table + 0x20);
    if (index < 0 || count <= index || count > 1024 ||
        !heap.Contains(entries, size_t(count) * 0x68)) return {};
    const auto entry = entries + size_t(index) * 0x68;
    if (heap.Read<uint32_t>(entry + 8) != expectedMap) return {};
    const auto handle = heap.Read<uint32_t>(entry + 0x50);
    // HG handle decoder main+8ac1f0 rejects handles without the high bit.
    if (!(handle & 0x80000000u) || handle == 0xffffffffu) {
        LOGW("PlayerMimic", "map graphics handle unavailable: %08x", handle);
        return {};
    }

    // Checked version of the native getter main+66d10c (no unchecked pointer derefs).
    const auto root = Root(rt, kGraphicsRoot);
    if (!heap.Contains(root, 0x10)) return {};
    const auto first = heap.Read<uintptr_t>(root + 8);
    if (!heap.Contains(first, 8)) return {};
    const auto second = heap.Read<uintptr_t>(first);
    if (!heap.Contains(second, 0x58)) return {};
    const auto writer = heap.Read<uintptr_t>(second + 0x50);
    if (!heap.Contains(writer, 0x38)) return {};
    if (Root(rt, kWorldMapManager) != manager ||
        heap.Read<int32_t>(manager + 0x28) != index ||
        heap.Read<uintptr_t>(manager + 0x10) != table ||
        heap.Read<uintptr_t>(table + 0x20) != entries ||
        heap.Read<uint32_t>(entry + 0x50) != handle) return {};
    return GraphicsContext{writer, handle};
}

void ReleaseProfile(const Runtime& runtime, const Heap& heap, const World& world, const Instance& actor) {
    if (world.profiles != actor.profileBase || world.flags != actor.flags ||
        heap.Read<uint8_t>(actor.flags + actor.profileIndex) != 1 ||
        heap.Read<int32_t>(actor.profile + 0x10) != kCharacterKey)
        return;
    if (actor.setEquipment) {
        Write(actor.profile + 0xa4, actor.savedBody);
        Call<int>(runtime, kImportEquipment, actor.profile, actor.savedEquipment.data());
        Call(runtime, kCopyFace, actor.profile, actor.savedFace.data());
        Write(actor.profile + 0x14, actor.savedHP);
        // Restore the scalar slot indices/flags that the packet importer normalizes.
        Write(actor.profile + 0x284, actor.savedEquipIndices);
        Write(actor.profile + 0x2e8, actor.savedEquipValues);
    }
    Call(runtime, kReleaseProfile, actor.profileIndex);
    Write(actor.profile + 0x10, actor.savedKey);
    Write(actor.profile + 0xa4, actor.savedBody);
    Write(world.dataManager + 0xc8 + actor.profileIndex, actor.savedProfileState);
}

bool Remove(const Runtime& runtime, const Heap& heap, const World& world) {
    const auto target = world.Slot(heap, active.slot);
    if (active.manager != world.manager || target != active.entity ||
        target == world.local || !heap.Contains(target, 0x510) ||
        heap.Read<int32_t>(target + 0x500) != kCharacterKey ||
        heap.Read<uintptr_t>(target + 0x508) != active.profile)
        return false;
    Trace("despawn: begin");
    Call(runtime, kRemove, world.manager, target);
    Trace("despawn: native removal returned");
    if (world.Slot(heap, active.slot) == target) return false;
    ReleaseProfile(runtime, heap, world, active);
    active = {};
    hasInstance = false;
    return true;
}

void Spawn(const Runtime& runtime, const Heap& heap, const World& world, const MimicSource& source) {
    if (!world.profiles || !world.flags || !heap.Contains(heap.Read<uintptr_t>(world.manager + 8), 0x1c)) {
        status = "fichas do jogo ainda indisponíveis";
        return;
    }
    const auto graphics = ReadGraphicsContext(runtime, heap, *source.mapId);
    if (!graphics) {
        status = "contexto gráfico do mapa indisponível";
        LOGW("PlayerMimic", "graphics preflight rejected before spawn");
        return;
    }
    const auto hp = *source.hp;
    if (hp[0] <= 0 || hp[1] < hp[0]) {
        status = "HP local inválido";
        return;
    }
    LOGI("PlayerMimic", "graphics preflight: map=%08x handle=%08x localHandle=%08x writer=%p",
         *source.mapId, graphics->handle, heap.Read<uint32_t>(world.local + 0x138),
         reinterpret_cast<void*>(graphics->writer));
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
    Trace("01 find profile: begin");
    const int index = Call<int>(runtime, kFindProfile);
    LOGI("PlayerMimic", "01 find profile: end index=%d", index);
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
    // Native packet import updates the profile's equipment table and its linked
    // appearance object. Never copy a profile wholesale or share a local pointer.
    const auto localLinked = heap.Read<uintptr_t>(localProfile + 0x360);
    const auto remoteLinked = heap.Read<uintptr_t>(actor.profile + 0x360);
    const auto localEquip = heap.Read<uintptr_t>(world.local + 0x7d8);
    if (!heap.Contains(localEquip, 0x80) ||
        (remoteLinked && (!heap.Contains(remoteLinked, 0x8a) ||
                          remoteLinked == localLinked || remoteLinked == localEquip))) {
        status = "ficha de aparência não isolada";
        return;
    }
    alignas(16) EquipmentPacket equipment{};
    if (!Call<int>(runtime, kExportEquipment, localProfile, equipment.data()) ||
        !Call<int>(runtime, kExportEquipment, actor.profile, actor.savedEquipment.data())) {
        status = "exportação nativa de equipamentos falhou";
        return;
    }
    actor.savedFace = heap.Read<FaceData>(actor.profile + 0x4a0);
    actor.savedHP = heap.Read<std::array<int32_t, 2>>(actor.profile + 0x14);
    actor.savedEquipIndices = heap.Read<decltype(actor.savedEquipIndices)>(actor.profile + 0x284);
    actor.savedEquipValues = heap.Read<decltype(actor.savedEquipValues)>(actor.profile + 0x2e8);
    const auto face = heap.Read<FaceData>(localProfile + 0x4a0);
    memcpy(equipment.data(), &kCharacterKey, sizeof(kCharacterKey));
    Trace("02 reserve profile: begin");
    Call(runtime, kReserveProfile, index);
    if (heap.Read<uint8_t>(world.flags + index) != 1) {
        status = "reserva de ficha não confirmada";
        Trace("02 reserve profile: rejected");
        return;
    }
    Write(actor.profile + 0x10, kCharacterKey);
    Write(actor.profile + 0xa4, *source.bodyType);
    Trace("02 reserve profile: end");
    // Same native importer used at main+5be880, before constructing the actor.
    Trace("02b import appearance: begin");
    actor.setEquipment = true;
    const bool imported = Call<int>(runtime, kImportEquipment, actor.profile, equipment.data()) != 0;
    Call(runtime, kCopyFace, actor.profile, face.data());
    Write(actor.profile + 0x14, hp);
    EquipmentPacket verified{};
    const bool exported = Call<int>(runtime, kExportEquipment, actor.profile, verified.data()) != 0;
    // Ignore packet padding: 0..5, 8..55 and 60..73 are the actual serialized fields.
    if (!imported || !exported || memcmp(equipment.data(), verified.data(), 6) ||
        memcmp(equipment.data() + 8, verified.data() + 8, 0x50) ||
        memcmp(equipment.data() + 0x60, verified.data() + 0x60, 0x14)) {
        ReleaseProfile(runtime, heap, world, actor);
        status = "importação da aparência não confirmada";
        Trace("02b import appearance: rejected");
        return;
    }
    LOGI("PlayerMimic", "02b import appearance: end hp=%d/%d, native packet verified", hp[0], hp[1]);
    Trace("03 resolve profile: begin");
    const auto resolved = Call<uintptr_t>(runtime, kResolveProfile, kCharacterKey);
    if (resolved != actor.profile) {
        ReleaseProfile(runtime, heap, world, actor);
        status = "resolução da ficha não corresponde à reserva";
        Trace("03 resolve profile: rejected");
        return;
    }
    Trace("03 resolve profile: end");

    // Use the native empty identity object. The debug actor is owned by this bridge.
    alignas(16) std::array<std::byte, 0x30> identity{};
    Trace("04 identity constructor: begin");
    Call(runtime, kEmptyIdentity, identity.data());
    Trace("04 identity constructor: end");
    status = "pedido recebido · inicializando entidade";
    LOGI("PlayerMimic", "spawn begin: slot=%zu sheet=%d map=%08x", slot, index, *source.mapId);
    Trace("05 native character constructor: begin");
    actor.entity = Call<uintptr_t>(runtime, kCreate, world.manager + 0x30, *source.bodyType,
                                    kCharacterKey, identity.data());
    LOGI("PlayerMimic", "05 native character constructor: end entity=%p", reinterpret_cast<void*>(actor.entity));
    Trace("06 identity destructor: begin");
    Call(runtime, kDestroyIdentity, identity.data());
    Trace("06 identity destructor: end");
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

    const auto hpBefore = heap.Read<std::array<int32_t, 2>>(actor.entity + 0x388);
    LOGI("PlayerMimic", "HP after construction: %d/%d; initialize from local %d/%d",
         hpBefore[0], hpBefore[1], hp[0], hp[1]);
    Write(actor.entity + 0x388, hp);

    // The remote constructor can skip equipment initialization without a native
    // online identity. Copy the profile's value-only appearance via its own routine.
    const auto actorEquip = heap.Read<uintptr_t>(actor.entity + 0x7d8);
    if (!heap.Contains(actorEquip, 0x80) || actorEquip == localEquip ||
        actorEquip == localLinked) {
        status = "equipamento da entidade não isolado";
        Remove(runtime, heap, world);
        return;
    }
    Trace("06b actor equipment: begin");
    Call(runtime, kCopyActorEquipment, actorEquip, actor.profile);
    Trace("06b actor equipment: end");

    // The body refresh and native bind do not substitute for the graphics context.
    // Initialize the actor's handle before the asynchronous model build reuses it.
    LOGI("PlayerMimic", "graphics before bind: handle=%08x model=%p",
         heap.Read<uint32_t>(actor.entity + 0x138),
         reinterpret_cast<void*>(heap.Read<uintptr_t>(actor.entity + 0x7e8)));
    const auto binder = heap.Read<uintptr_t>(world.manager + 0x1e10);
    Trace("07 bind character: begin");
    if (binder) Call(runtime, kBindCharacter, actor.entity, binder);
    Trace("07 bind character: end");
    // Native caller main+6c4614 writes body type then invokes vtable+0x140.
    // Appearance is initialized before this refresh; graphics binding remains unchanged.
    uintptr_t refresh = 0;
    memcpy(&refresh, reinterpret_cast<const void*>(runtime.main.Addr(kPlayerVtable + 0x140)), sizeof(refresh));
    if (!TextTarget(runtime, refresh)) {
        status = "entidade registrada · callback corporal inválido";
        Trace("08 refresh body: invalid target");
        return;
    }
    Write(actor.entity + 0xac, *source.bodyType);
    Trace("08 refresh body: begin");
    arch::GuestCall<void>(reinterpret_cast<const void*>(refresh), actor.entity);
    Trace("08 refresh body: end");
    const auto hpRefreshed = heap.Read<std::array<int32_t, 2>>(actor.entity + 0x388);
    LOGI("PlayerMimic", "HP after body refresh: %d/%d", hpRefreshed[0], hpRefreshed[1]);
    Write(actor.entity + 0x388, hp);
    uintptr_t graphicsBind = 0;
    memcpy(&graphicsBind, reinterpret_cast<const void*>(runtime.main.Addr(kPlayerVtable + 0x88)), sizeof(graphicsBind));
    if (graphicsBind != runtime.main.Addr(kGraphicsBind) || !TextTarget(runtime, graphicsBind)) {
        status = "callback gráfico inesperado";
        Remove(runtime, heap, world);
        return;
    }
    Trace("08b native graphics bind: begin");
    // Native model setup main+300bcc subsequently passes the stored handle to this same callback.
    // Provide the selected map's verified handle rather than the zero from a fresh actor.
    arch::GuestCall<void>(reinterpret_cast<const void*>(graphicsBind), actor.entity, graphics->writer, graphics->handle);
    const auto bound = heap.Read<uint32_t>(actor.entity + 0x138);
    LOGI("PlayerMimic", "08b native graphics bind: end handle=%08x expected=%08x", bound, graphics->handle);
    if (bound != graphics->handle) {
        status = "vinculação gráfica não confirmada";
        Remove(runtime, heap, world);
        return;
    }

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
    // Use the character-level wrapper at main+2d33d4, which obtains the component itself.
    Trace("09 set position: begin");
    Call(runtime, kSetPosition, actor.entity, position.data());
    Trace("09 set position: end");
    status = "ativo · registrado na tabela do jogo";
    active.spawned = Clock::now();
    active.observations = 0;
    const auto finalHP = heap.Read<std::array<int32_t, 2>>(actor.entity + 0x388);
    LOGI("PlayerMimic", "10 spawn registered: slot=%zu key=%d hp=%d/%d graphics=%08x",
         slot, kCharacterKey, finalHP[0], finalHP[1], heap.Read<uint32_t>(actor.entity + 0x138));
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
        } else if (active.spawned != Clock::time_point{} && active.observations < 2 &&
                   Clock::now() - active.spawned >= std::chrono::milliseconds(active.observations ? 2000 : 500)) {
            const auto hp = heap.Read<std::array<int32_t, 2>>(active.entity + 0x388);
            const auto equip = heap.Read<uintptr_t>(active.entity + 0x7d8);
            const auto values = heap.Read<std::array<int32_t, 19>>(equip + 8);
            const auto component = heap.Read<uintptr_t>(active.entity + 0x48);
            LOGI("PlayerMimic", "11 live check %u: hp=%d/%d armor=%d,%d,%d,%d weapons=%d,%d component=%p model=%p",
                 ++active.observations, hp[0], hp[1], values[15], values[16], values[17], values[18],
                 values[7], values[8], reinterpret_cast<void*>(component),
                 reinterpret_cast<void*>(heap.Read<uintptr_t>(active.entity + 0x7e8)));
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
    Trace("00 local spawn request accepted");
    Spawn(runtime, heap, world, captured.source);
    LOGI("PlayerMimic", "spawn result: %s", status.load());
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

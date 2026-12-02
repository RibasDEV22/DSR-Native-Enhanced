#include "runtime/player_reader.h"
#include "runtime/ground_items/ground_item_reader.h"
#include "runtime/runtime.h"
#include "hle/os/heap.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <cmath>
#include <limits>
#include <locale>
#include <iomanip>
#include <cstring>
#include <mutex>
#include <sstream>
#include <unistd.h>

namespace dsr::player_reader {
namespace {
struct Profile {
    const char* build;
    enum class Probe { Hp, Movement } probe;
    uint64_t codeOffset;
    // Root slot is a module-relative global manager pointer, not the player itself.
    std::optional<uint64_t> rootSlot;
};
// Enhanced multiplayer and runtime acquisition are validated only on the exact Switch 1.0.0 NSO.
// Other versions may fail; the 1.0.3 entry below is a research-only probe, not a data mapping.
constexpr Profile profiles[] = {
    {"df3766a2bb651a3e822828abf10b6f7b", Profile::Probe::Hp, 0x3be784, std::nullopt},
    // kGrazeFixes in hooks.cpp documents this instruction sequence for the base game.
    {kSwitch100BuildId, Profile::Probe::Movement, 0x2a3be8, 0x22cf620},
};
std::mutex sessionMutex;
const Runtime* session = nullptr;
const Profile* profile = nullptr;
std::string versionName;
std::optional<std::string> symbolEvidence;
std::string FindResearchSymbols(const loader::NsoImage& image) {
    std::ostringstream result;
    size_t count = 0;
    for (const auto& symbol : image.symbols) {
        if (!symbol.defined() || !symbol.value || symbol.value >= image.image_size()) continue;
        // Report only context for offline inspection. Matching text never activates a field.
        const auto& name = symbol.name;
        if (name.find("WorldChrMan") == name.npos && name.find("PlayerIns") == name.npos &&
            name.find("GetLocalPlayer") == name.npos && name.find("GetPlayerChr") == name.npos) continue;
        if (++count <= 12)
            result << "\n  main+" << std::hex << symbol.value << " " << name.substr(0, 120);
    }
    return "Símbolos relacionados definidos em main: " + std::to_string(count) + result.str();
}
constexpr const char* fields[] = {"Entidade local", "Posição X", "Posição Y", "Posição Z", "Orientação bruta (4 floats)",
    "Vida atual", "Vida máxima", "Animação ID", "Estado da animação", "Progresso da animação",
    "Velocidade da animação", "Equipamento ativo", "Estado corporal", "Buffs", "Debuffs", "Área / mapa"};

// Module maps the game's ARM64 image into this process. Only approved segment-relative
// ranges are exposed. Kernel-mediated copy handles mapping failures without a fault on the worker.
class ModuleView {
public:
    explicit ModuleView(const Runtime& rt) : rt_(rt) {}
    template<class T> bool read(uint64_t offset, uint64_t start, uint64_t length, T& dst) {
        if (!InRange(start, length, offset, sizeof(T)) ||
            !InRange(0, rt_.main.size(), offset, sizeof(T))) return false;
        return copy(rt_.main.Addr(offset), dst);
    }
    bool copyBytes(uint64_t address, void* dst, size_t bytes) {
        if (!address || !bytes || address > uint64_t(INT64_MAX) ||
            bytes - 1 > uint64_t(INT64_MAX) - address) return false;
        if (!file_) file_ = fopen("/proc/self/mem", "rb");
        return file_ && pread(fileno(file_), dst, bytes, static_cast<off_t>(address))
                            == static_cast<ssize_t>(bytes);
    }
    ~ModuleView() { if (file_) fclose(file_); }
private:
    template<class T> bool copy(uintptr_t address, T& dst) {
        return copyBytes(address, &dst, sizeof(T));
    }
    const Runtime& rt_;
    FILE* file_ = nullptr;
};

const char* Label(FieldStatus status) {
    switch (status) {
        case FieldStatus::Waiting: return "aguardando carregamento";
        case FieldStatus::Invalid: return "inválido";
        case FieldStatus::Available: return "disponível";
        default: return "indisponível";
    }
}

// Switch 1.0.0: main+0x122444 returns the selected world block ID.
// main+0x2065c0 uses exactly this chain to record MapName together with local
// player position. main+0x3b1510 formats its four bytes as mAA_BB_CC_DD.
// This is the selected world block, not the last bonfire or a save-map name.
void ReadCurrentMap(const Runtime& rt, uintptr_t heap, size_t bytes, ModuleView& mem, Snapshot& snap, bool appendMapping = true) {
    auto& result = snap.player[size_t(Field::Map)];
    result = {FieldStatus::Waiting, {}};
    constexpr uint64_t slot = 0x22cf7a8;
    constexpr uint64_t stride = 0x68;
    const auto& nso = rt.main_nso;
    if (!heap || !bytes) return;
    if (nso.image_size() < nso.data.mem_offset ||
        !InRange(nso.data.mem_offset, nso.image_size() - nso.data.mem_offset, slot, 8) ||
        !InRange(0, rt.main.size(), slot, 8)) {
        result.status = FieldStatus::Invalid;
        return;
    }

    auto load = [&](uint64_t base, uint64_t offset, auto& value, size_t alignment) {
        if (!base || offset > UINT64_MAX - base) return false;
        const uint64_t address = base + offset;
        return address % alignment == 0 && InRange(heap, bytes, address, sizeof(value)) &&
               mem.copyBytes(address, &value, sizeof(value));
    };
    struct MapSample {
        uint64_t manager = 0, table = 0, entries = 0;
        int32_t index = -1, count = 0;
        uint32_t id = UINT32_MAX;
    };
    auto acquire = [&](MapSample& m) {
        if (!mem.read(slot, nso.data.mem_offset, nso.image_size() - nso.data.mem_offset, m.manager))
            return FieldStatus::Invalid;
        if (!m.manager) return FieldStatus::Waiting;
        if (!load(m.manager, 0x28, m.index, 4)) return FieldStatus::Invalid;
        if (m.index < 0) return FieldStatus::Waiting;
        if (!load(m.manager, 0x10, m.table, 8)) return FieldStatus::Invalid;
        if (!m.table) return FieldStatus::Waiting;
        if (!load(m.table, 0x18, m.count, 4)) return FieldStatus::Invalid;
        if (m.count < 0) return FieldStatus::Invalid;
        if (m.index >= m.count) return FieldStatus::Waiting;
        if (!load(m.table, 0x20, m.entries, 8)) return FieldStatus::Invalid;
        if (!m.entries) return FieldStatus::Waiting;
        if (!load(m.entries, uint64_t(m.index) * stride + 8, m.id, 4))
            return FieldStatus::Invalid;
        if (m.id == UINT32_MAX || m.id == 0) return FieldStatus::Waiting;
        return FieldStatus::Available;
    };
    MapSample first{}, second{};
    result.status = acquire(first);
    if (result.status != FieldStatus::Available) return;
    if (acquire(second) != FieldStatus::Available ||
        first.manager != second.manager || first.table != second.table ||
        first.entries != second.entries || first.index != second.index ||
        first.count != second.count || first.id != second.id) {
        result.status = FieldStatus::Waiting;
        return;
    }
    const unsigned area = first.id >> 24, block = (first.id >> 16) & 255,
                   variant = (first.id >> 8) & 255, revision = first.id & 255;
    if (area == 0 || area > 99 || block > 99 || variant > 99 || revision > 99) {
        result.status = FieldStatus::Invalid;
        return;
    }
    const char* name = nullptr;
    // Map IDs describe world blocks; multiple named gameplay zones can share one.
    // Keep the raw ID visible, including unknown/test maps and DLC variants.
    switch ((area << 8) | block) {
        case 0x0a00: name = "Profundezas"; break;
        case 0x0a01: name = "Burgo / Paróquia dos Mortos-Vivos"; break;
        case 0x0a02: name = "Santuário do Elo de Fogo"; break;
        case 0x0b00: name = "Mundo Pintado de Ariamis"; break;
        case 0x0c00: name = "Jardim / Bacia da Raiz Negra"; break;
        case 0x0c01: name = "Oolacile"; break;
        case 0x0d00: name = "Catacumbas"; break;
        case 0x0d01: name = "Tumba dos Gigantes"; break;
        case 0x0d02: name = "Grande Vazio / Lago das Cinzas"; break;
        case 0x0e00: name = "Cidade das Moléstias"; break;
        case 0x0e01: name = "Ruínas Demoníacas / Izalith Perdida"; break;
        case 0x0f00: name = "Fortaleza de Sen"; break;
        case 0x0f01: name = "Anor Londo"; break;
        case 0x1000: name = "Ruínas de Nova Londo / Vale dos Dragões"; break;
        case 0x1100: name = "Arquivos do Duque / Caverna de Cristal"; break;
        case 0x1200: name = "Forno da Primeira Chama"; break;
        case 0x1201: name = "Asilo dos Mortos-Vivos do Norte"; break;
    }
    char id[24];
    snprintf(id, sizeof(id), "m%02u_%02u_%02u_%02u", area, block, variant, revision);
    result = {FieldStatus::Available, name ? std::string(name) + " · " + id : std::string(id)};
    snap.mimic.mapId = first.id;
    if (appendMapping) snap.mapping += "\nMapa · índice: " + std::to_string(first.index) + " · ID: " + id;
}

void ReadPlayer(const Runtime& rt, const Profile& build, uintptr_t heap, size_t bytes, Snapshot& snap, bool includeMimicDraft) {
    if (!build.rootSlot) return;
    const auto& nso = rt.main_nso;
    const uint64_t slot = *build.rootSlot;
    if ((slot & 7) || nso.image_size() < nso.data.mem_offset ||
        !InRange(nso.data.mem_offset, nso.image_size() - nso.data.mem_offset, slot, 8) ||
        !InRange(0, rt.main.size(), slot, 8) || !rt.main.base() ||
        slot > UINTPTR_MAX - rt.main.base()) {
        snap.player[size_t(Field::Entity)].status = FieldStatus::Invalid;
        snap.error = "slot do gerenciador fora do módulo";
        return;
    }
    ModuleView mem(rt);
    Snapshot before;
    if (includeMimicDraft) ReadCurrentMap(rt, heap, bytes, mem, before, false);
    ReadMappedPlayer(rt.main.Addr(slot), heap, bytes,
        [&](uint64_t address, void* dst, size_t size) { return mem.copyBytes(address, dst, size); }, snap);
    // Map acquisition is independent: failure must never invalidate other fields.
    if (snap.player[size_t(Field::Entity)].status == FieldStatus::Available)
        ReadCurrentMap(rt, heap, bytes, mem, snap);
    else
        snap.player[size_t(Field::Map)] = {FieldStatus::Waiting, {}};
    if (includeMimicDraft && before.mimic.mapId != snap.mimic.mapId)
        snap.mimic.mapId.reset();
}

std::string Evidence(const Runtime& rt, const Profile& build, bool& failed) {
    const auto& nso = rt.main_nso;
    ModuleView mem(rt);
    // Include the producer of the argument when it is nearby, and the original following loads.
    constexpr unsigned before = 8;
    std::array<uint32_t, before + 4> words{};
    const bool movement = build.probe == Profile::Probe::Movement;
    const char* label = movement ? "movimento" : "HP";
    const uint64_t first = build.codeOffset - before * 4;
    if (!mem.read(first, nso.text.mem_offset, nso.text.size, words)) {
        failed = true;
        return std::string("Referência de código ") + label + ": inválida (falha de leitura de .text)";
    }
    std::ostringstream out;
    out << "Código próximo à referência de " << label << " (ARM64, main+" << std::hex << first << "):";
    for (auto word : words) {
        char hex[12];
        snprintf(hex, sizeof(hex), " %08X", word);
        out << hex;
    }
    if (movement) {
        out << "\nReferência de movimento: main+" << build.codeOffset
            << " (rotina de corrida; evidência estática)";
        return out.str();
    }
    // Check the two original pointer loads inferred from the published replacement stubs.
    // Modified instructions, register arguments from callers and other address forms stay unresolved.
    if (words[before] != 0xf9400008 || words[before+1] != 0xf9403108) {
        out << "\nAssinatura esperada: divergente";
        return out.str();
    }
    auto global = GlobalArgument(build.codeOffset - 8, words[before-2], words[before-1]);
    if (!global) {
        out << "\nOrigem de X0: cadeia ainda não resolvida";
        return out.str();
    }
    uintptr_t candidate = 0;
    if ((*global & 7) || !mem.read(*global, nso.data.mem_offset, nso.image_size() - nso.data.mem_offset, candidate)) {
        failed = true;
        out << "\nReferência candidata: inválida";
        return out.str();
    }
    uintptr_t heap = 0;
    size_t bytes = 0;
    hle::os::GuestHeapRange(&heap, &bytes);
    out << "\nReferência candidata main+" << *global << ": "
        << (!candidate ? "nula" : (!(candidate & 7) && InRange(heap, bytes, candidate, 8))
              ? "no heap guest" : "fora do heap ou desalinhada");
    return out.str();
}
}


// Mirror the two AnimationId queries in the game's debug panel (main+0x298de0).
// References and pool keys can be recycled during a blend. Check their generations.
namespace {
std::mutex locomotionMutex;
uintptr_t locomotionComponent=0;
int32_t locomotionId=-1, requestedId=-1;
std::chrono::steady_clock::time_point locomotionAt{};
}
void PublishLocomotion(uintptr_t component,int32_t id,int32_t requested){
    std::lock_guard lock(locomotionMutex);
    locomotionComponent=component;locomotionId=id;requestedId=requested;locomotionAt=std::chrono::steady_clock::now();
}
static int32_t RecentLocomotion(uint64_t component){
    std::lock_guard lock(locomotionMutex);
    return component&&component==locomotionComponent&&std::chrono::steady_clock::now()-locomotionAt<=std::chrono::milliseconds(500)?locomotionId:-1;
}
static int32_t RecentRequested(uint64_t component){
    std::lock_guard lock(locomotionMutex);
    return component&&component==locomotionComponent&&std::chrono::steady_clock::now()-locomotionAt<=std::chrono::milliseconds(500)?requestedId:-1;
}
static std::array<int32_t, 2> AnimationLayers(uint64_t component, uint64_t heapBase,
                                              uint64_t heapSize, const ReadBytes& read,
                                              std::array<const char*, 2>& stage) {
    std::array<int32_t, 2> ids{-1, -1};
    auto get = [&](uint64_t base, uint64_t offset, auto& value) {
        return base && offset <= UINT64_MAX - base &&
               (base + offset) % alignof(decltype(value)) == 0 &&
               InRange(heapBase, heapSize, base + offset, sizeof(value)) &&
               read(base + offset, &value, sizeof(value));
    };
    uint64_t controller = 0, owner = 0, slots = 0, pool = 0, tracks = 0, entries = 0;
    uint32_t count = 0;
    auto missing = [&](const char* reason) {
        stage.fill(reason);
        return ids;
    };
    if (!get(component, 0x40, controller) || !controller) return missing("controlador");
    if (!get(controller, 8, owner) || !owner || owner!=component) return missing("origem das pistas");
    if (!get(component, 0x18, slots) || !slots) return missing("slots");
    if (!get(slots, 0x1310, tracks) || !tracks) return missing("tabela de pistas");
    // The player caller (main+0x303f5c) uses component+0x10 for the final lookup.
    if (!get(component, 0x10, pool) || !pool) return missing("pool do personagem");
    if (!get(pool, 0, count) || !count || !get(pool, 8, entries) || !entries)
        return missing("entradas do pool");

    for (size_t layer = 0; layer < ids.size(); ++layer) {
        stage[layer] = "referência da camada";
        // +0x70 is UpperBody and +0x78 is LowerBody (0x297e08/0x297e30).
        std::array<uint32_t, 2> handle{};
        if (!get(controller, 0x70 + layer * 8, handle) || handle[1] > 28) continue;
        stage[layer] = "registro do slot";
        std::array<uint32_t, 2> record{};
        if (!get(slots, handle[1] * 0xa8, record) || record[0] != handle[0]) continue;
        uint32_t trackSlot = record[1] & 0xffff;
        uint64_t track = 0;
        uint32_t trackKey = 0, clipKey = 0;
        stage[layer] = "pista ativa";
        if (trackSlot > 5 || !get(tracks, 8 + trackSlot * 8, track) ||
            !get(track, 0, trackKey) || trackKey != record[1] ||
            !get(track, 0x150, clipKey) || clipKey == UINT32_MAX) continue;

        // +0x150 is a key, not the displayed ID. Resolve it as in main+0x8dd38.
        uint32_t index = clipKey & 0xffff;
        uint32_t entryKey = 0;
        uint64_t clip = 0, binding = 0;
        int32_t id = -1;
        stage[layer] = "chave do clipe";
        if (index >= count || !get(entries, index * 0x78, entryKey) || entryKey != clipKey) continue;
        stage[layer] = "descritor do clipe";
        if (!get(entries, index * 0x78 + 0x20, clip) || !get(clip, 8, binding) || !binding ||
            !get(clip, 0, id) || id < 0) continue;
        stage[layer] = "ok";
        ids[layer] = id;
    }
    return ids;
}

std::array<int32_t,2> ReadAnimationIds(uint64_t component,uint64_t heapBase,uint64_t heapSize,const ReadBytes& read) {
    std::array<const char*,2> stages{};
    auto first=AnimationLayers(component,heapBase,heapSize,read,stages);
    auto second=AnimationLayers(component,heapBase,heapSize,read,stages);
    for(size_t i=0;i<first.size();++i) if(first[i]!=second[i]) first[i]=-1;
    return first;
}
struct EffectLabel {
    int first, last;
    Field group;
    const char* name;
};
// DS1R Paramdex rows. Other IDs remain visible, including internal effects.
static constexpr EffectLabel effectLabels[] = {
    {530,530,Field::Buffs,"Corpo oculto"}, {1000,1000,Field::Buffs,"Arma mágica"}, {1010,1010,Field::Buffs,"Grande arma mágica"}, {1020,1020,Field::Buffs,"Arma mágica de cristal"},
    {1040,1040,Field::Buffs,"Escudo mágico"}, {1050,1050,Field::Buffs,"Grande escudo mágico"}, {1060,1060,Field::Buffs,"Arma oculta"},
    {1070,1070,Field::Buffs,"Lâmina solar"}, {1080,1083,Field::Buffs,"Lâmina da Lua Negra"},
    {1090,1090,Field::Buffs,"Poder interior"}, {1120,1120,Field::Buffs,"Suor intenso"},
    {1130,1130,Field::Buffs,"Carne de ferro · defesa"},
    {1140,1140,Field::Debuffs,"Carne de ferro · lentidão"},
    {1160,1160,Field::Buffs,"Barreira mágica"}, {1170,1170,Field::Buffs,"Grande barreira mágica"},
    {2000,2000,Field::Buffs,"Anel de Havel"}, {2010,2010,Field::Buffs,"Lágrima vermelha"},
    {2013,2013,Field::Buffs,"Clorântia"}, {2023,2023,Field::Buffs,"Proteção de aço"},
    {2090,2090,Field::Buffs,"Anel do lobo"}, {2250,2250,Field::Buffs,"Favor e proteção"},
    {2290,2290,Field::Buffs,"Lágrima azul"}, {3040,3040,Field::Buffs,"Flor verde"},
    {3041,3041,Field::Buffs,"Cogumelo de Elizabeth"}, {3160,3160,Field::Buffs,"Resina de carvão"},
    {3170,3170,Field::Buffs,"Resina dourada"}, {3180,3180,Field::Buffs,"Maldição transitória"},
    {3190,3190,Field::Buffs,"Resina podre"}, {5250,5255,Field::Debuffs,"Veneno"},
    {5260,5265,Field::Debuffs,"Toxina"}, {5269,5269,Field::Debuffs,"Toxina"},
    {5270,5275,Field::Debuffs,"Sangramento"}, {5279,5279,Field::Debuffs,"Sangramento"},
    {5280,5284,Field::Debuffs,"Maldição"}, {5290,5294,Field::Debuffs,"Maldição cristalina"},
};

template<class Load>
static void ReadEffects(uint64_t player, const Load& load, Snapshot& snap) {
    auto& buffs = snap.player[size_t(Field::Buffs)];
    auto& debuffs = snap.player[size_t(Field::Debuffs)];
    uint64_t manager = 0, head = 0;
    if (!load(player, 0x248, &manager, 8, 8)) {
        buffs.status = debuffs.status = FieldStatus::Invalid;
        return;
    }
    if (!manager) return;
    buffs.status = debuffs.status = FieldStatus::Invalid;
    if (!load(manager, 8, &head, 8, 8)) return;

    // main+0x33e24c tests active flags. Nodes are 0x48 bytes with
    // prev/next links maintained by main+0x33e2cc.
    std::string positive, negative, other;
    uint64_t previous = 0, node = head;
    for (unsigned visited = 0; node; ++visited) {
        // The guest fields start at +0x10 so the 64-bit links retain natural alignment.
        struct Record {
            uint32_t unused, flags;
            uint8_t data[16];
            int32_t id;
            uint32_t padding;
            uint64_t param, next, prev;
        } entry{};
        static_assert(sizeof(entry) == 0x38 && offsetof(Record, id) == 0x18);
        if (visited >= 512 || !load(node, 0x10, &entry, sizeof(entry), 8) ||
            entry.prev != previous) return;
        if (!(entry.flags & 0x800c0003u)) {
            if (entry.id < 0) return;
            std::string* list = &other;
            const char* name = nullptr;
            for (const auto& label : effectLabels) {
                if (entry.id < label.first || entry.id > label.last) continue;
                list = label.group == Field::Buffs ? &positive : &negative;
                name = label.name;
                break;
            }
            if (!list->empty()) *list += ", ";
            if (name) *list += std::string(name) + " ";
            *list += "#" + std::to_string(entry.id);
        }
        previous = node;
        node = entry.next;
    }
    uint64_t latest = 0;
    if (!load(player, 0x248, &latest, 8, 8) || latest != manager ||
        !load(manager, 8, &latest, 8, 8) || latest != head) return;
    buffs = {FieldStatus::Available, positive.empty() ? "nenhum identificado" : positive};
    debuffs = {FieldStatus::Available, negative.empty() ? "nenhum identificado" : negative};
    if (!other.empty()) debuffs.value += "\nOutros efeitos ativos: " + other;
}

template<class Load>
static std::string DescribePlayerSlots(uint64_t manager, uint64_t localPlayer, const Load& load) {
    // Switch 1.0.0: main+320394 initializes six records, main+322a80 looks up the key.
    auto describe = [&]() -> std::string {
        int32_t count = 0;
        uint64_t records = 0;
        if (!load(manager, 0x30, &count, sizeof(count), 4) || count != 6 ||
            !load(manager, 0x38, &records, sizeof(records), 8) || !records) return {};
        std::array<uint64_t, 6 * 7> words{};
        if (!load(records, 0, words.data(), sizeof(words), 8)) return {};
        std::ostringstream slots;
        for (size_t i = 0; i < 6; ++i) {
            const uint64_t entity = words[i * 7];
            slots << (i ? " | " : "") << i << "=";
            if (!entity) { slots << "livre"; continue; }
            int32_t key = 0;
            if ((entity & 7) || !load(entity, 0x500, &key, sizeof(key), 4)) return {};
            slots << (entity == localPlayer ? "local" : "entidade") << "(" << key << ")";
        }
        return slots.str();
    };
    const auto first = describe();
    if (first.empty() || first != describe()) return "aguardando tabela estável";
    return first;
}

void ReadMappedPlayer(uint64_t managerSlot, uint64_t heapBase, uint64_t heapSize,
                      const ReadBytes& read, Snapshot& snap) {
    // Ghidra evidence for NSO 5A797A3A5DA6C4F3 (full ID in profiles):
    // resolver 0x12381c, HP ratio 0x2de508, spatial getters 0x29dbb4/0x29dbec.
    // These are static hypotheses, never guest function calls or memory writes.
    constexpr Field mapped[] = {Field::Entity, Field::Hp, Field::MaxHp,
                               Field::X, Field::Y, Field::Z, Field::Rotation, Field::Equipment, Field::Animation,
                               Field::Body, Field::Buffs, Field::Debuffs};
    for (auto f : mapped) snap.player[size_t(f)] = {FieldStatus::Waiting, {}};
    snap.error.clear();
    snap.mimic = {};
    uint64_t manager = 0, player = 0, component = 0, transform = 0;
    std::ostringstream trace;
    trace << std::hex << "Slot manager (runtime): 0x" << managerSlot;
    auto finish = [&] { snap.mapping = trace.str(); };
    auto fail = [&](FieldStatus state, const char* message) {
        for (auto f : mapped) snap.player[size_t(f)] = {state, {}};
        snap.mimic = {};
        if (state == FieldStatus::Invalid) snap.error = message;
        trace << "\nCadeia: " << message;
        finish();
    };
    auto inHeap = [&](uint64_t address, size_t size, size_t alignment) {
        return heapBase && !(address % alignment) && InRange(heapBase, heapSize, address, size);
    };
    auto load = [&](uint64_t base, uint64_t offset, void* dst, size_t size, size_t alignment) {
        return offset <= UINT64_MAX - base &&
               inHeap(base + offset, size, alignment) && read(base + offset, dst, size);
    };
    if (!heapBase || !heapSize) { fail(FieldStatus::Waiting, "heap ainda não disponível"); return; }
    if (!managerSlot || (managerSlot & 7) || !read(managerSlot, &manager, sizeof(manager))) {
        fail(FieldStatus::Invalid, "falha na leitura do slot do gerenciador"); return;
    }
    trace << "\nManager: 0x" << manager;
    if (!manager) { fail(FieldStatus::Waiting, "gerenciador nulo"); return; }
    if (!inHeap(manager, 8, 8) || !load(manager, 0x60, &player, 8, 8)) {
        fail(FieldStatus::Invalid, "manager fora do heap ou ilegível"); return;
    }
    trace << "\nPlayer: 0x" << player;
    if (!player) { fail(FieldStatus::Waiting, "jogador nulo"); return; }
    if (!inHeap(player, 8, 8)) { fail(FieldStatus::Invalid, "player fora do heap"); return; }
    snap.player[size_t(Field::Entity)] = {FieldStatus::Available, "candidata experimental"};

    ReadEffects(player, load, snap);
    int32_t bodyType = -1;
    auto& body = snap.player[size_t(Field::Body)];
    if (load(player, 0xac, &bodyType, 4, 4) && bodyType >= 0) {
        const char* name = bodyType == 0 ? "Humano" : bodyType == 8 ? "Hollow" :
                           bodyType == 1 ? "Fantasma branco" : bodyType == 2 ? "Fantasma negro" : "Tipo";
        snap.mimic.bodyType = bodyType;
        body = {FieldStatus::Available, std::string(name) + " #" + std::to_string(bodyType)};
    } else body.status = FieldStatus::Invalid;
    std::string appearance;

    std::array<int32_t, 2> hp{};
    auto& current = snap.player[size_t(Field::Hp)];
    auto& maximum = snap.player[size_t(Field::MaxHp)];
    current.status = maximum.status = FieldStatus::Invalid;
    if (load(player, 0x388, hp.data(), sizeof(hp), 4) &&
        hp[0] >= 0 && hp[1] > 0 && hp[0] <= hp[1]) {
        snap.mimic.hp = hp;
        current = {FieldStatus::Available, std::to_string(hp[0])};
        maximum = {FieldStatus::Available, std::to_string(hp[1])};
    } else snap.error = "HP ilegível ou inconsistente";

    // Both player vtables in this build resolve slot +0x320 to main+0x310210:
    // ldr x0, [x0, #0x7d8]; ret. Mirror the load without calling guest code.
    auto& equipment = snap.player[size_t(Field::Equipment)];
    uint64_t vtable = 0, equip = 0;
    const bool knownTable = managerSlot >= 0x22cf620 && load(player, 0, &vtable, 8, 8) &&
        vtable >= managerSlot - 0x22cf620 &&
        (vtable - (managerSlot - 0x22cf620) == 0x1b02b20 ||
         vtable - (managerSlot - 0x22cf620) == 0x1b033a8);
    if (!knownTable) equipment.status = FieldStatus::Unavailable;
    else if (!load(player, 0x7d8, &equip, 8, 8)) equipment.status = FieldStatus::Invalid;
    else if (equip) {
        // Read selectors and slots together. Word zero below is equip+0x08.
        std::array<int32_t, 19> words{};
        equipment.status = FieldStatus::Invalid;
        if (inHeap(equip, 8, 8) && load(equip, 8, words.data(), sizeof(words), 4)) {
            std::ostringstream ids;
            auto hand = [&](const char* name, int first, int selector) {
                ids << "\n" << name << " · ID 1: " << words[first]
                    << " · ID 2: " << words[first + 2] << " · ativo: ";
                if (selector == 0 || selector == 1) ids << words[first + 2 * selector];
                else ids << "indisponível";
            };
            constexpr const char* styles[] = {"mãos vazias", "uma mão", "duas mãos (esquerda)", "duas mãos (direita)"};
            ids << "Empunhadura: " << (words[0] >= 0 && words[0] < 4 ? styles[words[0]] : "indisponível");
            if (words[16] == 1001000) appearance = "corpo de dragão";
            else if (words[15] == 1000000) appearance = "cabeça de dragão";
            else if (words[15] == 1010000) appearance = "cabeça com ovo";
            else if (words[15] == 1020000) appearance = "cabeça com ovo (estágio final)";
            hand("Esquerda", 7, words[1]);
            hand("Direita", 8, words[2]);
            ids << "\nIDs armadura · Cabeça: " << words[15] << " · Tronco: " << words[16]
                << "\nBraços: " << words[17] << " · Pernas: " << words[18];
            snap.mimic.equipment = MimicSource::Equipment{
                words[0], words[1], words[2], {words[7], words[9]}, {words[8], words[10]},
                {words[15], words[16], words[17], words[18]}};
            equipment = {FieldStatus::Available, ids.str()};
        }
    }

    auto spatialStatus = [&](FieldStatus state) {
        for (auto f : {Field::X, Field::Y, Field::Z, Field::Rotation})
            snap.player[size_t(f)] = {state, {}};
    };
    bool componentRead = load(player, 0x48, &component, 8, 8);
    if (componentRead && component) {
        std::array<const char*, 2> stage{};
        auto ids = AnimationLayers(component, heapBase, heapSize, read, stage);
        if (ids[0] >= 0 || ids[1] >= 0) {
            std::array<const char*, 2> nextStage{};
            auto next = AnimationLayers(component, heapBase, heapSize, read, nextStage);
            for (size_t i = 0; i < ids.size(); ++i) {
                if (ids[i] != next[i]) {
                    ids[i] = -1;
                    stage[i] = "transição";
                }
            }
        }
        auto label = [](int32_t id) {
            return id >= 0 ? std::to_string(id) : std::string("indisponível");
        };
        const bool fallback=ids[1]<0;
        if(fallback){
            const auto id=RecentLocomotion(component);
            if(id>=0){ids[1]=id;stage[1]="locomoção nativa";}
        }
        if (ids[0] >= 0 || ids[1] >= 0)
            snap.player[size_t(Field::Animation)] = {FieldStatus::Available,
                "Tronco: " + label(ids[0]) + " · Pernas: " + label(ids[1]) +
                (fallback&&ids[1]>=0?" (locomoção)":"")};
        else if(component) snap.player[size_t(Field::Animation)]={FieldStatus::Unavailable,"nenhum clipe resolvido nesta amostra"};
        if(const auto req=RecentRequested(component);req>=0){
            auto& field=snap.player[size_t(Field::Animation)];
            field.value+=" · solicitação slot 0: "+std::to_string(req);
        }
        trace << "\nLeitura de animação · tronco: " << stage[0] << " · pernas: " << stage[1];
    }
    bool transformRead = false;
    trace << "\nComponent: 0x" << component;
    if (!componentRead || (component && !inHeap(component, 8, 8))) {
        spatialStatus(FieldStatus::Invalid);
        snap.error = "componente espacial inválido";
    } else if (component) {
        transformRead = load(component, 0x20, &transform, 8, 8);
        trace << "\nTransform: 0x" << transform;
        if (!transformRead || (transform && !inHeap(transform, 8, 8))) {
            spatialStatus(FieldStatus::Invalid);
            snap.error = "transform inválido";
        } else if (transform) {
            std::array<float, 8> raw{};
            spatialStatus(FieldStatus::Invalid);
            if (load(transform, 0, raw.data(), sizeof(raw), 4)) {
                if (std::isfinite(raw[4]) && std::isfinite(raw[5]) && std::isfinite(raw[6])) {
                    snap.mimic.position = std::array<float, 3>{raw[4], raw[5], raw[6]};
                    snap.player[size_t(Field::X)] = {FieldStatus::Available, std::to_string(raw[4])};
                    snap.player[size_t(Field::Y)] = {FieldStatus::Available, std::to_string(raw[5])};
                    snap.player[size_t(Field::Z)] = {FieldStatus::Available, std::to_string(raw[6])};
                } else snap.error = "posição não finita";
                if (std::isfinite(raw[0]) && std::isfinite(raw[1]) &&
                    std::isfinite(raw[2]) && std::isfinite(raw[3])) {
                    std::ostringstream value;
                    value << std::fixed << std::setprecision(5) << '[' << raw[0] << ", "
                          << raw[1] << ", " << raw[2] << ", " << raw[3] << ']';
                    snap.player[size_t(Field::Rotation)] = {FieldStatus::Available, value.str()};
                } else snap.error = "orientação bruta não finita";
            } else snap.error = "transform ilegível";
        }
    }
    // Detect common lifetime/area transitions without claiming a coherent game-frame lock.
    uint64_t m2 = 0, p2 = 0, c2 = 0, t2 = 0;
    const auto slots = DescribePlayerSlots(manager, player, load);
    if (!read(managerSlot, &m2, 8) || m2 != manager ||
        !load(manager, 0x60, &p2, 8, 8) || p2 != player ||
        (componentRead && (!load(player, 0x48, &c2, 8, 8) || c2 != component)) ||
        (transformRead && (!load(component, 0x20, &t2, 8, 8) || t2 != transform))) {
        fail(FieldStatus::Waiting, "cadeia mudou durante a amostra");
        snap.error = "cadeia mudou durante a amostra";
        return;
    }
    if (equipment.status == FieldStatus::Available) {
        uint64_t latestTable = 0, latestEquip = 0;
        if (!load(player, 0, &latestTable, 8, 8) || latestTable != vtable ||
            !load(player, 0x7d8, &latestEquip, 8, 8) || latestEquip != equip) {
            equipment = {FieldStatus::Waiting, {}};
            snap.mimic.equipment.reset();
        } else if (!appearance.empty() && body.status == FieldStatus::Available)
            body.value += " · " + appearance;
    }
    trace << "\nVagas de jogador (3B): " << slots;
    trace << "\nCadeia: experimental; orientação sem formato confirmado";
    finish();
}

std::optional<uint64_t> GlobalArgument(uint64_t pc, uint32_t adrp, uint32_t ldr) {
    unsigned reg = adrp & 31;
    if (reg == 31 || (adrp & 0x9f000000) != 0x90000000 ||
        (ldr & 0xffc003ff) != (0xf9400000u | (reg << 5))) return {};
    int64_t pages = ((adrp >> 29) & 3) | (((adrp >> 5) & 0x7ffff) << 2);
    if (pages & 0x100000) pages -= 0x200000;
    int64_t delta = pages * 4096 + ((ldr >> 10) & 0xfff) * 8;
    pc &= ~uint64_t(4095);
    if ((delta < 0 && pc < uint64_t(-delta)) || (delta >= 0 && pc > UINT64_MAX - uint64_t(delta))) return {};
    return pc + delta;
}

std::optional<uint32_t> ReadMimicMap(const Runtime& runtime, uintptr_t heapBase, size_t heapSize) {
    ModuleView memory(runtime);
    Snapshot snapshot;
    ReadCurrentMap(runtime, heapBase, heapSize, memory, snapshot, false);
    return snapshot.mimic.mapId;
}

void Attach(const Runtime& rt, const char* version) {
    std::lock_guard lock(sessionMutex);
    session = &rt;
    profile = nullptr;
    symbolEvidence.reset();
    versionName = version ? version : "desconhecida";
    auto id = rt.main_nso.build_id_hex;
    for (char& c : id) if (c >= 'A' && c <= 'F') c += 'a' - 'A';
    for (const auto& p : profiles) {
        // Only the exact full researched NSO ID enables data acquisition.
        if (p.rootSlot ? id == p.build : id.rfind(p.build, 0) == 0) profile = &p;
    }
}
void Detach() {
    std::lock_guard lock(sessionMutex);
    session = nullptr;
    profile = nullptr;
    PublishLocomotion(0,-1);
}

static void AppendMimicDraft(std::ostream& out, const MimicSource& source, bool compatible) {
    out << "\nPlayerMimic · diagnóstico local";
    if (!compatible || !source.mapId || !source.position || !source.bodyType) {
        out << "\nAguardando";
        if (!compatible) {
            out << " o jogo Switch 1.0.0 com o perfil da Phase 3.";
            return;
        }
        out << " dados:";
        if (!source.mapId) out << " mapa estável";
        if (!source.position) out << " XYZ";
        if (!source.bodyType) out << " tipo corporal";
        return;
    }

    // The diagnostic uses ID 1 in its own scope. Guest handles belong to the future bridge.
    std::ostringstream json;
    json.imbue(std::locale::classic());
    json << std::setprecision(std::numeric_limits<float>::max_digits10);
    json << R"({"version":1,"operation":"spawn","source":"local_debug","mimicId":1,"mapId":)"
         << *source.mapId << R"(,"position":[)" << (*source.position)[0] << ',' << (*source.position)[1]
         << ',' << (*source.position)[2] << R"(],"bodyType":)" << *source.bodyType;
    if (source.hp)
        json << R"(,"hp":{"current":)" << (*source.hp)[0] << R"(,"maximum":)" << (*source.hp)[1] << '}';
    if (source.equipment) {
        const auto& e = *source.equipment;
        json << R"(,"equipment":{"leftWeapons":[)" << e.leftWeapons[0] << ',' << e.leftWeapons[1]
             << R"(],"rightWeapons":[)" << e.rightWeapons[0] << ',' << e.rightWeapons[1]
             << R"(],"armor":{"head":)" << e.armor[0] << R"(,"chest":)" << e.armor[1]
             << R"(,"hands":)" << e.armor[2] << R"(,"legs":)" << e.armor[3] << '}';
        if (e.grip >= 0 && e.grip <= 3) json << R"(,"grip":)" << e.grip;
        if (e.leftActive == 0 || e.leftActive == 1) json << R"(,"leftActive":)" << e.leftActive;
        if (e.rightActive == 0 || e.rightActive == 1) json << R"(,"rightActive":)" << e.rightActive;
        json << '}';
    }
    out << "\nPedido de spawn preparado\n" << json.str() << '}';
}

Snapshot Sample(bool includeMimicDraft) {
    std::lock_guard lock(sessionMutex);
    std::ostringstream out;
    Snapshot snapshot;
    snapshot.running = session != nullptr;
    bool failed = false;
    if (session) {
        auto id = session->main_nso.build_id_hex;
        for (char& c : id) if (c >= 'a' && c <= 'f') c -= 'a' - 'A';
        out << "Versão: " << versionName << "  ·  ARM64\nBuild ID: " << id
            << "\nPerfil: " << (profile ? "compatível (experimental)" : "build sem perfil");
    } else out << "Versão / Build ID / perfil: aguardando o jogo";
    if (session)
        for (auto& field : snapshot.player) field.status = FieldStatus::Unavailable;
    uintptr_t base = 0;
    size_t bytes = 0;
    if (profile) {
        hle::os::GuestHeapRange(&base, &bytes);
        ReadPlayer(*session, *profile, base, bytes, snapshot, includeMimicDraft);
    }
    static_assert(std::size(fields) == size_t(Field::Count));
    for (size_t i = 0; i < snapshot.player.size(); ++i) {
        if (i == size_t(Field::AnimationState) || i == size_t(Field::Progress) || i == size_t(Field::Speed))
            continue;
        const auto& f = snapshot.player[i];
        out << '\n' << fields[i] << ": " << Label(f.status);
        if (!f.value.empty()) out << " · " << f.value;
    }
    // Developer-only diagnostic report; no effect on multiplayer or guest state.
    if (profile && profile->rootSlot && snapshot.mimic.mapId && session) {
        out << "\nGround Items · experimental · somente leitura";
        const auto& rt=*session;
        const auto& nso=rt.main_nso;
        const auto slot=ground_items::kManagerSlot;
        ModuleView memory(rt);
        std::optional<ground_items::Capture> items;
        if(nso.image_size()>=nso.data.mem_offset &&
            InRange(nso.data.mem_offset,nso.image_size()-nso.data.mem_offset,slot,8) &&
            InRange(0,rt.main.size(),slot,8)) {
            items=ground_items::ReadDrops(rt.main.Addr(slot),base,bytes,
                [&](uint64_t a,void* dst,size_t n){return memory.copyBytes(a,dst,n);});
        }
        if (!items) out << "\nMapItemMan: aguardando lista estável";
        else {
            out << "\nMapItemMan: candidato · drops " << items->drops.size();
            for(const auto& d:items->drops) {
                out << "\n  Drop " << std::hex << d.handle << std::dec
                    << " · XYZ " << d.position[0] << "/" << d.position[1] << "/" << d.position[2]
                    << " · flags " << std::hex << d.flags << std::dec << " · piso bruto " << d.floor;
                for(uint32_t i=0;i<d.count;++i) {
                    const auto& item=d.items[i];
                    out << "\n    ID " << std::hex << item.id << std::dec << " x" << item.quantity
                        << " · aux " << item.auxiliary << " · propriedade bruta " << item.property;
                }
            }
        }
    }
    if (profile) {
        if (!symbolEvidence) symbolEvidence = FindResearchSymbols(session->main_nso);
        out << "\nHeap guest comprometido: " << bytes / (1024 * 1024) << " MiB\n" << Evidence(*session, *profile, failed)
            << "\n" << *symbolEvidence;
        if (!snapshot.mapping.empty()) out << "\n" << snapshot.mapping;
    }
    out << "\nCompatibilidade: multiplayer e diagnóstico runtime validados apenas na versão Switch 1.0.0. Outras versões podem falhar.";
    out << "\nDiagnóstico: " << (!session ? "nnMain inativo" : !profile ? "build sem mapeamento" :
           profile->rootSlot ? "mapeamento estático experimental; validar em gameplay" :
           "raiz da entidade local ainda sem validação");
    if (failed && snapshot.error.empty()) snapshot.error = "intervalo inválido ou inacessível";
    if (includeMimicDraft) AppendMimicDraft(out, snapshot.mimic, profile && profile->rootSlot.has_value());
    snapshot.report = out.str();
    return snapshot;
}
}


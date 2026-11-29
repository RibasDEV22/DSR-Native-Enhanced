#include "runtime/player_reader.h"
#include "runtime/runtime.h"
#include "hle/os/heap.h"

#include <array>
#include <cstdio>
#include <cmath>
#include <limits>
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
    // Only fill these after a Switch validation. Separate pointer slots and scalar offsets
    // keep a real zero offset distinct from an unknown mapping.
    std::optional<uint64_t> rootSlot;
    struct Scalar {
        Field field;
        uint32_t offset;
        enum Type { Float, NonnegativeInt } type;
    };
    const Scalar* scalars = nullptr;
    size_t count = 0;
};
constexpr Profile profiles[] = {
    {"df3766a2bb651a3e822828abf10b6f7b", Profile::Probe::Hp, 0x3be784, std::nullopt},
    // kGrazeFixes in hooks.cpp documents this instruction sequence for the base game.
    {"5a797a3a5da6c4f3468cb7c84e4dde63", Profile::Probe::Movement, 0x2a3be8, std::nullopt},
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
constexpr const char* fields[] = {"Entidade local", "Posição X", "Posição Y", "Posição Z", "Rotação",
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
    template<class T> bool heap(uintptr_t address, uintptr_t base, size_t bytes, T& dst) {
        return base && !(address % alignof(T)) && InRange(base, bytes, address, sizeof(T)) && copy(address, dst);
    }
    ~ModuleView() { if (file_) fclose(file_); }
private:
    template<class T> bool copy(uintptr_t address, T& dst) {
        if (!file_) file_ = fopen("/proc/self/mem", "rb");
        if (!file_) return false;
        return address && address <= INT64_MAX &&
               pread(fileno(file_), &dst, sizeof(T), static_cast<off_t>(address)) == sizeof(T);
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

void ReadPlayer(const Runtime& rt, const Profile& build, uintptr_t heap, size_t bytes, Snapshot& snap) {
    if (!build.rootSlot) return;
    ModuleView mem(rt);
    const auto& nso = rt.main_nso;
    auto root = [&] (uintptr_t& value) {
        return !(*build.rootSlot % alignof(uintptr_t)) && mem.read(*build.rootSlot, nso.data.mem_offset,
            nso.image_size() - nso.data.mem_offset, value);
    };
    uintptr_t player = 0;
    FieldStatus state = FieldStatus::Invalid;
    if (root(player)) {
        if (!player) state = FieldStatus::Waiting;
        else if (heap && !(player % alignof(uintptr_t)) && InRange(heap, bytes, player, sizeof(uintptr_t)))
            state = FieldStatus::Available;
    }
    snap.player[size_t(Field::Entity)] = {state, state == FieldStatus::Available ? "localizada" : ""};
    if (state == FieldStatus::Invalid) snap.error = "ponteiro da entidade inválido";
    for (size_t i = 0; i < build.count; ++i) {
        const auto& spec = build.scalars[i];
        auto& field = snap.player[size_t(spec.field)];
        field.status = state;
        if (state != FieldStatus::Available) continue;
        field.status = FieldStatus::Invalid;
        uintptr_t address = player + spec.offset;
        if (address >= player) {
            if (spec.type == Profile::Scalar::Float) {
                float v;
                if (mem.heap(address, heap, bytes, v) && std::isfinite(v))
                    field = {FieldStatus::Available, std::to_string(v)};
            } else {
                int32_t v;
                if (mem.heap(address, heap, bytes, v) && v >= 0)
                    field = {FieldStatus::Available, std::to_string(v)};
            }
        }
        if (field.status == FieldStatus::Invalid) snap.error = std::string("campo inválido: ") + fields[size_t(spec.field)];
    }
    uintptr_t after;
    if (state == FieldStatus::Available && (!root(after) || after != player)) {
        for (auto& field : snap.player) field = {};
        snap.error = "entidade mudou durante a amostra";
    }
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
            << " (rotina de corrida; entidade ainda sem validação)";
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

void Attach(const Runtime& rt, const char* version) {
    std::lock_guard lock(sessionMutex);
    session = &rt;
    profile = nullptr;
    symbolEvidence.reset();
    versionName = version ? version : "desconhecida";
    for (const auto& p : profiles)
        if (rt.main_nso.build_id_hex.rfind(p.build, 0) == 0) profile = &p;
}
void Detach() {
    std::lock_guard lock(sessionMutex);
    session = nullptr;
    profile = nullptr;
}

Snapshot Sample() {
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
        ReadPlayer(*session, *profile, base, bytes, snapshot);
    }
    static_assert(std::size(fields) == size_t(Field::Count));
    for (size_t i = 0; i < snapshot.player.size(); ++i) {
        const auto& f = snapshot.player[i];
        out << '\n' << fields[i] << ": " << Label(f.status);
        if (!f.value.empty()) out << " · " << f.value;
    }
    if (profile) {
        if (!symbolEvidence) symbolEvidence = FindResearchSymbols(session->main_nso);
        out << "\nHeap guest comprometido: " << bytes / (1024 * 1024) << " MiB\n" << Evidence(*session, *profile, failed)
            << "\n" << *symbolEvidence;
    }
    out << "\nDiagnóstico: " << (!session ? "nnMain inativo" : !profile ? "build sem mapeamento" :
           "raiz da entidade local ainda sem validação");
    if (failed) snapshot.error = "intervalo inválido ou inacessível";
    snapshot.report = out.str();
    return snapshot;
}
}

#include "loader/module.h"

#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <unordered_map>

#include "arch/arch.h"
#include "common/log.h"
#include "loader/dynamic_thunks.h"
#include "loader/thunks.h"

namespace dsr::loader {

namespace {
constexpr const char* kTag = "loader";
constexpr uint8_t STB_WEAK = 2;

size_t AlignUp(size_t v, size_t a) { return (v + a - 1) & ~(a - 1); }
}  // namespace

size_t HostPageSize() {
    long p = sysconf(_SC_PAGESIZE);
    return p > 0 ? size_t(p) : 4096;
}

Module::~Module() {
    if (base_) munmap(reinterpret_cast<void*>(base_), size_ + 3 * host_page_);
    if (thunk_block_) munmap(thunk_block_, thunk_block_size_);
    for (void* p : dummy_data_) free(p);
}

uintptr_t Module::Export(const std::string& name) const {
    uint64_t v = nso_->FindExport(name);
    return v ? base_ + v : 0;
}

bool Module::HookFunction(uint64_t off, void* host_fn, std::string* err) {
    if (off % 4 || off + 16 > nso_->text.size) {
        *err = "hook offset outside .text";
        return false;
    }
    void* thunk = MakeDynamicThunk(host_fn, 0);
    // ldr x16, #8 ; br x16 ; .quad thunk   (x16/x17 are free at a function entry)
    uint8_t patch[16];
    const uint32_t ldr = 0x58000050, br = 0xD61F0200;
    const uint64_t target = reinterpret_cast<uint64_t>(thunk);
    memcpy(patch, &ldr, 4);
    memcpy(patch + 4, &br, 4);
    memcpy(patch + 8, &target, 8);
    uintptr_t addr = base_ + off;
    uintptr_t page_lo = addr & ~(host_page_ - 1);
    uintptr_t page_hi = (addr + sizeof(patch) + host_page_ - 1) & ~(host_page_ - 1);
    if (mprotect(reinterpret_cast<void*>(page_lo), page_hi - page_lo, PROT_READ | PROT_WRITE) != 0) {
        *err = "mprotect(RW) for hook failed";
        return false;
    }
    memcpy(reinterpret_cast<void*>(addr), patch, sizeof(patch));
    if (mprotect(reinterpret_cast<void*>(page_lo), page_hi - page_lo, PROT_READ | PROT_EXEC) != 0) {
        *err = "mprotect(RX) after hook failed";
        return false;
    }
    arch::FlushICache(reinterpret_cast<void*>(addr), sizeof(patch));
    patched_.push_back({off, off + sizeof(patch)});
    return true;
}

bool Module::HookCall(uint64_t off, uint32_t expected, const void* host_fn, std::string* err) {
    if (!base_ || !host_fn || (expected >> 26) != 0x25 ||
        off % 4 || off > nso_->text.size || nso_->text.size-off < 4 || Patched(off, 4)) {
        *err = "invalid call-site hook";
        return false;
    }
    uint32_t current=0;
    memcpy(&current,reinterpret_cast<const void*>(base_+off),4);
    if(current!=expected){*err="call-site instruction mismatch";return false;}
    constexpr size_t stride=16;
    size_t veneer=0;
    for(const auto& entry:call_veneers_) if(entry.first==host_fn){veneer=entry.second;break;}
    if(!veneer){
        if(call_veneers_.size()>=host_page_/stride){*err="call-site veneer page full";return false;}
        veneer=size_+host_page_+call_veneers_.size()*stride;
        const int64_t delta=static_cast<int64_t>(veneer)-static_cast<int64_t>(off);
        if(delta<-(1<<27)||delta>=(1<<27)){*err="call-site veneer outside BL range";return false;}
        auto* page=reinterpret_cast<void*>(base_+size_+host_page_);
        auto* code=reinterpret_cast<void*>(base_+veneer);
        const auto target=reinterpret_cast<uintptr_t>(MakeDynamicThunk(host_fn,0));
        if(!target){*err="call-site thunk allocation failed";return false;}
        if(mprotect(page,host_page_,PROT_READ|PROT_WRITE)!=0){*err="mprotect(RW) for call-site veneer failed";return false;}
        const uint32_t instructions[]={0x58000050,0xd61f0200};
        memcpy(code,instructions,sizeof(instructions));
        memcpy(static_cast<uint8_t*>(code)+sizeof(instructions),&target,sizeof(target));
        arch::FlushICache(code,stride);
        if(mprotect(page,host_page_,PROT_READ|PROT_EXEC)!=0){*err="mprotect(RX) for call-site veneer failed";return false;}
        call_veneers_.push_back({host_fn,veneer});
    }
    const int64_t delta=static_cast<int64_t>(veneer)-static_cast<int64_t>(off);
    if(delta<-(1<<27)||delta>=(1<<27)){*err="call-site veneer outside BL range";return false;}
    return PatchInstruction(off,expected,0x94000000u|(static_cast<uint32_t>(delta/4)&0x03ffffffu),err);
}

bool Module::ConditionalInstruction(uint64_t off, uint32_t expected, uint32_t replacement,
                                    uint32_t scratch_offset, uint32_t* branch, std::string* err,
                                    uint32_t observe_offset) {
    constexpr size_t stride = 256;
    const bool observe = observe_offset != UINT32_MAX;
    const uint32_t rt = expected & 31u;
    const uint32_t rn = (expected >> 5) & 31u;
    if (!base_ || !branch || off % 4 || off + 4 > nso_->text.size ||
        Patched(off, 4) || scratch_offset > 4092 || scratch_offset % 4 ||
        (observe && (observe_offset > 4092 || observe_offset % 4 || observe_offset == scratch_offset ||
            (expected & 0xffc00000u) != 0x39400000u || rt == 16 || rt == 31 || rn == 16 || rn == 31)) ||
        conditional_veneer_count_ >= host_page_ / stride) {
        *err = "invalid conditional instruction";
        return false;
    }
    const uint64_t veneer = size_ + 2 * host_page_ + conditional_veneer_count_ * stride;
    auto encode_branch = [](int64_t delta, uint32_t* out) {
        if (delta % 4 || delta < -(1ll << 27) || delta >= (1ll << 27)) return false;
        *out = 0x14000000u | (uint32_t(delta / 4) & 0x03ffffffu);
        return true;
    };
    uint32_t enter, back;
    if (!encode_branch(int64_t(veneer) - int64_t(off), &enter) ||
        !encode_branch(int64_t(off + 4) - int64_t(veneer + (observe ? 52 : 36)), &back)) {
        *err = "conditional veneer outside branch range";
        return false;
    }
    auto* page = reinterpret_cast<void*>(base_ + size_ + 2 * host_page_);
    auto* code = reinterpret_cast<void*>(base_ + veneer);
    // x16 saved; read a 32-bit acquire flag. No NZCV changes, no host call.
    // CBZ -> original; otherwise use replacement. Both paths restore x16 and resume at off+4.
    uint32_t ins[14] = {0xf81f0ff0u, EncodeAdrp(veneer + 4, 16, ScratchPage()),
        0x91000210u | (scratch_offset << 10), 0x88dffe10u, 0x34000070u,
        replacement, 0x14000002u, expected, 0xf84107f0u, back};
    const size_t ins_size = (observe ? 14u : 10u) * sizeof(uint32_t);
    if (observe) {
        // Original LDRB executes once; +1 reserves zero for not observed. STLR publishes
        // the raw state independently of the bypass. ADD/SUB (without S) preserve NZCV.
        const uint32_t observed[] = {0xf81f0ff0u, expected,
            0x11000400u | (rt << 5) | rt, EncodeAdrp(veneer + 12, 16, ScratchPage()),
            0x91000210u | (observe_offset << 10), 0x889ffe00u | rt,
            0x51000400u | (rt << 5) | rt, EncodeAdrp(veneer + 28, 16, ScratchPage()),
            0x91000210u | (scratch_offset << 10), 0x88dffe10u, 0x34000050u,
            replacement, 0xf84107f0u, back};
        memcpy(ins, observed, sizeof(observed));
    }
    if (mprotect(page, host_page_, PROT_READ | PROT_WRITE) != 0) {
        *err = "conditional veneer RW failed";
        return false;
    }
    memcpy(code, ins, ins_size);
    arch::FlushICache(code, ins_size);
    if (mprotect(page, host_page_, PROT_READ | PROT_EXEC) != 0) {
        *err = "conditional veneer RX failed";
        return false;
    }
    if (!PatchInstruction(off, expected, enter, err)) return false;
    ++conditional_veneer_count_;
    *branch = enter;
    return true;
}

bool Module::ObserveCall(uint64_t start,uint64_t end,uint64_t target,uint32_t scratch,
                         const std::vector<std::pair<uint32_t,uint32_t>>& fields,std::string* err) {
    constexpr size_t stride=256;
    if (!base_ || start>=end || end>nso_->text.size || target>=nso_->text.size ||
        ((start|end|target|scratch)&3u) || fields.empty() || fields.size()>16 ||
        scratch>4096-4*(fields.size()+1) || conditional_veneer_count_>=host_page_/stride) {
        *err="invalid parameter observation"; return false;
    }
    uint64_t off=0; uint32_t expected=0; unsigned matches=0;
    for(uint64_t p=start;p<end;p+=4) {
        const uint32_t i=*reinterpret_cast<const uint32_t*>(base_+p);
        if((i&0xfc000000u)!=0x94000000u) continue;
        int64_t delta=int64_t(i&0x03ffffffu)*4;
        if(delta&(1ll<<27)) delta-=1ll<<28;
        if(int64_t(p)+delta==int64_t(target)){off=p;expected=i;++matches;}
    }
    if(matches!=1 || Patched(off,4)){*err="native parameter call not unique";return false;}
    for(auto [r,o]:fields)
        if(r>63 || r==16 || r==17 || r==31 || o%4 || o>16380 || (r>=32 && o)){
            *err="invalid observation field";return false;
        }
    const uint64_t veneer=size_+2*host_page_+conditional_veneer_count_*stride;
    auto branch=[](int64_t d,uint32_t opcode,uint32_t& out){
        if(d%4 || d<-(1ll<<27) || d>=(1ll<<27))return false;
        out=opcode|(uint32_t(d/4)&0x03ffffffu);return true;
    };
    uint32_t enter=0,tail=0;
    if(!branch(int64_t(veneer)-int64_t(off),0x94000000u,enter)){*err="observe BL range";return false;}
    // Single graphics-update producer per site. Preserve IP registers, NZCV,
    // SIMD registers and the original BL's LR. No host call.
    std::vector<uint32_t> ins{0xa9bf47f0u,EncodeAdrp(veneer+4,16,ScratchPage()),
        0x91000210u|(scratch<<10),0x88dffe11u,0x11000631u,0x889ffe11u,0xd5033bbfu};
    for(size_t j=0;j<fields.size();++j){
        auto [r,o]=fields[j];
        ins.push_back(r>=32 ? 0x1e260011u|((r-32)<<5) : 0xb9400011u|((o/4)<<10)|(r<<5));
        ins.push_back(0xb9000211u|(uint32_t(j+1)<<10));
    }
    ins.insert(ins.end(),{0xd5033bbfu,0xb9400211u,0x11000631u,0x889ffe11u,0xa8c147f0u});
    if(!branch(int64_t(target)-int64_t(veneer+ins.size()*4),0x14000000u,tail)){
        *err="observe tail range";return false;
    }
    ins.push_back(tail);
    auto* page=reinterpret_cast<void*>(base_+size_+2*host_page_);
    auto* code=reinterpret_cast<void*>(base_+veneer);
    if(mprotect(page,host_page_,PROT_READ|PROT_WRITE)!=0){*err="observe RW";return false;}
    memcpy(code,ins.data(),ins.size()*4);arch::FlushICache(code,ins.size()*4);
    if(mprotect(page,host_page_,PROT_READ|PROT_EXEC)!=0){*err="observe RX";return false;}
    if(!PatchInstruction(off,expected,enter,err))return false;
    ++conditional_veneer_count_;return true;
}

uint32_t Module::EncodeAdrp(uint64_t pc_offset, int rd, uintptr_t target) const {
    const int64_t pages = int64_t(target >> 12) - int64_t((base_ + pc_offset) >> 12);
    const uint32_t imm = uint32_t(pages) & 0x1FFFFF;
    return 0x90000000u | ((imm & 3u) << 29) | ((imm >> 2) << 5) | uint32_t(rd);
}

bool Module::PatchInstruction(uint64_t off, uint32_t expected, uint32_t replacement, std::string* err) {
    if (off % 4 || off + 4 > nso_->text.size) {
        *err = "patch offset outside .text";
        return false;
    }
    const uintptr_t addr = base_ + off;
    uint32_t current;
    memcpy(&current, reinterpret_cast<const void*>(addr), 4);
    if (current != expected) {
        char buf[96];
        snprintf(buf, sizeof(buf), "instruction is %08x, expected %08x", current, expected);
        *err = buf;
        return false;
    }
    const uintptr_t page_lo = addr & ~(host_page_ - 1);
    if (mprotect(reinterpret_cast<void*>(page_lo), host_page_, PROT_READ | PROT_WRITE) != 0) {
        *err = "mprotect(RW) for patch failed";
        return false;
    }
    memcpy(reinterpret_cast<void*>(addr), &replacement, 4);
    if (mprotect(reinterpret_cast<void*>(page_lo), host_page_, PROT_READ | PROT_EXEC) != 0) {
        *err = "mprotect(RX) after patch failed";
        return false;
    }
    arch::FlushICache(reinterpret_cast<void*>(addr), 4);
    patched_.push_back({off, off + 4});
    return true;
}

bool Module::Patched(uint64_t off, size_t size) const {
    for (const auto& [b, e] : patched_)
        if (off < e && off + size > b) return true;
    return false;
}

bool Module::WriteReadOnly(uint64_t off, const void* data, size_t size) {
    const uint64_t ro_end = nso_->data.mem_offset;  // .text and .rodata come before .data
    if (size == 0 || off >= ro_end || size > ro_end - off) return false;
    const uintptr_t addr = base_ + off;
    const uintptr_t page_lo = addr & ~(host_page_ - 1);
    const uintptr_t page_hi = (addr + size + host_page_ - 1) & ~(host_page_ - 1);
    // Other threads may be running code on these pages: they stay executable throughout.
    if (mprotect(reinterpret_cast<void*>(page_lo), page_hi - page_lo, PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
        return false;
    memcpy(reinterpret_cast<void*>(addr), data, size);
    // Back to what Protect gave each page. On 16 KiB-page devices a page can hold the end of .rodata and the start
    // of .data: it must stay writable (made read-only, the game's next write there crashed).
    for (uintptr_t p = page_lo; p < page_hi; p += host_page_) {
        const size_t pg = (p - base_) / host_page_;
        int prot = PROT_READ;
        if (pg < page_prot_.size()) prot = page_prot_[pg];
        else if (p - base_ < uint64_t(nso_->text.mem_offset) + nso_->text.size) prot = PROT_READ | PROT_EXEC;
        mprotect(reinterpret_cast<void*>(p), host_page_, prot);
    }
    arch::FlushICache(reinterpret_cast<void*>(addr), size);
    return true;
}

bool Module::Load(const NsoImage& nso, const ImportResolver& resolver, std::string* err) {
    nso_ = &nso;
    host_page_ = HostPageSize();
    if (!MapAndCopy(err)) return false;
    if (!Relocate(resolver, err)) return false;
    if (!Protect(err)) return false;
    LOGI(kTag, "%s loaded at 0x%lx (size 0x%zx, host page %zu)", nso.name.c_str(), (unsigned long)base_, size_,
         host_page_);
    return true;
}

bool Module::MapAndCopy(std::string* err) {
    size_ = AlignUp(nso_->image_size(), host_page_);
    // Keep the scratch page writable and reserve a separate page for a call-site veneer.
    void* p = mmap(nullptr, size_ + 3 * host_page_, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) {
        *err = "mmap of module image failed";
        return false;
    }
    base_ = reinterpret_cast<uintptr_t>(p);
    memcpy(p, nso_->image.data(), nso_->image.size());  // bss stays zero from MAP_ANONYMOUS
    return true;
}

bool Module::Relocate(const ImportResolver& resolver, std::string* err) {
    const auto& syms = nso_->symbols;

    // Pass 1: collect distinct imported symbols that are referenced.
    std::unordered_map<uint32_t, size_t> import_of_sym;
    for (const Reloc& r : nso_->relocs) {
        if (r.type == R_AARCH64_RELATIVE || r.sym == 0) continue;
        if (syms[r.sym].defined()) continue;
        auto [it, inserted] = import_of_sym.emplace(r.sym, imports_.size());
        if (inserted) imports_.push_back({r.sym, syms[r.sym].name, BindKind::Unimplemented, 0, 0});
        imports_[it->second].ref_count++;
    }

    // Pass 2: decide what each import binds to; functions get thunks.
    size_t n_funcs = 0;
    for (auto& imp : imports_)
        if (syms[imp.sym_index].type == STT_FUNC) n_funcs++;
    thunk_block_size_ = AlignUp(std::max<size_t>(1, n_funcs) * kThunkSize, host_page_);
    void* tb = mmap(nullptr, thunk_block_size_, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (tb == MAP_FAILED) {
        *err = "mmap of thunk block failed";
        return false;
    }
    thunk_block_ = tb;
    uint8_t* tcur = static_cast<uint8_t*>(tb);
    const uint64_t restore = reinterpret_cast<uint64_t>(arch::RestoreHostX18Entry());

    for (size_t i = 0; i < imports_.size(); i++) {
        ImportBinding& imp = imports_[i];
        const Symbol& s = syms[imp.sym_index];
        if (s.type == STT_FUNC) {
            void* host = resolver.find_function ? resolver.find_function(s.name) : nullptr;
            uint64_t target = reinterpret_cast<uint64_t>(host ? host : resolver.unimplemented_entry);
            imp.kind = host ? BindKind::HleFunction : BindKind::Unimplemented;
            EmitImportThunk(tcur, restore, i, target);
            imp.address = reinterpret_cast<uintptr_t>(tcur);
            tcur += kThunkSize;
        } else {
            void* host = resolver.find_data ? resolver.find_data(s.name, s.size) : nullptr;
            if (host) {
                imp.kind = BindKind::HleData;
                imp.address = reinterpret_cast<uintptr_t>(host);
            } else if (s.bind == STB_WEAK) {
                imp.kind = BindKind::Absolute;
                imp.address = 0;
            } else {
                // Unknown data: give it a private zeroed block so reads do not fault.
                size_t sz = std::max<size_t>(s.size, 0x100);
                void* blk = calloc(1, sz);
                dummy_data_.push_back(blk);
                imp.kind = BindKind::DummyData;
                imp.address = reinterpret_cast<uintptr_t>(blk);
            }
        }
    }
    if (mprotect(thunk_block_, thunk_block_size_, PROT_READ | PROT_EXEC) != 0) {
        *err = "mprotect(RX) of thunk block failed";
        return false;
    }
    arch::FlushICache(thunk_block_, thunk_block_size_);

    // Pass 3: apply relocations.
    const uint64_t limit = nso_->image_size();
    for (const Reloc& r : nso_->relocs) {
        if (r.offset + 8 > limit) {
            *err = "relocation outside module image";
            return false;
        }
        auto* slot = reinterpret_cast<uint64_t*>(base_ + r.offset);
        switch (r.type) {
            case R_AARCH64_RELATIVE:
                *slot = base_ + r.addend;
                break;
            case R_AARCH64_ABS64:
            case R_AARCH64_GLOB_DAT:
            case R_AARCH64_JUMP_SLOT: {
                const Symbol& s = syms[r.sym];
                uint64_t v;
                if (s.defined()) {
                    v = base_ + s.value;
                } else {
                    const ImportBinding& imp = imports_[import_of_sym.at(r.sym)];
                    if (imp.kind == BindKind::Absolute && imp.address == 0) {
                        *slot = 0;
                        break;
                    }
                    v = imp.address;
                }
                *slot = v + (r.type == R_AARCH64_ABS64 || r.type == R_AARCH64_GLOB_DAT ? r.addend : 0);
                break;
            }
            default:
                *err = "unsupported relocation type " + std::to_string(r.type);
                return false;
        }
    }
    return true;
}

bool Module::Protect(std::string* err) {
    // Segment permissions are defined at 4 KiB granularity; on 16 KiB-page devices a host page can
    // straddle two segments, so each host page receives the union of the permissions it needs.
    struct Range { uint64_t start, end; int prot; };
    const Range ranges[] = {
        {nso_->text.mem_offset, uint64_t(nso_->text.mem_offset) + nso_->text.size, PROT_READ | PROT_EXEC},
        {nso_->rodata.mem_offset, uint64_t(nso_->rodata.mem_offset) + nso_->rodata.size, PROT_READ},
        {nso_->data.mem_offset, nso_->image_size(), PROT_READ | PROT_WRITE},
    };
    const size_t npages = size_ / host_page_;
    std::vector<int> prot(npages, PROT_NONE);
    for (const Range& r : ranges) {
        if (r.end <= r.start) continue;
        for (size_t pg = r.start / host_page_; pg <= (r.end - 1) / host_page_ && pg < npages; pg++) prot[pg] |= r.prot;
    }
    size_t rwx_pages = 0;
    for (size_t pg = 0; pg < npages;) {
        size_t run = pg;
        while (run < npages && prot[run] == prot[pg]) run++;
        if ((prot[pg] & PROT_WRITE) && (prot[pg] & PROT_EXEC)) rwx_pages += run - pg;
        if (mprotect(reinterpret_cast<void*>(base_ + pg * host_page_), (run - pg) * host_page_, prot[pg]) != 0) {
            *err = "mprotect of module pages failed";
            return false;
        }
        pg = run;
    }
    if (rwx_pages) LOGW(kTag, "%zu host page(s) needed RWX (segment boundary inside a page)", rwx_pages);
    page_prot_ = prot;
    arch::FlushICache(reinterpret_cast<void*>(base_), nso_->text.size);
    return true;
}

}  // namespace dsr::loader

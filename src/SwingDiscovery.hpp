// SPDX-License-Identifier: MIT
#pragma once
#include "QuartzProfile.hpp"
#include "SwingSceneForceProfile.hpp"
#include <algorithm>
#include <array>

namespace gbb::profile {
inline constexpr char DiscoveredName[] = "gakumas-burst-structural-windows-x64";
struct SwingCandidate {
    uint32_t entry{}, deltaReturn{}, deltaSlot{}, wrapperReturn{};
    // The wrapper's single Quartz call, recorded while the wrapper is verified.
    uint32_t wrapper{}, wrapperEnd{}, quartz{}, quartzEnd{}, quartzReturn{};
    unsigned form{};
};

struct BurstImage {
    uintptr_t base{};
    uint32_t size{};
    const IMAGE_SECTION_HEADER* sections{};
    unsigned sectionCount{};

    bool Load(HMODULE module) {
        base = reinterpret_cast<uintptr_t>(module);
        size = ImageSize(module);
        if (!size) return false;
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        if (nt->FileHeader.SizeOfOptionalHeader != sizeof(IMAGE_OPTIONAL_HEADER64) ||
            nt->OptionalHeader.SizeOfHeaders > size || !nt->FileHeader.NumberOfSections ||
            nt->FileHeader.NumberOfSections > 96) return false;
        const uint64_t first = static_cast<uint64_t>(dos->e_lfanew) + sizeof(*nt);
        sectionCount = nt->FileHeader.NumberOfSections;
        if (first + sectionCount * sizeof(IMAGE_SECTION_HEADER) > nt->OptionalHeader.SizeOfHeaders) return false;
        sections = reinterpret_cast<const IMAGE_SECTION_HEADER*>(base + first);
        return true;
    }
    const unsigned char* At(uint32_t rva) const { return reinterpret_cast<const unsigned char*>(base + rva); }
    bool InSection(const IMAGE_SECTION_HEADER& s, uint32_t rva, uint32_t bytes) const {
        return s.Misc.VirtualSize && s.VirtualAddress < size && s.Misc.VirtualSize <= size - s.VirtualAddress &&
               rva >= s.VirtualAddress && bytes <= s.Misc.VirtualSize &&
               rva - s.VirtualAddress <= s.Misc.VirtualSize - bytes;
    }
    bool Contains(uint32_t rva, uint32_t bytes, bool code) const {
        for (unsigned i = 0; i < sectionCount; ++i) {
            const auto& section = sections[i];
            if ((section.Characteristics & IMAGE_SCN_MEM_READ) &&
                ((section.Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0) == code &&
                InSection(section, rva, bytes)) return true;
        }
        return false;
    }
    const RUNTIME_FUNCTION* Function(uint32_t rva) const {
        DWORD64 foundBase{};
        const auto* fn = RtlLookupFunctionEntry(base + rva, &foundBase, nullptr);
        return fn && foundBase == base && fn->BeginAddress <= rva && rva < fn->EndAddress &&
               Contains(fn->BeginAddress, fn->EndAddress - fn->BeginAddress, true) ? fn : nullptr;
    }
    uint32_t RelativeTarget(uint32_t nextInstruction) const {
        int32_t offset{};
        std::memcpy(&offset, At(nextInstruction - 4), sizeof(offset));
        const auto target = static_cast<int64_t>(nextInstruction) + offset;
        return target > 0 && target < size ? static_cast<uint32_t>(target) : 0;
    }
};

struct ScalarInstruction {
    unsigned opcode{}, reg{}, rm{}, avxSource{}, size{};
    bool avx{};
};

// The scanner recognizes a few scalar SSE/AVX encodings used by the clock
// check. It does not attempt general disassembly.
inline ScalarInstruction DecodeScalar(const unsigned char* at, size_t remaining, int timeOffset) {
    if (remaining < 4) return {};
    unsigned index{}, r{}, b{}, avxSource{};
    bool avx = false;
    if (at[0] == 0xf3) {
        index = 1;
        if ((at[index] & 0xf0) == 0x40) {
            r = (at[index] & 4) << 1;
            b = (at[index] & 1) << 3;
            ++index;
        }
        if (at[index++] != 0x0f) return {};
    } else if (at[0] == 0xc5 && (at[1] & 7) == 2) {
        avx = true; index = 2;
        r = ((at[1] ^ 0xff) & 0x80) >> 4;
        avxSource = ((at[1] ^ 0xff) >> 3) & 15;
    } else if (at[0] == 0xc4 && (at[1] & 0x1f) == 1 && (at[2] & 7) == 2) {
        avx = true; index = 3;
        r = ((at[1] ^ 0xff) & 0x80) >> 4;
        b = ((at[1] ^ 0xff) & 0x20) >> 2;
        avxSource = ((at[2] ^ 0xff) >> 3) & 15;
    } else return {};
    if (remaining < index + 2) return {};
    const unsigned opcode = at[index++];
    const unsigned modrm = at[index++];
    const unsigned reg = ((modrm >> 3) & 7) | r;
    const unsigned rm = (modrm & 7) | b;
    if (opcode == 0x58 && (modrm & 0xc0) == 0xc0)
        return {opcode, reg, rm, avxSource, index, avx};
    if ((opcode != 0x10 && opcode != 0x11) || (avx && avxSource != 0) ||
        (modrm & 0xc0) != 0x80 || (rm & 7) == 4 || remaining < index + 4) return {};
    int32_t offset{};
    std::memcpy(&offset, at + index, sizeof(offset));
    return offset == timeOffset ? ScalarInstruction{opcode, reg, rm, avxSource, index + 4, avx}
                                : ScalarInstruction{};
}

inline bool CopiesFirstArgument(const unsigned char* p, unsigned reg) {
    if ((p[0] & 0xfa) != 0x48 || (p[2] & 0xc0) != 0xc0) return false;
    const unsigned sourceOrDestination = ((p[2] >> 3) & 7) | ((p[0] & 4) << 1);
    const unsigned other = (p[2] & 7) | ((p[0] & 1) << 3);
    return (p[1] == 0x89 && sourceOrDestination == 1 && other == reg) ||
           (p[1] == 0x8b && other == 1 && sourceOrDestination == reg);
}

// DMM 2026-11-08 dump, ActorAnimationSwingJobSkeleton.Execute: read the job
// clock, add GetDeltaTime's scalar result, and write the same clock back.
inline bool MatchesClock(const BurstImage& image, uint32_t entry, uint32_t end, uint32_t returned, int timeOffset) {
    const uint32_t call = returned - 6;
    const uint32_t limit = returned + (std::min)(end - returned, uint32_t{64});
    for (uint32_t i = call - (std::min)(call - entry, uint32_t{128}); i < call; ++i) {
        const auto load = DecodeScalar(image.At(i), call - i, timeOffset);
        if (load.opcode != 0x10 || load.reg < 6 ||
            (load.rm != 3 && load.rm != 5 && load.rm != 6 && load.rm != 7 && load.rm < 12)) continue;
        bool copiesJob = false;
        for (uint32_t move = entry; move + 3 <= i; ++move)
            if (CopiesFirstArgument(image.At(move), load.rm)) { copiesJob = true; break; }
        if (!copiesJob) continue;
        for (uint32_t j = returned; j < limit; ++j) {
            const auto add = DecodeScalar(image.At(j), limit - j, timeOffset);
            if (add.opcode != 0x58) continue;
            const unsigned left = add.avx ? add.avxSource : add.reg;
            if (!((left == 0 && add.rm == load.reg) || (left == load.reg && add.rm == 0))) continue;
            for (uint32_t k = j + add.size; k < limit; ++k) {
                const auto store = DecodeScalar(image.At(k), limit - k, timeOffset);
                if (store.opcode == 0x11 && store.rm == load.rm && store.reg == add.reg) return true;
            }
        }
    }
    return false;
}

struct SwingCandidates {
    std::array<SwingCandidate, 8> values{};
    unsigned count{};
    bool Add(SwingCandidate candidate) {
        for (unsigned i = 0; i < count; ++i) {
            const auto& existing = values[i];
            if (existing.wrapperReturn == candidate.wrapperReturn) return false;
            const bool sameEntry = existing.entry == candidate.entry;
            if (sameEntry != (existing.deltaReturn == candidate.deltaReturn)) return false;
            if (sameEntry && existing.deltaSlot != candidate.deltaSlot) return false;
        }
        if (count == values.size()) return false;
        values[count++] = candidate;
        return true;
    }
    const SwingCandidate* Wrapper(uint32_t entry, uintptr_t base, uintptr_t caller) const {
        for (unsigned i = 0; i < count; ++i) {
            const auto& candidate = values[i];
            if (candidate.entry == entry && base + candidate.wrapperReturn == caller) return &candidate;
        }
        return nullptr;
    }
    bool AllowsWrapper(uint32_t entry, uintptr_t base, uintptr_t caller) const {
        return Wrapper(entry, base, caller) != nullptr;
    }
    const SwingCandidate* ForEntry(uint32_t entry) const {
        for (unsigned i = 0; i < count; ++i) if (values[i].entry == entry) return &values[i];
        return nullptr;
    }
};

// Verify that Quartz and Swing are called by one Campus wrapper with the
// same stream argument and the metadata-derived job-to-Swing displacement.
// On success the wrapper range and its single Quartz call are recorded.
inline bool MatchesWrapper(const BurstImage& image, uint32_t at, const QuartzVariant& form, SwingCandidate* site = nullptr) {
    const auto* wrapper = image.Function(at);
    if (!wrapper || wrapper->EndAddress - at <= form.swingArgsSize + 5) return false;
    const uint32_t low = at - (std::min)(at - static_cast<uint32_t>(wrapper->BeginAddress), uint32_t{96});
    unsigned matches{};
    SwingCandidate found{};
    for (uint32_t q = low; q + form.quartzArgsSize + 5 <= at; ++q) {
        const auto* bytes = image.At(q);
        if (std::memcmp(bytes, form.quartzArgs, form.quartzArgsSize) || bytes[form.quartzArgsSize] != 0xe8) continue;
        const auto target = image.RelativeTarget(q + form.quartzArgsSize + 5);
        const auto* quartz = target ? image.Function(target) : nullptr;
        // Saved-register prologue shared by the two measured Quartz forms.
        constexpr uint32_t prologueBytes = 12;
        if (quartz && quartz->BeginAddress == target && quartz != wrapper &&
            quartz->EndAddress - target >= prologueBytes && Executable(image.At(target)) &&
            !std::memcmp(image.At(target), form.prefix, prologueBytes)) {
            ++matches;
            found.quartz = target; found.quartzEnd = quartz->EndAddress;
            found.quartzReturn = q + form.quartzArgsSize + 5;
        }
    }
    if (matches != 1) return false;
    if (site) {
        site->wrapper = wrapper->BeginAddress; site->wrapperEnd = wrapper->EndAddress;
        site->quartz = found.quartz; site->quartzEnd = found.quartzEnd; site->quartzReturn = found.quartzReturn;
    }
    return true;
}

inline SwingCandidate FindClockCall(const BurstImage& image, uint32_t entry, uint32_t wrapperReturn, int timeOffset) {
    const auto* fn = image.Function(entry);
    constexpr size_t prologueBytes = 11; // Permit stack allocation size changes.
    if (!fn || fn->BeginAddress != entry || fn->EndAddress - entry < sizeof(Entry) ||
        !Executable(image.At(entry)) || std::memcmp(image.At(entry), Entry, prologueBytes)) return {};
    const uint32_t limit = entry + (std::min)(static_cast<uint32_t>(fn->EndAddress) - entry, uint32_t{512});
    SwingCandidate candidate{};
    for (uint32_t at = entry + sizeof(Entry); at + 6 < limit; ++at) {
        const auto* bytes = image.At(at);
        if (bytes[0] != 0xff || bytes[1] != 0x15) continue;
        const uint32_t returned = at + 6;
        const uint32_t slot = image.RelativeTarget(returned);
        if (!slot || slot % alignof(void*) || !image.Contains(slot, sizeof(void*), false) ||
            !MatchesClock(image, entry, fn->EndAddress, returned, timeOffset)) continue;
        if (candidate.entry) return {};
        candidate = {entry, returned, slot, wrapperReturn};
    }
    return candidate;
}

inline SwingCandidates ScanSwing(HMODULE module, int swingOffset, int timeOffset) {
    __try {
        BurstImage image;
        if (!image.Load(module) || swingOffset <= 0 || timeOffset < 0) return {};
        SwingCandidates result;
        uint32_t scanBytes{};
        for (unsigned i = 0; i < image.sectionCount; ++i) {
            const auto& section = image.sections[i];
            const auto begin = section.VirtualAddress;
            const auto size = section.Misc.VirtualSize;
            if (!(section.Characteristics & IMAGE_SCN_MEM_EXECUTE) || !(section.Characteristics & IMAGE_SCN_MEM_READ) ||
                !image.InSection(section, begin, size)) continue;
            constexpr uint32_t budget = 32 * 1024 * 1024;
            if (size > budget - scanBytes) return {};
            scanBytes += size;
            const auto end = begin + size;
            for (uint32_t at = begin; end - at >= 21; ++at) {
                const auto* bytes = image.At(at);
                if (bytes[0] != 0x48 || bytes[1] != 0x81 || bytes[2] != 0xc7) continue;
                int32_t displacement{};
                std::memcpy(&displacement, bytes + 3, sizeof(displacement));
                if (displacement != swingOffset) continue;
                for (unsigned f = 0; f < std::size(QuartzVariants); ++f) {
                    const auto& form = QuartzVariants[f];
                    if (std::memcmp(bytes + 7, form.swingArgs + 7, form.swingArgsSize - 7) ||
                        bytes[form.swingArgsSize] != 0xe8) continue;
                    const uint32_t wrapperReturn = at + form.swingArgsSize + 5;
                    const auto entry = image.RelativeTarget(wrapperReturn);
                    SwingCandidate wrapper{};
                    if (!entry || !MatchesWrapper(image, at, form, &wrapper)) continue;
                    auto candidate = FindClockCall(image, entry, wrapperReturn, timeOffset);
                    if (!candidate.entry) continue;
                    candidate.wrapper = wrapper.wrapper; candidate.wrapperEnd = wrapper.wrapperEnd;
                    candidate.quartz = wrapper.quartz; candidate.quartzEnd = wrapper.quartzEnd;
                    candidate.quartzReturn = wrapper.quartzReturn; candidate.form = f;
                    if (!result.Add(candidate)) return {};
                }
            }
        }
        return result;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return {}; }
}

inline bool ObservedDelta(HMODULE module, const SwingCandidate& candidate, uintptr_t caller, const void* delta) {
    if (caller != reinterpret_cast<uintptr_t>(module) + candidate.deltaReturn) return false;
    __try {
        const void* callee{};
        std::memcpy(&callee, reinterpret_cast<const unsigned char*>(module) + candidate.deltaSlot, sizeof(callee));
        return delta && callee == delta;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// The Quartz/Swing pair of one verified wrapper, in the form the fixed
// QuartzVariants record. Argument bytes and the prologue come from the
// matched SSE/AVX form; every address comes from the loaded image.
inline QuartzVariant DeriveQuartz(const SwingCandidate& c) {
    QuartzVariant v = QuartzVariants[c.form < std::size(QuartzVariants) ? c.form : 0];
    v.swing = c.entry; v.wrapper = c.wrapper; v.wrapperEnd = c.wrapperEnd;
    v.quartz = c.quartz; v.quartzEnd = c.quartzEnd; v.quartzReturn = c.quartzReturn; v.swingReturn = c.wrapperReturn;
    return v;
}

struct PropertyReaderSite { uint32_t reader{}, end{}, callReturn{}; };

// lea r64, [rbp+disp8/disp32] into the given register. Returns its length.
inline unsigned FrameAddress(const unsigned char* p, unsigned reg) {
    if ((p[0] & 0xfb) != 0x48 || p[1] != 0x8d || (p[2] & 7) != 5) return 0;
    if ((((p[2] >> 3) & 7u) | ((p[0] & 4u) << 1)) != reg) return 0;
    const unsigned mod = p[2] >> 6;
    return mod == 1 ? 4 : mod == 2 ? 7 : 0;
}

// mov r64, rdx into a non-volatile register (rbx, rsi, rdi, r12-r15).
inline unsigned SavedSecondArgument(const unsigned char* p) {
    if ((p[0] & 0xfa) != 0x48 || (p[2] & 0xc0) != 0xc0) return 16;
    const unsigned reg = ((p[2] >> 3) & 7) | ((p[0] & 4) << 1);
    const unsigned rm = (p[2] & 7) | ((p[0] & 1) << 3);
    const unsigned saved = p[1] == 0x89 && reg == 2 ? rm : p[1] == 0x8b && rm == 2 ? reg : 16;
    return saved == 3 || saved == 6 || saved == 7 || saved >= 12 ? saved : 16;
}

// [base+disp8] memory operand on a known base register (no SIB, no rbp/r13 mod 0 trap).
inline bool BaseDisp8(const unsigned char* modrm, unsigned rexB, unsigned base, unsigned disp) {
    return (modrm[0] >> 6) == 1 && (modrm[0] & 7u) == (base & 7) && (base & 7) != 4 &&
           rexB == (base >> 3) && modrm[1] == disp;
}

// movss/vmovss [base+disp8], xmm
inline bool ScalarStore(const unsigned char* p, unsigned base, unsigned disp) {
    if (p[0] == 0xf3) {
        unsigned i = 1, b = 0;
        if ((p[i] & 0xf0) == 0x40) { if (p[i] & 8) return false; b = p[i] & 1; ++i; }
        return p[i] == 0x0f && p[i + 1] == 0x11 && BaseDisp8(p + i + 2, b, base, disp);
    }
    if (p[0] == 0xc5 && (p[1] & 3) == 2) return p[2] == 0x11 && BaseDisp8(p + 3, 0, base, disp);
    if (p[0] == 0xc4 && (p[1] & 0x1f) == 1 && (p[2] & 3) == 2)
        return p[3] == 0x11 && BaseDisp8(p + 4, ((p[1] ^ 0xff) >> 5) & 1, base, disp);
    return false;
}

// mov dword [base+disp8], r32
inline bool DwordStore(const unsigned char* p, unsigned base, unsigned disp) {
    unsigned i = 0, b = 0;
    if ((p[0] & 0xf0) == 0x40) { if (p[0] & 8) return false; b = p[0] & 1; i = 1; }
    return p[i] == 0x89 && BaseDisp8(p + i + 1, b, base, disp);
}

// mov rax, base
inline bool ReturnsRegister(const unsigned char* p, unsigned base) {
    return (p[0] & 0xfa) == 0x48 && ((p[0] >> 2) & 1u) == (base >> 3) && !(p[0] & 1) &&
           p[1] == 0x89 && p[2] == (0xc0u | ((base & 7) << 3));
}

// DMM 2026-11-08 dump, ActorAnimationSwingJobSkeleton.Execute: after the
// clock update Swing reads its per-frame properties through one helper that
// takes (table, output, stream) as rbp-relative addresses. The helper saves
// the output pointer, writes the scene-force block and the trailing count of
// the metadata-verified output layout, and returns the output pointer.
inline bool MatchesPropertyReader(const BurstImage& image, uint32_t reader, unsigned outputSize, unsigned forceOffset) {
    const auto* fn = image.Function(reader);
    if (!fn || fn->BeginAddress != reader || !Executable(image.At(reader))) return false;
    const uint32_t end = fn->EndAddress;
    if (end - reader < 64 || outputSize < 8 || outputSize - 4 > 0x7f || forceOffset > 0x7f) return false;
    unsigned base = 16;
    for (uint32_t at = reader; at + 3 <= end && at < reader + 192; ++at)
        if ((base = SavedSecondArgument(image.At(at))) != 16) break;
    if (base == 16) return false;
    bool force = false;
    unsigned returns = 0;
    for (uint32_t at = reader; at + 8 <= end; ++at) {
        const auto* p = image.At(at);
        if (!force && ScalarStore(p, base, forceOffset)) force = true;
        if (!DwordStore(p, base, outputSize - 4)) continue;
        for (uint32_t next = at + 3; next + 3 <= end && next < at + 20; ++next)
            if (ReturnsRegister(image.At(next), base)) { ++returns; break; }
    }
    return force && returns == 1;
}

inline PropertyReaderSite FindPropertyReader(HMODULE module, const SwingCandidate& swing,
                                             unsigned outputSize, unsigned forceOffset) {
    __try {
        BurstImage image;
        if (!image.Load(module) || !swing.entry || swing.deltaReturn <= swing.entry) return {};
        const auto* fn = image.Function(swing.entry);
        if (!fn || fn->BeginAddress != swing.entry || swing.deltaReturn >= fn->EndAddress) return {};
        const uint32_t end = fn->EndAddress;
        PropertyReaderSite site{};
        for (uint32_t at = swing.deltaReturn; at + 16 <= end; ++at) {
            const auto* p = image.At(at);
            unsigned length = FrameAddress(p, 1), total = length;
            if (!length || !(length = FrameAddress(p + total, 2))) continue;
            total += length;
            if (!(length = FrameAddress(p + total, 8))) continue;
            total += length;
            if (p[total] == 0xc5 && p[total + 1] == 0xf8 && p[total + 2] == 0x77) total += 3; // vzeroupper
            if (p[total] != 0xe8 || at + total + 5 > end) continue;
            const uint32_t returned = at + total + 5;
            const auto target = image.RelativeTarget(returned);
            if (!target || target == swing.entry || (target >= swing.entry && target < end) ||
                !MatchesPropertyReader(image, target, outputSize, forceOffset)) continue;
            if (site.reader) return {};
            const auto* reader = image.Function(target);
            site = {target, static_cast<uint32_t>(reader->EndAddress), returned};
        }
        return site;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return {}; }
}

// Sleeve diagnostics: the natural AnimationHumanStream.GetMuscle call that
// reads ActorAnimationQuartzDriverHumanoidSleeveJobBone.forearmTwistMuscleHandle.
struct SleeveSite { uint32_t begin{}, end{}, returned{}, slot{}; };

// lea r64, [rbp+disp]; returns the length, register and displacement.
inline unsigned FrameLea(const unsigned char* p, unsigned& reg, int32_t& disp) {
    if ((p[0] & 0xfb) != 0x48 || p[1] != 0x8d || (p[2] & 7) != 5) return 0;
    reg = ((p[2] >> 3) & 7u) | ((p[0] & 4u) << 1);
    const unsigned mod = p[2] >> 6;
    if (mod == 1) { disp = static_cast<signed char>(p[3]); return 4; }
    if (mod == 2) { std::memcpy(&disp, p + 3, sizeof(disp)); return 7; }
    return 0;
}
// mov [rbp+disp], r64
inline unsigned FrameStore(const unsigned char* p, unsigned& reg, int32_t& disp) {
    if ((p[0] & 0xfb) != 0x48 || p[1] != 0x89 || (p[2] & 7) != 5) return 0;
    reg = ((p[2] >> 3) & 7u) | ((p[0] & 4u) << 1);
    const unsigned mod = p[2] >> 6;
    if (mod == 1) { disp = static_cast<signed char>(p[3]); return 4; }
    if (mod == 2) { std::memcpy(&disp, p + 3, sizeof(disp)); return 7; }
    return 0;
}
// mov r64, [base+offset] without SIB; returns the length when offset matches.
inline unsigned FieldLoad(const unsigned char* p, int offset, unsigned& reg) {
    if ((p[0] & 0xfa) != 0x48 || p[1] != 0x8b || (p[2] & 7) == 4) return 0;
    reg = ((p[2] >> 3) & 7u) | ((p[0] & 4u) << 1);
    const unsigned mod = p[2] >> 6;
    int32_t disp{};
    if (mod == 1) disp = static_cast<signed char>(p[3]);
    else if (mod == 2) std::memcpy(&disp, p + 3, sizeof(disp));
    else return 0;
    return disp == offset ? (mod == 1 ? 4 : 7) : 0;
}

// handle = bone.field; copy it to a frame slot; pass (&humanStream, &slot).
inline bool MuscleArguments(const BurstImage& image, uint32_t call, uint32_t floor, int handleOffset) {
    for (unsigned second : {4u, 7u}) for (unsigned first : {4u, 7u}) {
        if (call < floor + second + first + 8) continue;
        const uint32_t b = call - second, a = b - first;
        unsigned ra{}, rb{}; int32_t da{}, db{};
        if (FrameLea(image.At(a), ra, da) != first || FrameLea(image.At(b), rb, db) != second) continue;
        if (!((ra == 1 && rb == 2) || (ra == 2 && rb == 1))) continue;
        const int32_t muscle = ra == 2 ? da : db;
        for (unsigned stored : {4u, 7u}) {
            unsigned value{}; int32_t slot{};
            if (FrameStore(image.At(a - stored), value, slot) != stored || slot != muscle) continue;
            for (unsigned loaded : {4u, 7u}) {
                unsigned target{};
                if (a - stored - loaded >= floor && FieldLoad(image.At(a - stored - loaded), handleOffset, target) == loaded &&
                    target == value) return true;
            }
        }
    }
    return false;
}

// Starting from the verified Quartz entry, follow direct calls two levels
// deep (Quartz -> driver -> Sleeve body) and accept the one indirect call
// whose RIP-relative slot holds the resolved GetMuscle icall and whose
// argument is the metadata-verified forearm twist handle.
inline SleeveSite FindSleeveReaderSite(HMODULE module, const QuartzVariant& quartz, const void* reader, int handleOffset) {
    __try {
        BurstImage image;
        if (!image.Load(module) || !reader || handleOffset < 0) return {};
        const auto* root = image.Function(quartz.quartz);
        if (!root || root->BeginAddress != quartz.quartz || root->EndAddress != quartz.quartzEnd) return {};
        std::array<uint32_t, 512> functions{};
        unsigned count = 0, expanded = 0;
        uint64_t scanned = 0;
        constexpr uint64_t budget = 32ull * 1024 * 1024;
        auto add = [&](uint32_t target) {
            for (unsigned i = 0; i < count; ++i) if (functions[i] == target) return true;
            if (count == functions.size()) return false;
            functions[count++] = target;
            return true;
        };
        auto calls = [&](uint32_t begin, uint32_t end) {
            if ((scanned += end - begin) > budget) return false;
            for (uint32_t at = begin; at + 5 <= end; ++at) {
                if (*image.At(at) != 0xe8) continue;
                const auto target = image.RelativeTarget(at + 5);
                const auto* fn = target ? image.Function(target) : nullptr;
                if (fn && fn->BeginAddress == target && target != begin && !add(target)) return false;
            }
            return true;
        };
        if (!calls(quartz.quartz, quartz.quartzEnd)) return {};
        const unsigned first = count;
        for (; expanded < first; ++expanded) {
            const auto* fn = image.Function(functions[expanded]);
            if (!calls(fn->BeginAddress, fn->EndAddress)) return {};
        }
        SleeveSite site{};
        for (unsigned i = 0; i < count; ++i) {
            const auto* fn = image.Function(functions[i]);
            const uint32_t begin = fn->BeginAddress, end = fn->EndAddress;
            if ((scanned += end - begin) > budget) return {};
            for (uint32_t at = begin; at + 6 <= end; ++at) {
                const auto* p = image.At(at);
                if (p[0] != 0xff || p[1] != 0x15) continue;
                const uint32_t returned = at + 6;
                const uint32_t slot = image.RelativeTarget(returned);
                if (!slot || slot % alignof(void*) || !image.Contains(slot, sizeof(void*), false)) continue;
                const void* callee{};
                std::memcpy(&callee, image.At(slot), sizeof(callee));
                if (callee != reader || !MuscleArguments(image, at, begin, handleOffset)) continue;
                if (site.returned && site.returned != returned) return {};
                site = {begin, end, returned, slot};
            }
        }
        return site;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return {}; }
}
} // namespace gbb::profile

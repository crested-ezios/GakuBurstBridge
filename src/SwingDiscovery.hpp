// SPDX-License-Identifier: MIT
#pragma once
#include "QuartzProfile.hpp"
#include <algorithm>
#include <array>

namespace gbb::profile {
inline constexpr char DiscoveredName[] = "gakumas-burst-structural-windows-x64";
struct SwingCandidate {
    uint32_t entry{}, deltaReturn{}, deltaSlot{}, wrapperReturn{};
};

struct BurstImage {
    uintptr_t base{};
    uint32_t size{};
    const IMAGE_SECTION_HEADER* sections{};
    unsigned sectionCount{};
    const CleanModuleCode* cleanCode{};

    bool Load(HMODULE module, const CleanModuleCode* clean = nullptr) {
        base = reinterpret_cast<uintptr_t>(module);
        size = ImageSize(module);
        if (!size) return false;
        cleanCode = (clean && clean->MatchesModule(module)) ? clean : nullptr;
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
    const void* Live(uint32_t rva) const { return reinterpret_cast<const void*>(base + rva); }
    const unsigned char* At(uint32_t rva) const {
        if (cleanCode) {
            if (const auto* clean = cleanCode->At(rva)) return clean;
        }
        return reinterpret_cast<const unsigned char*>(base + rva);
    }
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
    bool AllowsWrapper(uint32_t entry, uintptr_t base, uintptr_t caller) const {
        for (unsigned i = 0; i < count; ++i) {
            const auto& candidate = values[i];
            if (candidate.entry == entry && base + candidate.wrapperReturn == caller) return true;
        }
        return false;
    }
};

// Verify that Quartz and Swing are called by one Campus wrapper with the
// same stream argument and the metadata-derived job-to-Swing displacement.
inline bool MatchesWrapper(const BurstImage& image, uint32_t at, const QuartzVariant& form) {
    const auto* wrapper = image.Function(at);
    if (!wrapper || wrapper->EndAddress - at <= form.swingArgsSize + 5) return false;
    const uint32_t low = at - (std::min)(at - static_cast<uint32_t>(wrapper->BeginAddress), uint32_t{96});
    unsigned matches{};
    for (uint32_t q = low; q + form.quartzArgsSize + 5 <= at; ++q) {
        const auto* bytes = image.At(q);
        if (std::memcmp(bytes, form.quartzArgs, form.quartzArgsSize) || bytes[form.quartzArgsSize] != 0xe8) continue;
        const auto target = image.RelativeTarget(q + form.quartzArgsSize + 5);
        const auto* quartz = target ? image.Function(target) : nullptr;
        // Saved-register prologue shared by the two measured Quartz forms.
        constexpr uint32_t prologueBytes = 12;
        if (quartz && quartz->BeginAddress == target && quartz != wrapper &&
            quartz->EndAddress - target >= prologueBytes && Executable(image.Live(target)) &&
            !std::memcmp(image.At(target), form.prefix, prologueBytes)) ++matches;
    }
    return matches == 1;
}

inline SwingCandidate FindClockCall(const BurstImage& image, uint32_t entry, uint32_t wrapperReturn, int timeOffset) {
    const auto* fn = image.Function(entry);
    constexpr size_t prologueBytes = 11; // Permit stack allocation size changes.
    if (!fn || fn->BeginAddress != entry || fn->EndAddress - entry < sizeof(Entry) ||
        !Executable(image.Live(entry)) || std::memcmp(image.At(entry), Entry, prologueBytes)) return {};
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

inline SwingCandidates ScanSwing(HMODULE module, int swingOffset, int timeOffset,
                                 const CleanModuleCode* cleanCode = nullptr) {
    __try {
        BurstImage image;
        if (!image.Load(module, cleanCode) || swingOffset <= 0 || timeOffset < 0) return {};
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
                // QuartzVariants[0] (SSE) and [1] (AVX) define the shared Campus wrapper instruction forms.
                static_assert(std::size(QuartzVariants) >= 2);
                for (unsigned formIndex = 0; formIndex < 2; ++formIndex) {
                    const auto& form = QuartzVariants[formIndex];
                    if (std::memcmp(bytes + 7, form.swingArgs + 7, form.swingArgsSize - 7) ||
                        bytes[form.swingArgsSize] != 0xe8) continue;
                    const uint32_t wrapperReturn = at + form.swingArgsSize + 5;
                    const auto entry = image.RelativeTarget(wrapperReturn);
                    if (!entry || !MatchesWrapper(image, at, form)) continue;
                    const auto candidate = FindClockCall(image, entry, wrapperReturn, timeOffset);
                    if (candidate.entry && !result.Add(candidate)) return {};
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
} // namespace gbb::profile

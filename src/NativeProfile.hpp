#pragma once
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace gbb::profile {
// Measured fallback profiles. Disk hashes and field definitions live in profiles/supported-build-*.json.
inline constexpr char Name[] = "gakumas-burst-20261008-windows-x64";
inline constexpr int BoxHeader = 16, StreamSize = 56, HandleSize = 12;
inline constexpr int Hair = 80, Arm = 144, Swing = 208, SwingTime = 556;
inline constexpr int SwingRootHandle = 0x10, SwingHipsHandle = 0x28, ReadOnlyHandleIsStream = 0x14;
struct JobLayout {
    int hair{Hair}, arm{Arm}, swing{Swing}, time{SwingTime};
    bool operator==(const JobLayout&) const = default;
    bool Legacy() const { return hair == Hair && arm == Arm && swing == Swing && time == SwingTime; }
};
inline constexpr uint32_t DeltaSlot = 0x1585c0;
struct Variant { uint32_t begin, end, returned; };
inline constexpr Variant Variants[] = {
    {0x280b0, 0x28e48, 0x281d4}, {0xcc8e0, 0xcd3f3, 0xcc9c8}
};
struct MeasuredProfile {
    const char* name;
    JobLayout layout;
    uint32_t deltaSlot;
    Variant variants[2];
};
inline constexpr MeasuredProfile MeasuredProfiles[] = {
    {Name, {Hair, Arm, Swing, SwingTime}, DeltaSlot, {{0x280b0, 0x28e48, 0x281d4}, {0xcc8e0, 0xcd3f3, 0xcc9c8}}},
    {"gakumas-burst-20261212-windows-x64", {80, 144, 240, 556}, 0x16a5e0, {{0x2d3d0, 0x2e168, 0x2d4f4}, {0xd9d80, 0xda893, 0xd9e68}}}
};
inline constexpr unsigned char Entry[] = {
    0x55,0x41,0x57,0x41,0x56,0x56,0x57,0x53,0x48,0x81,0xec,0x38,0x03,0,0
};
struct Field { const char* name; int offset; };
inline constexpr Field StreamFields[] = {
    {"m_AnimatorBindingsVersion",0}, {"constant",8}, {"input",16},
    {"output",24}, {"workspace",32}, {"inputStreamAccessor",40}, {"animationHandleBinder",48}
};
inline constexpr Field HandleFields[] = {
    {"m_AnimatorBindingsVersion",0}, {"handleIndex",4}, {"skeletonIndex",8}
};
inline bool Executable(const void* ptr) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (!ptr || !VirtualQuery(ptr, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
        (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
    const DWORD p = mbi.Protect & 0xff;
    return p == PAGE_EXECUTE || p == PAGE_EXECUTE_READ ||
           p == PAGE_EXECUTE_READWRITE || p == PAGE_EXECUTE_WRITECOPY;
}
inline uint32_t ImageSize(HMODULE module) {
    __try {
        if (!module) return 0;
        auto base = reinterpret_cast<uintptr_t>(module);
        auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0) return 0;
        auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        return nt->Signature == IMAGE_NT_SIGNATURE && nt->FileHeader.Machine == IMAGE_FILE_MACHINE_AMD64 &&
            nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC ? nt->OptionalHeader.SizeOfImage : 0;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

// Read-only clean PE code-section mirror loaded from disk so Burst target
// discovery/verification still succeeds after another plugin hooks ProcessAnimation.
struct CleanModuleCode {
    struct Chunk {
        uint32_t virtualAddress{};
        std::vector<unsigned char> bytes{};
    };

    HMODULE module{};
    uint32_t sizeOfImage{};
    uint32_t timeDateStamp{};
    std::vector<Chunk> chunks{};

    static bool ReadLiveIdentity(HMODULE mod, uint32_t& outSize, uint32_t& outStamp) noexcept {
        __try {
            if (!mod) return false;
            const auto base = reinterpret_cast<uintptr_t>(mod);
            const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
            if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0) return false;
            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
            if (nt->Signature != IMAGE_NT_SIGNATURE ||
                nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
                nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
                nt->OptionalHeader.SizeOfImage == 0) return false;
            outSize = nt->OptionalHeader.SizeOfImage;
            outStamp = nt->FileHeader.TimeDateStamp;
            return true;
        } __except(EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    void Clear() noexcept {
        module = nullptr;
        sizeOfImage = 0;
        timeDateStamp = 0;
        chunks.clear();
    }

    bool Load(HMODULE mod) {
        Clear();
        uint32_t liveSize = 0, liveStamp = 0;
        if (!ReadLiveIdentity(mod, liveSize, liveStamp)) return false;

        wchar_t path[MAX_PATH]{};
        const DWORD pathLen = GetModuleFileNameW(mod, path, MAX_PATH);
        if (pathLen == 0 || pathLen >= MAX_PATH) return false;

        HANDLE file = CreateFileW(path, GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return false;

        LARGE_INTEGER fileSize{};
        std::vector<unsigned char> raw;
        bool readOk = GetFileSizeEx(file, &fileSize) &&
                      fileSize.QuadPart > static_cast<LONGLONG>(sizeof(IMAGE_DOS_HEADER)) &&
                      fileSize.QuadPart <= 64LL * 1024LL * 1024LL;
        if (readOk) {
            raw.resize(static_cast<size_t>(fileSize.QuadPart));
            size_t total = 0;
            while (total < raw.size()) {
                DWORD chunkRead = 0;
                const DWORD toRead = static_cast<DWORD>((std::min)(raw.size() - total, size_t{1u << 20}));
                if (!ReadFile(file, raw.data() + total, toRead, &chunkRead, nullptr) || chunkRead == 0) {
                    readOk = false;
                    break;
                }
                total += chunkRead;
            }
        }
        CloseHandle(file);
        if (!readOk || raw.size() < sizeof(IMAGE_DOS_HEADER)) return false;

        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(raw.data());
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 ||
            static_cast<size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > raw.size()) return false;
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(raw.data() + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE ||
            nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
            nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
            nt->OptionalHeader.SizeOfImage != liveSize ||
            nt->FileHeader.TimeDateStamp != liveStamp ||
            nt->FileHeader.NumberOfSections == 0 ||
            nt->FileHeader.NumberOfSections > 96) return false;

        const size_t secOffset = static_cast<size_t>(dos->e_lfanew) + sizeof(*nt);
        const size_t secBytes = static_cast<size_t>(nt->FileHeader.NumberOfSections) * sizeof(IMAGE_SECTION_HEADER);
        if (secOffset + secBytes > raw.size()) return false;
        const auto* sections = reinterpret_cast<const IMAGE_SECTION_HEADER*>(raw.data() + secOffset);

        for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
            const auto& sec = sections[i];
            if (!(sec.Characteristics & IMAGE_SCN_MEM_EXECUTE) ||
                !(sec.Characteristics & IMAGE_SCN_MEM_READ)) continue;
            if (!sec.Misc.VirtualSize || sec.VirtualAddress >= liveSize ||
                sec.Misc.VirtualSize > liveSize - sec.VirtualAddress) continue;
            if (sec.PointerToRawData >= raw.size() || sec.SizeOfRawData == 0) continue;

            Chunk chunk;
            chunk.virtualAddress = sec.VirtualAddress;
            chunk.bytes.resize(sec.Misc.VirtualSize, 0);
            const size_t avail = raw.size() - sec.PointerToRawData;
            const size_t copyLen = (std::min)(
                static_cast<size_t>(sec.Misc.VirtualSize),
                (std::min)(static_cast<size_t>(sec.SizeOfRawData), avail));
            std::memcpy(chunk.bytes.data(), raw.data() + sec.PointerToRawData, copyLen);
            chunks.push_back(std::move(chunk));
        }
        if (chunks.empty()) return false;
        module = mod;
        sizeOfImage = liveSize;
        timeDateStamp = liveStamp;
        return true;
    }

    bool MatchesModule(HMODULE mod) const noexcept {
        uint32_t liveSize = 0, liveStamp = 0;
        return !chunks.empty() && mod == module &&
               ReadLiveIdentity(mod, liveSize, liveStamp) &&
               liveSize == sizeOfImage && liveStamp == timeDateStamp;
    }

    const unsigned char* At(uint32_t rva, size_t minBytes = 1) const noexcept {
        for (const auto& chunk : chunks) {
            if (rva >= chunk.virtualAddress &&
                minBytes <= chunk.bytes.size() &&
                rva - chunk.virtualAddress <= chunk.bytes.size() - minBytes) {
                return chunk.bytes.data() + (rva - chunk.virtualAddress);
            }
        }
        return nullptr;
    }
};

inline bool LooksDetouredPrologue(const unsigned char* code) noexcept {
    return code && (code[0] == 0xE9 || code[0] == 0xEB || (code[0] == 0xFF && code[1] == 0x25));
}
inline bool MatchesMeasuredLayout(const JobLayout& layout, const char** matchedName = nullptr) {
    for (const auto& p : MeasuredProfiles) {
        if (p.layout == layout) {
            if (matchedName) *matchedName = p.name;
            return true;
        }
    }
    return false;
}
inline uintptr_t VerifyCallerInProfile(uintptr_t caller, HMODULE module, void* deltaEntry,
                                        const MeasuredProfile& profile,
                                        const CleanModuleCode* cleanCode = nullptr) {
    __try {
        if (!module || !deltaEntry) return 0;
        auto base = reinterpret_cast<uintptr_t>(module);
        auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0) return 0;
        auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
            nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
            profile.deltaSlot + sizeof(void*) > nt->OptionalHeader.SizeOfImage) return 0;
        if (caller < base || caller >= base + nt->OptionalHeader.SizeOfImage) return 0;
        const Variant* variant = nullptr;
        for (const auto& v : profile.variants) if (caller - base == v.returned) variant = &v;
        if (!variant) return 0;
        DWORD64 foundBase{};
        auto* rf = RtlLookupFunctionEntry(caller, &foundBase, nullptr);
        if (!rf || foundBase != base || rf->BeginAddress != variant->begin || rf->EndAddress != variant->end) return 0;
        auto begin = base + variant->begin;
        const auto* beginPtr = reinterpret_cast<const unsigned char*>(begin);
        if (!Executable(beginPtr)) return 0;
        bool prologueMatches = std::memcmp(beginPtr, Entry, sizeof(Entry)) == 0;
        if (!prologueMatches && cleanCode && cleanCode->MatchesModule(module) &&
            LooksDetouredPrologue(beginPtr)) {
            const auto* cleanBegin = cleanCode->At(variant->begin, sizeof(Entry));
            prologueMatches = cleanBegin && std::memcmp(cleanBegin, Entry, sizeof(Entry)) == 0;
        }
        if (!prologueMatches) return 0;
        auto* call = reinterpret_cast<const unsigned char*>(caller - 6);
        if (call[0] != 0xff || call[1] != 0x15) return 0;
        int32_t displacement{};
        std::memcpy(&displacement, call + 2, sizeof(displacement));
        const uintptr_t slot = caller + displacement;
        if (slot != base + profile.deltaSlot) return 0;
        uintptr_t callee{};
        std::memcpy(&callee, reinterpret_cast<void*>(slot), sizeof(callee));
        return callee == reinterpret_cast<uintptr_t>(deltaEntry) ? begin : 0;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
inline uintptr_t VerifyMeasuredCaller(uintptr_t caller, HMODULE module, void* deltaEntry,
                                      const JobLayout& layout, const char** matchedName = nullptr,
                                      const CleanModuleCode* cleanCode = nullptr) {
    for (const auto& p : MeasuredProfiles) {
        if (!(p.layout == layout)) continue;
        if (const auto verified = VerifyCallerInProfile(caller, module, deltaEntry, p, cleanCode)) {
            if (matchedName) *matchedName = p.name;
            return verified;
        }
    }
    return 0;
}
inline uintptr_t VerifyCaller(uintptr_t caller, HMODULE module, void* deltaEntry,
                              const CleanModuleCode* cleanCode = nullptr) {
    return VerifyCallerInProfile(caller, module, deltaEntry, MeasuredProfiles[0], cleanCode);
}
} // namespace gbb::profile

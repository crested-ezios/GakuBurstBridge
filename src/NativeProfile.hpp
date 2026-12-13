#pragma once
#include <windows.h>
#include <cstdint>
#include <cstring>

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
inline bool MatchesMeasuredLayout(const JobLayout& layout, const char** matchedName = nullptr) {
    for (const auto& p : MeasuredProfiles) {
        if (p.layout == layout) {
            if (matchedName) *matchedName = p.name;
            return true;
        }
    }
    return false;
}
inline uintptr_t VerifyCallerInProfile(uintptr_t caller, HMODULE module, void* deltaEntry, const MeasuredProfile& profile) {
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
        if (!Executable(reinterpret_cast<void*>(begin)) ||
            std::memcmp(reinterpret_cast<void*>(begin), Entry, sizeof(Entry))) return 0;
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
                                      const JobLayout& layout, const char** matchedName = nullptr) {
    for (const auto& p : MeasuredProfiles) {
        if (!(p.layout == layout)) continue;
        if (const auto verified = VerifyCallerInProfile(caller, module, deltaEntry, p)) {
            if (matchedName) *matchedName = p.name;
            return verified;
        }
    }
    return 0;
}
inline uintptr_t VerifyCaller(uintptr_t caller, HMODULE module, void* deltaEntry) {
    return VerifyCallerInProfile(caller, module, deltaEntry, MeasuredProfiles[0]);
}
} // namespace gbb::profile

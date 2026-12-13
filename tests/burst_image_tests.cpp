// SPDX-License-Identifier: MIT
// Offline check against a client's lib_burst_generated.dll: the structural
// scan must reproduce the measured fixed entries on the image they describe.
#include <windows.h>
#include <cstdio>
#include <cstring>
#include "../src/SleeveMuscleProbe.hpp"
namespace gbb { struct SleeveProbeTestAccess {
    static constexpr auto& Sites = SleeveMuscleProbe::Sites;
    static constexpr uint32_t Slot = SleeveMuscleProbe::Slot;
}; }
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#expr); return 1; } } while (0)
int wmain(int argc, wchar_t** argv) {
    using namespace gbb::profile;
    if (argc != 2) { std::fprintf(stderr, "usage: burst_image_tests <lib_burst_generated.dll>\n"); return 2; }
    const auto module = LoadLibraryExW(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    CHECK(module);
    const auto found = ScanSwing(module, Swing, SwingTime);
    std::printf("candidates: %u\n", found.count);
    unsigned quartzMatches{}, readerMatches{};
    for (unsigned i = 0; i < found.count; ++i) {
        const auto& c = found.values[i];
        const auto reader = FindPropertyReader(module, c, SwingPropertiesSize, SwingSceneForceOffset);
        std::printf("swing 0x%x wrapper 0x%x-0x%x swing_return 0x%x quartz 0x%x-0x%x quartz_return 0x%x reader 0x%x-0x%x call_return 0x%x\n",
            c.entry, c.wrapper, c.wrapperEnd, c.wrapperReturn, c.quartz, c.quartzEnd, c.quartzReturn,
            reader.reader, reader.end, reader.callReturn);
        CHECK(reader.reader);
        for (const auto& v : QuartzVariants) {
            if (v.swing != c.entry || v.swingReturn != c.wrapperReturn) continue;
            const auto d = DeriveQuartz(c);
            CHECK(d.wrapper == v.wrapper && d.wrapperEnd == v.wrapperEnd && d.quartz == v.quartz &&
                  d.quartzEnd == v.quartzEnd && d.quartzReturn == v.quartzReturn && d.swingReturn == v.swingReturn);
            ++quartzMatches;
        }
        for (const auto& v : SwingPropertyReaders) {
            if (v.swing != c.entry) continue;
            CHECK(reader.reader == v.reader && reader.end == v.end && reader.callReturn == v.callReturn);
            ++readerMatches;
        }
    }
    CHECK(quartzMatches == std::size(QuartzVariants));
    // Offline the icall slot is unresolved: store a stand-in reader in the
    // measured slot, then derive the Sleeve site from every verified Quartz.
    using Probe = gbb::SleeveProbeTestAccess;
    auto* slot = reinterpret_cast<unsigned char*>(module) + Probe::Slot;
    DWORD old{};
    CHECK(VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old));
    const void* stand = reinterpret_cast<const void*>(0x1234567890ull);
    std::memcpy(slot, &stand, sizeof(stand));
    unsigned sleeveMatches{};
    for (unsigned i = 0; i < found.count; ++i) {
        const auto d = DeriveQuartz(found.values[i]);
        const auto s = FindSleeveReaderSite(module, d, stand, 0x28);
        std::printf("quartz 0x%x sleeve 0x%x-0x%x return 0x%x slot 0x%x\n", d.quartz, s.begin, s.end, s.returned, s.slot);
        CHECK(s.returned && s.slot == Probe::Slot);
        for (const auto& fixed : Probe::Sites)
            if (fixed.returned == s.returned) { CHECK(fixed.begin == s.begin && fixed.end == s.end); ++sleeveMatches; }
    }
    CHECK(sleeveMatches == found.count);
    CHECK(!FindSleeveReaderSite(module, DeriveQuartz(found.values[0]), reinterpret_cast<const void*>(1), 0x28).returned);
    CHECK(readerMatches >= std::size(SwingPropertyReaders));
    std::puts("Burst image tests: structural Quartz, property reader and Sleeve site match the fixed SSE/AVX entries.");
    return 0;
}

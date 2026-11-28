#include "Arm64Pretranslation.h"
#include "ElfImage.h"
#include "cpu/arm64/Arm64BlockCompiler.h"
#include "cpu/arm64/Arm64BlockJit.h"
#include "cpu/arm64/cache/Arm64BlockCache.h"
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <set>
#include <stdexcept>

namespace stone::windows {
namespace {
constexpr size_t MaximumEntries = 256, OrdinaryEntries = 768, ArtEntries = 256;

struct HostState {
    DWORD error = GetLastError();
    int savedErrno = errno;

    ~HostState()
    {
        errno = savedErrno;
        SetLastError(error);
    }
};
}

Arm64PretranslationResult PretranslateArm64Blocks(const ElfImage& image, std::span<const uintptr_t> entries,
                                                  size_t maximumEntries)
{
    const HostState preserve;
    if (image.Architecture() != ElfImage::Machine::Arm64 || !maximumEntries || maximumEntries > MaximumEntries)
        throw std::invalid_argument("invalid ARM64 pretranslation request");
    if (!Arm64BlockDiskCacheEnabled())
        throw std::runtime_error("ARM64 pretranslation requires the native disk cache");
    Arm64PretranslationResult result;
    const auto count = std::min(entries.size(), maximumEntries);
    result.limited = entries.size() > count;
    std::set<uintptr_t> visited;
    for (const auto pc : entries.first(count)) {
        ++result.attempted;
        const auto source = image.CodeAt(pc, Arm64MaximumBlockInstructions * 4);
        MEMORY_BASIC_INFORMATION region{};
        if ((pc & 3) || pc < image.LoadBias() || source.size() < 4 || !visited.insert(pc).second ||
            !VirtualQuery(source.data(), &region, sizeof(region)) || region.State != MEM_COMMIT ||
            (region.Protect != PAGE_READONLY && region.Protect != PAGE_EXECUTE_READ) ||
            source.size() > region.RegionSize - (pc - reinterpret_cast<uintptr_t>(region.BaseAddress))) {
            ++result.rejected;
            continue;
        }
        if (LoadArm64DiskBlock(image.Identity(), pc - image.LoadBias(), 4, source)) {
            ++result.reused;
            continue;
        }
        auto compiled =
            CompileArm64Block(pc, image.LoadBias(), source,
                              {.immutable = true, .relocatable = true, .compactPc = Arm64CompactPcEnabled()});
        if (!compiled.Supported(4)) {
            ++result.unsupported;
            continue;
        }
        if (RecordArm64DiskBlock(image.Identity(), pc - image.LoadBias(), 4,
                                 MakeArm64BlockArtifact(compiled, image.LoadBias())))
            ++result.compiled;
        else
            ++result.rejected;
    }
    return result;
}

void PretranslateArm64Image(const ElfImage& image, Arm64PretranslationRole role) noexcept
{
    const HostState preserve;
    wchar_t enabled[2]{};
    if (image.Architecture() != ElfImage::Machine::Arm64 || !Arm64BlockJitEnabled() || !Arm64BlockDiskCacheEnabled() ||
        GetEnvironmentVariableW(L"STONE_ARM64_PRETRANSLATE", enabled, 2) != 1 || enabled[0] != L'1')
        return;
    try {
        // Keep total foreground work bounded across dlopen and concurrent loads.
        // ART is prepared after its dependencies. Reserve its quota so that
        // eager warming of those dependencies cannot starve libart itself.
        static std::atomic<size_t> ordinaryRemaining{OrdinaryEntries}, artRemaining{ArtEntries};
        const bool art = role == Arm64PretranslationRole::ArtRuntime;
        auto& remaining = art ? artRemaining : ordinaryRemaining;
        const auto entries = image.CodeEntryPoints(art ? ArtEntries : 64);
        if (entries.empty())
            return;
        auto available = remaining.load(std::memory_order_relaxed);
        size_t count = 0;
        do {
            count = std::min(available, entries.size());
            if (!count)
                return;
        } while (!remaining.compare_exchange_weak(available, available - count, std::memory_order_relaxed));
        const auto result = PretranslateArm64Blocks(image, entries, count);
        // A completed ART pretranslation stage can be reused even if a later
        // APK startup fails. Cache writes retain the ordinary authentication,
        // source checks, writer lease, bounds and atomic replacement protocol.
        if (art)
            FlushArm64BlockDiskCache();
        std::fprintf(
            stderr,
            "[arm64-pretranslate] attempted=%zu compiled=%zu reused=%zu unsupported=%zu rejected=%zu limited=%u role=%s\n",
            result.attempted, result.compiled, result.reused, result.unsupported, result.rejected,
            result.limited ? 1u : 0u, art ? "art" : "ordinary");
    }
    catch (const std::exception& error) {
        std::fprintf(stderr, "[arm64-pretranslate] skipped: %s\n", error.what());
    }
    catch (...) {
        std::fputs("[arm64-pretranslate] skipped: unknown failure\n", stderr);
    }
}
}

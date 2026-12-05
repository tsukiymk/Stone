#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace stone::windows {

inline constexpr size_t Arm64MaximumBlockInstructions = 32;

struct Arm64BlockCompileOptions {
    bool immutable = false;
    bool relocatable = false;
    bool compactPc = true;
    bool stackStoreTrace = false;
    bool scalarTransfers = false;
};

struct Arm64BlockCompilation {
    std::vector<uint8_t> code;
    std::vector<uint32_t> words, relocations;
    size_t observed = 0;
    bool requiresFlags = false, needsMemory = false, needsVectors = false;
    bool terminates = false, hasLoop = false, relocatable = false;

    bool Supported(uint32_t minimumInstructions) const;
};

// Emit bytes and relocation metadata only. Does not execute guest code, publish
// executable pages, consult environment variables, or read/write a cache.
Arm64BlockCompilation CompileArm64Block(uintptr_t pc, uintptr_t bias, std::span<const uint8_t> source,
                                        Arm64BlockCompileOptions options = {});

struct Arm64BlockArtifact;
// Remove the load bias from recorded PC literals. The result contains no live
// host pointers and is still subject to the cache's format/source validation.
Arm64BlockArtifact MakeArm64BlockArtifact(const Arm64BlockCompilation& compiled, uintptr_t bias);

} // namespace stone::windows

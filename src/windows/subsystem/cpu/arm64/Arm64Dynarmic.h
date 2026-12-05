#pragma once

#include "Arm64BlockJit.h"

namespace stone::windows {

// The initial adapter admits immutable, straight-line integer computation only.
// Memory, SP writes, branches, floating point and imports retain their existing
// interpreter paths. No guest fault or host exception crosses a Dynarmic frame.
bool Arm64DynarmicAvailable();
bool Arm64DynarmicEnabled();

// This cheap filter never authorizes execution; the adapter still validates the
// complete admitted prefix, source bytes, owner and execution budget.
inline bool Arm64DynarmicAdditionalLowering(uint32_t word)
{
    const auto unary = word & 0x7ffffc00;
    return (word & 0x1fe0fc00) == 0x1a000000 || (word & 0x1f800000) == 0x13800000 || unary == 0x5ac00000 ||
           unary == 0x5ac00400 || unary == 0x5ac00800 || (unary == 0x5ac00c00 && (word >> 31)) || unary == 0x5ac01000 ||
           unary == 0x5ac01400;
}

struct Arm64DynarmicOptions {
    bool requireHot = false;
    bool preferNativeBlocks = false;
    uint32_t minimumInstructions = 4;
};

bool RunArm64Dynarmic(uint64_t identity, uintptr_t bias, std::span<const uint8_t> source, Arm64BlockContext& context,
                      Arm64DynarmicOptions options = {});

struct Arm64DynarmicStatistics {
    uint64_t executions = 0, instructions = 0, engines = 0, invalidations = 0;
};

Arm64DynarmicStatistics GetArm64DynarmicStatistics();

} // namespace stone::windows

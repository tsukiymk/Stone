#include "cpu/arm64/Arm64ExecutionSession.h"
#include "cpu/arm64/cache/Arm64BlockCache.h"
#include "cpu/arm64/Arm64ExecutionProfile.h"
#include "cpu/arm64/Arm64Dynarmic.h"
#include <cstdio>

namespace stone::windows {
void FinishArm64ExecutionSession() noexcept
{
    FlushArm64BlockDiskCache();
    DumpArm64ExecutionProfile();
    const auto dynarmic = GetArm64DynarmicStatistics();
    if (dynarmic.engines)
        std::fprintf(stderr, "[arm64-dynarmic] engines=%llu executions=%llu instructions=%llu invalidations=%llu\n",
                     static_cast<unsigned long long>(dynarmic.engines),
                     static_cast<unsigned long long>(dynarmic.executions),
                     static_cast<unsigned long long>(dynarmic.instructions),
                     static_cast<unsigned long long>(dynarmic.invalidations));
}
}

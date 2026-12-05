#include "../../support/test-suite.h"
#include "cpu/arm64/Arm64BlockCompiler.h"
#include "cpu/arm64/Arm64BlockJit.h"
#include "cpu/arm64/cache/Arm64BlockCache.h"
#include <array>
#include <cstring>

namespace stone::windows::test {
namespace {
template <size_t N> std::span<const uint8_t> Bytes(const uint32_t (&words)[N])
{
    return {reinterpret_cast<const uint8_t*>(words), sizeof(words)};
}

bool Rejects(auto operation)
{
    try {
        operation();
        return false;
    }
    catch (const std::invalid_argument&) {
        return true;
    }
}
}

void TestArm64Compiler(Suite& suite)
{
    suite.Run("scalar-multiply-and-vector-ranking-publish-complete-state-requirements", [] {
        for (uint32_t word : {0x1b02358du, 0x9b040c42u, 0x1b028c20u}) {
            const uint32_t words[]{word, 0xd503201f};
            const auto compiled = CompileArm64Block(0x1000, 0, Bytes(words));
            STONE_CHECK(compiled.words.size() == 2 && !compiled.needsVectors && !compiled.requiresFlags);
        }
        for (uint32_t word : {0x4e020e02u, 0x6e623422u, 0x4e71b842u}) {
            const uint32_t words[]{word, 0xd503201f};
            const auto compiled = CompileArm64Block(0x1000, 0, Bytes(words));
            STONE_CHECK(compiled.words.size() == 2 && compiled.needsVectors && !compiled.requiresFlags);
        }
        for (uint32_t word :
             {0x0e000c00u, 0x0e080c00u, 0x4e100c00u, 0x0eb1b800u, 0x4ef1b800u, 0x3b02358du, 0x5b02358du, 0x9b22358du}) {
            const uint32_t words[]{word, 0xd503201f};
            STONE_CHECK(CompileArm64Block(0x1000, 0, Bytes(words)).words.empty());
        }
    });
    suite.Run("pretranslation-emits-relocatable-bytes-without-native-publication", [] {
        const uint32_t words[]{0x10000000, 0x90000001, 0xd503201f, 0x94000002}; // ADR, ADRP, NOP, BL.
        const auto before = GetArm64BlockStatistics();
        const auto recorded = GetArm64DiskCacheStatistics().recorded;
        const auto first =
            CompileArm64Block(0x101100, 0x100000, Bytes(words), {.immutable = true, .relocatable = true});
        const auto second =
            CompileArm64Block(0x401100, 0x400000, Bytes(words), {.immutable = true, .relocatable = true});
        STONE_CHECK(first.Supported(4) && first.words.size() == 4 && first.terminates);
        const auto a = MakeArm64BlockArtifact(first, 0x100000);
        const auto b = MakeArm64BlockArtifact(second, 0x400000);
        STONE_CHECK(!a.relocations.empty() && a.code == b.code && a.relocations == b.relocations &&
                    a.source == b.source);
        const auto after = GetArm64BlockStatistics();
        STONE_CHECK(after.compiled == before.compiled && after.entries == before.entries &&
                    after.committedCodeBytes == before.committedCodeBytes &&
                    after.unwindTables == before.unwindTables && GetArm64DiskCacheStatistics().recorded == recorded);
    });
    suite.Run("unsupported-prefix-and-block-size-remain-explicit", [] {
        const uint32_t words[]{0xd2800540, 0x91000400, 0xd4000001, 0xd65f03c0}; // MOV, ADD, SVC, RET.
        const auto compiled = CompileArm64Block(0x1000, 0, Bytes(words));
        STONE_CHECK(compiled.words.size() == 2 && compiled.observed == 3 && compiled.Supported(1) &&
                    !compiled.Supported(4) && !compiled.terminates);
        const auto unsupported = CompileArm64Block(0x1008, 0, Bytes(words).subspan(8));
        STONE_CHECK(unsupported.words.empty() && unsupported.observed == 1 && !unsupported.Supported(1));
        std::array<uint32_t, 64> nops;
        nops.fill(0xd503201f);
        const auto bounded =
            CompileArm64Block(0x2000, 0, {reinterpret_cast<const uint8_t*>(nops.data()), sizeof(nops)});
        STONE_CHECK(bounded.words.size() == Arm64MaximumBlockInstructions &&
                    bounded.observed == Arm64MaximumBlockInstructions);
        STONE_CHECK(!bounded.Supported(0) && !bounded.Supported(33));
    });
    suite.Run("vector-lane-callbacks-require-a-bank-and-reject-reserved-arrangements", [] {
        for (const uint32_t word : {0x0dc38440u, 0x4dc38440u, 0x0d818400u, 0x4d818400u, 0x0d40c000u}) {
            const uint32_t words[]{word, 0xd503201f, 0xd65f03c0};
            const auto compiled = CompileArm64Block(0x1000, 0, Bytes(words), {.immutable = true});
            STONE_CHECK(compiled.words.size() == 3 && compiled.needsMemory && compiled.needsVectors);
        }
        for (const uint32_t word : {0x0d018400u, 0x0d008800u, 0x0d009400u, 0x0d00c000u, 0x0dc0a000u}) {
            const uint32_t words[]{word, 0xd503201f, 0xd65f03c0};
            STONE_CHECK(CompileArm64Block(0x1000, 0, Bytes(words), {.immutable = true}).words.empty());
        }
        const uint32_t store[]{0x0d818400, 0xd503201f, 0xd65f03c0};
        STONE_CHECK(CompileArm64Block(0x1000, 0, Bytes(store)).words.size() == 1);
    });
    suite.Run("mutable-store-exits-and-stack-proof-are-explicit-compile-options", [] {
        const uint32_t words[]{0xd2800540, 0xf90003e0, 0x91000400, 0xd65f03c0}; // MOV, STR [SP], ADD, RET.
        const auto dynamic = CompileArm64Block(0x3000, 0, Bytes(words));
        const auto traced = CompileArm64Block(0x3000, 0, Bytes(words), {.stackStoreTrace = true});
        const auto immutable = CompileArm64Block(0x3000, 0, Bytes(words), {.immutable = true, .relocatable = true});
        STONE_CHECK(dynamic.words.size() == 2 && dynamic.needsMemory && traced.words.size() == 4 &&
                    immutable.words.size() == 4);
        STONE_CHECK(Rejects([&] {
            MakeArm64BlockArtifact(dynamic, 0);
        }));
        STONE_CHECK(Rejects([&] {
            MakeArm64BlockArtifact(traced, 0);
        }));
        STONE_CHECK(!MakeArm64BlockArtifact(immutable, 0).relocations.empty());
    });
    suite.Run("invalid-input-cannot-request-persistent-dynamic-code", [] {
        const uint32_t words[]{0xd2800540, 0xd65f03c0};
        STONE_CHECK(Rejects([&] {
            CompileArm64Block(0x1001, 0, Bytes(words));
        }));
        STONE_CHECK(Rejects([&] {
            CompileArm64Block(0x1000, 0, {});
        }));
        STONE_CHECK(Rejects([&] {
            CompileArm64Block(0x1000, 0, Bytes(words), {.relocatable = true});
        }));
    });
}
}

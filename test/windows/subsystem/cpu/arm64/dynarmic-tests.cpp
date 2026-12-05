#include "../../support/test-suite.h"
#include "cpu/arm64/Arm64Dynarmic.h"
#include <windows.h>
#include <array>
#include <cerrno>
#include <latch>
#include <thread>

namespace stone::windows::test {
namespace {
struct State {
    std::array<uint64_t, 31> registers{};
    Arm64BlockContext context;

    State()
    {
        registers.fill(0xfeedface);
        context.registers = registers.data();
        context.pc = 0x1000;
        context.sp = 0x8000;
        context.nzcv = 10;
        context.flagsValid = 1;
        context.budget = 256;
    }
};

template <size_t N> bool Execute(State& state, const uint32_t (&words)[N], uint64_t identity = 1)
{
    return RunArm64Dynarmic(identity, 0x1000, {reinterpret_cast<const uint8_t*>(words), sizeof(words)}, state.context);
}
}

void TestArm64Dynarmic(Suite& suite)
{
    STONE_CHECK(Arm64DynarmicAvailable());
    suite.Run("integer-results-preserve-host-state-and-stop-before-return", [] {
        const uint32_t words[]{0xd28000a0, 0x91001c00, 0xd2800061, 0x9b017c02, 0xd65f03c0};
        State state;
        errno = EDOM;
        SetLastError(12345);
        STONE_CHECK(Execute(state, words));
        STONE_CHECK(errno == EDOM && GetLastError() == 12345);
        STONE_CHECK(state.registers[0] == 12 && state.registers[1] == 3 && state.registers[2] == 36);
        STONE_CHECK(state.registers[3] == 0xfeedface && state.registers[30] == 0xfeedface);
        STONE_CHECK(state.context.pc == 0x1010 && state.context.instruction == 0x100c && state.context.executed == 4 &&
                    state.context.completed == 4 && state.context.sp == 0x8000 && state.context.nzcv == 10 &&
                    state.context.flagsValid);
    });
    suite.Run("carry-and-zero-flags-survive-the-native-exit", [] {
        const uint32_t words[]{0xb1000400, 0x9a010002, 0xd503201f, 0xd503201f};
        State state;
        state.registers[0] = UINT64_MAX;
        state.registers[1] = 4;
        state.context.flagsValid = 0;
        STONE_CHECK(Execute(state, words));
        STONE_CHECK(state.registers[0] == 0 && state.registers[2] == 5 && state.context.nzcv == 6 &&
                    state.context.flagsValid);
        const uint32_t readsFlags[]{0x9a010002, 0xd503201f, 0xd503201f, 0xd503201f};
        State invalid;
        invalid.context.flagsValid = 0;
        STONE_CHECK(!Execute(invalid, readsFlags));
        STONE_CHECK(invalid.context.pc == 0x1000 && invalid.registers[2] == 0xfeedface);
    });
    suite.Run("memory-sp-writes-and-calls-remain-unexecuted", [] {
        for (const uint32_t tail :
             {0xf9400000u, 0xf9000000u, 0x910043ffu, 0xd63f0000u, 0xd4000001u, 0x1e602800u, 0xd5033bbfu, 0xc85f7c00u}) {
            const uint32_t words[]{0xd28000a0, 0x91001c00, 0xd2800061, 0x9b017c02, tail};
            State state;
            STONE_CHECK(Execute(state, words));
            STONE_CHECK(state.context.pc == 0x1010 && state.context.executed == 4 && state.registers[0] == 12 &&
                        state.context.sp == 0x8000);
        }
    });
    suite.Run("source-and-owner-changes-cannot-reuse-stale-results", [] {
        uint32_t words[]{0xd28000a0, 0x91001c00, 0xd2800061, 0x9b017c02};
        State first;
        STONE_CHECK(Execute(first, words));
        words[0] = 0xd2800120; // MOV X0,#9.
        State changed;
        STONE_CHECK(Execute(changed, words) && changed.registers[2] == 48);
        words[0] = 0xd2800160; // MOV X0,#11.
        State otherOwner;
        STONE_CHECK(Execute(otherOwner, words, 2) && otherOwner.registers[2] == 54);
    });
    suite.Run("reserved-encoding-does-not-commit-or-replay-the-current-instruction", [] {
        const uint32_t words[]{0xd28000a0, 0x91001c00, 0xd2800061,
                               0x9b017c02, 0x9200fc00, 0xd2800f63}; // Reserved logical immediate, then MOV X3,#123.
        State state;
        STONE_CHECK(Execute(state, words));
        STONE_CHECK(state.context.pc == 0x1010 && state.context.executed == 4 && state.registers[0] == 12 &&
                    state.registers[3] == 0xfeedface);
    });
    suite.Run("mutable-code-and-polling-boundaries-retain-fallback", [] {
        const uint32_t words[]{0xd28000a0, 0x91001c00, 0xd2800061, 0x9b017c02};
        State state;
        STONE_CHECK(!Execute(state, words, 0));
        STONE_CHECK(!RunArm64Dynarmic(1, 0x1000, {}, state.context));
        state.context.budget = 30;
        STONE_CHECK(!Execute(state, words));
        state.context.budget = 256;
        state.context.pc = 0x1074;
        STONE_CHECK(!Execute(state, words));
        STONE_CHECK(state.registers[0] == 0xfeedface && state.context.sp == 0x8000);
    });
    suite.Run("thread-local-execution-keeps-registers-and-flags-independent", [] {
        std::array<bool, 3> results{};
        std::array<std::thread, 3> workers;
        for (size_t i = 0; i < workers.size(); ++i)
            workers[i] = std::thread([&, i] {
                const uint32_t words[]{0x91000400, 0x91000400, 0x91000400, 0x91000400};
                State state;
                state.registers[0] = i * 100;
                results[i] = Execute(state, words) && state.registers[0] == i * 100 + 4 && state.context.nzcv == 10;
            });
        for (auto& worker : workers)
            worker.join();
        STONE_CHECK(results[0] && results[1] && results[2]);
    });
    suite.Run("native-blocks-retain-already-supported-integer-work", [] {
        const uint32_t words[]{0x91000400, 0x91000400, 0x91000400, 0x91000400};
        State state;
        STONE_CHECK(!RunArm64Dynarmic(1, 0x1000, {reinterpret_cast<const uint8_t*>(words), sizeof(words)},
                                      state.context, {.preferNativeBlocks = true}));
        STONE_CHECK(state.context.pc == 0x1000 && state.registers[0] == 0xfeedface);
        const uint32_t products[]{0x9b017c02, 0x9b017c02, 0x9b017c02, 0x9b017c02};
        STONE_CHECK(!RunArm64Dynarmic(1, 0x1000, {reinterpret_cast<const uint8_t*>(products), sizeof(products)},
                                      state.context, {.preferNativeBlocks = true}));
    });
    suite.Run("short-prefixes-retain-fallback-under-runtime-admission", [] {
        std::array<uint32_t, 12> words;
        words.fill(0x91000400);
        const auto source = std::span(reinterpret_cast<const uint8_t*>(words.data()), sizeof(words));
        State state;
        STONE_CHECK(!RunArm64Dynarmic(1, 0x1000, source.first(11 * 4), state.context, {.minimumInstructions = 12}));
        STONE_CHECK(state.context.pc == 0x1000 && state.registers[0] == 0xfeedface);
        STONE_CHECK(RunArm64Dynarmic(1, 0x1000, source, state.context, {.minimumInstructions = 12}));
        STONE_CHECK(state.context.pc == 0x1030 && state.registers[0] == 0xfeedface + 12 &&
                    state.context.executed == 12);
    });
    suite.Run("statistics-retain-completed-work-after-thread-exit", [] {
        const auto before = GetArm64DynarmicStatistics();
        std::array<std::thread, 3> workers;
        std::array<bool, 3> results{true, true, true};
        for (size_t thread = 0; thread < workers.size(); ++thread)
            workers[thread] = std::thread([&, thread] {
                const uint32_t words[]{0x91000400, 0x91000400, 0x91000400, 0x91000400};
                for (unsigned i = 0; i < 128; ++i) {
                    State state;
                    results[thread] = Execute(state, words) && results[thread];
                }
            });
        for (auto& worker : workers)
            worker.join();
        STONE_CHECK(results[0] && results[1] && results[2]);
        const auto after = GetArm64DynarmicStatistics();
        STONE_CHECK(after.executions - before.executions == 3 * 128);
        STONE_CHECK(after.instructions - before.instructions == 3 * 128 * 4);
    });
    suite.Run("engine-limit-retains-safe-fallback", [] {
        std::array<std::thread, 8> workers;
        std::array<bool, 8> accepted{}, valid{};
        std::latch attempted(8), release(1);
        for (size_t i = 0; i < workers.size(); ++i)
            workers[i] = std::thread([&, i] {
                try {
                    const uint32_t words[]{0x91000400, 0x91000400, 0x91000400, 0x91000400};
                    State state;
                    accepted[i] = Execute(state, words);
                    valid[i] = state.registers[0] == 0xfeedface + (accepted[i] ? 4 : 0) &&
                               state.context.pc == 0x1000 + (accepted[i] ? 16 : 0);
                }
                catch (...) {
                    valid[i] = false;
                }
                attempted.count_down();
                release.wait();
            });
        attempted.wait();
        release.count_down();
        for (auto& worker : workers)
            worker.join();
        size_t count = 0;
        for (size_t i = 0; i < workers.size(); ++i) {
            STONE_CHECK(valid[i]);
            count += accepted[i];
        }
        STONE_CHECK(count == 7); // The calling thread already owns the eighth engine.
    });
    const auto stats = GetArm64DynarmicStatistics();
    STONE_CHECK(stats.executions && stats.instructions && stats.engines && stats.invalidations);
}
} // namespace stone::windows::test

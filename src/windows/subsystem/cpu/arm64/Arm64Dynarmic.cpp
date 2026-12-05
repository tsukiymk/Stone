#include "Arm64Dynarmic.h"

#include <windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cerrno>
#include <cstring>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <unordered_map>

#if STONE_HAVE_DYNARMIC
#include <dynarmic/interface/A64/a64.h>
#endif

namespace stone::windows {
namespace {
std::atomic<uint64_t> executions{}, instructions{}, engines{}, invalidations{};

struct HostState {
    DWORD error = GetLastError();
    int savedErrno = errno;

    ~HostState()
    {
        errno = savedErrno;
        SetLastError(error);
    }
};

#if STONE_HAVE_DYNARMIC
constexpr size_t MaximumInstructions = 31;
constexpr uint32_t StopInstruction = 0xd4200000; // Internal BRK, never written to guest memory.

struct alignas(64) StatisticsSlot {
    std::atomic<uint64_t> executions{}, instructions{};
    bool occupied = false;
    std::array<uint8_t, 64 - 2 * sizeof(std::atomic<uint64_t>) - sizeof(bool)> padding{};
};

static_assert(sizeof(StatisticsSlot) == 64);

std::array<StatisticsSlot, 8> statisticsSlots;
std::mutex statisticsMutex;
std::atomic<unsigned> activeEngines{};

struct Description {
    std::array<uint32_t, MaximumInstructions> words{};
    uint32_t count = 0, reads = 0, writes = 0;
    bool needsFlags = false, writesFlags = false, additionalLowering = false;
};

bool Admit(uint32_t word, Description& result)
{
    const unsigned dest = word & 31, left = (word >> 5) & 31, right = (word >> 16) & 31;
    const unsigned width = word >> 31 ? 64 : 32;
    const auto read = [&](unsigned reg) {
        result.reads |= (uint32_t{1} << reg) & 0x7fffffff;
    };
    const auto write = [&] {
        result.writes |= (uint32_t{1} << dest) & 0x7fffffff;
    };
    const auto flags = [&] {
        result.writesFlags |= (word & 0x20000000) != 0;
    };
    const auto requireFlags = [&] {
        result.needsFlags |= !result.writesFlags;
    };
    if (word == 0xd503201f || word == 0xd503245f || word == 0xd503249f || word == 0xd50324df)
        return true;
    if ((word & 0x1f000000) == 0x10000000) { // ADR/ADRP.
        write();
        return true;
    }
    if ((word & 0x1f800000) == 0x12800000) { // MOVN/MOVZ/MOVK.
        const unsigned kind = (word >> 29) & 3;
        if (kind == 1 || ((word >> 21) & 3) * 16 >= width)
            return false;
        if (kind == 3)
            read(dest);
        write();
        return true;
    }
    const bool immediate = (word & 0x1f800000) == 0x11000000;
    const bool shifted = (word & 0x1f200000) == 0x0b000000;
    const bool extended = (word & 0x1f200000) == 0x0b200000;
    if (immediate || shifted || extended) {
        if ((immediate || extended) && dest == 31 && !(word & 0x20000000))
            return false; // SP writes retain the interpreter's stack checks.
        if (shifted && (((word >> 22) & 3) == 3 || ((word >> 10) & 63) >= width))
            return false;
        if (extended && ((word & 0x00c00000) || ((word >> 10) & 7) > 4))
            return false;
        read(left);
        if (!immediate)
            read(right);
        write();
        flags();
        return true;
    }
    const bool logicalImmediate = (word & 0x1f800000) == 0x12000000;
    if (logicalImmediate || (word & 0x1f000000) == 0x0a000000) {
        const unsigned operation = (word >> 29) & 3;
        if ((logicalImmediate && dest == 31 && operation != 3) || (!logicalImmediate && ((word >> 10) & 63) >= width))
            return false;
        read(left);
        if (!logicalImmediate)
            read(right);
        write();
        result.writesFlags |= operation == 3;
        return true;
    }
    if ((word & 0x7fe0f000) == 0x1ac02000 || (word & 0x1f800000) == 0x13800000) {
        result.additionalLowering |= (word & 0x1f800000) == 0x13800000;
        read(left);
        read(right);
        write();
        return true;
    }
    if ((word & 0x1f800000) == 0x13000000) {
        const unsigned kind = (word >> 29) & 3;
        if (kind == 3 || ((word >> 22) & 1) != (width == 64) || ((word >> 16) & 63) >= width ||
            ((word >> 10) & 63) >= width)
            return false;
        read(left);
        if (kind == 1)
            read(dest);
        write();
        return true;
    }
    if ((word & 0x1fe0fc00) == 0x1a000000 || (word & 0x1fe00800) == 0x1a800000) {
        requireFlags();
        read(left);
        read(right);
        write();
        if ((word & 0x1fe0fc00) == 0x1a000000) {
            result.additionalLowering = true;
            flags();
        }
        return true;
    }
    if ((word & 0x1fe00000) == 0x1b000000) { // MADD/MSUB, including MUL aliases.
        read(left);
        read(right);
        read((word >> 10) & 31);
        write();
        return true;
    }
    const auto unary = word & 0x7ffffc00;
    if (unary == 0x5ac00000 || unary == 0x5ac00400 || unary == 0x5ac00800 || (unary == 0x5ac00c00 && width == 64) ||
        unary == 0x5ac01000 || unary == 0x5ac01400) {
        result.additionalLowering = true;
        read(left);
        write();
        return true;
    }
    return false;
}

Description Describe(uintptr_t pc, std::span<const uint8_t> source)
{
    Description result;
    // A fixed address boundary makes the synthetic stop independent of the
    // entry PC. Cached translations therefore see one consistent code view.
    const auto limit = std::min(source.size() / 4, (124 - (pc & 127)) / 4);
    for (size_t i = 0; i < limit; ++i) {
        uint32_t word;
        std::memcpy(&word, source.data() + i * 4, 4);
        if (!Admit(word, result))
            break;
        result.words[result.count++] = word;
    }
    return result;
}

const Description& Plan(uint64_t identity, uintptr_t bias, uintptr_t pc, std::span<const uint8_t> source)
{
    struct Hint {
        uint64_t identity = 0;
        uintptr_t bias = 0, pc = 0;
        std::array<uint8_t, 128> bytes{};
        size_t size = 0;
        Description description;
    };

    thread_local std::array<Hint, 64> hints;
    auto& hint = hints[(pc >> 2) & (hints.size() - 1)];
    const auto size = std::min(source.size(), hint.bytes.size());
    if (hint.identity != identity || hint.bias != bias || hint.pc != pc || hint.size != size ||
        std::memcmp(hint.bytes.data(), source.data(), size)) {
        hint.identity = identity;
        hint.bias = bias;
        hint.pc = pc;
        hint.size = size;
        std::memcpy(hint.bytes.data(), source.data(), size);
        hint.description = Describe(pc, source.first(size));
    }
    return hint.description;
}

class Engine final : public Dynarmic::A64::UserCallbacks {
public:
    explicit Engine(StatisticsSlot& counters) : publication(counters)
    {
        Dynarmic::A64::UserConfig config{};
        config.callbacks = this;
        config.enable_cycle_counting = false;
        config.code_cache_size = 8 * 1024 * 1024;
        config.unsafe_optimizations = false;
        cpu = std::make_unique<Dynarmic::A64::Jit>(config);
        ++engines;
    }

    ~Engine() override
    {
        cpu.reset();
        const std::lock_guard lock(statisticsMutex);
        executions.fetch_add(calls, std::memory_order_relaxed);
        instructions.fetch_add(completedInstructions, std::memory_order_relaxed);
        publication.executions.store(0, std::memory_order_relaxed);
        publication.instructions.store(0, std::memory_order_relaxed);
        publication.occupied = false;
        activeEngines.fetch_sub(1, std::memory_order_relaxed);
    }

    bool Run(uint64_t owner, uintptr_t bias, const Description& description, Arm64BlockContext& context)
    {
        if (identity != owner || loadBias != bias || sources.size() >= 4096) {
            cpu->ClearCache();
            sources.clear();
            identity = owner;
            loadBias = bias;
            ++invalidations;
        }
        const auto found = sources.find(context.pc);
        bool remember = found == sources.end();
        if (found != sources.end() &&
            (found->second.count != description.count ||
             !std::equal(description.words.begin(), description.words.begin() + description.count,
                         found->second.words.begin()))) {
            cpu->ClearCache();
            sources.clear();
            remember = true;
            ++invalidations;
        }
        if (remember)
            sources.insert_or_assign(context.pc, description);
        current = description;
        start = context.pc;
        stopped = start;
        unexpected = false;
        cpu->ClearHalt();
        for (uint32_t mask = description.reads; mask; mask &= mask - 1) {
            const auto reg = std::countr_zero(mask);
            cpu->SetRegister(reg, context.registers[reg]);
        }
        cpu->SetSP(context.sp);
        cpu->SetPC(start);
        cpu->SetPstate(context.nzcv << 28);
        const auto reason = cpu->Run();
        if (unexpected || !Dynarmic::Has(reason, Dynarmic::HaltReason::UserDefined1) || stopped < start ||
            (stopped - start) % 4 || (stopped - start) / 4 > description.count)
            throw std::runtime_error("Dynarmic computation block violated its exit contract");
        const auto completed = static_cast<uint32_t>((stopped - start) / 4);
        if (!completed)
            return false;
        Description committed = description;
        if (completed != description.count) {
            committed = {};
            for (uint32_t i = 0; i < completed; ++i)
                Admit(description.words[i], committed);
        }
        for (uint32_t mask = committed.writes; mask; mask &= mask - 1) {
            const auto reg = std::countr_zero(mask);
            context.registers[reg] = cpu->GetRegister(reg);
        }
        context.nzcv = cpu->GetPstate() >> 28;
        context.flagsValid = context.flagsValid || committed.writesFlags;
        context.pc = stopped;
        context.instruction = stopped - 4;
        context.executed = context.completed = completed;
        context.exit = Arm64BlockExit::Continue;
        // Each engine has one writer and a separate cache line. Publishing with
        // stores avoids a contended global atomic RMW on every short prefix.
        publication.executions.store(++calls, std::memory_order_relaxed);
        completedInstructions += completed;
        publication.instructions.store(completedInstructions, std::memory_order_relaxed);
        return true;
    }

private:
    std::optional<uint32_t> MemoryReadCode(uint64_t address) override
    {
        if (address >= start && (address - start) % 4 == 0 && (address - start) / 4 < current.count)
            return current.words[(address - start) / 4];
        if (address != start + current.count * 4)
            unexpected = true;
        return StopInstruction;
    }

    void Stop(uint64_t address)
    {
        stopped = address;
        cpu->HaltExecution();
    }

    void Unexpected()
    {
        unexpected = true;
        cpu->HaltExecution();
    }

    void InterpreterFallback(uint64_t address, size_t) override
    {
        Stop(address);
    }

    void ExceptionRaised(uint64_t address, Dynarmic::A64::Exception exception) override
    {
        // An unsupported encoding exits before that instruction; the existing
        // interpreter diagnoses it. The synthetic BRK exits at the exact end.
        if (exception == Dynarmic::A64::Exception::Breakpoint && address != start + current.count * 4)
            unexpected = true;
        Stop(address);
    }

    void CallSVC(uint32_t) override
    {
        Unexpected();
    }

    uint8_t MemoryRead8(uint64_t) override
    {
        Unexpected();
        return 0;
    }

    uint16_t MemoryRead16(uint64_t) override
    {
        Unexpected();
        return 0;
    }

    uint32_t MemoryRead32(uint64_t) override
    {
        Unexpected();
        return 0;
    }

    uint64_t MemoryRead64(uint64_t) override
    {
        Unexpected();
        return 0;
    }

    Dynarmic::A64::Vector MemoryRead128(uint64_t) override
    {
        Unexpected();
        return {};
    }

    void MemoryWrite8(uint64_t, uint8_t) override
    {
        Unexpected();
    }

    void MemoryWrite16(uint64_t, uint16_t) override
    {
        Unexpected();
    }

    void MemoryWrite32(uint64_t, uint32_t) override
    {
        Unexpected();
    }

    void MemoryWrite64(uint64_t, uint64_t) override
    {
        Unexpected();
    }

    void MemoryWrite128(uint64_t, Dynarmic::A64::Vector) override
    {
        Unexpected();
    }

    void AddTicks(uint64_t) override
    {
    }

    uint64_t GetTicksRemaining() override
    {
        return 0;
    }

    uint64_t GetCNTPCT() override
    {
        Unexpected();
        return 0;
    }

    std::unique_ptr<Dynarmic::A64::Jit> cpu;
    StatisticsSlot& publication;
    uint64_t calls = 0, completedInstructions = 0;
    std::unordered_map<uintptr_t, Description> sources;
    Description current;
    uint64_t identity = 0;
    uintptr_t loadBias = 0, start = 0, stopped = 0;
    bool unexpected = false;
};

Engine* CurrentEngine()
{
    thread_local std::unique_ptr<Engine> engine;
    if (!engine) {
        if (activeEngines.load(std::memory_order_relaxed) >= statisticsSlots.size())
            return nullptr;
        StatisticsSlot* publication = nullptr;
        {
            const std::lock_guard lock(statisticsMutex);
            for (auto& slot : statisticsSlots)
                if (!slot.occupied) {
                    slot.occupied = true;
                    publication = &slot;
                    activeEngines.fetch_add(1, std::memory_order_relaxed);
                    break;
                }
        }
        if (!publication)
            return nullptr;
        try {
            engine = std::make_unique<Engine>(*publication);
        }
        catch (...) {
            const std::lock_guard lock(statisticsMutex);
            publication->occupied = false;
            activeEngines.fetch_sub(1, std::memory_order_relaxed);
            throw;
        }
    }
    return engine.get();
}
#endif
} // namespace

bool Arm64DynarmicAvailable()
{
    return STONE_HAVE_DYNARMIC != 0;
}

bool Arm64DynarmicEnabled()
{
    static const bool enabled = [] {
        const auto error = GetLastError();
        char value[2]{};
        const bool requested = GetEnvironmentVariableA("STONE_ARM64_DYNARMIC", value, 2) == 1 && value[0] == '1';
        SetLastError(error);
        if (requested && !Arm64DynarmicAvailable())
            throw std::runtime_error("STONE_ARM64_DYNARMIC requires a build with STONE_DYNARMIC=ON");
        return requested;
    }();
    return enabled;
}

bool RunArm64Dynarmic(uint64_t identity, uintptr_t bias, std::span<const uint8_t> source, Arm64BlockContext& context,
                      Arm64DynarmicOptions options)
{
    const HostState preserve;
#if STONE_HAVE_DYNARMIC
    if (!identity || !context.registers || source.size() < 4 * sizeof(uint32_t) || (context.pc & 3) ||
        context.budget < MaximumInstructions)
        return false;
    const auto& description = Plan(identity, bias, context.pc, source);
    if (description.count < std::max(4u, options.minimumInstructions) ||
        (description.needsFlags && !context.flagsValid) ||
        (options.preferNativeBlocks && !description.additionalLowering))
        return false;
    if (options.requireHot && !WarmArm64Block(identity, context.pc, bias))
        return false;
    if (auto* engine = CurrentEngine())
        return engine->Run(identity, bias, description, context);
#else
    (void)identity;
    (void)bias;
    (void)source;
    (void)context;
    (void)options;
#endif
    return false;
}

Arm64DynarmicStatistics GetArm64DynarmicStatistics()
{
#if STONE_HAVE_DYNARMIC
    const std::lock_guard lock(statisticsMutex);
#endif
    Arm64DynarmicStatistics result{
        executions.load(std::memory_order_relaxed), instructions.load(std::memory_order_relaxed),
        engines.load(std::memory_order_relaxed), invalidations.load(std::memory_order_relaxed)};
#if STONE_HAVE_DYNARMIC
    for (const auto& slot : statisticsSlots) {
        result.executions += slot.executions.load(std::memory_order_relaxed);
        result.instructions += slot.instructions.load(std::memory_order_relaxed);
    }
#endif
    return result;
}

} // namespace stone::windows

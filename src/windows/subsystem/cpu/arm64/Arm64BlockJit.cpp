#include "Arm64BlockJit.h"
#include "Arm64BlockCompiler.h"
#include "cache/Arm64BlockCache.h"

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <bit>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <vector>

namespace stone::windows {
namespace {
constexpr size_t MaximumEntries = 32768;

struct Hotness {
    uint64_t tag;
    uint32_t hits;
};

thread_local std::array<Hotness, 4096> hotness{};
static_assert(std::is_trivially_destructible_v<decltype(hotness)>);
std::atomic<uint64_t> warmupSkipped{0};

struct HostState {
    DWORD error = GetLastError();
    int savedErrno = errno;

    ~HostState()
    {
        errno = savedErrno;
        SetLastError(error);
    }
};

struct GrowableApi {
    decltype(&RtlAddGrowableFunctionTable) add;
    decltype(&RtlGrowFunctionTable) grow;
    decltype(&RtlDeleteGrowableFunctionTable) remove;

    GrowableApi()
    {
        const auto module = GetModuleHandleW(L"ntdll.dll");
        add = reinterpret_cast<decltype(add)>(GetProcAddress(module, "RtlAddGrowableFunctionTable"));
        grow = reinterpret_cast<decltype(grow)>(GetProcAddress(module, "RtlGrowFunctionTable"));
        remove = reinterpret_cast<decltype(remove)>(GetProcAddress(module, "RtlDeleteGrowableFunctionTable"));
        if (!add || !grow || !remove)
            throw std::runtime_error("growable native unwind tables are unavailable");
    }
};

const GrowableApi& UnwindApi()
{
    static const auto* api = new GrowableApi;
    return *api;
}

std::atomic<uint64_t> arenasCreated{0}, activeArenas{0}, committedCodeBytes{0}, arenaErrors{0};

struct Arena {
    static constexpr size_t Capacity = 1024, MaximumBlockBytes = 16384;
    std::array<RUNTIME_FUNCTION, Capacity> functions{};
    void* base = nullptr;
    void* table = nullptr;
    size_t page = 0, metadata = 0, reserved = 0, next = 0, count = 0;
    std::atomic<uint64_t> committed{0};

    size_t Rounded(size_t bytes) const
    {
        return (bytes + page - 1) & ~(page - 1);
    }

    Arena()
    {
        const auto& api = UnwindApi();
        SYSTEM_INFO system{};
        GetSystemInfo(&system);
        page = system.dwPageSize;
        metadata = Rounded((Capacity + 1) * 8);
        next = metadata;
        reserved = metadata + Capacity * MaximumBlockBytes;
        base = VirtualAlloc(nullptr, reserved, MEM_RESERVE, PAGE_NOACCESS);
        if (!base)
            throw std::bad_alloc();
        if (!VirtualAlloc(base, metadata, MEM_COMMIT, PAGE_READWRITE) ||
            api.add(&table, functions.data(), 0, Capacity, reinterpret_cast<ULONG_PTR>(base),
                    reinterpret_cast<ULONG_PTR>(base) + reserved)) {
            VirtualFree(base, 0, MEM_RELEASE);
            base = nullptr;
            throw std::runtime_error("cannot register native code arena unwind table");
        }
        arenasCreated.fetch_add(1, std::memory_order_relaxed);
        activeArenas.fetch_add(1, std::memory_order_relaxed);
    }

    ~Arena()
    {
        const HostState hostState;
        UnwindApi().remove(table);
        committedCodeBytes.fetch_sub(committed.load(std::memory_order_relaxed), std::memory_order_relaxed);
        VirtualFree(base, 0, MEM_RELEASE);
        activeArenas.fetch_sub(1, std::memory_order_relaxed);
    }

    bool Fits(size_t bytes) const
    {
        return count < Capacity && bytes <= MaximumBlockBytes && Rounded(bytes) <= reserved - next;
    }

    std::pair<void*, size_t> Publish(std::span<const uint8_t> code)
    {
        if (!Fits(code.size()))
            throw std::runtime_error("native code arena capacity exceeded");
        const auto bytes = Rounded(code.size());
        auto* address = static_cast<uint8_t*>(base) + next;
        if (!VirtualAlloc(address, bytes, MEM_COMMIT, PAGE_READWRITE))
            throw std::bad_alloc();
        std::memcpy(address, code.data(), code.size());
        DWORD previous = 0;
        if (!VirtualProtect(address, bytes, PAGE_EXECUTE_READ, &previous) ||
            !FlushInstructionCache(GetCurrentProcess(), address, bytes)) {
            VirtualFree(address, bytes, MEM_DECOMMIT);
            throw std::runtime_error("cannot publish native ARM64 block");
        }
        constexpr uint8_t info[]{1, 5, 2, 0, 5, 0x32, 1, 0x30}; // ALLOC_SMALL 32; PUSH_NONVOL RBX.
        const auto unwind = (count + 1) * sizeof(info);
        std::memcpy(static_cast<uint8_t*>(base) + unwind, info, sizeof(info));
        functions[count] = {static_cast<DWORD>(next), static_cast<DWORD>(next + code.size()),
                            static_cast<DWORD>(unwind)};
        // Only append sorted immutable entries. Metadata stays committed even
        // after an individual code page is retired, until the last owner exits.
        UnwindApi().grow(table, static_cast<DWORD>(count + 1));
        ++count;
        next += bytes;
        committed.fetch_add(bytes, std::memory_order_relaxed);
        committedCodeBytes.fetch_add(bytes, std::memory_order_relaxed);
        return {address, bytes};
    }

    void Release(void* address, size_t bytes)
    {
        if (VirtualFree(address, bytes, MEM_DECOMMIT)) {
            committed.fetch_sub(bytes, std::memory_order_relaxed);
            committedCodeBytes.fetch_sub(bytes, std::memory_order_relaxed);
        }
        else
            arenaErrors.fetch_add(1, std::memory_order_relaxed);
    }
};

using Key = std::tuple<uint64_t, uintptr_t, uintptr_t, uint32_t>;

struct Entry {
    Key key{};
    uint64_t used = 0;
    std::shared_ptr<const Arm64Block> block;
};

struct Cache {
    std::mutex mutex;
    Arm64BlockStatistics stats;
    // Four ways per bucket bound lookup cost and keep hot blocks when cold
    // code arrives. No tree nodes or iterator bookkeeping in guest dispatch.
    std::array<Entry, MaximumEntries> entries;
    std::shared_ptr<Arena> arena;
    uint64_t serial = 0;
    std::atomic<uint64_t> executions{0}, instructions{0}, dispatches{0};
};

Cache& Blocks()
{
    static auto* cache = new Cache;
    return *cache;
}
}

struct Arm64Block::Implementation {
    uint64_t image = 0, generation = 0;
    uintptr_t pc = 0, bias = 0;
    std::vector<uint8_t> source;
    std::vector<uint32_t> words;
    bool requiresFlags = false, needsMemory = false, needsVectors = false;
    void* memory = nullptr;
    size_t bytes = 0, codeBytes = 0;
    std::shared_ptr<Arena> arena;

    ~Implementation()
    {
        const HostState hostState;
        if (memory)
            arena->Release(memory, bytes);
    }
};

Arm64Block::Arm64Block() : impl(std::make_unique<Implementation>())
{
}

Arm64Block::~Arm64Block() = default;

bool Arm64Block::Matches(uint64_t image, uintptr_t pc, uintptr_t bias, uint64_t generation,
                         std::span<const uint8_t> source) const
{
    return impl->image == image && impl->pc == pc && impl->bias == bias && impl->generation == generation &&
           source.size() >= impl->source.size() &&
           !std::memcmp(source.data(), impl->source.data(), impl->source.size());
}

uint32_t Arm64Block::Instructions() const
{
    return static_cast<uint32_t>(impl->words.size());
}

size_t Arm64Block::CodeBytes() const
{
    return impl->codeBytes;
}

bool Arm64Block::RequiresFlags() const
{
    return impl->requiresFlags;
}

std::span<const uint32_t> Arm64Block::Words() const
{
    return impl->words;
}

void Arm64Block::Run(Arm64BlockContext& context) const
{
    if (!impl->memory || !context.registers || (impl->needsMemory && !context.memory) ||
        (impl->needsVectors && !context.vectors) || (RequiresFlags() && !context.flagsValid) || context.nzcv > 15 ||
        (context.budget && context.budget < Instructions()))
        throw std::invalid_argument("invalid native ARM64 block context");
    context.exit = Arm64BlockExit::Continue;
    context.executed = context.completed = 0;
    reinterpret_cast<void (*)(Arm64BlockContext*)>(impl->memory)(&context);
}

bool Arm64StackStoreTraceEnabled()
{
    static const bool enabled = [] {
        const HostState preserve;
        wchar_t value[2]{};
        return GetEnvironmentVariableW(L"STONE_ARM64_STACK_STORE_TRACE", value, 2) == 1 && value[0] == L'1';
    }();
    return enabled;
}

bool Arm64ScalarTransfersEnabled()
{
    static const bool enabled = [] {
        const HostState preserve;
        wchar_t value[2]{};
        return GetEnvironmentVariableW(L"STONE_ARM64_SCALAR_TRANSFERS", value, 2) == 1 && value[0] == L'1';
    }();
    return enabled;
}

bool Arm64CompactPcEnabled()
{
    static const bool enabled = [] {
        const HostState preserve;
        wchar_t value[2]{};
        return !(GetEnvironmentVariableW(L"STONE_ARM64_COMPACT_PC", value, 2) == 1 && value[0] == L'0');
    }();
    return enabled;
}

size_t Arm64ExpandedLocalCacheBuckets()
{
    static const size_t buckets = [] {
        const HostState preserve;
        wchar_t value[2]{};
        const bool large = GetEnvironmentVariableW(L"STONE_ARM64_LOCAL_CACHE_LARGE", value, 2) == 1 && value[0] == L'1';
        return large ? size_t{4096} : size_t{512};
    }();
    return buckets;
}

bool Arm64BlockJitEnabled()
{
    const HostState hostState;
    static const bool enabled = [] {
        const DWORD error = GetLastError();
        char value[2]{};
        const auto size = GetEnvironmentVariableA("STONE_ARM64_BLOCK_JIT", value, 2);
        SetLastError(error);
        // Remains opt-in until the native-block validation stage is complete.
        return size == 1 && value[0] == '1';
    }();
    return enabled;
}

bool WarmArm64Block(uint64_t image, uintptr_t pc, uintptr_t bias)
{
    // A bounded thread-local admission hint, never a code identity check.
    // Collisions can delay or accelerate compilation but cannot reuse code.
    static const bool direct = [] {
        const HostState preserve;
        wchar_t value[2]{};
        return GetEnvironmentVariableW(L"STONE_ARM64_HOTNESS_DIRECT", value, 2) == 1 && value[0] == L'1';
    }();
    const auto hash = (pc >> 2) ^ (pc >> 14) ^ (bias >> 16) ^ (image * 0x9e3779b97f4a7c15ull);
    const auto tag = pc ^ std::rotl(image, 17) ^ std::rotl(uint64_t{bias}, 29);
    const auto ways = direct ? size_t{1} : size_t{4};
    auto* bucket = hotness.data() + (direct ? hash & (hotness.size() - 1) : (hash & (hotness.size() / 4 - 1)) * 4);
    if (bucket[0].tag != tag || !bucket[0].hits) {
        size_t way = 1;
        while (way < ways && (bucket[way].tag != tag || !bucket[way].hits))
            ++way;
        if (way < ways)
            std::swap(bucket[0], bucket[way]);
        else {
            for (size_t i = ways - 1; i > 0; --i)
                bucket[i] = bucket[i - 1];
            bucket[0] = {};
        }
    }
    auto& entry = bucket[0];
    if (!entry.hits) {
        entry = {tag, MayHaveArm64DiskBlock(image, pc - bias, 4) ? 64u : 1u};
    }
    else if (entry.hits < 64)
        ++entry.hits;
    return entry.hits >= 64;
}

std::shared_ptr<const Arm64Block> FindArm64Block(uint64_t image, uintptr_t pc, uintptr_t bias, uint64_t generation,
                                                 std::span<const uint8_t> source, uint32_t minimumInstructions)
{
    const HostState hostState;
    if (source.size() < 4 || (pc & 3) || !minimumInstructions || minimumInstructions > Arm64MaximumBlockInstructions)
        return {};
    source = source.first(std::min(source.size(), Arm64MaximumBlockInstructions * 4));
    auto& cache = Blocks();
    std::shared_ptr<const Arm64Block> retired;
    std::shared_ptr<Arena> retiredArena;
    const std::unique_lock lock(cache.mutex);
    ++cache.stats.lookups;
    const Key key{image, pc, bias, minimumInstructions};
    const auto hash = (pc >> 2) ^ (pc >> 12) ^ (bias >> 16) ^ (image * 0x9e3779b97f4a7c15ull);
    const auto start = (hash & (MaximumEntries / 4 - 1)) * 4;
    auto* replacement = &cache.entries[start];
    for (size_t way = 0; way < 4; ++way) {
        auto& entry = cache.entries[start + way];
        if (entry.block && entry.key == key) {
            if (entry.block->Matches(image, pc, bias, generation, source)) {
                ++cache.stats.hits;
                entry.used = ++cache.serial;
                return entry.block;
            }
            ++cache.stats.invalidations;
            replacement = &entry;
            break;
        }
        if (!entry.block || (replacement->block && entry.used < replacement->used))
            replacement = &entry;
    }
    try {
        auto disk = LoadArm64DiskBlock(image, pc - bias, minimumInstructions, source);
        Arm64BlockCompilation compiler;
        if (disk) {
            compiler.code = disk->code;
            for (auto offset : disk->relocations) {
                uint64_t value;
                std::memcpy(&value, compiler.code.data() + offset, 8);
                value += bias;
                std::memcpy(compiler.code.data() + offset, &value, 8);
            }
            compiler.words.resize(disk->instructions);
            std::memcpy(compiler.words.data(), disk->source.data(), disk->instructions * 4);
            compiler.requiresFlags = (disk->flags & 1) != 0;
            compiler.needsMemory = (disk->flags & 2) != 0;
            compiler.needsVectors = (disk->flags & 4) != 0;
        }
        else {
            const auto compileStart = Arm64CacheTimingStart();
            compiler = CompileArm64Block(pc, bias, source,
                                         {.immutable = image != 0,
                                          .relocatable = image != 0 && Arm64BlockDiskCacheEnabled(),
                                          .compactPc = Arm64CompactPcEnabled(),
                                          .stackStoreTrace = Arm64StackStoreTraceEnabled(),
                                          .scalarTransfers = Arm64ScalarTransfersEnabled()});
            if (compileStart)
                cache.stats.compileTicks += Arm64CacheTimingElapsed(compileStart);
        }
        auto result = std::shared_ptr<Arm64Block>(new Arm64Block);
        auto& block = *result->impl;
        block.image = image;
        block.pc = pc;
        block.bias = bias;
        block.generation = generation;
        block.requiresFlags = compiler.requiresFlags;
        block.needsMemory = compiler.needsMemory;
        block.needsVectors = compiler.needsVectors;
        const bool supported =
            bool(disk) || compiler.words.size() >= 2 || (compiler.terminates && !compiler.words.empty());
        if (disk || compiler.Supported(minimumInstructions)) {
            block.source.assign(source.begin(), source.begin() + compiler.words.size() * 4);
            if (!cache.arena || !cache.arena->Fits(compiler.code.size())) {
                auto next = std::make_shared<Arena>();
                retiredArena = std::move(cache.arena);
                cache.arena = std::move(next);
            }
            block.arena = cache.arena;
            const auto publishStart = Arm64CacheTimingStart();
            const auto published = block.arena->Publish(compiler.code);
            if (publishStart)
                cache.stats.publishTicks += Arm64CacheTimingElapsed(publishStart);
            block.memory = published.first;
            block.bytes = published.second;
            block.codeBytes = compiler.code.size();
            if (!disk) {
                ++cache.stats.compiled;
                if (image && Arm64BlockDiskCacheEnabled()) {
                    auto artifact = MakeArm64BlockArtifact(compiler, bias);
                    RecordArm64DiskBlock(image, pc - bias, minimumInstructions, std::move(artifact));
                }
            }
            block.words = std::move(compiler.words);
        }
        else {
            const auto size = std::min(source.size(), std::max(size_t{4}, compiler.observed * 4));
            block.source.assign(source.begin(), source.begin() + size);
            if (supported)
                ++cache.stats.unprofitable;
            else
                ++cache.stats.unsupported;
        }
        if (!replacement->block)
            ++cache.stats.entries;
        else if (replacement->key != key)
            ++cache.stats.evictions;
        retired = std::move(replacement->block);
        *replacement = {key, ++cache.serial, result};
        return result;
    }
    catch (...) {
        ++cache.stats.failures;
        return {};
    }
}

void RecordArm64BlockExecution(uint64_t instructions, uint64_t calls, uint64_t warmupSkips, uint64_t dispatches)
{
    const HostState hostState;
    auto& cache = Blocks();
    if (calls)
        cache.executions.fetch_add(calls, std::memory_order_relaxed);
    if (instructions)
        cache.instructions.fetch_add(instructions, std::memory_order_relaxed);
    if (warmupSkips)
        warmupSkipped.fetch_add(warmupSkips, std::memory_order_relaxed);
    if (dispatches)
        cache.dispatches.fetch_add(dispatches, std::memory_order_relaxed);
}

Arm64BlockStatistics GetArm64BlockStatistics()
{
    const HostState hostState;
    auto& cache = Blocks();
    const std::lock_guard lock(cache.mutex);
    auto result = cache.stats;
    result.warmupSkipped = warmupSkipped.load(std::memory_order_relaxed);
    result.unwindTables = arenasCreated.load(std::memory_order_relaxed);
    result.activeUnwindTables = activeArenas.load(std::memory_order_relaxed);
    result.committedCodeBytes = committedCodeBytes.load(std::memory_order_relaxed);
    result.failures += arenaErrors.load(std::memory_order_relaxed);
    result.executions = cache.executions.load(std::memory_order_relaxed);
    result.instructions = cache.instructions.load(std::memory_order_relaxed);
    result.dispatches = cache.dispatches.load(std::memory_order_relaxed);
    return result;
}

void ClearArm64BlockCache()
{
    const HostState hostState;
    auto& cache = Blocks();
    std::vector<std::shared_ptr<const Arm64Block>> retired;
    retired.reserve(MaximumEntries);
    std::shared_ptr<Arena> retiredArena;
    {
        const std::lock_guard lock(cache.mutex);
        for (auto& entry : cache.entries) {
            retired.push_back(std::move(entry.block));
            entry = {};
        }
        retiredArena = std::move(cache.arena);
        cache.stats.entries = 0;
    }
}
} // namespace stone::windows

#include "ArtNativeBridgeSignals.h"
#include "ArtNativeBridge.h"
#include "loader/AndroidLibraryState.h"
#include "signals/AndroidSignalContext.h"
#include "signals/Arm64SignalContext.h"
#include <array>
#include <cerrno>
#include <cstdio>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>

namespace stone::windows {
using namespace android_libraries;

namespace {
constexpr uint32_t SignalInfo = 4, SignalResetHand = 0x80000000;

struct Entry {
    const ElfImage* image;
    LibraryNamespace* scope;
    uintptr_t handler, proxy = 0;
    bool withInfo;
};

struct Registry {
    std::recursive_mutex mutex;
    std::map<std::pair<uintptr_t, bool>, Entry> entries;
    std::array<std::optional<AndroidSignalAction>, 64> actions;
};

Registry& Signals()
{
    static auto* registry = new Registry;
    return *registry;
}

thread_local uint64_t failures = 0;

uint64_t Invoke(const AndroidScalarArguments& args, uintptr_t opaque)
{
    const auto& entry = *reinterpret_cast<const Entry*>(opaque);
    const ScopedNamespace scope(*entry.scope);
    const auto signal = static_cast<int>(args.integers[0]);
    try {
        auto& registry = Signals();
        {
            const std::lock_guard lock(registry.mutex);
            if (signal > 0 && signal <= 64) {
                auto& current = registry.actions[signal - 1];
                if (current && current->handler == entry.handler && (current->flags & SignalResetHand))
                    current = AndroidSignalAction{};
            }
        }
        auto* native = entry.withInfo ? reinterpret_cast<AndroidSignalContext*>(args.integers[2]) : nullptr;
        const auto mask = native ? native->mask : 0;
        if (RunArm64Signal(entry.handler, signal, mask, entry.withInfo))
            return 0;

        struct Frame {
            AndroidSignalInfo info{};
            Arm64SignalContext context{};
        } frame;

        if (entry.withInfo) {
            if (!args.integers[1] || !native)
                throw std::runtime_error("Native bridge signal callback has no signal frame");
            frame.info = *reinterpret_cast<const AndroidSignalInfo*>(args.integers[1]);
            frame.context.mask = mask;
            if (signal == 11 || signal == 7)
                frame.context.fault = frame.info.detail[0];
        }
        const std::array<uint64_t, 3> arguments{static_cast<uint64_t>(signal), reinterpret_cast<uintptr_t>(&frame.info),
                                                reinterpret_cast<uintptr_t>(&frame.context)};
        const auto jni = Arm64JniBridge();
        RunArm64Callback(*entry.image, entry.handler, Arm64ImportAt, AndroidProperty, jni,
                         std::span(arguments).first(entry.withInfo ? 3 : 1),
                         std::span(reinterpret_cast<uint8_t*>(&frame), sizeof(frame)));
        if (entry.withInfo) {
            if (frame.context.pc || frame.context.sp || frame.context.pstate)
                throw std::runtime_error("ARM64 signal handler cannot redirect an x64 interrupted context");
            native->mask = frame.context.mask;
        }
    }
    catch (const std::exception& error) {
        ++failures;
        std::fprintf(stderr, "[native-bridge] signal callback failed: %s\n", error.what());
    }
    return 0;
}
}

int ArtNativeBridgeSigaction(int signal, const AndroidSignalAction* action, AndroidSignalAction* previous)
{
    if (signal <= 0 || signal > 64 || (action && (signal == 9 || signal == 19))) {
        errno = EINVAL;
        return -1;
    }
    // ART's image sigchain must retain first refusal for x64 implicit null
    // checks and suspension faults. Only its user handler is cross-ISA.
    LoadArtImageLibrary("libsigchain.so");
    const auto address = ArtImageLibraryExport("libsigchain.so", "sigaction");
    if (!address) {
        errno = 95;
        return -1;
    }
    using Function = int (*)(int, const AndroidSignalAction*, AndroidSignalAction*);
    const auto function = reinterpret_cast<Function>(MakeNativeAndroidThunk(address, "(ILL)I"));
    auto& registry = Signals();
    const std::lock_guard lock(registry.mutex);
    AndroidSignalAction translated{}, old{};
    if (action) {
        translated = *action;
        if (action->handler > 1) {
            const auto key = std::pair{action->handler, (action->flags & SignalInfo) != 0};
            const ElfImage* image;
            LibraryNamespace* scope;
            {
                const std::lock_guard processLock(Process().mutex);
                image = FindArm64Code(action->handler);
                scope = NamespaceForCode(action->handler);
            }
            if (!image || !scope || !scope->nativeBridge || action->handler % 4) {
                errno = EINVAL;
                return -1;
            }
            auto [found, inserted] =
                registry.entries.try_emplace(key, Entry{image, scope, action->handler, 0, key.second});
            auto& entry = found->second;
            if (!entry.proxy) {
                const std::array<char, 3> parameters{'I', 'L', 'L'};
                try {
                    entry.proxy =
                        ImportAndroidScalars("native-bridge signal:" + std::to_string(action->handler) +
                                                 (entry.withInfo ? ":info" : ":plain"),
                                             reinterpret_cast<uintptr_t>(&entry), Invoke,
                                             {std::span(parameters).first(entry.withInfo ? 3 : 1), 'V', false});
                }
                catch (...) {
                    registry.entries.erase(found);
                    throw;
                }
            }
            translated.handler = entry.proxy;
        }
    }
    const ScopedNamespace nativeScope(Process().runtime);
    const int result = function(signal, action ? &translated : nullptr, previous ? &old : nullptr);
    if (result != 0)
        return result;
    if (action)
        registry.actions[signal - 1] = *action;
    if (previous) {
        for (const auto& [key, entry] : registry.entries)
            if (old.handler == entry.proxy) {
                old.handler = entry.handler;
                break;
            }
        *previous = old;
    }
    return 0;
}

bool TakeArtNativeBridgeSignalAction(int signal, AndroidSignalAction& action)
{
    auto& registry = Signals();
    const std::lock_guard lock(registry.mutex);
    if (signal <= 0 || signal > 64 || !registry.actions[signal - 1])
        return false;
    const auto current = registry.actions[signal - 1];
    if (current->flags & SignalResetHand) {
        const AndroidSignalAction empty{};
        if (ArtNativeBridgeSigaction(signal, &empty, nullptr) != 0)
            return false;
    }
    action = *current;
    return true;
}

uint64_t ArtNativeBridgeSignalFailureGeneration()
{
    return failures;
}
}

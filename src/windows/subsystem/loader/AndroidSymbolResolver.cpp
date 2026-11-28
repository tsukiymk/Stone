#include "loader/AndroidSymbolResolver.h"
#include "../framework/ArtGralloc.h"

namespace stone::windows::android_libraries {
uintptr_t LookupSystemSymbol(const SystemLibrary& library, std::string_view symbol)
{
    auto& state = Process();
    const auto address = LookupHleSystemSymbol(
        library, symbol, {CurrentNamespace().artRuntime, NamespaceTranslated(CurrentNamespace())});
    if (address && NamespaceTranslated(CurrentNamespace()))
        state.arm64ImportNames.try_emplace(address, symbol);
    return address;
}

ElfImage::LinkSymbol DependencySymbol(const Library& lib, std::string_view symbol,
                                      [[maybe_unused]] const ElfImage* imageUnwind,
                                      AndroidElfLinkReport::Binding* binding)
{
    const auto record = [&](ElfImage::LinkSymbol result, std::string_view provider, bool host) {
        if (result && binding) {
            binding->provider = provider;
            binding->hostBridge = host;
        }
        return result;
    };
    // Public NDK handles come from the host bridge. An image dependency such
    // as libjnigraphics -> libhwui -> libnativewindow must not interpose its
    // incompatible window/buffer ABI on a direct libandroid consumer.
    if (lib.systemDependencies.test(SystemLibraryIndex("libandroid.so")) &&
        (symbol.starts_with("ANativeWindow_") || symbol.starts_with("AHardwareBuffer_"))) {
        const auto& android = systemLibraries[SystemLibraryIndex("libandroid.so")];
        return record(LookupSystemSymbol(android, symbol), android.name, true);
    }
    auto systemDependencies = lib.systemDependencies;
    if (auto result = FindDependency(lib, [&](const Library& dependency) {
            systemDependencies |= dependency.systemDependencies;
            if (dependency.scope->imageLog && dependency.name == "liblog.so") {
                if (const auto address = LookupSystemSymbol(systemLibraries[SystemLibraryIndex("liblog.so")], symbol))
                    return record(address, dependency.name, true);
            }
            if (dependency.scope->artRuntime && Process().machine == ElfImage::Machine::X64 &&
                (dependency.name == "libui.so" || dependency.name == "libgui.so") &&
                dependency.image.FindLinkSymbol(symbol)) {
                if (const auto address = ArtGrallocImport(symbol))
                    return record(address, dependency.name, true);
            }
            return record(dependency.image.FindLinkSymbol(symbol), dependency.name, false);
        }))
        return result;
    for (size_t i = 0; i < SystemLibraryCount; ++i) {
        if (!systemDependencies[i])
            continue;
        const auto& library = systemLibraries[i];
        if (const auto address = LookupSystemSymbol(library, symbol))
            return record(address, library.name, true);
        if (imageUnwind && library.name == "libc.so" &&
            (symbol.starts_with("_Unwind_") || symbol == "__libc_current_sigrtmin" ||
             symbol == "__libc_current_sigrtmax" || symbol == "rand_r"))
            if (const auto result = imageUnwind->FindLinkSymbol(symbol, true))
                return record(result, "libc.so:unwind", false);
    }
    return 0;
}

ElfImage::LinkSymbol GlobalSymbol(const LibraryNamespace& scope, std::string_view symbol)
{
    for (const auto* image : scope.globalImages) {
        if (const auto result = image->image.FindLinkSymbol(symbol)) {
            if (scope.artRuntime && Process().machine == ElfImage::Machine::X64 &&
                (image->name == "libui.so" || image->name == "libgui.so")) {
                if (const auto address = ArtGrallocImport(symbol))
                    return ElfImage::LinkSymbol{address};
            }
            return result;
        }
    }
    return 0;
}

}

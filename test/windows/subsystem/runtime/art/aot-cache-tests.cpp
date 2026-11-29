#include "../../support/test-suite.h"
#include "runtime/art/ArtAot.h"
#include "filesystem/AndroidSystemFiles.h"
#include "../../../../../src/windows/host/WindowsPath.h"
#include <windows.h>
#include <fstream>

namespace stone::windows::test::checks {
void CheckArtAotCache()
{
    namespace fs = std::filesystem;
    const auto root = fs::current_path() / ("art-aot-cache-" + std::to_string(GetCurrentProcessId()));

    struct Cleanup {
        fs::path root;

        ~Cleanup()
        {
            std::error_code ignored;
            fs::remove_all(root, ignored);
        }
    } cleanup{root};

    const auto image = root / "image", data = root / "data";
    for (const auto* directory : {"system", "lib64", "bin"})
        fs::create_directories(image / directory);
    fs::create_directories(data);
    const auto save = [](const fs::path& path, const char* value) {
        std::ofstream(path, std::ios::binary) << value;
    };
    save(image / "system/build.prop", "image-a");
    save(image / "lib64/libart.so", "same-isa-art");
    save(image / "bin/dex2oat64", "compiler");
    save(image / "system/core.jar", "boot-dex");
    SetAndroidSystemDirectory(image, data);
    const auto app = ResolveAndroidSystemFile(L"data/app/base.apk");
    const auto select = [&] {
        ConfigureArtAotCache(image, "/system/core.jar");
        const auto cache = ResolveAndroidSystemFile(L"data/dalvik-cache/x86_64");
        fs::create_directories(cache);
        return cache / "data@probe.apk@classes.dex";
    };
    const auto first = select();
    save(first, "image-a-oat");
    STONE_CHECK(AndroidSystemCachedPath(first) == L"data/dalvik-cache/x86_64/data@probe.apk@classes.dex");
    STONE_CHECK(ResolveAndroidSystemFile(L"data/dalvik-cache/x86_64-other") != first.parent_path());
    const auto arm64 = ResolveAndroidSystemFile(L"data/dalvik-cache/arm64/data@probe.apk@classes.dex");
    STONE_CHECK(arm64.parent_path().parent_path() == first.parent_path().parent_path() && arm64 != first);
    bool listed = false;
    for (const auto& [type, name] : ListAndroidSystemDirectory(L"data/dalvik-cache"))
        if (name == L"x86_64" && type == 4)
            listed = true;
    STONE_CHECK(listed);
    STONE_CHECK(ResolveAndroidSystemFile(L"data/app/base.apk") == app);
    const auto boot = ResolveAndroidSystemFile(L"data/dalvik-cache/stone-boot");
    save(image / "system/build.prop", "image-b");
    const auto second = select();
    STONE_CHECK(first != second && !fs::exists(second));
    STONE_CHECK(ResolveAndroidSystemFile(L"data/app/base.apk") == app);
    save(second, "image-b-oat");
    save(image / "system/build.prop", "image-a");
    STONE_CHECK(select() == first && fs::exists(second));
    std::ifstream input(first);
    std::string contents;
    input >> contents;
    STONE_CHECK(contents == "image-a-oat");
    input.close();
    STONE_CHECK(ResolveAndroidSystemFile(L"data/dalvik-cache/stone-boot") == boot);
    save(image / "system/core.jar", "changed-boot-dex");
    STONE_CHECK(select() != first);
    // Compiler children address staging by its physical path without the alias.
    const auto physical = first.lexically_relative(ExtendedWindowsPath(fs::canonical(data))).generic_wstring();
    SetAndroidSystemDirectory(image, data);
    STONE_CHECK(ResolveAndroidSystemFile(L"data/" + physical) == first);
    STONE_CHECK(ResolveAndroidSystemFile(L"data/dalvik-cache/x86_64/data@probe.apk@classes.dex") != first);
    bool rejected = false;
    try {
        SetAndroidArtCacheIdentity("../other-image");
    }
    catch (const std::runtime_error&) {
        rejected = true;
    }
    STONE_CHECK(rejected);
}

}

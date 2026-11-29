#include "ArtNativeBridgeAssets.h"
#include "ArtNativeBridge.h"
#include "ArtJni.h"
#include "loader/AndroidLibraryState.h"
#include <algorithm>
#include <array>
#include <map>
#include <mutex>
#include <stdexcept>

namespace stone::windows {
namespace {
struct Functions {
    void* (*manager)(JNIEnv*, jobject) = nullptr;
    void* (*open)(void*, const char*, int) = nullptr;
    void (*close)(void*) = nullptr;
    int (*read)(void*, void*, size_t) = nullptr;
    int64_t (*seek)(void*, int64_t, int) = nullptr;
    int64_t (*length)(const void*) = nullptr;
    int64_t (*remaining)(const void*) = nullptr;
    const void* (*buffer)(const void*) = nullptr;
    int (*descriptor)(const void*, int64_t*, int64_t*) = nullptr;
    void* (*openDirectory)(void*, const char*) = nullptr;
    void (*closeDirectory)(void*) = nullptr;
    const char* (*nextFile)(void*) = nullptr;
    void (*rewindDirectory)(void*) = nullptr;
    void* (*newConfiguration)() = nullptr;
    void (*deleteConfiguration)(void*) = nullptr;
    void (*configuration)(void*, void*) = nullptr;
    int (*density)(void*) = nullptr;
    int (*width)(void*) = nullptr;
    int (*height)(void*) = nullptr;
};

Functions& Image()
{
    static Functions functions;
    return functions;
}

template <typename Function> Function Export(const char* name, const char* signature)
{
    const auto address = ArtImageLibraryExport("libandroid.so", name);
    if (!address)
        throw std::runtime_error(std::string("Missing image asset export: ") + name);
    return reinterpret_cast<Function>(MakeNativeAndroidThunk(address, signature));
}

jobject Manager(JNIEnv* env, jobject object)
{
    if (!env || !object || ArtJni<&JNINativeInterface_::ExceptionCheck>(env))
        return nullptr;
    const auto type = ArtJni<&JNINativeInterface_::FindClass>(env, "android/content/res/AssetManager");
    if (!type)
        return nullptr;
    const bool valid = ArtJni<&JNINativeInterface_::IsInstanceOf>(env, object, type) == JNI_TRUE;
    ArtJni<&JNINativeInterface_::DeleteLocalRef>(env, type);
    if (!valid)
        throw std::invalid_argument("Native bridge requires an image AssetManager");
    auto* manager = Image().manager(ArtNativeBridgeOriginal(env), object);
    if (!manager || ArtJni<&JNINativeInterface_::ExceptionCheck>(env))
        return nullptr;
    // Java owns the actual image manager. Retain that ownership while its
    // opaque NDK identity remains reachable by translated application code.
    static auto* owners = new std::map<void*, jobject>;
    const std::lock_guard lock(android_libraries::Process().mutex);
    if (!owners->contains(manager)) {
        if (owners->size() >= 4096)
            throw std::runtime_error("Too many native bridge asset managers");
        const auto reference = ArtJni<&JNINativeInterface_::NewGlobalRef>(env, object);
        if (!reference)
            return nullptr;
        try {
            owners->emplace(manager, reference);
        }
        catch (...) {
            ArtJni<&JNINativeInterface_::DeleteGlobalRef>(env, reference);
            throw;
        }
    }
    return reinterpret_cast<jobject>(manager);
}
}

Arm64AssetBridge MakeArtNativeBridgeAssets()
{
    if (!ArtNativeBridgeEnabled())
        return {};
    const std::lock_guard lock(android_libraries::Process().mutex);
    if (!android_libraries::Process().runtime.artRuntime)
        return {}; // Standalone ELF inspection/execution has no image AssetManager.
    auto& image = Image();
    if (!image.manager) {
        // Prepare every ABI adapter before entering the interpreter's asset
        // registry: publication takes the recursive ELF loader mutex.
        LoadArtImageLibrary("libandroid.so");
        Functions functions;
#define ASSET(Member, Name, Signature) functions.Member = Export<decltype(functions.Member)>(Name, Signature)
        ASSET(manager, "AAssetManager_fromJava", "(LL)L");
        ASSET(open, "AAssetManager_open", "(LLI)L");
        ASSET(close, "AAsset_close", "(L)V");
        ASSET(read, "AAsset_read", "(LLJ)I");
        ASSET(seek, "AAsset_seek64", "(LJI)J");
        ASSET(length, "AAsset_getLength64", "(L)J");
        ASSET(remaining, "AAsset_getRemainingLength64", "(L)J");
        ASSET(buffer, "AAsset_getBuffer", "(L)L");
        ASSET(descriptor, "AAsset_openFileDescriptor64", "(LLL)I");
        ASSET(openDirectory, "AAssetManager_openDir", "(LL)L");
        ASSET(closeDirectory, "AAssetDir_close", "(L)V");
        ASSET(nextFile, "AAssetDir_getNextFileName", "(L)L");
        ASSET(rewindDirectory, "AAssetDir_rewind", "(L)V");
        ASSET(newConfiguration, "AConfiguration_new", "()L");
        ASSET(deleteConfiguration, "AConfiguration_delete", "(L)V");
        ASSET(configuration, "AConfiguration_fromAssetManager", "(LL)V");
        ASSET(density, "AConfiguration_getDensity", "(L)I");
        ASSET(width, "AConfiguration_getScreenWidthDp", "(L)I");
        ASSET(height, "AConfiguration_getScreenHeightDp", "(L)I");
#undef ASSET
        image = functions;
    }
    return {Manager,
            +[](jobject manager, const char* path, int mode) {
                return Image().open(manager, path, mode);
            },
            image.close,
            image.read,
            image.seek,
            image.length,
            image.remaining,
            image.buffer,
            image.descriptor,
            +[](jobject manager, Arm64Configuration& output) {
                auto& functions = Image();
                auto* config = functions.newConfiguration();
                if (!config)
                    return false;
                functions.configuration(config, manager);
                output = {functions.density(config), functions.width(config), functions.height(config)};
                functions.deleteConfiguration(config);
                return true;
            },
            +[](jobject manager, const char* path) {
                return Image().openDirectory(manager, path);
            },
            image.closeDirectory,
            image.nextFile,
            image.rewindDirectory};
}

uintptr_t ArtNativeBridgeAssetImport(std::string_view name)
{
    if (!ArtNativeBridgeEnabled())
        return 0;
    constexpr std::string_view names[]{"AAssetManager_fromJava",
                                       "AAssetManager_open",
                                       "AAssetManager_openDir",
                                       "AAsset_close",
                                       "AAsset_read",
                                       "AAsset_seek",
                                       "AAsset_seek64",
                                       "AAsset_getLength",
                                       "AAsset_getLength64",
                                       "AAsset_getRemainingLength",
                                       "AAsset_getRemainingLength64",
                                       "AAsset_getBuffer",
                                       "AAsset_isAllocated",
                                       "AAsset_openFileDescriptor",
                                       "AAsset_openFileDescriptor64",
                                       "AAssetDir_close",
                                       "AAssetDir_getNextFileName",
                                       "AAssetDir_rewind"};
    static const std::array<uint8_t, std::size(names)> tokens{};
    const auto found = std::ranges::find(names, name);
    return found == std::end(names) ? 0 : reinterpret_cast<uintptr_t>(&tokens[found - names]);
}
}

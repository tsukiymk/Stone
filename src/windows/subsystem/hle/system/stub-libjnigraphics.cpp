#include "stub-libjnigraphics.h"
#include "abi/AndroidLibraryImports.h"
#include "abi/TypedAndroidImport.h"
#include "loader/AndroidSystemElf.h"
#include "runtime/art/ArtJni.h"
#include "runtime/art/ArtNativeBridge.h"

#include <algorithm>
#include <mutex>
#include <new>
#include <stdexcept>
#include <vector>

namespace stone::windows {
namespace {
constexpr int Invalid = -1, Exception = -2, NoMemory = -3;

struct Lock {
    jobject bitmap;
    uintptr_t pixels;
    size_t bytes;
};

struct State {
    std::mutex mutex;
    std::vector<Lock> locks;
};

State& Locks()
{
    // Native adapters and TLS cleanup outlive static destructors. Java owns
    // each retained reference until balanced unlock or VM destruction.
    static auto* state = new State;
    return *state;
}

template <class Function> Function ImageFunction(const char* name, const char* signature)
{
    LoadArtImageLibrary("libjnigraphics.so");
    const auto address = ArtImageLibraryExport("libjnigraphics.so", name);
    if (!address)
        throw std::runtime_error(std::string("Missing image Bitmap NDK export: ") + name);
    return reinterpret_cast<Function>(MakeNativeAndroidThunk(address, signature));
}

int Validate(JNIEnv* env, jobject bitmap)
{
    if (!env || !bitmap)
        return Invalid;
    if (ArtJni<&JNINativeInterface_::ExceptionCheck>(env))
        return Exception;
    const auto type = ArtJni<&JNINativeInterface_::FindClass>(env, "android/graphics/Bitmap");
    if (!type)
        return Exception;
    const auto valid = ArtJni<&JNINativeInterface_::IsInstanceOf>(env, bitmap, type);
    ArtJni<&JNINativeInterface_::DeleteLocalRef>(env, type);
    return valid ? 0 : Invalid;
}

int Info(JNIEnv* env, jobject bitmap, AndroidBitmapInfo* output)
{
    if (!output)
        return Invalid;
    if (const auto status = Validate(env, bitmap))
        return status;
    const auto call = ImageFunction<int (*)(JNIEnv*, jobject, AndroidBitmapInfo*)>("AndroidBitmap_getInfo", "(LLL)I");
    return call(ArtNativeBridgeOriginal(env), bitmap, output);
}

int Unlock(JNIEnv* env, jobject bitmap)
{
    if (const auto status = Validate(env, bitmap))
        return status;
    auto& state = Locks();
    const auto call = ImageFunction<int (*)(JNIEnv*, jobject)>("AndroidBitmap_unlockPixels", "(LL)I");
    auto* original = ArtNativeBridgeOriginal(env);
    // Prepare adapters before taking the pixel registry lock. Image loading
    // and adapter publication use the loader mutex, including during OnLoad.
    const auto same = reinterpret_cast<jboolean (*)(JNIEnv*, jobject, jobject)>(
        MakeNativeAndroidThunk(reinterpret_cast<uintptr_t>(original->functions->IsSameObject), "(LLL)Z"));
    jobject reference = nullptr;
    int status;
    {
        const std::lock_guard guard(state.mutex);
        const auto found = std::ranges::find_if(state.locks, [&](const Lock& lock) {
            return same(original, bitmap, lock.bitmap) == JNI_TRUE;
        });
        if (found == state.locks.end())
            return Invalid;
        status = call(original, bitmap);
        if (!status) {
            reference = found->bitmap;
            state.locks.erase(found);
        }
    }
    if (reference)
        ArtJni<&JNINativeInterface_::DeleteGlobalRef>(env, reference);
    return status;
}

int LockPixels(JNIEnv* env, jobject bitmap, void** output)
{
    if (!output)
        return Invalid;
    AndroidBitmapInfo info{};
    if (const auto status = Info(env, bitmap, &info))
        return status;
    const uint64_t bytes = uint64_t{info.stride} * info.height;
    if (!info.width || !info.height || !info.stride || !bytes || bytes > 512ull * 1024 * 1024 ||
        (info.flags & (1u << 31)))
        return Invalid;
    const auto call = ImageFunction<int (*)(JNIEnv*, jobject, void**)>("AndroidBitmap_lockPixels", "(LLL)I");
    const auto undo = ImageFunction<int (*)(JNIEnv*, jobject)>("AndroidBitmap_unlockPixels", "(LL)I");

    struct Reference {
        JNIEnv* env;
        jobject value;

        ~Reference()
        {
            if (value)
                ArtJni<&JNINativeInterface_::DeleteGlobalRef>(env, value);
        }
    } reference{env, ArtJni<&JNINativeInterface_::NewGlobalRef>(env, bitmap)};

    if (!reference.value)
        return Exception;
    auto& state = Locks();
    const std::lock_guard guard(state.mutex);
    if (state.locks.size() >= 4096)
        return NoMemory;
    void* pixels = nullptr;
    const auto status = call(ArtNativeBridgeOriginal(env), bitmap, &pixels);
    if (status)
        return status;
    if (!pixels) {
        undo(ArtNativeBridgeOriginal(env), bitmap);
        return Invalid;
    }
    try {
        state.locks.push_back({reference.value, reinterpret_cast<uintptr_t>(pixels), static_cast<size_t>(bytes)});
    }
    catch (const std::bad_alloc&) {
        undo(ArtNativeBridgeOriginal(env), bitmap);
        return NoMemory;
    }
    reference.value = nullptr;
    *output = pixels;
    return 0;
}
}

bool AndroidBitmapBridgeAvailable()
{
    return ArtNativeBridgeEnabled() && IsArm64LibraryContext();
}

uintptr_t AndroidBitmapImport(std::string_view name, bool hostAbi)
{
    if (!AndroidBitmapBridgeAvailable())
        return 0;
    const auto bind = [name, hostAbi]<class Function>(Function function) {
        const auto address = reinterpret_cast<uintptr_t>(function);
        return hostAbi ? address : ImportAndroidScalars<Function>(name, address);
    };
    if (name == "AndroidBitmap_getInfo")
        return bind(&Info);
    if (name == "AndroidBitmap_lockPixels")
        return bind(&LockPixels);
    if (name == "AndroidBitmap_unlockPixels")
        return bind(&Unlock);
    return 0;
}

uint8_t* LockedAndroidBitmapData(uintptr_t address, unsigned bytes)
{
    if (!ArtNativeBridgeEnabled())
        return nullptr;
    auto& state = Locks();
    const std::lock_guard guard(state.mutex);
    for (const auto& lock : state.locks)
        if (address >= lock.pixels && address - lock.pixels < lock.bytes &&
            bytes <= lock.bytes - (address - lock.pixels))
            return reinterpret_cast<uint8_t*>(address);
    return nullptr;
}

void ForgetAndroidBitmapBridge()
{
    auto& state = Locks();
    const std::lock_guard guard(state.mutex);
    state.locks.clear();
}
}

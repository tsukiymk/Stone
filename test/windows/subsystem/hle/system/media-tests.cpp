#include "../../support/test-suite.h"

#include "abi/AndroidLibraryImports.h"
#include "hle/system/stub-libc.h"
#include "hle/system/stub-libOpenSLES.h"
#include "hle/system/stub-libmediandk-format.h"
#include "hle/system/stub-libmediandk-image-reader.h"
#include "hle/system/stub-libsqlite.h"
#include "hle/system/stub-libz.h"
#include "cpu/arm64/Arm64Initializer.h"
#include "loader/AndroidLibraryState.h"
#include "memory/GuestHeap.h"
#include <sqlite3.h>

#include <array>
#include <iostream>

namespace stone::windows::test {
namespace {
void CheckOpenSlEffectInterfaces()
{
    android_libraries::LibraryNamespace translated;
    translated.machine = ElfImage::Machine::Arm64;
    const android_libraries::ScopedNamespace context(translated);
    const auto iid = [](std::string_view symbol) {
        uintptr_t value = 0;
        STONE_CHECK(ReadArm64GuestAllocation(Libopensles(symbol), &value, sizeof(value)) && value);
        return value;
    };
    const auto effect = iid("SL_IID_EFFECTSEND"), reverb = iid("SL_IID_ENVIRONMENTALREVERB");
    const std::array<uint8_t, 16> effectBytes{0x00, 0xd2, 0xe7, 0x56, 0xd4, 0xdd, 0xdb, 0x11,
                                              0xfb, 0xae, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b};
    const std::array<uint8_t, 16> reverbBytes{0xf0, 0xd5, 0xe5, 0xc2, 0xbd, 0x94, 0x63, 0x47,
                                              0xac, 0x9c, 0x4e, 0x23, 0x4d, 0x06, 0x83, 0x9e};
    std::array<uint8_t, 16> actual{};
    STONE_CHECK(ReadArm64GuestAllocation(effect, actual.data(), actual.size()) && actual == effectBytes);
    STONE_CHECK(ReadArm64GuestAllocation(reverb, actual.data(), actual.size()) && actual == reverbBytes);

    struct Parameters {
        uintptr_t result, requested;
        uint32_t required;
        std::array<uint32_t, 2> queue;
        std::array<uint32_t, 7> pcm;
        std::array<uintptr_t, 2> mixLocator, source;
        uintptr_t sink;
    } data{};

    const auto address = [](const void* pointer) {
        return reinterpret_cast<uintptr_t>(pointer);
    };
    const auto call = [&](std::string_view name, const std::array<uint64_t, 8>& args) {
        return CallArm64OpenSl(name, args, [&](uintptr_t pointer, unsigned size, bool write) {
            const auto offset = pointer - address(&data);
            if (offset < sizeof(data) && size <= sizeof(data) - offset)
                return reinterpret_cast<uint8_t*>(pointer);
            auto* bytes = Arm64GuestHeap().At(pointer, size);
            STONE_CHECK(bytes && !write);
            return bytes;
        });
    };
    const auto output = address(&data.result);
    STONE_CHECK(call("slCreateEngine", {output}) == 0 && data.result);
    const auto engine = data.result;
    STONE_CHECK(call("OpenSLES.Realize", {engine}) == 0);
    STONE_CHECK(call("OpenSLES.GetInterface", {engine, iid("SL_IID_ENGINE"), output}) == 0 && data.result);
    const auto engineInterface = data.result;
    data.requested = reverb;
    data.required = 1;
    const std::array<uint64_t, 8> mixArgs{engineInterface, output, 1, address(&data.requested),
                                          address(&data.required)};
    STONE_CHECK(call("OpenSLES.CreateOutputMix", mixArgs) == 12 && !data.result);
    data.required = 0;
    STONE_CHECK(call("OpenSLES.CreateOutputMix", mixArgs) == 0 && data.result);
    const auto mix = data.result;
    STONE_CHECK(call("OpenSLES.Realize", {mix}) == 0);
    STONE_CHECK(call("OpenSLES.GetInterface", {mix, reverb, output}) == 12 && !data.result);

    data.queue = {6, 1}; // One buffer, mono PCM16 at 44.1 kHz.
    data.pcm = {2, 1, 44100000, 16, 16, 4, 2};
    data.source = {address(&data.queue), address(&data.pcm)};
    data.mixLocator = {4, mix};
    data.sink = address(&data.mixLocator);
    data.requested = effect;
    data.required = 1;
    const std::array<uint64_t, 8> playerArgs{engineInterface,        output, address(&data.source),
                                             address(&data.sink),    1,      address(&data.requested),
                                             address(&data.required)};
    STONE_CHECK(call("OpenSLES.CreateAudioPlayer", playerArgs) == 12 && !data.result);
    data.required = 0;
    STONE_CHECK(call("OpenSLES.CreateAudioPlayer", playerArgs) == 0 && data.result);
    const auto player = data.result;
    STONE_CHECK(call("OpenSLES.GetInterface", {player, effect, output}) == 12 && !data.result);
    for (const auto object : {player, mix, engine})
        STONE_CHECK(call("OpenSLES.Destroy", {object}) == 0);
}

void CheckMediaFormat()
{
    const auto create = Guest<void* (*)()>(AndroidMediaImport("AMediaFormat_new"), "()L");
    const auto destroy = Guest<void (*)(void*)>(AndroidMediaImport("AMediaFormat_delete"), "(L)V");
    const auto set =
        Guest<void (*)(void*, const char*, int32_t)>(AndroidMediaImport("AMediaFormat_setInt32"), "(LLI)V");
    const auto get =
        Guest<bool (*)(void*, const char*, int32_t*)>(AndroidMediaImport("AMediaFormat_getInt32"), "(LLL)Z");
    const auto format = create();
    STONE_CHECK(format);
    set(format, "width", 1920);
    int32_t width = 0;
    const auto found = get(format, "width", &width);
    const auto absent = get(format, "height", &width);
    destroy(format);
    STONE_CHECK(found && !absent && width == 1920);
}

void CheckImageReader()
{
    const auto create = Guest<int (*)(int, int, int, int, void**)>(AndroidMediaImport("AImageReader_new"), "(IIIIL)I");
    const auto next = Guest<int (*)(void*, void**)>(AndroidMediaImport("AImageReader_acquireNextImage"), "(LL)I");
    const auto destroy = Guest<void (*)(void*)>(AndroidMediaImport("AImageReader_delete"), "(L)V");
    void* reader = nullptr;
    STONE_CHECK(create(0, 8, 1, 2, &reader) == -10004 && !reader);
    STONE_CHECK(create(8, 8, 1, 2, &reader) == 0 && reader);
    void* image = nullptr;
    const int result = next(reader, &image);
    STONE_CHECK(result == -30001 && !image);
    const auto getWindow = Guest<int (*)(void*, void**)>(AndroidMediaImport("AImageReader_getWindow"), "(LL)I");
    const auto dimension = Guest<int (*)(void*)>(Libandroid("ANativeWindow_getWidth"), "(L)I");
    const auto geometry =
        Guest<int (*)(void*, int, int, int)>(Libandroid("ANativeWindow_setBuffersGeometry"), "(LIII)I");
    const auto lock = Guest<int (*)(void*, AndroidNativeWindowBuffer*, AndroidWindowRect*)>(
        Libandroid("ANativeWindow_lock"), "(LLL)I");
    const auto post = Guest<int (*)(void*)>(Libandroid("ANativeWindow_unlockAndPost"), "(L)I");
    const auto hardware = Guest<int (*)(void*, void**)>(AndroidMediaImport("AImage_getHardwareBuffer"), "(LL)I");
    const auto lockBuffer =
        Guest<int (*)(void*, uint64_t, int, const void*, void**)>(Libandroid("AHardwareBuffer_lock"), "(LJILL)I");
    const auto unlockBuffer = Guest<int (*)(void*, int*)>(Libandroid("AHardwareBuffer_unlock"), "(LL)I");
    const auto deleteImage = Guest<void (*)(void*)>(AndroidMediaImport("AImage_delete"), "(L)V");
    void* window = nullptr;
    STONE_CHECK(getWindow(reader, &window) == 0 && window && dimension(window) == 8);
    STONE_CHECK(geometry(window, 0, 0, 0) == 0 && geometry(window, 4, 8, 1) == -22);
    AndroidNativeWindowBuffer pixels{};
    STONE_CHECK(lock(window, &pixels, nullptr) == 0 && pixels.width == 8 && pixels.height == 8 && pixels.stride >= 8 &&
                pixels.format == 1 && pixels.bits);
    auto* rgba = static_cast<uint8_t*>(pixels.bits);
    rgba[0] = 0x12;
    rgba[1] = 0x34;
    rgba[2] = 0x56;
    rgba[3] = 0xff;
    STONE_CHECK(post(window) == 0 && next(reader, &image) == 0 && image);
    void* storage = nullptr;
    void* address = nullptr;
    STONE_CHECK(hardware(image, &storage) == 0 && storage && lockBuffer(storage, 3, -1, nullptr, &address) == 0 &&
                address);
    const auto* bytes = static_cast<const uint8_t*>(address);
    STONE_CHECK(bytes[0] == 0x12 && bytes[1] == 0x34 && bytes[2] == 0x56 && bytes[3] == 0xff);
    STONE_CHECK(unlockBuffer(storage, nullptr) == 0);
    deleteImage(image);
    destroy(reader);
}
}

void TestMedia(Suite& suite)
{
    suite.Run("libaaudio-callback-free-streams-fail-explicitly", [] {
        const auto create = Guest<int (*)(void**)>(AndroidAudioImport("AAudio_createStreamBuilder"), "(L)I");
        const auto open = Guest<int (*)(void*, void**)>(AndroidAudioImport("AAudioStreamBuilder_openStream"), "(LL)I");
        const auto destroy = Guest<int (*)(void*)>(AndroidAudioImport("AAudioStreamBuilder_delete"), "(L)I");
        void* builder = nullptr;
        STONE_CHECK(create(&builder) == 0 && builder);
        void* stream = builder;
        const int result = open(builder, &stream);
        STONE_CHECK(destroy(builder) == 0);
        STONE_CHECK(result == -890 && stream == nullptr);
    });
    suite.Run("libaaudio-actual-shared-stream-performance-capability", [] {
        const auto create = Guest<int (*)(void**)>(AndroidAudioImport("AAudio_createStreamBuilder"), "(L)I");
        const auto callback = Guest<void (*)(void*, uintptr_t, void*)>(
            AndroidAudioImport("AAudioStreamBuilder_setDataCallback"), "(LJL)V");
        const auto hint =
            Guest<void (*)(void*, int)>(AndroidAudioImport("AAudioStreamBuilder_setPerformanceMode"), "(LI)V");
        const auto open = Guest<int (*)(void*, void**)>(AndroidAudioImport("AAudioStreamBuilder_openStream"), "(LL)I");
        const auto remove = Guest<int (*)(void*)>(AndroidAudioImport("AAudioStreamBuilder_delete"), "(L)I");
        const auto close = Guest<int (*)(void*)>(AndroidAudioImport("AAudioStream_close"), "(L)I");
        const auto mode = Guest<int (*)(void*)>(AndroidAudioImport("AAudioStream_getPerformanceMode"), "(L)I");
        const auto mmap = Guest<bool (*)(void*)>(AndroidAudioImport("AAudioStream_isMMapUsed"), "(L)Z");
        void* builder = nullptr;
        STONE_CHECK(create(&builder) == 0);
        // The stream is never started. No callback or audible output is used.
        const auto silent = +[](void*, void*, void*, int) -> int {
            return 1;
        };
        callback(builder, reinterpret_cast<uintptr_t>(silent), nullptr);
        hint(builder, 12);
        void* stream = nullptr;
        const int result = open(builder, &stream);
        STONE_CHECK(remove(builder) == 0);
        if (result == -889) {
            std::cout << "SKIP actual AAudio capability query: no Windows output endpoint\n";
            return;
        }
        STONE_CHECK(result == 0 && stream);
        const bool truthful = mode(stream) == 10 && !mmap(stream);
        STONE_CHECK(close(stream) == 0 && truthful);
    });
    suite.Run("libopensles-native-x86-64-fallback", [] {
        const auto create = Guest<uint32_t (*)(void**, uint32_t, const void*, uint32_t, const void*, const void*)>(
            Libopensles("slCreateEngine"), "(LILILL)I");
        void* engine = nullptr;
        STONE_CHECK(create(&engine, 0, nullptr, 0, nullptr, nullptr) == 12); // SL_RESULT_FEATURE_UNSUPPORTED.
        STONE_CHECK(engine == nullptr && Libopensles("SL_IID_ENGINE"));
    });
    suite.Run("libopensles-arm64-effect-identities-and-unsupported-requests", CheckOpenSlEffectInterfaces);
    suite.Run("libmediandk-media-format-round-trip", CheckMediaFormat);
    suite.Run("libmediandk-codec-capability", [] {
        const auto decoder =
            Guest<void* (*)(const char*)>(AndroidMediaImport("AMediaCodec_createDecoderByType"), "(L)L");
        const auto encoder =
            Guest<void* (*)(const char*)>(AndroidMediaImport("AMediaCodec_createEncoderByType"), "(L)L");
        STONE_CHECK(decoder("video/avc") == nullptr);
        STONE_CHECK(encoder("application/stone-unknown") == nullptr);
    });
    suite.Run("libmediandk-image-reader-software-window-pixel-round-trip", CheckImageReader);
    suite.Run("libsqlite-image-required-and-win32-vfs-registration-contract", [] {
        sqlite3_vfs local{};
        STONE_CHECK(WindowsSqliteVfs(&local) == &local);
        STONE_CHECK(std::string_view(local.zName) == "stone-win32");
        STONE_CHECK(local.iVersion == 2 && local.szOsFile >= sizeof(sqlite3_file) && !local.pNext);
        STONE_CHECK(local.xOpen && local.xAccess && local.xFullPathname && local.xCurrentTimeInt64);
        STONE_CHECK(NativeSystemElfExport("libsqlite.so", "sqlite3_open") == 0);
        const auto random =
            Guest<int (*)(sqlite3_vfs*, int, char*)>(reinterpret_cast<uintptr_t>(local.xRandomness), "(LIL)I");
        std::array<char, 16> bytes{};
        STONE_CHECK(random(&local, static_cast<int>(bytes.size()), bytes.data()) == bytes.size());
    });
    suite.Run("libz-image-required-and-arm64-error-before-native-dispatch", [] {
        STONE_CHECK(Libz("crc32") == 0);
        constexpr std::array<uint64_t, 8> args{};
        const auto result = CallArm64Zlib("inflate", args, {}, {});
        STONE_CHECK(static_cast<int32_t>(result) == -2); // Z_STREAM_ERROR.
    });
}
}

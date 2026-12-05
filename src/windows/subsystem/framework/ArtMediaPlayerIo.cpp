#include "ArtMediaPlayerIo.h"
#include "ArtSurfaces.h"
#include "ArtGralloc.h"
#include "../abi/Arm64ExecutionBridge.h"
#include "../hle/system/stub-libandroid.h"
#include "../hle/system/stub-libc.h"
#include "../hle/system/stub-libmediandk-image-reader.h"
#include "../runtime/art/ArtJni.h"
#include <mfapi.h>
#include <mfidl.h>
#include <wrl/implements.h>
#include <io.h>
#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <stdexcept>

namespace stone::windows {
ArtMediaPlayerThreadEnv::ArtMediaPlayerThreadEnv(JavaVM* imageVm) : vm_(imageVm)
{
    if (!vm_)
        return;
    using Get = jint (*)(JavaVM*, void**, jint);
    const auto getEnv =
        reinterpret_cast<Get>(MakeNativeAndroidThunk(reinterpret_cast<uintptr_t>(vm_->functions->GetEnv), "(LLI)I"));
    void* raw = nullptr;
    const auto result = getEnv(vm_, &raw, JNI_VERSION_1_6);
    if (result == JNI_EDETACHED) {
        using Attach = jint (*)(JavaVM*, void**, void*);
        const auto attach = reinterpret_cast<Attach>(
            MakeNativeAndroidThunk(reinterpret_cast<uintptr_t>(vm_->functions->AttachCurrentThreadAsDaemon), "(LLL)I"));
        attached_ = attach(vm_, &raw, nullptr) == JNI_OK;
        if (!attached_)
            return;
    }
    else if (result != JNI_OK)
        return;
    env_ = static_cast<JNIEnv*>(raw);
}

ArtMediaPlayerThreadEnv::~ArtMediaPlayerThreadEnv()
{
    if (attached_) {
        using Detach = jint (*)(JavaVM*);
        reinterpret_cast<Detach>(
            MakeNativeAndroidThunk(reinterpret_cast<uintptr_t>(vm_->functions->DetachCurrentThread), "(L)I"))(vm_);
    }
}

namespace {
using namespace Microsoft::WRL;

struct MediaSource {
    virtual ~MediaSource() = default;
    virtual HRESULT Size(int64_t& bytes) = 0;
    virtual HRESULT ReadAt(int64_t offset, BYTE* destination, ULONG count, ULONG& actual) = 0;
};

// A separate cursor for each reader preserves the caller's fd position and
// confines all Media Foundation seeks to its Android AssetFileDescriptor range.
class MediaStream final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IStream> {
public:
    MediaStream(std::shared_ptr<MediaSource> source, int64_t length) : source_(std::move(source)), length_(length)
    {
    }

    STDMETHODIMP Read(void* data, ULONG count, ULONG* received) override
    {
        if (received)
            *received = 0;
        if (!data && count)
            return STG_E_INVALIDPOINTER;
        const std::lock_guard lock(mutex_);
        const ULONG wanted = static_cast<ULONG>(std::min<int64_t>(count, std::max<int64_t>(0, length_ - position_)));
        ULONG total = 0;
        while (total < wanted) {
            ULONG actual = 0;
            const auto chunk = std::min<ULONG>(wanted - total, 65536);
            const auto result = source_->ReadAt(position_, static_cast<BYTE*>(data) + total, chunk, actual);
            if (FAILED(result))
                return result;
            if (!actual || actual > chunk)
                return STG_E_READFAULT;
            position_ += actual;
            total += actual;
            if (received)
                *received = total;
        }
        return total == count ? S_OK : S_FALSE;
    }

    STDMETHODIMP Seek(LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER* result) override
    {
        const std::lock_guard lock(mutex_);
        if (origin > STREAM_SEEK_END)
            return STG_E_INVALIDFUNCTION;
        const auto base = origin == STREAM_SEEK_SET ? 0 : origin == STREAM_SEEK_CUR ? position_ : length_;
        if (move.QuadPart < -base || move.QuadPart > INT64_MAX - base)
            return STG_E_SEEKERROR;
        position_ = base + move.QuadPart;
        if (result)
            result->QuadPart = position_;
        return S_OK;
    }

    STDMETHODIMP Stat(STATSTG* out, DWORD) override
    {
        if (!out)
            return E_POINTER;
        *out = {};
        out->type = STGTY_STREAM;
        out->grfMode = STGM_READ;
        out->cbSize.QuadPart = length_;
        return S_OK;
    }

    STDMETHODIMP Clone(IStream** out) override
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        const std::lock_guard lock(mutex_);
        auto clone = Make<MediaStream>(source_, length_);
        if (!clone)
            return E_OUTOFMEMORY;
        clone->position_ = position_;
        return clone.CopyTo(out);
    }

    STDMETHODIMP Write(const void*, ULONG, ULONG*) override
    {
        return STG_E_ACCESSDENIED;
    }

    STDMETHODIMP SetSize(ULARGE_INTEGER) override
    {
        return STG_E_ACCESSDENIED;
    }

    STDMETHODIMP CopyTo(IStream*, ULARGE_INTEGER, ULARGE_INTEGER*, ULARGE_INTEGER*) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP Commit(DWORD) override
    {
        return STG_E_ACCESSDENIED;
    }

    STDMETHODIMP Revert() override
    {
        return STG_E_INVALIDFUNCTION;
    }

    STDMETHODIMP LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override
    {
        return STG_E_INVALIDFUNCTION;
    }

    STDMETHODIMP UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override
    {
        return STG_E_INVALIDFUNCTION;
    }

private:
    std::shared_ptr<MediaSource> source_;
    const int64_t length_;
    std::mutex mutex_;
    int64_t position_ = 0;
};

MediaPlayerSourceFactory Factory(std::shared_ptr<MediaSource> source)
{
    return [source = std::move(source)](IMFByteStream** out) -> HRESULT {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        int64_t length = 0;
        const auto status = source->Size(length);
        if (FAILED(status))
            return status;
        if (length <= 0)
            return STG_E_READFAULT;
        const auto stream = Make<MediaStream>(source, length);
        return stream ? MFCreateMFByteStreamOnStream(stream.Get(), out) : E_OUTOFMEMORY;
    };
}

struct FileSource final : MediaSource {
    ~FileSource() override
    {
        if (mapping)
            CloseHandle(mapping);
    }

    HRESULT Size(int64_t& bytes) override
    {
        bytes = length;
        return S_OK;
    }

    HRESULT ReadAt(int64_t offset, BYTE* destination, ULONG count, ULONG& actual) override
    {
        const auto absolute = static_cast<uint64_t>(start + offset);
        const auto aligned = absolute - absolute % granularity;
        const auto prefix = static_cast<size_t>(absolute - aligned);
        const auto view = static_cast<const BYTE*>(MapViewOfFile(
            mapping, FILE_MAP_READ, static_cast<DWORD>(aligned >> 32), static_cast<DWORD>(aligned), prefix + count));
        if (!view)
            return HRESULT_FROM_WIN32(GetLastError());
        std::memcpy(destination, view + prefix, count);
        UnmapViewOfFile(view);
        actual = count;
        return S_OK;
    }

    HANDLE mapping = nullptr;
    int64_t start = 0, length = 0;
    DWORD granularity = 0;
};

bool ClearWorkerException(JNIEnv* env)
{
    if (!ArtJni<&JNINativeInterface_::ExceptionCheck>(env))
        return false;
    if (GetEnvironmentVariableW(L"STONE_TRACE_MEDIA_PLAYER", nullptr, 0))
        ArtJni<&JNINativeInterface_::ExceptionDescribe>(env);
    ArtJni<&JNINativeInterface_::ExceptionClear>(env);
    return true;
}

struct NetworkSource final : MediaSource {
    JavaVM* vm = nullptr;
    jobject remote = nullptr;
    jmethodID size = nullptr, read = nullptr, close = nullptr;

    ~NetworkSource() override
    {
        if (!remote)
            return;
        ArtMediaPlayerThreadEnv thread(vm);
        if (auto* env = thread.get()) {
            const auto pending = ArtJni<&JNINativeInterface_::ExceptionOccurred>(env);
            if (pending)
                ArtJni<&JNINativeInterface_::ExceptionClear>(env);
            ArtJni<&JNINativeInterface_::CallVoidMethodA>(env, remote, close, nullptr);
            ClearWorkerException(env);
            ArtJni<&JNINativeInterface_::DeleteGlobalRef>(env, remote);
            if (pending) {
                ArtJni<&JNINativeInterface_::Throw>(env, pending);
                ArtJni<&JNINativeInterface_::DeleteLocalRef>(env, pending);
            }
        }
    }

    HRESULT Size(int64_t& length) override
    {
        ArtMediaPlayerThreadEnv thread(vm);
        auto* env = thread.get();
        if (!env)
            return E_FAIL;
        length = ArtJni<&JNINativeInterface_::CallLongMethodA>(env, remote, size, nullptr);
        return ClearWorkerException(env) || length < 0 ? STG_E_READFAULT : S_OK;
    }

    HRESULT ReadAt(int64_t offset, BYTE* destination, ULONG count, ULONG& actual) override
    {
        ArtMediaPlayerThreadEnv thread(vm);
        auto* env = thread.get();
        if (!env)
            return E_FAIL;
        auto array = ArtJni<&JNINativeInterface_::NewByteArray>(env, static_cast<jsize>(count));
        if (ClearWorkerException(env) || !array)
            return E_OUTOFMEMORY;
        const jvalue args[]{jvalue{.j = offset}, jvalue{.l = array}};
        const jint bytes = ArtJni<&JNINativeInterface_::CallIntMethodA>(env, remote, read, args);
        bool failed = ClearWorkerException(env) || bytes < 0 || static_cast<ULONG>(bytes) > count;
        if (!failed && bytes > 0) {
            ArtJni<&JNINativeInterface_::GetByteArrayRegion>(env, array, 0, bytes,
                                                             reinterpret_cast<jbyte*>(destination));
            failed = ClearWorkerException(env);
        }
        ArtJni<&JNINativeInterface_::DeleteLocalRef>(env, array);
        if (failed)
            return STG_E_READFAULT;
        actual = static_cast<ULONG>(bytes);
        return S_OK;
    }
};
}

MediaPlayerSourceFactory MakeArtMediaPlayerFdSource(int fd, int64_t offset, int64_t length)
{
    if (fd < 0 || offset < 0 || length <= 0)
        throw std::invalid_argument("Invalid media file descriptor range");
    auto file = std::make_shared<FileSource>();
    const int copy = DuplicateAndroidFileFd(fd, true);
    if (copy < 0)
        throw std::invalid_argument("Invalid media file descriptor");
    const auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(copy));
    LARGE_INTEGER size{};
    if (GetFileType(handle) == FILE_TYPE_DISK && GetFileSizeEx(handle, &size) && offset < size.QuadPart)
        file->mapping = CreateFileMappingW(handle, nullptr, PAGE_READONLY, 0, 0, nullptr);
    CloseAndroidFd(copy);
    if (!file->mapping)
        throw std::runtime_error("Media source must be a readable, nonempty regular file");
    file->start = offset;
    file->length = std::min<int64_t>(length, size.QuadPart - offset);
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    file->granularity = system.dwAllocationGranularity;
    return Factory(std::move(file));
}

MediaPlayerSourceFactory MakeArtMediaPlayerUrlSource(JNIEnv* env, jstring url, jobjectArray keys, jobjectArray values)
{
    const auto type = ArtJni<&JNINativeInterface_::FindClass>(env, "com/trebledot/stone/runtime/ArtMediaPlayerHttp");
    if (!type)
        throw std::runtime_error("Media HTTP source class is unavailable");
    auto source = std::make_shared<NetworkSource>();
    const auto ctor = ArtJni<&JNINativeInterface_::GetMethodID>(
        env, type, "<init>", "(Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;)V");
    if (!ctor)
        throw std::runtime_error("Media HTTP source constructor is unavailable");
    source->size = ArtJni<&JNINativeInterface_::GetMethodID>(env, type, "size", "()J");
    source->read = ArtJni<&JNINativeInterface_::GetMethodID>(env, type, "readAt", "(J[B)I");
    source->close = ArtJni<&JNINativeInterface_::GetMethodID>(env, type, "close", "()V");
    if (!source->size || !source->read || !source->close ||
        ArtJni<&JNINativeInterface_::GetJavaVM>(env, &source->vm) != JNI_OK)
        throw std::runtime_error("Media HTTP source methods are unavailable");
    const jvalue args[]{jvalue{.l = url}, jvalue{.l = keys}, jvalue{.l = values}};
    const auto remote = ArtJni<&JNINativeInterface_::NewObjectA>(env, type, ctor, args);
    if (remote)
        source->remote = ArtJni<&JNINativeInterface_::NewGlobalRef>(env, remote);
    if (!source->remote)
        throw std::runtime_error("Cannot create media HTTP source");
    return Factory(std::move(source));
}

std::function<HRESULT(int, int, std::span<const uint8_t>)> MakeArtMediaPlayerSurface(JNIEnv* env, jobject surface)
{
    if (!surface)
        return {};
    const auto type = ArtJni<&JNINativeInterface_::GetObjectClass>(env, surface);
    const auto field = type ? ArtJni<&JNINativeInterface_::GetFieldID>(env, type, "mNativeObject", "J") : nullptr;
    if (!field)
        throw std::invalid_argument("Invalid MediaPlayer Surface");
    const auto token = static_cast<uintptr_t>(ArtJni<&JNINativeInterface_::GetLongField>(env, surface, field));
    auto queue = ArtSoftwareSurfaceQueue(token);
    JavaVM* vm = nullptr;
    if (ArtJni<&JNINativeInterface_::GetJavaVM>(env, &vm) != JNI_OK)
        throw std::runtime_error("Cannot resolve MediaPlayer Surface VM");
    if (!queue) {
        auto* window = reinterpret_cast<NativeWindow*>(ArtSurfaceFromJava(env, surface));
        if (!window)
            throw std::invalid_argument("Invalid image MediaPlayer Surface");
        auto owner = std::shared_ptr<NativeWindow>(window, &ReleaseWindow);
        // A stopped UI consumer must not trap MediaPlayer.release() in dequeue.
        if (!IsArtImageWindow(window) || SetArtImageWindowDequeueTimeout(window, 500000000) != 0)
            throw std::invalid_argument("MediaPlayer image Surface requires bounded dequeue");
        return [owner = std::move(owner), vm](int width, int height, std::span<const uint8_t> bgra) -> HRESULT {
            if (width <= 0 || height <= 0 || uint64_t(width) * height > 16777216 ||
                bgra.size() != uint64_t(width) * height * 4)
                return E_INVALIDARG;
            ArtMediaPlayerThreadEnv thread(vm);
            if (!thread.get() || SetWindowGeometry(owner.get(), width, height, Rgba8888) != 0)
                return E_FAIL;
            AndroidNativeWindowBuffer buffer{};
            if (LockWindow(owner.get(), &buffer, nullptr) != 0)
                return E_FAIL;
            const bool valid = buffer.bits && buffer.format == Rgba8888 && buffer.width == width &&
                               buffer.height == height && buffer.stride >= width;
            if (valid) {
                for (int row = 0; row < height; ++row) {
                    const auto* src = bgra.data() + size_t(row) * width * 4;
                    auto* dst = static_cast<uint8_t*>(buffer.bits) + size_t(row) * buffer.stride * 4;
                    for (int x = 0; x < width; ++x, src += 4, dst += 4) {
                        dst[0] = src[2];
                        dst[1] = src[1];
                        dst[2] = src[0];
                        dst[3] = 255;
                    }
                }
            }
            const auto posted = UnlockAndPostWindow(owner.get());
            return valid && posted == 0 ? S_OK : E_FAIL;
        };
    }
    if (!queue || !RetainArtSoftwareSurface(token))
        throw std::invalid_argument("MediaPlayer video requires a Stone software Surface");
    auto owner = std::shared_ptr<void>(reinterpret_cast<void*>(token), [](void* value) {
        ReleaseArtSoftwareSurface(reinterpret_cast<uintptr_t>(value));
    });
    return [owner = std::move(owner), queue = std::move(queue), vm](int width, int height,
                                                                    std::span<const uint8_t> bgra) -> HRESULT {
        if (width <= 0 || height <= 0 || uint64_t(width) * height > 16777216 ||
            bgra.size() != uint64_t(width) * height * 4)
            return E_INVALIDARG;
        ArtMediaPlayerThreadEnv thread(vm); // SurfaceTexture posts frame-available on an attached producer thread.
        if (!thread.get())
            return E_FAIL;
        if (ResizeAndroidSoftwareSurfaceQueue(*queue, width, height) != 0)
            return E_FAIL;
        AndroidNativeWindowBuffer buffer{};
        if (LockAndroidImageQueue(*queue, buffer, nullptr) != 0)
            return E_FAIL;
        if (!buffer.bits || buffer.format != Rgba8888 || buffer.width != width || buffer.height != height ||
            buffer.stride < width) {
            CancelAndroidImageQueue(*queue);
            return E_FAIL;
        }
        for (int row = 0; row < height; ++row) {
            const auto* src = bgra.data() + size_t(row) * width * 4;
            auto* dst = static_cast<uint8_t*>(buffer.bits) + size_t(row) * buffer.stride * 4;
            for (int x = 0; x < width; ++x, src += 4, dst += 4) {
                dst[0] = src[2];
                dst[1] = src[1];
                dst[2] = src[0];
                dst[3] = 255;
            }
        }
        return PostAndroidImageQueue(*queue) == 0 ? S_OK : E_FAIL;
    };
}
}

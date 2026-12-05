#include "ArtMediaPlayer.h"
#include "ArtMediaPlayerIo.h"
#include "ArtParcels.h"
#include "abi/TypedAndroidImport.h"
#include "runtime/art/ArtJni.h"
#include "../../host/audio/AudioOutput.h"
#include "../../host/media/MediaPlayer.h"

#include <mferror.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <unordered_map>

namespace stone::windows {
namespace {
JavaVM* imageVm = nullptr;
jclass playerClass = nullptr;
jfieldID nativeContext = nullptr, descriptorField = nullptr;
jmethodID postEvent = nullptr;

struct Player {
    std::mutex mutex;
    jobject cookie = nullptr; // A global reference to Java's WeakReference<MediaPlayer>.
    WindowsMediaPlayer::Frame surface;
    std::unique_ptr<WindowsMediaPlayer> backend;
    std::atomic<int> session{0}, stream{3};
};

std::mutex playersMutex;
std::unordered_map<jlong, std::shared_ptr<Player>> players;
jlong nextPlayer = 1;
bool closing = false;

void Throw(JNIEnv* env, const char* type, const char* message)
{
    if (ArtJni<&JNINativeInterface_::ExceptionCheck>(env))
        return;
    if (auto cls = ArtJni<&JNINativeInterface_::FindClass>(env, type)) {
        ArtJni<&JNINativeInterface_::ThrowNew>(env, cls, message);
        ArtJni<&JNINativeInterface_::DeleteLocalRef>(env, cls);
    }
}

void Check(JNIEnv* env, HRESULT hr, bool io = false)
{
    if (SUCCEEDED(hr))
        return;
    const char* type = io ? "java/io/IOException" : "java/lang/IllegalStateException";
    if (hr == MF_E_INVALIDREQUEST || hr == MF_E_SHUTDOWN)
        type = "java/lang/IllegalStateException";
    else if (hr == E_INVALIDARG || hr == E_POINTER)
        type = "java/lang/IllegalArgumentException";
    else if (hr == E_ACCESSDENIED)
        type = "java/lang/SecurityException";
    else if (hr == E_OUTOFMEMORY)
        type = "java/lang/OutOfMemoryError";
    else if (hr == E_NOTIMPL && !io)
        type = "java/lang/UnsupportedOperationException";
    char text[80];
    std::snprintf(text, sizeof(text), "Windows MediaPlayer operation failed (0x%08lx)", static_cast<unsigned long>(hr));
    Throw(env, type, text);
}

// Contain C++ exceptions at the image JNI boundary, including source or Surface construction failures.
template <auto Function> struct Native;

template <typename R, typename... A, R (*Function)(JNIEnv*, A...)> struct Native<Function> {
    static R Call(JNIEnv* env, A... args)
    {
        try {
            return Function(env, args...);
        }
        catch (const std::bad_alloc&) {
            Throw(env, "java/lang/OutOfMemoryError", "Cannot allocate MediaPlayer state");
        }
        catch (const std::invalid_argument& error) {
            Throw(env, "java/lang/IllegalArgumentException", error.what());
        }
        catch (const std::exception& error) {
            Throw(env, "java/io/IOException", error.what());
        }
        return R();
    }
};

template <auto Function> JNINativeMethod Method(const char* name, const char* signature)
{
    auto wrapper = &Native<Function>::Call;
    const auto address = ImportAndroidScalars<decltype(wrapper)>(std::string("ART MediaPlayer ") + name + signature,
                                                                 reinterpret_cast<uintptr_t>(wrapper));
    return {const_cast<char*>(name), const_cast<char*>(signature), reinterpret_cast<void*>(address)};
}

void Init(JNIEnv* env, jclass cls)
{
    const std::lock_guard lock(playersMutex);
    if (closing) {
        Throw(env, "java/lang/IllegalStateException", "MediaPlayer runtime is shutting down");
        return;
    }
    nativeContext = ArtJni<&JNINativeInterface_::GetFieldID>(env, cls, "mNativeContext", "J");
    if (!nativeContext)
        return;
    postEvent = ArtJni<&JNINativeInterface_::GetStaticMethodID>(env, cls, "postEventFromNative",
                                                                "(Ljava/lang/Object;IIILjava/lang/Object;)V");
    if (!postEvent)
        return;
    auto fd = ArtJni<&JNINativeInterface_::FindClass>(env, "java/io/FileDescriptor");
    if (!fd)
        return;
    descriptorField = ArtJni<&JNINativeInterface_::GetFieldID>(env, fd, "descriptor", "I");
    ArtJni<&JNINativeInterface_::DeleteLocalRef>(env, fd);
    if (!descriptorField)
        return;
    if (ArtJni<&JNINativeInterface_::GetJavaVM>(env, &imageVm) != JNI_OK) {
        Throw(env, "java/lang/IllegalStateException", "Cannot acquire the MediaPlayer image VM");
        return;
    }
    playerClass = static_cast<jclass>(ArtJni<&JNINativeInterface_::NewGlobalRef>(env, cls));
}

void Post(const std::weak_ptr<Player>& token, int event, int first, int second)
{
    const auto state = token.lock();
    if (!state)
        return;
    ArtMediaPlayerThreadEnv thread(imageVm);
    auto* env = thread.get();
    if (!env)
        return;
    jobject cookie = nullptr;
    {
        const std::lock_guard lock(state->mutex);
        if (state->cookie)
            cookie = ArtJni<&JNINativeInterface_::NewLocalRef>(env, state->cookie);
    }
    if (cookie) {
        if (event == 100) {
            const HRESULT hr = second;
            second = hr == MF_E_INVALIDMEDIATYPE || hr == MF_E_TOPO_CODEC_NOT_FOUND || hr == E_NOTIMPL ? -1010
                     : hr == MF_E_INVALID_FILE_FORMAT                                                  ? -1007
                     : hr == HRESULT_FROM_WIN32(ERROR_TIMEOUT)                                         ? -110
                                                                                                       : -1004;
        }
        const jvalue args[]{jvalue{.l = cookie}, jvalue{.i = event}, jvalue{.i = first}, jvalue{.i = second},
                            jvalue{.l = nullptr}};
        ArtJni<&JNINativeInterface_::CallStaticVoidMethodA>(env, playerClass, postEvent, args);
        ArtJni<&JNINativeInterface_::DeleteLocalRef>(env, cookie);
    }
    if (ArtJni<&JNINativeInterface_::ExceptionCheck>(env)) {
        ArtJni<&JNINativeInterface_::ExceptionDescribe>(env);
        ArtJni<&JNINativeInterface_::ExceptionClear>(env);
    }
}

void Setup(JNIEnv* env, jobject self, jobject weakSelf, jobject, jint session)
{
    if (!weakSelf || session < 0) {
        Throw(env, "java/lang/IllegalArgumentException", "Invalid MediaPlayer session or callback");
        return;
    }
    auto state = std::make_shared<Player>();
    state->session = session ? session : NewWindowsAudioSession();
    if (state->session <= 0) {
        Throw(env, "java/lang/IllegalStateException", "Cannot allocate a MediaPlayer audio session");
        return;
    }
    std::weak_ptr<Player> weak = state;
    state->backend = std::make_unique<WindowsMediaPlayer>(
        [weak](int event, int first, int second) {
            Post(weak, event, first, second);
        },
        [weak](int width, int height, std::span<const uint8_t> pixels) -> HRESULT {
            const auto target = weak.lock();
            if (!target)
                return MF_E_SHUTDOWN;
            WindowsMediaPlayer::Frame surface;
            {
                const std::lock_guard lock(target->mutex);
                surface = target->surface;
            }
            return surface ? surface(width, height, pixels) : S_OK;
        });
    const std::lock_guard lock(playersMutex);
    if (closing || ArtJni<&JNINativeInterface_::GetLongField>(env, self, nativeContext)) {
        Throw(env, "java/lang/IllegalStateException", "MediaPlayer cannot acquire native state");
        return;
    }
    const jlong id = nextPlayer++;
    players.emplace(id, state);
    state->cookie = ArtJni<&JNINativeInterface_::NewGlobalRef>(env, weakSelf);
    if (!state->cookie) {
        players.erase(id);
        return;
    }
    ArtJni<&JNINativeInterface_::SetLongField>(env, self, nativeContext, id);
}

std::shared_ptr<Player> Find(JNIEnv* env, jobject self)
{
    const std::lock_guard lock(playersMutex);
    const auto id = ArtJni<&JNINativeInterface_::GetLongField>(env, self, nativeContext);
    if (auto it = players.find(id); it != players.end())
        return it->second;
    Throw(env, "java/lang/IllegalStateException", "MediaPlayer has been released");
    return {};
}

void ClosePlayer(JNIEnv* env, Player& state)
{
    state.backend->Release();
    const std::lock_guard lock(state.mutex);
    state.surface = {};
    if (state.cookie) {
        ArtJni<&JNINativeInterface_::DeleteGlobalRef>(env, state.cookie);
        state.cookie = nullptr;
    }
}

void Release(JNIEnv* env, jobject self)
{
    std::shared_ptr<Player> state;
    jlong id;
    {
        const std::lock_guard lock(playersMutex);
        id = ArtJni<&JNINativeInterface_::GetLongField>(env, self, nativeContext);
        auto it = players.find(id);
        if (it == players.end())
            return;
        state = it->second;
        ArtJni<&JNINativeInterface_::SetLongField>(env, self, nativeContext, 0);
    }
    ClosePlayer(env, *state);
    const std::lock_guard lock(playersMutex);
    players.erase(id);
}

void SetFd(JNIEnv* env, jobject self, jobject fd, jlong offset, jlong length)
{
    if (const auto state = Find(env, self)) {
        if (!fd) {
            Throw(env, "java/lang/IllegalArgumentException", "A file descriptor is required");
            return;
        }
        auto source = MakeArtMediaPlayerFdSource(ArtJni<&JNINativeInterface_::GetIntField>(env, fd, descriptorField),
                                                 offset, length);
        Check(env, state->backend->SetSource(std::move(source)), true);
    }
}

void SetUrl(JNIEnv* env, jobject self, jobject, jstring url, jobjectArray keys, jobjectArray values)
{
    if (const auto state = Find(env, self)) {
        auto source = MakeArtMediaPlayerUrlSource(env, url, keys, values);
        if (!ArtJni<&JNINativeInterface_::ExceptionCheck>(env))
            Check(env, state->backend->SetSource(std::move(source)), true);
    }
}

void SetSurface(JNIEnv* env, jobject self, jobject surface)
{
    if (const auto state = Find(env, self)) {
        auto sink = MakeArtMediaPlayerSurface(env, surface);
        if (!ArtJni<&JNINativeInterface_::ExceptionCheck>(env)) {
            const std::lock_guard lock(state->mutex);
            state->surface = std::move(sink);
        }
    }
}

template <bool Async> jint Prepare(JNIEnv* env, jobject self, jobject)
{
    if (const auto state = Find(env, self))
        Check(env, state->backend->Prepare(Async), !Async);
    return 0;
}

template <auto Operation> void Control(JNIEnv* env, jobject self)
{
    if (const auto state = Find(env, self))
        Check(env, ((*state->backend).*Operation)());
}

template <auto Operation> jint Time(JNIEnv* env, jobject self)
{
    int64_t ms = -1;
    if (const auto state = Find(env, self))
        Check(env, ((*state->backend).*Operation)(ms));
    return static_cast<jint>(std::clamp<int64_t>(ms, -1, INT_MAX));
}

template <bool Width> jint Dimension(JNIEnv* env, jobject self)
{
    int width = 0, height = 0;
    if (const auto state = Find(env, self))
        state->backend->GetVideoSize(width, height);
    return Width ? width : height;
}

void Seek(JNIEnv* env, jobject self, jlong ms, jint mode)
{
    if (const auto state = Find(env, self))
        Check(env, state->backend->Seek(ms, mode));
}

void Volume(JNIEnv* env, jobject self, jfloat left, jfloat right)
{
    if (const auto state = Find(env, self))
        Check(env, state->backend->SetVolume(left, right));
}

void Loop(JNIEnv* env, jobject self, jboolean loop)
{
    if (const auto state = Find(env, self))
        Check(env, state->backend->SetLooping(loop != JNI_FALSE));
}

jboolean IsLooping(JNIEnv* env, jobject self)
{
    const auto state = Find(env, self);
    return state && state->backend->IsLooping();
}

jboolean Playing(JNIEnv* env, jobject self)
{
    bool playing = false;
    if (const auto state = Find(env, self))
        Check(env, state->backend->IsPlaying(playing));
    return playing;
}

template <bool Session> jint GetAudioId(JNIEnv* env, jobject self)
{
    const auto state = Find(env, self);
    return state ? (Session ? state->session.load() : state->stream.load()) : -1;
}

template <bool Session> void SetAudioId(JNIEnv* env, jobject self, jint id)
{
    if (const auto state = Find(env, self)) {
        if (id < 0 || (!Session && id > 12)) {
            Throw(env, "java/lang/IllegalArgumentException", "Invalid MediaPlayer audio session or stream");
            return;
        }
        if constexpr (Session) {
            const auto session = id ? id : NewWindowsAudioSession();
            if (session <= 0) {
                Throw(env, "java/lang/IllegalStateException", "Cannot allocate a MediaPlayer audio session");
                return;
            }
            state->session = session;
        }
        else
            state->stream = id;
    }
}

// API 37 scans in-band tracks through this parcel protocol for both prepare variants.
jint Invoke(JNIEnv* env, jobject self, jobject request, jobject reply)
{
    const auto state = Find(env, self);
    if (!state || !request || !reply)
        return -22;
    const auto parcel = ArtJni<&JNINativeInterface_::GetObjectClass>(env, request);
    const auto position = ArtJni<&JNINativeInterface_::GetMethodID>(env, parcel, "dataPosition", "()I");
    const auto setPosition = ArtJni<&JNINativeInterface_::GetMethodID>(env, parcel, "setDataPosition", "(I)V");
    const auto enforce =
        ArtJni<&JNINativeInterface_::GetMethodID>(env, parcel, "enforceInterface", "(Ljava/lang/String;)V");
    const auto readInt = ArtJni<&JNINativeInterface_::GetMethodID>(env, parcel, "readInt", "()I");
    const auto writeInt = ArtJni<&JNINativeInterface_::GetMethodID>(env, parcel, "writeInt", "(I)V");
    const auto writeString =
        ArtJni<&JNINativeInterface_::GetMethodID>(env, parcel, "writeString", "(Ljava/lang/String;)V");
    if (!position || !setPosition || !enforce || !readInt || !writeInt || !writeString)
        return -22;
    const jvalue saved{.i = ArtJni<&JNINativeInterface_::CallIntMethodA>(env, request, position, nullptr)};
    const jvalue zero{.i = 0};
    ArtJni<&JNINativeInterface_::CallVoidMethodA>(env, request, setPosition, &zero);
    const jvalue token{.l = ArtJni<&JNINativeInterface_::NewStringUTF>(env, "android.media.IMediaPlayer")};
    if (!token.l)
        return -12;
    auto& binder = LocalArtBinderState();
    const auto savedBinder = binder;
    ArtJni<&JNINativeInterface_::CallVoidMethodA>(env, request, enforce, &token);
    binder = savedBinder;
    if (ArtJni<&JNINativeInterface_::ExceptionCheck>(env))
        return -22;
    const jint command = ArtJni<&JNINativeInterface_::CallIntMethodA>(env, request, readInt, nullptr);
    const int type = command == 7 ? ArtJni<&JNINativeInterface_::CallIntMethodA>(env, request, readInt, nullptr) : 0;
    ArtJni<&JNINativeInterface_::CallVoidMethodA>(env, request, setPosition, &saved);
    if (command != 1 && command != 7)
        return -38;
    std::vector<WindowsMediaTrack> tracks;
    if (FAILED(state->backend->GetTracks(tracks)))
        return -38;
    auto integer = [&](int value) {
        const jvalue arg{.i = value};
        ArtJni<&JNINativeInterface_::CallVoidMethodA>(env, reply, writeInt, &arg);
    };
    auto string = [&](const std::string& value) {
        const jvalue arg{.l = ArtJni<&JNINativeInterface_::NewStringUTF>(env, value.c_str())};
        if (arg.l) {
            ArtJni<&JNINativeInterface_::CallVoidMethodA>(env, reply, writeString, &arg);
            ArtJni<&JNINativeInterface_::DeleteLocalRef>(env, arg.l);
        }
    };
    ArtJni<&JNINativeInterface_::CallVoidMethodA>(env, reply, setPosition, &zero);
    if (command == 7) {
        const auto it = std::ranges::find_if(tracks, [&](const WindowsMediaTrack& track) {
            return track.type == type && track.selected;
        });
        integer(it == tracks.end() ? -1 : static_cast<int>(it - tracks.begin()));
        return 0;
    }
    integer(static_cast<int>(tracks.size()));
    for (const auto& track : tracks) {
        if (ArtJni<&JNINativeInterface_::ExceptionCheck>(env))
            return -12;
        integer(1); // Non-null typed array element.
        integer(track.type);
        string(track.mime);
        string(track.language);
        if (track.type == 2)
            integer(0); // Decoded PCM has no haptic channels.
    }
    return 0;
}

void DeviceCallback(JNIEnv* env, jobject self, jboolean enabled)
{
    if (Find(env, self) && enabled)
        Throw(env, "java/lang/IllegalStateException", "Audio route change notifications are unavailable");
}

jintArray RoutedDevices(JNIEnv* env, jobject self)
{
    const auto state = Find(env, self);
    if (!state)
        return nullptr;
    bool playing = false;
    if (FAILED(state->backend->IsPlaying(playing)))
        playing = false;
    std::vector<WindowsMediaTrack> tracks;
    const bool audible =
        playing && SUCCEEDED(state->backend->GetTracks(tracks)) && std::ranges::any_of(tracks, [](const auto& track) {
            return track.type == 2 && track.selected;
        });
    auto array = ArtJni<&JNINativeInterface_::NewIntArray>(env, audible ? 1 : 0);
    if (array && audible) {
        const jint bus = 1; // Stone's logical Windows default audio port.
        ArtJni<&JNINativeInterface_::SetIntArrayRegion>(env, array, 0, 1, &bus);
    }
    return array;
}

jboolean SetDevice(JNIEnv* env, jobject self, jint device)
{
    return Find(env, self) && (device == 0 || device == 1);
}

jboolean SetParameter(JNIEnv*, jobject, jint, jobject)
{
    return JNI_FALSE;
}

template <typename R, typename... Args> R Unsupported(JNIEnv* env, jobject, Args...)
{
    Throw(env, "java/lang/UnsupportedOperationException",
          "The Windows MediaPlayer backend does not support this operation");
    return R();
}
}

std::span<const JNINativeMethod> ArtMediaPlayerMethods()
{
    static const JNINativeMethod methods[]{
        Method<Init>("native_init", "()V"),
        Method<Setup>("native_setup", "(Ljava/lang/Object;Landroid/os/Parcel;I)V"),
        Method<Release>("native_finalize", "()V"),
        Method<Release>("_release", "()V"),
        Method<Control<&WindowsMediaPlayer::Reset>>("_reset", "()V"),
        Method<SetFd>("_setDataSource", "(Ljava/io/FileDescriptor;JJ)V"),
        Method<SetUrl>("nativeSetDataSource",
                       "(Landroid/os/IBinder;Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;)V"),
        Method<SetSurface>("_setVideoSurface", "(Landroid/view/Surface;)V"),
        Method<Prepare<false>>("_prepare", "(Landroid/os/Parcel;)I"),
        Method<Prepare<true>>("_prepareAsync", "(Landroid/os/Parcel;)I"),
        Method<Control<&WindowsMediaPlayer::Start>>("_start", "()V"),
        Method<Control<&WindowsMediaPlayer::Stop>>("_stop", "()V"),
        Method<Control<&WindowsMediaPlayer::Pause>>("_pause", "()V"),
        Method<Seek>("_seekTo", "(JI)V"),
        Method<Time<&WindowsMediaPlayer::GetDuration>>("getDuration", "()I"),
        Method<Time<&WindowsMediaPlayer::GetPosition>>("getCurrentPosition", "()I"),
        Method<Dimension<true>>("getVideoWidth", "()I"),
        Method<Dimension<false>>("getVideoHeight", "()I"),
        Method<Playing>("isPlaying", "()Z"),
        Method<Volume>("_setVolume", "(FF)V"),
        Method<Loop>("setLooping", "(Z)V"),
        Method<IsLooping>("isLooping", "()Z"),
        Method<GetAudioId<true>>("getAudioSessionId", "()I"),
        Method<SetAudioId<true>>("native_setAudioSessionId", "(I)V"),
        Method<GetAudioId<false>>("_getAudioStreamType", "()I"),
        Method<SetAudioId<false>>("_setAudioStreamType", "(I)V"),
        Method<Invoke>("native_invoke", "(Landroid/os/Parcel;Landroid/os/Parcel;)I"),
        Method<DeviceCallback>("native_enableDeviceCallback", "(Z)V"),
        Method<RoutedDevices>("native_getRoutedDeviceIds", "()[I"),
        Method<SetDevice>("native_setOutputDevice", "(I)Z"),
        Method<SetParameter>("setParameter", "(ILandroid/os/Parcel;)Z"),
        Method<Unsupported<void, jobject>>("_setDataSource", "(Landroid/media/MediaDataSource;)V"),
        Method<Unsupported<void, jlong>>("_notifyAt", "(J)V"),
        Method<Unsupported<void, jobject, jobject>>("_prepareDrm", "([B[B)V"),
        Method<Unsupported<void>>("_releaseDrm", "()V"),
        Method<Unsupported<void, jfloat>>("_setAuxEffectSendLevel", "(F)V"),
        Method<Unsupported<void, jint>>("attachAuxEffect", "(I)V"),
        Method<Unsupported<jint, jobject, jobject>>(
            "native_applyVolumeShaper",
            "(Landroid/media/VolumeShaper$Configuration;Landroid/media/VolumeShaper$Operation;)I"),
        Method<Unsupported<jobject, jint>>("native_getVolumeShaperState", "(I)Landroid/media/VolumeShaper$State;"),
        Method<Unsupported<jboolean, jboolean, jboolean, jobject>>("native_getMetadata", "(ZZLandroid/os/Parcel;)Z"),
        Method<Unsupported<jint, jobject>>("native_setMetadataFilter", "(Landroid/os/Parcel;)I"),
        Method<Unsupported<jobject>>("native_getMetrics", "()Landroid/os/PersistableBundle;"),
        Method<Unsupported<jint, jobject>>("native_pullBatteryData", "(Landroid/os/Parcel;)I"),
        Method<Unsupported<jint, jstring, jint>>("native_setRetransmitEndpoint", "(Ljava/lang/String;I)I"),
        Method<Unsupported<jobject>>("getPlaybackParams", "()Landroid/media/PlaybackParams;"),
        Method<Unsupported<jobject>>("getSyncParams", "()Landroid/media/SyncParams;"),
        Method<Unsupported<void, jobject>>("setPlaybackParams", "(Landroid/media/PlaybackParams;)V"),
        Method<Unsupported<void, jobject>>("setSyncParams", "(Landroid/media/SyncParams;)V"),
        Method<Unsupported<void, jobject>>("setNextMediaPlayer", "(Landroid/media/MediaPlayer;)V"),
    };
    return methods;
}

void ShutdownArtMediaPlayers(JNIEnv* env)
{
    decltype(players) pending;
    {
        const std::lock_guard lock(playersMutex);
        closing = true;
        players.swap(pending);
    }
    for (const auto& [id, state] : pending)
        ClosePlayer(env, *state);
    if (playerClass) {
        ArtJni<&JNINativeInterface_::DeleteGlobalRef>(env, playerClass);
        playerClass = nullptr;
    }
}
}

#pragma once

#include <windows.h>
#include <jni.h>
#include <cstdint>
#include <functional>
#include <span>

struct IMFByteStream;

namespace stone::windows {
class ArtMediaPlayerThreadEnv {
public:
    explicit ArtMediaPlayerThreadEnv(JavaVM* imageVm);
    ~ArtMediaPlayerThreadEnv();
    ArtMediaPlayerThreadEnv(const ArtMediaPlayerThreadEnv&) = delete;
    ArtMediaPlayerThreadEnv& operator=(const ArtMediaPlayerThreadEnv&) = delete;

    JNIEnv* get() const
    {
        return env_;
    }

private:
    JavaVM* vm_;
    JNIEnv* env_ = nullptr;
    bool attached_ = false;
};

using MediaPlayerSourceFactory = std::function<HRESULT(IMFByteStream**)>;
MediaPlayerSourceFactory MakeArtMediaPlayerFdSource(int fd, int64_t offset, int64_t length);
MediaPlayerSourceFactory MakeArtMediaPlayerUrlSource(JNIEnv* env, jstring url, jobjectArray keys, jobjectArray values);
std::function<HRESULT(int, int, std::span<const uint8_t>)> MakeArtMediaPlayerSurface(JNIEnv* env, jobject surface);
}

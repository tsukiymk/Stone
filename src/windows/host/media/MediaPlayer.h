#pragma once

#include <windows.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

struct IMFByteStream;

namespace stone::windows {
struct WindowsMediaTrack {
    int type;
    std::string mime;
    std::string language;
    bool selected;
};

class WindowsMediaPlayer {
public:
    using Source = std::function<HRESULT(IMFByteStream**)>;
    using Event = std::function<void(int, int, int)>;
    using Frame = std::function<HRESULT(int, int, std::span<const uint8_t>)>;

    // Events and tightly packed, top-down BGRA frames are delivered on the player's MTA.
    // An empty frame sink is valid for playback without a Surface.
    WindowsMediaPlayer(Event event, Frame frame);
    ~WindowsMediaPlayer();
    WindowsMediaPlayer(const WindowsMediaPlayer&) = delete;
    WindowsMediaPlayer& operator=(const WindowsMediaPlayer&) = delete;

    HRESULT SetSource(Source open);
    HRESULT Prepare(bool async);
    HRESULT Start();
    HRESULT Pause();
    HRESULT Stop();
    HRESULT Seek(int64_t milliseconds, int mode);
    HRESULT SetLooping(bool looping);
    HRESULT SetVolume(float left, float right);
    HRESULT Reset();
    void Release();
    HRESULT GetPosition(int64_t& milliseconds);
    HRESULT GetDuration(int64_t& milliseconds);
    HRESULT GetTracks(std::vector<WindowsMediaTrack>& tracks);
    HRESULT IsPlaying(bool& playing);
    void GetVideoSize(int& width, int& height);
    bool IsLooping();

private:
    struct Worker;
    std::shared_ptr<Worker> worker_;
};
}

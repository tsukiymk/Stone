#include "MediaPlayer.h"
#include "../audio/AudioOutput.h"

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <future>
#include <limits>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace stone::windows {
namespace {
using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;
using Tick = std::chrono::duration<int64_t, std::ratio<1, 10000000>>;
constexpr int64_t TicksPerMs = 10000;
constexpr DWORD NoStream = MAXDWORD;
constexpr int64_t MaxTime = INT64_MAX / 2;
enum class State {
    Idle,
    Initialized,
    Preparing,
    Prepared,
    Playing,
    Paused,
    Stopped,
    Complete,
    Error
};

struct Failure {
    HRESULT code;
};

void Check(HRESULT status)
{
    if (FAILED(status))
        throw Failure{status};
}

template <class F> HRESULT Guard(F&& action) noexcept
{
    try {
        action();
        return S_OK;
    }
    catch (Failure failure) {
        return failure.code;
    }
    catch (const std::bad_alloc&) {
        return E_OUTOFMEMORY;
    }
    catch (...) {
        return E_FAIL;
    }
}

struct Stream {
    DWORD index = NoStream;
    bool ended = true;
    ComPtr<IMFSample> sample;
    int64_t time = 0;
    DWORD consumed = 0;

    void Clear()
    {
        sample.Reset();
        ended = index == NoStream;
        consumed = 0;
    }
};

struct LockedBytes {
    IMFMediaBuffer* buffer;
    BYTE* bytes = nullptr;
    DWORD length = 0;

    explicit LockedBytes(IMFMediaBuffer* buffer) : buffer(buffer)
    {
        Check(buffer->Lock(&bytes, nullptr, &length));
    }

    ~LockedBytes()
    {
        buffer->Unlock();
    }
};

std::string Mime(const GUID& subtype)
{
    if (subtype == MFVideoFormat_H264 || subtype == MFVideoFormat_H264_ES)
        return "video/avc";
    if (subtype == MFVideoFormat_HEVC || subtype == MFVideoFormat_HEVC_ES)
        return "video/hevc";
    if (subtype == MFVideoFormat_MP4V)
        return "video/mp4v-es";
    if (subtype == MFVideoFormat_MJPG)
        return "video/mjpeg";
    if (subtype == MFVideoFormat_VP80)
        return "video/x-vnd.on2.vp8";
    if (subtype == MFVideoFormat_VP90)
        return "video/x-vnd.on2.vp9";
    if (subtype == MFVideoFormat_AV1)
        return "video/av01";
    if (subtype == MFAudioFormat_PCM || subtype == MFAudioFormat_Float)
        return "audio/raw";
    if (subtype == MFAudioFormat_AAC)
        return "audio/mp4a-latm";
    if (subtype == MFAudioFormat_MP3)
        return "audio/mpeg";
    if (subtype == MFAudioFormat_Dolby_AC3)
        return "audio/ac3";
    if (subtype == MFAudioFormat_Dolby_DDPlus)
        return "audio/eac3";
    if (subtype == MFAudioFormat_Opus)
        return "audio/opus";
    return {};
}

std::string Language(IMFSourceReader* reader, DWORD index)
{
    PROPVARIANT tag{};
    std::string language;
    if (SUCCEEDED(reader->GetPresentationAttribute(index, MF_SD_LANGUAGE, &tag)) && tag.vt == VT_LPWSTR &&
        tag.pwszVal) {
        const auto length = wcsnlen_s(tag.pwszVal, 128);
        if (length < 128) {
            for (size_t i = 0; i < length; ++i) {
                const auto ch = tag.pwszVal[i];
                if (ch > 0x7f) {
                    language.clear();
                    break;
                }
                language.push_back(static_cast<char>(ch));
            }
        }
    }
    PropVariantClear(&tag);
    return language.empty() ? "und" : language;
}

struct Decoder {
    ComPtr<IMFSourceReader> reader;
    Stream audio, video;
    UINT32 width = 0, height = 0, rate = 0, channels = 0;
    LONG stride = 0;
    int64_t duration = -1, lastEnd = 0, audioHandle = 0;
    int64_t audioStartTime = -1, audioStartFrame = 0, lastPlayedFrame = -1;
    std::vector<uint8_t> pixels;
    std::vector<WindowsMediaTrack> tracks;

    ~Decoder()
    {
        if (audioHandle)
            ReleaseWindowsAudio(audioHandle);
    }

    void Configure(DWORD index, bool isVideo)
    {
        ComPtr<IMFMediaType> output;
        Check(MFCreateMediaType(&output));
        Check(output->SetGUID(MF_MT_MAJOR_TYPE, isVideo ? MFMediaType_Video : MFMediaType_Audio));
        Check(output->SetGUID(MF_MT_SUBTYPE, isVideo ? MFVideoFormat_RGB32 : MFAudioFormat_PCM));
        if (!isVideo)
            Check(output->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16));
        Check(reader->SetCurrentMediaType(index, nullptr, output.Get()));
        Check(reader->SetStreamSelection(index, TRUE));
        auto& stream = isVideo ? video : audio;
        stream.index = index;
        stream.Clear();
        ComPtr<IMFMediaType> actual;
        Check(reader->GetCurrentMediaType(index, &actual));
        if (isVideo) {
            Check(MFGetAttributeSize(actual.Get(), MF_MT_FRAME_SIZE, &width, &height));
            if (!width || !height || width > 8192 || height > 8192 || uint64_t(width) * height > 16 * 1024 * 1024)
                throw Failure{MF_E_INVALIDMEDIATYPE};
            UINT32 rotation = MFGetAttributeUINT32(actual.Get(), MF_MT_VIDEO_ROTATION, 0);
            if (rotation)
                throw Failure{E_NOTIMPL};
            stride = static_cast<LONG>(MFGetAttributeUINT32(actual.Get(), MF_MT_DEFAULT_STRIDE, 0));
            if (!stride)
                Check(MFGetStrideForBitmapInfoHeader(MFVideoFormat_RGB32.Data1, width, &stride));
        }
        else {
            Check(actual->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate));
            Check(actual->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels));
            if (rate < 8000 || rate > 192000 || !channels || channels > 2 ||
                MFGetAttributeUINT32(actual.Get(), MF_MT_AUDIO_BITS_PER_SAMPLE, 0) != 16)
                throw Failure{MF_E_INVALIDMEDIATYPE};
        }
    }

    void Open(const WindowsMediaPlayer::Source& open)
    {
        ComPtr<IMFByteStream> bytes;
        Check(open(&bytes));
        if (!bytes)
            throw Failure{E_POINTER};
        // Accept self-contained media, not playlists or URL/shortcut files that
        // would send the host resolver outside the application's opened stream.
        std::array<BYTE, 12> magic{};
        ULONG size = 0;
        Check(bytes->Read(magic.data(), static_cast<ULONG>(magic.size()), &size));
        Check(bytes->SetCurrentPosition(0));
        const bool riff = size == magic.size() && !std::memcmp(magic.data(), "RIFF", 4) &&
                          (!std::memcmp(magic.data() + 8, "WAVE", 4) || !std::memcmp(magic.data() + 8, "AVI ", 4));
        const bool mp4 = size == magic.size() && !std::memcmp(magic.data() + 4, "ftyp", 4);
        const bool mp3 =
            size >= 4 && (!std::memcmp(magic.data(), "ID3", 3) || (magic[0] == 0xff && (magic[1] & 0xe6) == 0xe2));
        if (!riff && !mp4 && !mp3)
            throw Failure{MF_E_UNSUPPORTED_BYTESTREAM_TYPE};
        ComPtr<IMFAttributes> attributes;
        Check(MFCreateAttributes(&attributes, 1));
        Check(attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE));
        Check(MFCreateSourceReaderFromByteStream(bytes.Get(), attributes.Get(), &reader));
        Check(reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE));
        for (DWORD index = 0;; ++index) {
            ComPtr<IMFMediaType> native;
            auto status = reader->GetNativeMediaType(index, 0, &native);
            if (status == MF_E_INVALIDSTREAMNUMBER)
                break;
            Check(status);
            if (index >= 64)
                throw Failure{MF_E_INVALID_FILE_FORMAT};
            GUID major{};
            Check(native->GetGUID(MF_MT_MAJOR_TYPE, &major));
            PROPVARIANT protection{};
            const auto protectionStatus = reader->GetPresentationAttribute(index, MF_SD_PROTECTED, &protection);
            const bool protectedStream =
                SUCCEEDED(protectionStatus) &&
                ((protection.vt == VT_UI4 && protection.ulVal) || (protection.vt == VT_BOOL && protection.boolVal));
            PropVariantClear(&protection);
            if (major == MFMediaType_Protected || protectedStream)
                throw Failure{MF_E_DRM_UNSUPPORTED};
            if (major == MFMediaType_Audio || major == MFMediaType_Video) {
                GUID subtype{};
                Check(native->GetGUID(MF_MT_SUBTYPE, &subtype));
                const bool isVideo = major == MFMediaType_Video;
                const bool selected = (isVideo ? video : audio).index == NoStream;
                tracks.push_back({isVideo ? 1 : 2, Mime(subtype), Language(reader.Get(), index), selected});
                if (selected)
                    Configure(index, isVideo);
            }
        }
        if (audio.index == NoStream && video.index == NoStream)
            throw Failure{MF_E_INVALIDMEDIATYPE};
        PROPVARIANT length{};
        if (SUCCEEDED(reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION,
                                                       &length)) &&
            length.vt == VT_UI8 && length.uhVal.QuadPart <= MaxTime)
            duration = static_cast<int64_t>(length.uhVal.QuadPart);
        PropVariantClear(&length);
    }

    void AudioState(int state)
    {
        if (audioHandle) {
            StateWindowsAudio(audioHandle, state);
            if (QueryWindowsAudio(audioHandle, AudioQuery::State) != state)
                throw Failure{MF_E_AUDIO_PLAYBACK_DEVICE_INVALIDATED};
        }
    }

    void StartAudio(float left, float right)
    {
        if (audio.index == NoStream)
            return;
        if (!audioHandle) {
            audioHandle = CreateWindowsAudio(rate, channels, 2, rate / 4);
            if (!audioHandle || !VolumeWindowsAudio(audioHandle, left, right))
                throw Failure{MF_E_AUDIO_PLAYBACK_DEVICE_INVALIDATED};
        }
        AudioState(3);
    }

    void Reposition(int64_t target)
    {
        PROPVARIANT value{};
        value.vt = VT_I8;
        value.hVal.QuadPart = target;
        Check(reader->SetCurrentPosition(GUID_NULL, value));
        if (audioHandle) {
            AudioState(2);
            FlushWindowsAudio(audioHandle);
        }
        lastEnd = target;
        audioStartTime = lastPlayedFrame = -1;
        audioStartFrame = 0;
        audio.Clear();
        video.Clear();
    }

    void Read(Stream& stream)
    {
        if (stream.ended || stream.sample)
            return;
        DWORD index = 0, flags = 0;
        LONGLONG time = 0;
        Check(reader->ReadSample(stream.index, 0, &index, &flags, &time, &stream.sample));
        if (index != stream.index || (flags & MF_SOURCE_READERF_ERROR))
            throw Failure{E_FAIL};
        if (flags & (MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED | MF_SOURCE_READERF_NATIVEMEDIATYPECHANGED))
            throw Failure{MF_E_INVALIDMEDIATYPE};
        stream.ended = (flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0;
        stream.time = std::clamp<int64_t>(time, 0, MaxTime);
        stream.consumed = 0;
        if (stream.sample) {
            int64_t length = 0;
            stream.sample->GetSampleDuration(&length);
            lastEnd = std::max(lastEnd, stream.time + std::clamp<int64_t>(length, 0, MaxTime));
        }
    }

    int64_t AudioTicks(int64_t frames) const
    {
        return (frames / rate) * 10000000 + (frames % rate) * 10000000 / rate;
    }

    bool WriteAudio(int64_t now)
    {
        const auto queued = QueryWindowsAudio(audioHandle, AudioQuery::Written);
        const auto time = audio.time + AudioTicks(audio.consumed / (2 * channels));
        const bool discontinuity =
            audioStartTime < 0 ||
            std::abs(time - (audioStartTime + AudioTicks(queued - audioStartFrame))) > 2 * TicksPerMs;
        // Do not join two distant media timestamps in the same continuous PCM queue.
        if (discontinuity && (time > now || QueryWindowsAudio(audioHandle, AudioQuery::Position) < queued))
            return false;
        ComPtr<IMFMediaBuffer> buffer;
        Check(audio.sample->ConvertToContiguousBuffer(&buffer));
        LockedBytes data(buffer.Get());
        if (data.length > 8 * 1024 * 1024 || data.length % (2 * channels) || audio.consumed > data.length)
            throw Failure{MF_E_INVALID_STREAM_DATA};
        const auto written =
            WriteWindowsAudio(audioHandle, data.length - audio.consumed, false, [&](void* out, int offset, int count) {
                std::memcpy(out, data.bytes + audio.consumed + offset, count);
                return true;
            });
        if (written < 0)
            throw Failure{MF_E_AUDIO_PLAYBACK_DEVICE_INVALIDATED};
        if (written && discontinuity) {
            audioStartTime = time;
            audioStartFrame = queued;
            lastPlayedFrame = -1;
        }
        audio.consumed += written;
        if (audio.consumed == data.length)
            audio.sample.Reset();
        return written != 0;
    }

    void CopyRows(const BYTE* base, size_t length, size_t first, LONG pitch)
    {
        const auto rowSize = size_t(width) * 4;
        if (std::abs(int64_t(pitch)) < static_cast<int64_t>(rowSize) || first > length)
            throw Failure{MF_E_INVALID_STREAM_DATA};
        pixels.resize(rowSize * height);
        for (UINT32 y = 0; y < height; ++y) {
            const int64_t offset = static_cast<int64_t>(first) + int64_t(pitch) * y;
            if (offset < 0 || uint64_t(offset) + rowSize > length)
                throw Failure{MF_E_INVALID_STREAM_DATA};
            auto* dst = pixels.data() + rowSize * y;
            std::memcpy(dst, base + offset, rowSize);
            for (UINT32 x = 0; x < width; ++x)
                dst[4 * x + 3] = 255;
        }
    }

    void CopyVideo()
    {
        ComPtr<IMFMediaBuffer> buffer;
        Check(video.sample->ConvertToContiguousBuffer(&buffer));
        ComPtr<IMF2DBuffer2> image;
        if (SUCCEEDED(buffer.As(&image))) {
            BYTE *first = nullptr, *base = nullptr;
            LONG pitch = 0;
            DWORD length = 0;
            Check(image->Lock2DSize(MF2DBuffer_LockFlags_Read, &first, &pitch, &base, &length));
            const auto result = Guard([&] {
                CopyRows(base, length, uintptr_t(first) - uintptr_t(base), pitch);
            });
            image->Unlock2D();
            Check(result);
        }
        else {
            LockedBytes data(buffer.Get());
            size_t first = stride < 0 ? size_t(-int64_t(stride)) * (height - 1) : 0;
            CopyRows(data.bytes, data.length, first, stride);
        }
        video.sample.Reset();
    }
};
}

struct WindowsMediaPlayer::Worker {
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<std::function<void()>> jobs;
    std::thread::id owner;
    bool closing = false, finished = false;
    // Everything below this point belongs to the MTA thread.
    State state = State::Idle;
    Event event;
    Frame frame;
    Source source;
    std::shared_ptr<Decoder> decoder;
    HRESULT startup = E_FAIL;
    bool looping = false;
    float left = 1, right = 1;
    int64_t base = 0;
    Clock::time_point started{};

    Worker(Event event, Frame frame) : event(std::move(event)), frame(std::move(frame))
    {
    }

    template <class F> HRESULT Call(F action)
    {
        std::unique_lock lock(mutex);
        if (closing)
            return MF_E_SHUTDOWN;
        if (owner == std::this_thread::get_id()) {
            lock.unlock();
            return Guard(action);
        }
        if (jobs.size() >= 64)
            return MF_E_NOTACCEPTING;
        auto job = std::make_shared<std::packaged_task<HRESULT()>>([action = std::move(action)]() mutable {
            return Guard(action);
        });
        auto result = job->get_future();
        jobs.emplace_back([job] {
            (*job)();
        });
        changed.notify_one();
        lock.unlock();
        return result.get();
    }

    bool Closing()
    {
        const std::lock_guard lock(mutex);
        return closing;
    }

    void Notify(int what, int a = 0, int b = 0)
    {
        if (event && !Closing())
            event(what, a, b);
    }

    void ExpectPlayable()
    {
        if (!decoder ||
            (state != State::Prepared && state != State::Playing && state != State::Paused && state != State::Complete))
            throw Failure{MF_E_INVALIDREQUEST};
    }

    int64_t Timeline()
    {
        if (state != State::Playing)
            return base;
        const auto now = Clock::now();
        if (decoder->audioStartTime >= 0) {
            // The WASAPI playback head measures consumed PCM, including across a pause.
            // The monotonic clock takes over before audio starts, in gaps, and after its last frame.
            const auto played = QueryWindowsAudio(decoder->audioHandle, AudioQuery::Position);
            const auto written = QueryWindowsAudio(decoder->audioHandle, AudioQuery::Written);
            if (played < written || played != decoder->lastPlayedFrame) {
                base = std::max(base, decoder->audioStartTime + decoder->AudioTicks(played - decoder->audioStartFrame));
                started = now;
                decoder->lastPlayedFrame = played;
            }
        }
        return base + std::chrono::duration_cast<Tick>(now - started).count();
    }

    int64_t Position()
    {
        return decoder && decoder->duration >= 0 ? std::min(Timeline(), decoder->duration) : Timeline();
    }

    void Load(bool async)
    {
        const auto result = Guard([&] {
            Check(startup);
            auto next = std::make_shared<Decoder>();
            next->Open(source);
            decoder = std::move(next);
            state = State::Prepared;
            base = 0;
        });
        if (FAILED(result)) {
            state = State::Error;
            if (async)
                Notify(100, 1, result);
            else
                Check(result);
            return;
        }
        if (decoder->width)
            Notify(5, decoder->width, decoder->height);
        if (async && state == State::Prepared)
            Notify(1);
    }

    void Draw(const std::shared_ptr<Decoder>& current)
    {
        if (frame && !Closing()) {
            current->CopyVideo();
            Check(frame(current->width, current->height, current->pixels));
        }
        else {
            current->video.sample.Reset();
        }
    }

    void SeekTo(int64_t ticks, int mode, bool display)
    {
        auto current = decoder;
        if (current->video.index != NoStream && (mode == 1 || mode == 2))
            throw Failure{E_NOTIMPL}; // Source Reader exposes the preceding sync point only.
        const auto target = current->duration >= 0 ? std::min(ticks, current->duration) : ticks;
        current->Reposition(target);
        deferredVideo = {};
        if (current->video.index != NoStream) {
            auto& video = current->video;
            do {
                if (Closing())
                    throw Failure{MF_E_SHUTDOWN};
                current->Read(video);
            } while (!video.sample && !video.ended);
            if (mode == 3 && video.sample) {
                while (video.time < target && !video.ended) {
                    auto previous = std::move(video.sample);
                    const auto earlier = video.time;
                    do {
                        if (Closing())
                            throw Failure{MF_E_SHUTDOWN};
                        current->Read(video);
                    } while (!video.sample && !video.ended);
                    if (!video.sample || (video.time >= target && target - earlier <= video.time - target)) {
                        // Preserve the later decoded sample for subsequent playback.
                        if (video.sample)
                            deferredVideo = video;
                        video.sample = std::move(previous);
                        video.time = earlier;
                        break;
                    }
                }
            }
            base = video.sample ? video.time : target;
        }
        else {
            base = target;
        }
        // Demuxers can return audio from before the requested position. Trim at PCM frame boundaries.
        auto& audio = current->audio;
        while (audio.index != NoStream && !audio.ended) {
            if (Closing())
                throw Failure{MF_E_SHUTDOWN};
            current->Read(audio);
            if (!audio.sample)
                continue;
            if (audio.time >= base)
                break;
            DWORD bytes = 0;
            Check(audio.sample->GetTotalLength(&bytes));
            const auto distance = base - audio.time;
            const auto frames = bytes / (2 * current->channels);
            if (distance >= int64_t(frames) * 10000000 / current->rate) {
                audio.sample.Reset();
                continue;
            }
            audio.consumed = static_cast<DWORD>(distance * current->rate / 10000000) * 2 * current->channels;
            break;
        }
        started = Clock::now();
        if (state == State::Playing)
            current->StartAudio(left, right);
        if (display && current->video.sample)
            Draw(current);
    }

    Stream deferredVideo;

    std::chrono::milliseconds Step()
    {
        using namespace std::chrono_literals;
        auto current = decoder;
        auto& audio = current->audio;
        auto& video = current->video;
        current->Read(audio);
        if (!video.sample && deferredVideo.sample)
            video = std::exchange(deferredVideo, {});
        current->Read(video);
        if (current->audioHandle && !QueryWindowsAudio(current->audioHandle, AudioQuery::State))
            throw Failure{MF_E_AUDIO_PLAYBACK_DEVICE_INVALIDATED};
        const int64_t now = Timeline();
        if (audio.sample && audio.time <= now + 50 * TicksPerMs && current->WriteAudio(now))
            return 0ms;
        if (video.sample && video.time <= now) {
            Draw(current);
            return 0ms;
        }
        if (audio.ended && video.ended && !audio.sample && !video.sample) {
            const int64_t end = current->duration >= 0 ? current->duration : current->lastEnd;
            const bool drained =
                !current->audioHandle || QueryWindowsAudio(current->audioHandle, AudioQuery::Position) >=
                                             QueryWindowsAudio(current->audioHandle, AudioQuery::Written);
            if (drained && now >= end) {
                if (looping) {
                    deferredVideo = {};
                    SeekTo(0, 0, false);
                }
                else {
                    current->AudioState(2);
                    base = end;
                    state = State::Complete;
                    Notify(2);
                }
            }
        }
        return 3ms;
    }

    void Run()
    {
        const auto apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        HMODULE mf =
            SUCCEEDED(apartment) ? LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) : nullptr;
        HMODULE rw = mf ? LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) : nullptr;
        startup = FAILED(apartment) ? apartment : !rw ? HRESULT_FROM_WIN32(GetLastError()) : MFStartup(MF_VERSION);
        {
            std::lock_guard lock(mutex);
            owner = std::this_thread::get_id();
        }
        auto due = Clock::now();
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock lock(mutex);
                const auto ready = [&] {
                    return closing || !jobs.empty();
                };
                if (state == State::Playing)
                    changed.wait_until(lock, due, ready);
                else if (state != State::Preparing)
                    changed.wait(lock, ready);
                if (!jobs.empty()) {
                    job = std::move(jobs.front());
                    jobs.pop_front();
                }
                else if (closing) {
                    break;
                }
            }
            if (job) {
                job();
                due = Clock::now();
            }
            else {
                const auto result = Guard([&] {
                    if (state == State::Preparing)
                        Load(true);
                    else if (state == State::Playing)
                        due = Clock::now() + Step();
                });
                if (FAILED(result)) {
                    state = State::Error;
                    deferredVideo = {};
                    decoder.reset();
                    Guard([&] {
                        Notify(100, 1, result);
                    });
                }
            }
        }
        deferredVideo = {};
        decoder.reset();
        source = {};
        event = {};
        frame = {};
        if (SUCCEEDED(startup))
            MFShutdown();
        if (rw)
            FreeLibrary(rw);
        if (mf)
            FreeLibrary(mf);
        if (SUCCEEDED(apartment))
            CoUninitialize();
        {
            std::lock_guard lock(mutex);
            finished = true;
        }
        changed.notify_all();
    }
};

WindowsMediaPlayer::WindowsMediaPlayer(Event event, Frame frame)
    : worker_(std::make_shared<Worker>(std::move(event), std::move(frame)))
{
    std::thread([worker = worker_] {
        worker->Run();
    }).detach();
}

WindowsMediaPlayer::~WindowsMediaPlayer()
{
    Release();
}

HRESULT WindowsMediaPlayer::SetSource(Source open)
{
    if (!open)
        return E_INVALIDARG;
    return worker_->Call([&, open = std::move(open)]() mutable {
        if (worker_->state != State::Idle)
            throw Failure{MF_E_INVALIDREQUEST};
        worker_->source = std::move(open);
        worker_->state = State::Initialized;
    });
}

HRESULT WindowsMediaPlayer::Prepare(bool async)
{
    return worker_->Call([&] {
        if (worker_->state != State::Initialized && worker_->state != State::Stopped)
            throw Failure{MF_E_INVALIDREQUEST};
        worker_->state = State::Preparing;
        if (!async)
            worker_->Load(false);
    });
}

HRESULT WindowsMediaPlayer::Start()
{
    return worker_->Call([&] {
        auto& w = *worker_;
        w.ExpectPlayable();
        if (w.state == State::Playing)
            return;
        if (w.state == State::Complete) {
            w.deferredVideo = {};
            w.SeekTo(0, 0, false);
        }
        w.decoder->StartAudio(w.left, w.right);
        w.started = Clock::now();
        w.state = State::Playing;
    });
}

HRESULT WindowsMediaPlayer::Pause()
{
    return worker_->Call([&] {
        auto& w = *worker_;
        if (w.state == State::Paused || w.state == State::Complete)
            return;
        if (w.state != State::Playing)
            throw Failure{MF_E_INVALIDREQUEST};
        w.base = w.Position();
        w.decoder->AudioState(2);
        w.state = State::Paused;
    });
}

HRESULT WindowsMediaPlayer::Stop()
{
    return worker_->Call([&] {
        auto& w = *worker_;
        if (w.state == State::Stopped)
            return;
        w.ExpectPlayable();
        w.deferredVideo = {};
        w.decoder.reset();
        w.base = 0;
        w.state = State::Stopped;
    });
}

HRESULT WindowsMediaPlayer::Seek(int64_t milliseconds, int mode)
{
    if (mode < 0 || mode > 3)
        return E_INVALIDARG;
    return worker_->Call([&] {
        auto& w = *worker_;
        w.ExpectPlayable();
        w.SeekTo(std::clamp<int64_t>(milliseconds, 0, MaxTime / TicksPerMs) * TicksPerMs, mode,
                 w.state != State::Playing);
        if (w.state == State::Complete)
            w.state = State::Paused;
        w.Notify(4);
    });
}

HRESULT WindowsMediaPlayer::SetLooping(bool looping)
{
    return worker_->Call([&] {
        worker_->looping = looping;
    });
}

HRESULT WindowsMediaPlayer::SetVolume(float left, float right)
{
    if (!std::isfinite(left) || !std::isfinite(right))
        return E_INVALIDARG;
    return worker_->Call([&] {
        auto& w = *worker_;
        const float l = std::clamp(left, 0.f, 1.f), r = std::clamp(right, 0.f, 1.f);
        if (w.decoder && w.decoder->audioHandle && !VolumeWindowsAudio(w.decoder->audioHandle, l, r))
            throw Failure{MF_E_AUDIO_PLAYBACK_DEVICE_INVALIDATED};
        w.left = l;
        w.right = r;
    });
}

HRESULT WindowsMediaPlayer::Reset()
{
    return worker_->Call([&] {
        auto& w = *worker_;
        w.deferredVideo = {};
        w.decoder.reset();
        w.source = {};
        w.looping = false;
        w.left = w.right = 1;
        w.base = 0;
        w.state = State::Idle;
    });
}

void WindowsMediaPlayer::Release()
{
    auto w = worker_;
    std::unique_lock lock(w->mutex);
    w->closing = true;
    w->changed.notify_all();
    if (w->owner != std::this_thread::get_id())
        w->changed.wait(lock, [&] {
            return w->finished;
        });
}

HRESULT WindowsMediaPlayer::GetPosition(int64_t& milliseconds)
{
    return worker_->Call([&] {
        worker_->ExpectPlayable();
        milliseconds = worker_->Position() / TicksPerMs;
    });
}

HRESULT WindowsMediaPlayer::GetDuration(int64_t& milliseconds)
{
    return worker_->Call([&] {
        worker_->ExpectPlayable();
        auto duration = worker_->decoder->duration;
        milliseconds = duration < 0 ? -1 : duration / TicksPerMs;
    });
}

HRESULT WindowsMediaPlayer::GetTracks(std::vector<WindowsMediaTrack>& tracks)
{
    return worker_->Call([&] {
        worker_->ExpectPlayable();
        tracks = worker_->decoder->tracks;
    });
}

HRESULT WindowsMediaPlayer::IsPlaying(bool& playing)
{
    return worker_->Call([&] {
        if (worker_->state == State::Error)
            throw Failure{MF_E_INVALIDREQUEST};
        playing = worker_->state == State::Playing;
    });
}

void WindowsMediaPlayer::GetVideoSize(int& width, int& height)
{
    width = height = 0;
    worker_->Call([&] {
        if (worker_->decoder) {
            width = worker_->decoder->width;
            height = worker_->decoder->height;
        }
    });
}

bool WindowsMediaPlayer::IsLooping()
{
    bool value = false;
    worker_->Call([&] {
        value = worker_->looping;
    });
    return value;
}
}

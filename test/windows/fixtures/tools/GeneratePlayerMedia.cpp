#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;
constexpr UINT32 width = 160, height = 96, fps = 10, rate = 48000;

void Check(HRESULT result)
{
    if (FAILED(result)) {
        char message[80];
        std::snprintf(message, sizeof(message), "MP4 fixture generation failed (0x%08lx)", result);
        throw std::runtime_error(message);
    }
}

ComPtr<IMFMediaType> VideoType(GUID subtype)
{
    ComPtr<IMFMediaType> type;
    Check(MFCreateMediaType(&type));
    Check(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
    Check(type->SetGUID(MF_MT_SUBTYPE, subtype));
    Check(MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, width, height));
    Check(MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, fps, 1));
    Check(MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1));
    Check(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive));
    return type;
}

ComPtr<IMFMediaType> AudioType(GUID subtype, UINT32 bytesPerSecond)
{
    ComPtr<IMFMediaType> type;
    Check(MFCreateMediaType(&type));
    Check(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio));
    Check(type->SetGUID(MF_MT_SUBTYPE, subtype));
    Check(type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2));
    Check(type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, rate));
    Check(type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16));
    Check(type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, bytesPerSecond));
    return type;
}

void Write(IMFSinkWriter* writer, DWORD stream, UINT32 frame, const void* data, DWORD size)
{
    ComPtr<IMFMediaBuffer> buffer;
    Check(MFCreateMemoryBuffer(size, &buffer));
    BYTE* dest;
    Check(buffer->Lock(&dest, nullptr, nullptr));
    std::memcpy(dest, data, size);
    Check(buffer->Unlock());
    Check(buffer->SetCurrentLength(size));
    ComPtr<IMFSample> sample;
    Check(MFCreateSample(&sample));
    Check(sample->AddBuffer(buffer.Get()));
    constexpr LONGLONG duration = 10000000 / fps;
    Check(sample->SetSampleTime(frame * duration));
    Check(sample->SetSampleDuration(duration));
    Check(writer->WriteSample(stream, sample.Get()));
}

void Generate(const wchar_t* path)
{
    ComPtr<IMFSinkWriter> writer;
    Check(MFCreateSinkWriterFromURL(path, nullptr, nullptr, &writer));
    DWORD video, audio;
    auto h264 = VideoType(MFVideoFormat_H264);
    Check(h264->SetUINT32(MF_MT_AVG_BITRATE, 128000));
    Check(writer->AddStream(h264.Get(), &video));
    auto aac = AudioType(MFAudioFormat_AAC, 16000);
    Check(writer->AddStream(aac.Get(), &audio));
    auto nv12 = VideoType(MFVideoFormat_NV12);
    Check(writer->SetInputMediaType(video, nv12.Get(), nullptr));
    auto pcm = AudioType(MFAudioFormat_PCM, rate * 4);
    Check(pcm->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4));
    Check(writer->SetInputMediaType(audio, pcm.Get(), nullptr));
    Check(writer->BeginWriting());
    constexpr size_t luma = width * height;
    std::vector<BYTE> image(luma * 3 / 2);
    std::vector<short> samples(rate / fps * 2);
    for (UINT32 frame = 0; frame < 2 * fps; ++frame) {
        const bool red = frame < fps;
        std::fill_n(image.begin(), luma, red ? 81 : 41);
        for (size_t i = luma; i < image.size(); i += 2) {
            image[i] = red ? 90 : 240;
            image[i + 1] = red ? 240 : 110;
        }
        Write(writer.Get(), video, frame, image.data(), static_cast<DWORD>(image.size()));
        for (size_t i = 0; i < samples.size() / 2; ++i) {
            const double phase = (frame * (rate / fps) + i) * 6.283185307179586 / rate;
            samples[2 * i] = static_cast<short>(5000 * std::sin(phase * 997));
            samples[2 * i + 1] = static_cast<short>(5000 * std::sin(phase * 1499));
        }
        Write(writer.Get(), audio, frame, samples.data(), static_cast<DWORD>(samples.size() * sizeof(short)));
    }
    Check(writer->Finalize());
}
}

int wmain(int argc, wchar_t** argv)
try {
    if (argc != 2)
        throw std::invalid_argument("Expected an MP4 output path");
    Check(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    Check(MFStartup(MF_VERSION));
    Generate(argv[1]);
    Check(MFShutdown());
    CoUninitialize();
    return 0;
}
catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}

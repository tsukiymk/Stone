#pragma once

#include <filesystem>
#include <functional>

namespace stone::windows::test {
enum class LoopbackSignal {
    AudioTrackTones,
    PlayerStereoTones,
    AudiblePcm
};
void WithAudioLoopback(const std::function<void()>& test, const std::filesystem::path& output,
                       unsigned long process = 0, LoopbackSignal signal = LoopbackSignal::AudioTrackTones);
}

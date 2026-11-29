#pragma once
#include <cstdint>
#include <memory>
#include <vector>

namespace stone::windows {
inline constexpr char Arm64BridgeMathName[] = "/stone/native-bridge/arm64/libm.so";
std::shared_ptr<const std::vector<uint8_t>> ReadArtNativeBridgeMath();
}

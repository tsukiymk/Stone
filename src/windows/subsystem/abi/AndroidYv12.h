#pragma once

#include <cstddef>
#include <cstdint>

namespace stone::windows {
inline constexpr int32_t AndroidYv12 = 0x32315659;

// Android ImageFormat.YV12 uses 16-byte row alignment in each of its Y, Cr and Cb planes.
struct AndroidYv12Layout {
    uint32_t stride, chromaStride;
    size_t crOffset, cbOffset, bytes;

    static constexpr AndroidYv12Layout FromStride(uint32_t stride, uint32_t height)
    {
        const auto chromaStride = (stride / 2 + 15u) & ~15u;
        const auto luma = size_t(stride) * height;
        const auto chroma = size_t(chromaStride) * (height / 2);
        return {stride, chromaStride, luma, luma + chroma, luma + 2 * chroma};
    }
};
}

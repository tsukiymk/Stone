#pragma once

#include <algorithm>
#include <cstdint>

namespace stone::windows {
struct YuvColorMatrix {
    int gain, offset, redV, greenU, greenV, blueU;

    static constexpr YuvColorMatrix ForVideo(bool bt709, bool fullRange)
    {
        if (fullRange)
            return bt709 ? YuvColorMatrix{256, 0, 403, 48, 120, 475} : YuvColorMatrix{256, 0, 359, 88, 183, 454};
        return bt709 ? YuvColorMatrix{298, 16, 459, 55, 136, 541} : YuvColorMatrix{298, 16, 409, 100, 208, 516};
    }

    struct Rgb {
        uint8_t red, green, blue;
    };

    Rgb Convert(uint8_t y, uint8_t cb, uint8_t cr) const
    {
        const auto channel = [](int value) {
            return static_cast<uint8_t>(std::clamp((value + 128) >> 8, 0, 255));
        };
        const int luma = gain * (y - offset), u = cb - 128, v = cr - 128;
        return {channel(luma + redV * v), channel(luma - greenU * u - greenV * v), channel(luma + blueU * u)};
    }
};
}

#include "ArtNativeBridgeMath.h"
#include "loader/ElfImage.h"
#include "../../../host/WindowsPath.h"
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

namespace stone::windows {
std::shared_ptr<const std::vector<uint8_t>> ReadArtNativeBridgeMath()
{
    std::wstring value(32768, L'\0');
    const auto length =
        GetEnvironmentVariableW(L"STONE_NATIVE_BRIDGE_ARM64_LIBM", value.data(), static_cast<DWORD>(value.size()));
    if (!length)
        return {};
    if (length >= value.size())
        throw std::runtime_error("Native bridge ARM64 libm path is too long");
    value.resize(length);
    const auto path = ExtendedWindowsPath(std::filesystem::canonical(value));
    if (!std::filesystem::is_regular_file(path))
        throw std::runtime_error("Native bridge ARM64 libm must be a regular ELF file");
    const auto size = std::filesystem::file_size(path);
    if (size < 64 || size > 16 * 1024 * 1024)
        throw std::runtime_error("Native bridge ARM64 libm size is invalid");
    std::ifstream input(path, std::ios::binary);
    auto bytes = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(size));
    if (!input || !input.read(reinterpret_cast<char*>(bytes->data()), static_cast<std::streamsize>(size)))
        throw std::runtime_error("Cannot snapshot native bridge ARM64 libm");
    const ElfImage image(*bytes, ElfImage::Machine::Arm64, true);
    if (!image.Export("floorl", true) || !image.Export("sincosl", true))
        throw std::runtime_error("Native bridge ARM64 libm has no binary128 floorl/sincosl exports");
    for (const auto& dependency : image.Dependencies())
        if (dependency != "libc.so" && dependency != "libdl.so")
            throw std::runtime_error("Unsupported native bridge ARM64 libm dependency: " + dependency);
    return bytes;
}
}

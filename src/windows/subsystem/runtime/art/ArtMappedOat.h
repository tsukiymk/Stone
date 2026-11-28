#pragma once

#include <windows.h>
#include <cstdint>
#include <memory>
#include <span>

namespace stone::windows {
class ArtGsCode;

struct ArtMappedOat {
    uintptr_t begin = 0, end = 0;
    std::unique_ptr<ArtGsCode> code;
    ArtMappedOat();
    ~ArtMappedOat();
};

std::shared_ptr<ArtMappedOat> PrepareArtMappedOat(std::span<uint8_t> mapping, std::span<const uint8_t> file,
                                                  uint64_t fileOffset);
bool DispatchArtMappedOatBreakpoint(uintptr_t address, CONTEXT& context);
bool RecoverArtMappedOatTlsLoad(CONTEXT& context);
}

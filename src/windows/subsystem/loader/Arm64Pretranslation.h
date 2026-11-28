#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace stone::windows {
class ElfImage;

struct Arm64PretranslationResult {
    size_t attempted = 0, compiled = 0, reused = 0, unsupported = 0, rejected = 0;
    bool limited = false;
};

enum class Arm64PretranslationRole {
    Ordinary,
    ArtRuntime
};

// Entries are validated addresses in the caller-owned, protected static ELF.
// Emits cached bytes only; no constructors/guest code run or executable pages publish.
// The image must already have a persistent source registration.
Arm64PretranslationResult PretranslateArm64Blocks(const ElfImage& image, std::span<const uintptr_t> entries,
                                                  size_t maximumEntries = 64);

// Optional, bounded loader warming. Off by default; does not apply to OAT or
// anonymous ART JIT mappings. Failure leaves ordinary runtime dispatch intact.
void PretranslateArm64Image(const ElfImage& image,
                            Arm64PretranslationRole role = Arm64PretranslationRole::Ordinary) noexcept;
}

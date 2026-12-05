#include "../../support/test-suite.h"
#include "../../support/elf-fixtures.h"
#include "cpu/arm64/Arm64BlockJit.h"
#include "cpu/arm64/Arm64Initializer.h"
#include "loader/ElfImage.h"
#include <array>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace stone::windows::test {
namespace {
uint32_t Reference(uint32_t crc, uint64_t value, unsigned bytes, bool castagnoli)
{
    // Independent bit-at-a-time oracle, with no lookup table or host CRC instruction.
    const uint32_t polynomial = castagnoli ? 0x82f63b78 : 0xedb88320;
    for (unsigned bit = 0; bit < bytes * 8; ++bit) {
        const bool feedback = ((crc ^ value) & 1) != 0;
        crc >>= 1;
        if (feedback)
            crc ^= polynomial;
        value >>= 1;
    }
    return crc;
}

uint32_t Instruction(unsigned size, bool castagnoli, unsigned dest = 0, unsigned source = 0, unsigned data = 1)
{
    return 0x1ac04000 | (size == 3 ? 0x80000000 : 0) | (castagnoli ? 0x1000 : 0) | (size << 10) | (data << 16) |
           (source << 5) | dest;
}

auto Image(std::span<const uint32_t> code)
{
    auto bytes = checks::MakeArm64TlsElf();
    STONE_CHECK(code.size_bytes() <= 0x600);
    std::memcpy(bytes.data() + 0x1200, code.data(), code.size_bytes());
    auto image = std::make_unique<ElfImage>(bytes, ElfImage::Machine::Arm64, true);
    image->Protect(ElfImage::Execution::Translated);
    return image;
}

uint64_t Run(const ElfImage& image, std::span<const Arm64Argument> args)
{
    return RunArm64Function(image, image.LoadBias() + 0x1200, 'J', {}, nullptr, nullptr, args);
}
}

void TestArm64Crc32(Suite& suite, bool advertised)
{
    suite.Run("both-polynomials-all-widths-and-register-aliases", [] {
        for (bool castagnoli : {false, true})
            for (unsigned size = 0; size < 4; ++size)
                for (unsigned alias = 0; alias < 5; ++alias) {
                    const auto dest = alias == 1 ? 1u : alias == 4 ? 31u : 0u;
                    const auto source = alias == 2 ? 31u : 0u, data = alias == 3 ? 31u : 1u;
                    const std::array code{Instruction(size, castagnoli, dest, source, data),
                                          dest == 1 ? 0xaa0103e0u : 0xd503201fu, 0xd65f03c0u};
                    const auto image = Image(code);
                    uint64_t random = 0xd3267b8e932a19f1;
                    for (unsigned sample = 0; sample < 64; ++sample) {
                        random ^= random << 13;
                        random ^= random >> 7;
                        random ^= random << 17;
                        const auto seed = random, value = random * 0x9e3779b97f4a7c15ull;
                        const Arm64Argument args[]{{'J', seed}, {'J', value}};
                        const auto expected = dest == 31
                                                  ? seed
                                                  : uint64_t{Reference(source == 31 ? 0 : static_cast<uint32_t>(seed),
                                                                       data == 31 ? 0 : value, 1u << size, castagnoli)};
                        STONE_CHECK(Run(*image, args) == expected);
                    }
                    // Both sources can also alias the destination.
                    const auto same = Image(std::array{Instruction(size, castagnoli, 0, 0, 0), 0xd65f03c0u});
                    const Arm64Argument value{'J', 0xfedcba9876543210};
                    STONE_CHECK(Run(*same, {&value, 1}) == Reference(0x76543210, value.bits, 1u << size, castagnoli));
                }
    });
    suite.Run("known-message-checksums-and-nzcv-preservation", [] {
        for (bool castagnoli : {false, true}) {
            const auto image = Image(std::array{Instruction(0, castagnoli), 0xd65f03c0u});
            uint32_t crc = 0xffffffff;
            for (unsigned char byte : std::string_view("123456789")) {
                const Arm64Argument args[]{{'J', crc}, {'J', byte}};
                crc = static_cast<uint32_t>(Run(*image, args));
            }
            STONE_CHECK((crc ^ 0xffffffff) == (castagnoli ? 0xe3069283 : 0xcbf43926));
            for (unsigned size = 0; size < 4; ++size) {
                const auto flags =
                    Image(std::array{0xd51b4202u, Instruction(size, castagnoli), 0xd53b4200u, 0xd65f03c0u});
                for (unsigned nzcv = 0; nzcv < 16; ++nzcv) {
                    const Arm64Argument args[]{
                        {'J', 0xffffffff}, {'J', 0x0123456789abcdef}, {'J', uint64_t{nzcv} << 28}};
                    STONE_CHECK(Run(*flags, args) == uint64_t{nzcv} << 28);
                }
            }
        }
    });
    suite.Run("reserved-widths-fail-and-native-prefix-falls-back-precisely", [] {
        for (bool castagnoli : {false, true}) {
            for (unsigned size = 0; size < 4; ++size) {
                const auto invalid = Image(std::array{Instruction(size, castagnoli) ^ 0x80000000u, 0xd65f03c0u});
                bool rejected = false;
                try {
                    Run(*invalid, {});
                }
                catch (const std::runtime_error&) {
                    rejected = true;
                }
                STONE_CHECK(rejected);
            }
            std::vector<uint32_t> code(8, 0xd503201f);
            code.insert(code.end(), {0xeb02005f, Instruction(3, castagnoli), 0xd53b4202, 0xaa028000, 0xd65f03c0});
            const auto image = Image(code);
            const Arm64Argument args[]{{'J', 0x12345678}, {'J', 0xfedcba9876543210}};
            const uint64_t expected =
                uint64_t{Reference(0x12345678, args[1].bits, 8, castagnoli)} | 0x6000000000000000ull;
            const auto before = GetArm64BlockStatistics();
            for (unsigned i = 0; i < 160; ++i)
                STONE_CHECK(Run(*image, args) == expected);
            if (Arm64BlockJitEnabled())
                STONE_CHECK(GetArm64BlockStatistics().executions > before.executions);
        }
    });
    suite.Run("getauxval-and-both-ifunc-capability-routes-agree", [advertised] {
        auto bytes = checks::MakeArm64TlsElf();
        const uint32_t code[]{0xaa1e03f3, 0x580000b0, 0xd63f0200, 0xaa1303fe, 0xd65f03c0};
        constexpr uintptr_t token = 0x1234;
        std::memcpy(bytes.data() + 0x1200, code, sizeof(code));
        std::memcpy(bytes.data() + 0x1218, &token, sizeof(token));
        const uint32_t argument[]{0xf9400420, 0xd65f03c0}; // Return __ifunc_arg_t.hwcap.
        // Check x0's capability bits against __ifunc_arg_t.hwcap, while stripping the argument-provided marker.
        const uint32_t consistent[]{0x9240f400, 0xf9400422, 0xca020000, 0xf9400822, 0xaa020000, 0xd65f03c0};
        std::memcpy(bytes.data() + 0x1280, argument, sizeof(argument));
        std::memcpy(bytes.data() + 0x1300, consistent, sizeof(consistent));
        ElfImage image(bytes, ElfImage::Machine::Arm64, true);
        image.Protect(ElfImage::Execution::Translated);
        const auto names = [](uintptr_t value) -> std::string_view {
            return value == token ? "getauxval" : std::string_view{};
        };
        const uint64_t expected = advertised ? 0x80 : 0;
        for (uint64_t type : {16u, 26u}) {
            const Arm64Argument arg{'J', type};
            STONE_CHECK(RunArm64Function(image, image.LoadBias() + 0x1200, 'J', names, nullptr, nullptr, {&arg, 1}) ==
                        (type == 16 ? expected : 0));
        }
        STONE_CHECK(RunArm64IfuncResolver(image, image.LoadBias() + 0x1300, {}, nullptr) == 0);
        STONE_CHECK(RunArm64IfuncResolver(image, image.LoadBias() + 0x1280, {}, nullptr) == expected);
    });
}
}

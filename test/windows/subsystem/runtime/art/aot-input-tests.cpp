#include "../../support/test-suite.h"
#include "runtime/art/ArtAotInput.h"
#include <windows.h>
#include <miniz.h>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace stone::windows::test::checks {
namespace {
struct Entry {
    std::string name;
    std::vector<uint8_t> bytes;
    uint16_t method = 8, flags = 0;
    bool corrupt = false;
};

std::vector<uint8_t> Zip(const std::vector<Entry>& entries)
{
    std::vector<uint8_t> bytes, central;
    const auto u16 = [](auto& out, uint16_t value) {
        out.push_back(static_cast<uint8_t>(value));
        out.push_back(static_cast<uint8_t>(value >> 8));
    };
    const auto u32 = [&](auto& out, uint32_t value) {
        u16(out, static_cast<uint16_t>(value));
        u16(out, static_cast<uint16_t>(value >> 16));
    };
    for (const auto& entry : entries) {
        const auto offset = static_cast<uint32_t>(bytes.size());
        const auto size = static_cast<uint32_t>(entry.bytes.size());
        const auto crc =
            static_cast<uint32_t>(mz_crc32(0, entry.bytes.data(), entry.bytes.size())) ^ (entry.corrupt ? 1u : 0u);
        auto payload = entry.bytes;
        if (entry.method == 8) {
            // One final raw DEFLATE stored block, independently decoded by miniz.
            payload = {1};
            u16(payload, static_cast<uint16_t>(size));
            u16(payload, static_cast<uint16_t>(~size));
            payload.insert(payload.end(), entry.bytes.begin(), entry.bytes.end());
        }
        const auto compressed = static_cast<uint32_t>(payload.size());
        u32(bytes, 0x04034b50);
        u16(bytes, 20);
        u16(bytes, entry.flags);
        u16(bytes, entry.method);
        u16(bytes, 0);
        u16(bytes, 0x21);
        u32(bytes, crc);
        u32(bytes, compressed);
        u32(bytes, size);
        u16(bytes, static_cast<uint16_t>(entry.name.size()));
        u16(bytes, 0);
        bytes.insert(bytes.end(), entry.name.begin(), entry.name.end());
        bytes.insert(bytes.end(), payload.begin(), payload.end());
        u32(central, 0x02014b50);
        u16(central, 20);
        u16(central, 20);
        u16(central, entry.flags);
        u16(central, entry.method);
        u16(central, 0);
        u16(central, 0x21);
        u32(central, crc);
        u32(central, compressed);
        u32(central, size);
        u16(central, static_cast<uint16_t>(entry.name.size()));
        u16(central, 0);
        u16(central, 0);
        u16(central, 0);
        u16(central, 0);
        u32(central, 0);
        u32(central, offset);
        central.insert(central.end(), entry.name.begin(), entry.name.end());
    }
    const auto offset = static_cast<uint32_t>(bytes.size());
    bytes.insert(bytes.end(), central.begin(), central.end());
    u32(bytes, 0x06054b50);
    u16(bytes, 0);
    u16(bytes, 0);
    u16(bytes, static_cast<uint16_t>(entries.size()));
    u16(bytes, static_cast<uint16_t>(entries.size()));
    u32(bytes, static_cast<uint32_t>(central.size()));
    u32(bytes, offset);
    u16(bytes, 0);
    return bytes;
}
}

void CheckArtAotInput()
{
    const std::vector<std::string> startup{"com.example.App", "com.example.Main$Nested", "com.example.App",
                                           "android.app.Application"};
    const auto profile = BuildArtStartupProfile(startup);
    STONE_CHECK(
        profile ==
        "Lcom/example/App;\nHSLcom/example/App;->*\nLcom/example/Main$Nested;\nHSLcom/example/Main$Nested;->*\n");
    for (const auto& invalid : std::vector<std::vector<std::string>>{{},
                                                                     {"android.app.Application"},
                                                                     {"a.b\nHSLbad;->*"},
                                                                     {"a/b"},
                                                                     {"a..b"},
                                                                     std::vector<std::string>(65, "com.example.App")}) {
        bool rejected = false;
        try {
            BuildArtStartupProfile(invalid);
        }
        catch (const std::runtime_error&) {
            rejected = true;
        }
        STONE_CHECK(rejected);
    }
    namespace fs = std::filesystem;
    const auto prefix =
        L"art-aot-input-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    const auto source = fs::current_path() / (prefix + L".source.zip");
    const auto output = fs::current_path() / (prefix + L".output.zip");

    struct Cleanup {
        fs::path source, output;

        ~Cleanup()
        {
            std::error_code ignored;
            SetFileAttributesW(output.c_str(), FILE_ATTRIBUTE_NORMAL);
            fs::remove(source, ignored);
            fs::remove(output, ignored);
        }
    } cleanup{source, output};

    const auto save = [&](const auto& bytes) {
        std::ofstream file(source, std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        file.close();
        STONE_CHECK(bool(file));
    };
    const std::vector<uint8_t> primary(129, 0x31), secondary(257, 0x52);
    const auto valid = Zip({{"classes2.dex", secondary}, {"assets/other.dex", {0xff}}, {"classes.dex", primary, 0}});
    save(valid);
    PrepareArtAotInput(source, output);
    STONE_CHECK(GetFileAttributesW(output.c_str()) & FILE_ATTRIBUTE_READONLY);
    std::ifstream file(output, std::ios::binary);
    const std::vector<uint8_t> prepared((std::istreambuf_iterator<char>(file)), {});
    file.close();

    struct Archive {
        mz_zip_archive zip{};

        ~Archive()
        {
            if (zip.m_pState)
                mz_zip_reader_end(&zip);
        }
    } archive;

    STONE_CHECK(mz_zip_reader_init_mem(&archive.zip, prepared.data(), prepared.size(), 0));
    STONE_CHECK(mz_zip_reader_get_num_files(&archive.zip) == 2);
    for (unsigned i = 0; i < 2; ++i) {
        mz_zip_archive_file_stat info{};
        STONE_CHECK(mz_zip_reader_file_stat(&archive.zip, i, &info));
        const auto& expected = i ? secondary : primary;
        STONE_CHECK(info.m_method == 0 && info.m_uncomp_size == expected.size() &&
                    std::string_view(info.m_filename) == (i ? "classes2.dex" : "classes.dex"));
        const auto local = static_cast<size_t>(info.m_local_header_ofs);
        STONE_CHECK(local + 30 <= prepared.size());
        const auto u16 = [&](size_t offset) {
            return uint16_t(prepared[offset]) | (uint16_t(prepared[offset + 1]) << 8);
        };
        const auto dataOffset = local + 30 + u16(local + 26) + u16(local + 28);
        STONE_CHECK(dataOffset % 4 == 0 && dataOffset + expected.size() <= prepared.size());
        std::vector<uint8_t> extracted(expected.size());
        STONE_CHECK(mz_zip_reader_extract_to_mem(&archive.zip, i, extracted.data(), extracted.size(), 0));
        STONE_CHECK(extracted == expected && info.m_crc32 == mz_crc32(0, expected.data(), expected.size()));
    }
    // Exclusive creation must preserve an existing destination.
    bool rejected = false;
    try {
        PrepareArtAotInput(source, output);
    }
    catch (const std::runtime_error&) {
        rejected = true;
    }
    STONE_CHECK(rejected && fs::file_size(output) == prepared.size());
    STONE_CHECK(SetFileAttributesW(output.c_str(), FILE_ATTRIBUTE_NORMAL));
    fs::remove(output);
    const std::vector<std::vector<uint8_t>> invalid{{1, 2, 3},
                                                    Zip({{"classes2.dex", secondary}}),
                                                    Zip({{"classes.dex", primary}, {"classes.dex", secondary}}),
                                                    Zip({{"classes.dex", primary}, {"classes3.dex", secondary}}),
                                                    Zip({{"classes.dex", primary, 8, 0, true}}),
                                                    Zip({{"classes.dex", primary, 8, 1}}),
                                                    Zip({{"classes.dex", primary, 99}}),
                                                    Zip({{"classes.dex", {}}})};
    for (const auto& bytes : invalid) {
        save(bytes);
        rejected = false;
        try {
            PrepareArtAotInput(source, output);
        }
        catch (const std::runtime_error&) {
            rejected = true;
        }
        STONE_CHECK(rejected && !fs::exists(output));
    }
}
}

#include "ArtAotInput.h"
#include <windows.h>
#include <miniz.h>
#include <array>
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <span>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace stone::windows {
namespace {
void Check(bool value, const char* message)
{
    if (!value)
        throw std::runtime_error(message);
}

struct Handle {
    HANDLE value;

    explicit Handle(HANDLE handle) : value(handle == INVALID_HANDLE_VALUE ? nullptr : handle)
    {
    }

    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;

    ~Handle()
    {
        if (value)
            CloseHandle(value);
    }
};

void U16(std::vector<uint8_t>& out, uint16_t value)
{
    out.push_back(static_cast<uint8_t>(value));
    out.push_back(static_cast<uint8_t>(value >> 8));
}

void U32(std::vector<uint8_t>& out, uint32_t value)
{
    U16(out, static_cast<uint16_t>(value));
    U16(out, static_cast<uint16_t>(value >> 16));
}
}

std::string BuildArtStartupProfile(std::span<const std::string> classes)
{
    Check(classes.size() <= 64, "Too many startup AOT classes");
    std::set<std::string> selected;
    for (auto name : classes) {
        if (name.empty())
            continue;
        Check(name.size() <= 1024 && name.find_first_of(" /\\;[]()<>:\r\n\t") == name.npos &&
                  name.find('\0') == name.npos && name.front() != '.' && name.back() != '.' &&
                  name.find("..") == name.npos,
              "Invalid startup AOT class name");
        if (name.starts_with("android.") || name.starts_with("java.") || name.starts_with("javax.") ||
            name.starts_with("dalvik.") || name.starts_with("sun."))
            continue;
        std::replace(name.begin(), name.end(), '.', '/');
        selected.insert(std::move(name));
    }
    Check(!selected.empty(), "Startup AOT requires an APK Application, launcher or provider class");
    std::string result;
    for (const auto& name : selected)
        result += "L" + name + ";\nHSL" + name + ";->*\n";
    return result;
}

void PrepareArtAotInput(const std::filesystem::path& apk, const std::filesystem::path& output)
{
    Handle source(CreateFileW(apk.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
    LARGE_INTEGER length{};
    Check(source.value && GetFileSizeEx(source.value, &length) && length.QuadPart > 0 &&
              static_cast<uint64_t>(length.QuadPart) <= (uint64_t{2} << 30),
          "Invalid or oversized APK for AOT input preparation");
    Handle section(CreateFileMappingW(source.value, nullptr, PAGE_READONLY, 0, 0, nullptr));
    Check(section.value != nullptr, "Could not map APK for AOT input preparation");
    std::unique_ptr<void, decltype(&UnmapViewOfFile)> view(
        MapViewOfFile(section.value, FILE_MAP_READ, 0, 0, static_cast<size_t>(length.QuadPart)), &UnmapViewOfFile);
    Check(view != nullptr, "Could not read APK for AOT input preparation");

    struct Archive {
        mz_zip_archive zip{};

        ~Archive()
        {
            if (zip.m_pState)
                mz_zip_reader_end(&zip);
        }
    } archive;

    Check(mz_zip_reader_init_mem(&archive.zip, view.get(), static_cast<size_t>(length.QuadPart), 0) != 0,
          "Invalid APK ZIP for AOT input preparation");
    const auto count = mz_zip_reader_get_num_files(&archive.zip);
    Check(count <= 262144, "Too many APK ZIP entries for AOT input preparation");
    std::map<unsigned, mz_zip_archive_file_stat> dex;
    for (mz_uint index = 0; index < count; ++index) {
        std::array<char, 64> name{};
        const auto needed = mz_zip_reader_get_filename(&archive.zip, index, nullptr, 0);
        if (!needed || needed > name.size())
            continue;
        Check(mz_zip_reader_get_filename(&archive.zip, index, name.data(), static_cast<mz_uint>(name.size())) == needed,
              "Could not read APK ZIP entry name");
        const std::string_view filename(name.data(), needed - 1);
        unsigned number = 0;
        if (filename == "classes.dex")
            number = 1;
        else if (filename.starts_with("classes") && filename.ends_with(".dex")) {
            const auto digits = filename.substr(7, filename.size() - 11);
            if (digits.empty() || digits.front() == '0')
                continue;
            const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), number);
            if (parsed.ec != std::errc{} || parsed.ptr != digits.data() + digits.size() || number < 2)
                continue;
        }
        if (!number)
            continue;
        Check(number <= 256, "Too many APK DEX files for AOT input preparation");
        mz_zip_archive_file_stat info{};
        Check(mz_zip_reader_file_stat(&archive.zip, index, &info) && !info.m_is_directory && !info.m_is_encrypted &&
                  (info.m_method == 0 || info.m_method == 8),
              "Unsupported APK DEX compression or encryption");
        Check(dex.emplace(number, info).second, "Duplicate APK DEX entry");
    }
    Check(!dex.empty() && dex.begin()->first == 1 && dex.rbegin()->first == dex.size(),
          "APK AOT input requires a contiguous primary/multidex set");
    uint64_t total = 0;
    for (const auto& [number, info] : dex) {
        Check(info.m_uncomp_size && info.m_uncomp_size <= (uint64_t{256} << 20), "APK DEX exceeds AOT size limit");
        total += info.m_uncomp_size;
        Check(total <= (uint64_t{512} << 20), "APK DEX set exceeds AOT size limit");
    }

    struct Cleanup {
        const std::filesystem::path& file;
        bool created = false, complete = false;

        ~Cleanup()
        {
            if (created && !complete)
                DeleteFileW(file.c_str());
        }
    } cleanup{output};

    Handle target(CreateFileW(output.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL, nullptr));
    Check(target.value != nullptr, "Could not create exclusive APK AOT input snapshot");
    cleanup.created = true;
    uint32_t position = 0;
    const auto write = [&](std::span<const uint8_t> bytes) {
        DWORD written = 0;
        Check(bytes.size() <= UINT32_MAX - position &&
                  WriteFile(target.value, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
                  written == bytes.size(),
              "Could not write APK AOT input snapshot");
        position += written;
    };
    std::vector<uint8_t> central;
    for (const auto& [number, info] : dex) {
        const auto name = number == 1 ? std::string("classes.dex") : "classes" + std::to_string(number) + ".dex";
        std::vector<uint8_t> contents(static_cast<size_t>(info.m_uncomp_size));
        Check(mz_zip_reader_extract_to_mem(&archive.zip, info.m_file_index, contents.data(), contents.size(), 0) &&
                  mz_crc32(0, contents.data(), contents.size()) == info.m_crc32,
              "APK DEX extraction or CRC verification failed");
        const auto offset = position;
        const auto size = static_cast<uint32_t>(contents.size());
        // ART maps stored DEX directly only when its bytes are four-byte aligned.
        // Use a valid local ZIP extra field instead of modifying the DEX bytes.
        const auto padding = static_cast<uint16_t>((4 - (offset + 30 + name.size() + 4) % 4) % 4);
        std::vector<uint8_t> extra;
        U16(extra, 0xffff);
        U16(extra, padding);
        extra.resize(4 + padding);
        std::vector<uint8_t> header;
        U32(header, 0x04034b50);
        U16(header, 20);
        U16(header, 0);
        U16(header, 0);
        U16(header, 0);
        U16(header, 0x21);
        U32(header, info.m_crc32);
        U32(header, size);
        U32(header, size);
        U16(header, static_cast<uint16_t>(name.size()));
        U16(header, static_cast<uint16_t>(extra.size()));
        write(header);
        write({reinterpret_cast<const uint8_t*>(name.data()), name.size()});
        write(extra);
        write(contents);
        U32(central, 0x02014b50);
        U16(central, 20);
        U16(central, 20);
        U16(central, 0);
        U16(central, 0);
        U16(central, 0);
        U16(central, 0x21);
        U32(central, info.m_crc32);
        U32(central, size);
        U32(central, size);
        U16(central, static_cast<uint16_t>(name.size()));
        U16(central, 0);
        U16(central, 0);
        U16(central, 0);
        U16(central, 0);
        U32(central, 0);
        U32(central, offset);
        central.insert(central.end(), name.begin(), name.end());
    }
    const auto centralOffset = position;
    write(central);
    std::vector<uint8_t> end;
    U32(end, 0x06054b50);
    U16(end, 0);
    U16(end, 0);
    U16(end, static_cast<uint16_t>(dex.size()));
    U16(end, static_cast<uint16_t>(dex.size()));
    U32(end, static_cast<uint32_t>(central.size()));
    U32(end, centralOffset);
    U16(end, 0);
    write(end);
    Check(FlushFileBuffers(target.value) != 0, "Could not flush APK AOT input snapshot");
    Check(SetFileAttributesW(output.c_str(), FILE_ATTRIBUTE_READONLY) != 0, "Could not seal APK AOT input snapshot");
    cleanup.complete = true;
}
}

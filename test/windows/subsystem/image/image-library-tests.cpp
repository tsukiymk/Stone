#include "../support/test-suite.h"
#include "runtime/art/ArtRuntime.h"

#include "hle/system/stub-libsqlite.h"
#include "hle/system/stub-libz.h"
#include "cpu/arm64/Arm64Initializer.h"
#include <sqlite3.h>
#include <windows.h>

#include <array>
#include <fstream>
#include <iostream>
#include <sstream>
#include <vector>

namespace stone::windows::test {
namespace {
std::wstring Quote(std::wstring_view argument)
{
    std::wstring result = L"\"";
    size_t slashes = 0;
    for (const auto value : argument) {
        if (value == L'\\') {
            ++slashes;
            continue;
        }
        result.append(slashes * (value == L'"' ? 2 : 1), L'\\');
        slashes = 0;
        if (value == L'"')
            result += L'\\';
        result += value;
    }
    result.append(slashes * 2, L'\\');
    return result + L'"';
}

void RunTool(const std::vector<std::wstring>& arguments)
{
    wchar_t executable[32768]{};
    const auto size = GetEnvironmentVariableW(L"STONE_IMAGE_TOOLS", executable, 32768);
    STONE_CHECK(size && size < 32768);
    std::wstring command = Quote(executable);
    for (const auto& argument : arguments)
        command += L' ' + Quote(argument);
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    STONE_CHECK(CreateProcessW(executable, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr,
                               &startup, &process));
    CloseHandle(process.hThread);
    const auto wait = WaitForSingleObject(process.hProcess, 300000);
    if (wait != WAIT_OBJECT_0)
        TerminateProcess(process.hProcess, ERROR_TIMEOUT);
    DWORD code = 1;
    const auto exited = GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    STONE_CHECK(wait == WAIT_OBJECT_0 && exited && code == 0 && !GetModuleHandleW(L"jvm.dll"));
}

std::vector<uint8_t> ReadFile(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    STONE_CHECK(input);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(input), {});
}

std::vector<uint8_t> Extract(const std::filesystem::path& image, std::wstring_view directory, std::wstring_view name)
{
    const auto target = std::filesystem::current_path() / L"image-extraction" / name;
    RunTool({L"--extract-file", image.wstring(), std::wstring(directory), std::wstring(name), target.wstring()});
    return ReadFile(target);
}

void CheckSqlite(std::span<const uint8_t> bytes)
{
    LoadImageSqlite(bytes);
    const auto registerVfs = reinterpret_cast<int (*)(sqlite3_vfs*, int)>(SqliteExport("sqlite3_vfs_register", "(LI)"));
    const auto open = reinterpret_cast<int (*)(const char*, sqlite3**)>(SqliteExport("sqlite3_open", "(LL)"));
    const auto close = reinterpret_cast<int (*)(sqlite3*)>(SqliteExport("sqlite3_close", "(L)"));
    const auto prepare = reinterpret_cast<int (*)(sqlite3*, const char*, int, sqlite3_stmt**, const char**)>(
        SqliteExport("sqlite3_prepare_v2", "(LLILL)"));
    const auto step = reinterpret_cast<int (*)(sqlite3_stmt*)>(SqliteExport("sqlite3_step", "(L)"));
    const auto value = reinterpret_cast<int (*)(sqlite3_stmt*, int)>(SqliteExport("sqlite3_column_int", "(LI)"));
    const auto finalize = reinterpret_cast<int (*)(sqlite3_stmt*)>(SqliteExport("sqlite3_finalize", "(L)"));
    STONE_CHECK(registerVfs(WindowsSqliteVfs(), 1) == SQLITE_OK);
    sqlite3* database = nullptr;
    STONE_CHECK(open(":memory:", &database) == SQLITE_OK && database);
    sqlite3_stmt* statement = nullptr;
    const int prepared = prepare(database, "select 40+2", -1, &statement, nullptr);
    const int result = prepared == SQLITE_OK ? step(statement) : prepared;
    const int actual = result == SQLITE_ROW ? value(statement, 0) : -1;
    if (statement)
        finalize(statement);
    STONE_CHECK(close(database) == SQLITE_OK);
    STONE_CHECK(result == SQLITE_ROW && actual == 42);
}
}

void TestImage(Suite& suite, int api, const std::filesystem::path& image)
{
    std::cout << std::unitbuf;
    suite.Run("system-image-api-metadata", [&] {
        const auto props = Extract(image, L"", L"build.prop");
        std::istringstream lines(std::string(props.begin(), props.end()));
        for (std::string line; std::getline(lines, line);) {
            if (line.ends_with('\r'))
                line.pop_back();
            if (line.starts_with("ro.build.version.sdk=") || line.starts_with("ro.system.build.version.sdk=")) {
                STONE_CHECK(line.substr(line.find('=') + 1) == std::to_string(api));
                return;
            }
        }
        throw std::runtime_error("system image SDK property is missing");
    });
    suite.Run("libsqlite-image-query", [&] {
        CheckSqlite(Extract(image, L"lib64", L"libsqlite.so"));
    });
    suite.Run("libz-image-crc32", [&] {
        const auto bytes = Extract(image, L"lib64", L"libz.so");
        LoadNativeSystemElf("libz.so", bytes);
        constexpr char text[] = "123456789";
        std::array<uint64_t, 8> args{0, reinterpret_cast<uintptr_t>(text), sizeof(text) - 1};
        const auto memory = [&](uintptr_t address, unsigned size, bool write) -> uint8_t* {
            STONE_CHECK(address == args[1] && size == args[2] && !write);
            return reinterpret_cast<uint8_t*>(address);
        };
        STONE_CHECK(CallArm64Zlib("crc32", args, memory, {}) == 0xcbf43926);
    });
    suite.Run("libz-image-adler32-and-deflate-reset-roundtrip", [&] {
        struct Stream {
            uintptr_t nextIn = 0;
            uint32_t availIn = 0;
            uint64_t totalIn = 0;
            uintptr_t nextOut = 0;
            uint32_t availOut = 0;
            uint64_t totalOut = 0;
            uintptr_t message = 0, state = 0, allocate = 0, release = 0, opaque = 0;
            int32_t dataType = 0;
            uint64_t adler = 0, reserved = 0;
        } stream;
        static_assert(sizeof(Stream) == 112);
        constexpr char text[] = "123456789";
        const char version[] = "1.2.13";
        const auto versionAddress = reinterpret_cast<uintptr_t>(version);
        std::array<uint8_t, 128> encoded{}, repeated{}, decoded{};
        uint64_t decodedLength = decoded.size();
        const std::array<std::span<const uint8_t>, 6> regions{
            std::span(reinterpret_cast<const uint8_t*>(&stream), sizeof(stream)),
            std::span(reinterpret_cast<const uint8_t*>(text), sizeof(text)),
            encoded,
            repeated,
            decoded,
            std::span(reinterpret_cast<const uint8_t*>(&decodedLength), sizeof(decodedLength))};
        const auto memory = [&](uintptr_t address, unsigned size, bool write) -> uint8_t* {
            for (size_t i = 0; i < regions.size(); ++i) {
                const auto base = reinterpret_cast<uintptr_t>(regions[i].data());
                if (address >= base && address - base <= regions[i].size() &&
                    size <= regions[i].size() - (address - base) && (!write || i != 1))
                    return reinterpret_cast<uint8_t*>(address);
            }
            throw std::runtime_error("zlib accessed memory outside its test buffers");
        };
        const auto string = [&](uintptr_t address, unsigned) {
            STONE_CHECK(address == versionAddress);
            return std::string(version);
        };
        const auto call = [&](std::string_view name, std::array<uint64_t, 8> args) {
            return static_cast<int32_t>(CallArm64Zlib(name, args, memory, string));
        };
        const auto address = reinterpret_cast<uintptr_t>(&stream), source = reinterpret_cast<uintptr_t>(text);
        STONE_CHECK(Libz("adler32") && Libz("deflateReset"));
        STONE_CHECK(call("adler32", {0, 0, 0}) == 1);
        const auto seed = call("adler32", {1, source, 4});
        STONE_CHECK(call("adler32", {static_cast<uint32_t>(seed), source + 4, 5}) == 0x091e01de);
        STONE_CHECK(call("deflateReset", {address}) == -2);
        STONE_CHECK(call("deflateInit2_", {address, 6, 8, 15, 8, 0, versionAddress, sizeof(stream)}) == 0);
        const auto compress = [&](auto& output) {
            stream.nextIn = source;
            stream.availIn = sizeof(text) - 1;
            stream.nextOut = reinterpret_cast<uintptr_t>(output.data());
            stream.availOut = static_cast<uint32_t>(output.size());
            STONE_CHECK(call("deflate", {address, 4}) == 1 && stream.totalIn == sizeof(text) - 1);
            return stream.totalOut;
        };
        const auto size = compress(encoded);
        STONE_CHECK(call("deflateReset", {address}) == 0 && stream.totalIn == 0 && stream.totalOut == 0 &&
                    stream.adler == 1);
        STONE_CHECK(compress(repeated) == size && encoded == repeated);
        STONE_CHECK(call("deflateEnd", {address}) == 0 && call("deflateReset", {address}) == -2);
        const auto flags = call("zlibCompileFlags", {});
        STONE_CHECK((flags & 3) == 1 && ((flags >> 2) & 3) == 2 && ((flags >> 4) & 3) == 2);
        const auto decompress = [&] {
            return call("uncompress",
                        {reinterpret_cast<uintptr_t>(decoded.data()), reinterpret_cast<uintptr_t>(&decodedLength),
                         reinterpret_cast<uintptr_t>(encoded.data()), size});
        };
        STONE_CHECK(decompress() == 0 && decodedLength == sizeof(text) - 1 &&
                    std::memcmp(decoded.data(), text, sizeof(text) - 1) == 0);
        decodedLength = 1;
        STONE_CHECK(decompress() == -5 && decodedLength <= 1);
        STONE_CHECK(call("uncompress", {0, 0, 0, 0}) == -2);
        stream = {};
        STONE_CHECK(call("inflateInit_", {address, versionAddress, sizeof(stream)}) == 0);
        stream.nextIn = reinterpret_cast<uintptr_t>(encoded.data());
        stream.availIn = static_cast<uint32_t>(size);
        stream.nextOut = reinterpret_cast<uintptr_t>(decoded.data());
        stream.availOut = static_cast<uint32_t>(decoded.size());
        STONE_CHECK(call("inflate", {address, 4}) == 1 && stream.totalOut == sizeof(text) - 1 &&
                    std::memcmp(decoded.data(), text, sizeof(text) - 1) == 0);
        STONE_CHECK(call("inflateEnd", {address}) == 0);
        stream = {};
        STONE_CHECK(call("deflateInit_", {address, 6, versionAddress, sizeof(stream)}) == 0);
        STONE_CHECK(CallArm64Zlib("deflateBound", std::array<uint64_t, 8>{address, sizeof(text) - 1}, memory, string) >=
                    size);
        STONE_CHECK(compress(repeated) == size && call("deflateEnd", {address}) == 0);
        decodedLength = repeated.size();
        STONE_CHECK(call("compress", {reinterpret_cast<uintptr_t>(repeated.data()),
                                      reinterpret_cast<uintptr_t>(&decodedLength), source, sizeof(text) - 1}) == 0);
        STONE_CHECK(decodedLength == size && repeated == encoded);
        STONE_CHECK(CallArm64Zlib("compressBound", std::array<uint64_t, 8>{sizeof(text) - 1}, memory, string) >= size);
        const auto* versionCopy =
            reinterpret_cast<const char*>(CallArm64Zlib("zlibVersion", std::array<uint64_t, 8>{}, memory, string));
        STONE_CHECK(versionCopy && versionCopy[0] == '1' && versionCopy[1] == '.');
        const auto* table = reinterpret_cast<const uint32_t*>(
            CallArm64Zlib("get_crc_table", std::array<uint64_t, 8>{}, memory, string));
        uint32_t crc = UINT32_MAX;
        for (size_t i = 0; i < sizeof(text) - 1; ++i)
            crc = table[(crc ^ text[i]) & 255] ^ (crc >> 8);
        STONE_CHECK((crc ^ UINT32_MAX) == 0xcbf43926);
    });
    suite.Run("libz-image-custom-gzip-header-and-reset", [&] {
        struct Stream {
            uintptr_t nextIn = 0;
            uint32_t availIn = 0;
            uint64_t totalIn = 0;
            uintptr_t nextOut = 0;
            uint32_t availOut = 0;
            uint64_t totalOut = 0;
            uintptr_t message = 0, state = 0, allocate = 0, release = 0, opaque = 0;
            int32_t dataType = 0;
            uint64_t adler = 0, reserved = 0;
        } stream;
        struct Header {
            int32_t text = 1;
            uint64_t time = 0;
            int32_t xflags = 0, os = 13;
            uintptr_t extra = 0;
            uint32_t extraLength = 0, extraMaximum = 0;
            uintptr_t name = 0;
            uint32_t nameMaximum = 0;
            uintptr_t comment = 0;
            uint32_t commentMaximum = 0;
            int32_t headerCrc = 1, done = 0;
        } header;
        static_assert(sizeof(Stream) == 112 && sizeof(Header) == 80);
        const char version[] = "1.2.13", text[] = "actual image gzip header";
        char name[] = "stone.txt", comment[] = "native bridge";
        std::array<uint8_t, 2> extra{0xde, 0xad};
        std::array<uint8_t, 256> encoded{}, decoded{};
        header.extra = reinterpret_cast<uintptr_t>(extra.data());
        header.extraLength = static_cast<uint32_t>(extra.size());
        header.name = reinterpret_cast<uintptr_t>(name);
        header.comment = reinterpret_cast<uintptr_t>(comment);
        const std::array<std::span<const uint8_t>, 7> regions{
            std::span(reinterpret_cast<const uint8_t*>(&stream), sizeof(stream)),
            std::span(reinterpret_cast<const uint8_t*>(&header), sizeof(header)),
            std::span(reinterpret_cast<const uint8_t*>(text), sizeof(text)),
            extra,
            encoded,
            decoded,
            std::span(reinterpret_cast<const uint8_t*>(name), sizeof(name))};
        const auto memory = [&](uintptr_t address, unsigned size, bool write) -> uint8_t* {
            for (size_t index = 0; index < regions.size(); ++index) {
                const auto base = reinterpret_cast<uintptr_t>(regions[index].data());
                if (address >= base && address - base <= regions[index].size() &&
                    size <= regions[index].size() - (address - base) &&
                    (!write || index == 0 || index == 4 || index == 5))
                    return reinterpret_cast<uint8_t*>(address);
            }
            throw std::runtime_error("gzip header accessed memory outside its test buffers");
        };
        const auto string = [&](uintptr_t address, unsigned limit) {
            for (const auto* value : {version, static_cast<const char*>(name), static_cast<const char*>(comment)})
                if (address == reinterpret_cast<uintptr_t>(value) && std::strlen(value) < limit)
                    return std::string(value);
            throw std::runtime_error("gzip header read an invalid string");
        };
        const auto address = reinterpret_cast<uintptr_t>(&stream),
                   versionAddress = reinterpret_cast<uintptr_t>(version);
        const auto call = [&](std::string_view operation, std::array<uint64_t, 8> arguments) {
            return static_cast<int32_t>(CallArm64Zlib(operation, arguments, memory, string));
        };
        STONE_CHECK(Libz("deflateSetHeader"));
        STONE_CHECK(call("deflateSetHeader", {address, 1}) == -2);
        STONE_CHECK(call("deflateInit2_", {address, 6, 8, 15, 8, 0, versionAddress, sizeof(stream)}) == 0);
        STONE_CHECK(call("deflateSetHeader", {address, 1}) == -2); // Non-gzip rejects before reading the header.
        STONE_CHECK(call("deflateEnd", {address}) == 0);
        stream = {};
        STONE_CHECK(call("deflateInit2_", {address, 6, 8, 31, 8, 0, versionAddress, sizeof(stream)}) == 0);
        STONE_CHECK(call("deflateSetHeader", {address, reinterpret_cast<uintptr_t>(&header)}) == 0);
        header.time = 0x12345678;
        name[0] = 'S'; // zlib retains the supplied header until compression consumes it.
        const auto compress = [&] {
            stream.nextIn = reinterpret_cast<uintptr_t>(text);
            stream.availIn = sizeof(text) - 1;
            int result = 0;
            for (size_t attempt = 0; attempt < encoded.size() && result == 0; ++attempt) {
                stream.nextOut = reinterpret_cast<uintptr_t>(encoded.data() + stream.totalOut);
                stream.availOut = 1;
                result = call("deflate", {address, 4});
            }
            STONE_CHECK(result == 1 && stream.totalIn == sizeof(text) - 1);
            return static_cast<uint32_t>(stream.totalOut);
        };
        const auto size = compress();
        STONE_CHECK(encoded[0] == 0x1f && encoded[1] == 0x8b && encoded[3] == 31 && encoded[4] == 0x78 &&
                    encoded[7] == 0x12 && encoded[9] == 13 && encoded[10] == 2 && encoded[12] == 0xde &&
                    encoded[13] == 0xad && std::memcmp(encoded.data() + 14, "Stone.txt", sizeof(name)) == 0);
        STONE_CHECK(call("deflateReset", {address}) == 0);
        compress();
        STONE_CHECK(encoded[3] == 31 && encoded[4] == 0x78);
        STONE_CHECK(call("deflateReset", {address}) == 0 && call("deflateSetHeader", {address, 0}) == 0);
        compress();
        STONE_CHECK(encoded[3] == 0 && encoded[4] == 0);
        STONE_CHECK(call("deflateEnd", {address}) == 0);
        // Recreate the custom header stream and validate its header CRC and payload with image inflate.
        stream = {};
        STONE_CHECK(call("deflateInit2_", {address, 6, 8, 31, 8, 0, versionAddress, sizeof(stream)}) == 0);
        STONE_CHECK(call("deflateSetHeader", {address, reinterpret_cast<uintptr_t>(&header)}) == 0);
        STONE_CHECK(compress() == size && call("deflateEnd", {address}) == 0);
        stream = {};
        STONE_CHECK(call("inflateInit2_", {address, 47, versionAddress, sizeof(stream)}) == 0);
        stream.nextIn = reinterpret_cast<uintptr_t>(encoded.data());
        stream.availIn = size;
        stream.nextOut = reinterpret_cast<uintptr_t>(decoded.data());
        stream.availOut = static_cast<uint32_t>(decoded.size());
        STONE_CHECK(call("inflate", {address, 4}) == 1 && stream.totalOut == sizeof(text) - 1 &&
                    std::memcmp(decoded.data(), text, sizeof(text) - 1) == 0);
        STONE_CHECK(call("inflateEnd", {address}) == 0 && call("deflateSetHeader", {address, 0}) == -2);
    });
    suite.Run("libz-image-gzip-file-roundtrip-rewind-and-handle-lifetime", [&] {
        const auto file = std::filesystem::current_path() / L"zlib-roundtrip.gz";
        const auto utf8 = file.u8string();
        const std::string path(utf8.begin(), utf8.end()), writeMode = "wb", readMode = "rb", text = "gzip line\n";
        const std::array<std::string_view, 4> strings{path, writeMode, readMode, text};
        std::array<char, 64> output{};
        const auto string = [&](uintptr_t address, unsigned limit) {
            for (const auto value : strings)
                if (address == reinterpret_cast<uintptr_t>(value.data()) && value.size() < limit)
                    return std::string(value);
            throw std::runtime_error("gzip read an unowned input string");
        };
        const auto memory = [&](uintptr_t address, unsigned size, bool write) -> uint8_t* {
            STONE_CHECK(write && address == reinterpret_cast<uintptr_t>(output.data()) && size <= output.size());
            return reinterpret_cast<uint8_t*>(output.data());
        };
        const auto call = [&](std::string_view name, std::array<uint64_t, 8> args) {
            return CallArm64Zlib(name, args, memory, string);
        };
        const auto name = reinterpret_cast<uintptr_t>(path.c_str());
        auto handle = call("gzopen", {name, reinterpret_cast<uintptr_t>(writeMode.c_str())});
        STONE_CHECK(handle);
        STONE_CHECK(call("gzputs", {handle, reinterpret_cast<uintptr_t>(text.c_str())}) == text.size());
        STONE_CHECK(call("gzclose", {handle}) == 0);
        STONE_CHECK(static_cast<int32_t>(call("gzclose", {handle})) == -2);
        const auto bytes = ReadFile(file);
        STONE_CHECK(bytes.size() > 2 && bytes[0] == 0x1f && bytes[1] == 0x8b);
        handle = call("gzopen", {name, reinterpret_cast<uintptr_t>(readMode.c_str())});
        const auto destination = reinterpret_cast<uintptr_t>(output.data());
        STONE_CHECK(handle && call("gzeof", {handle}) == 0);
        STONE_CHECK(call("gzgets", {handle, destination, output.size()}) == destination &&
                    std::string(output.data()) == text);
        STONE_CHECK(call("gzgets", {handle, destination, output.size()}) == 0 && call("gzeof", {handle}) == 1);
        STONE_CHECK(call("gzrewind", {handle}) == 0 && call("gzeof", {handle}) == 0);
        STONE_CHECK(call("gzgets", {handle, destination, output.size()}) == destination &&
                    std::string(output.data()) == text);
        STONE_CHECK(call("gzclose", {handle}) == 0 && call("gzgets", {handle, destination, output.size()}) == 0);
    });
}

void InspectPreparedArm64Art(const std::filesystem::path& directory, bool framework)
{
    const auto reader = ArtRuntimeLibraries(directory);
    STONE_CHECK(!GetModuleHandleW(L"jvm.dll"));
    size_t missing = 0;
    std::vector<const char*> roots{"libart.so", "libartpalette-system.so", "libjavacore.so", "libopenjdkjvm.so",
                                   "libopenjdk.so"};
    if (framework)
        roots.insert(roots.end(), {"libandroid_runtime.so", "libhwui.so", "libjavacrypto.so", "libjnigraphics.so",
                                   "libandroid.so", "libsqlite.so"});
    for (const auto* root : roots) {
        const auto entry = std::string_view(root) == "libart.so" ? "JNI_CreateJavaVM" : "";
        const auto report = InspectAndroidElf(root, entry, reader, false, ElfImage::Machine::Arm64);
        std::cout << root << ": inspected " << report.libraries << " ARM64 ELF libraries, "
                  << report.indirectRelocations << " deferred indirect relocations.\n";
        for (const auto& symbol : report.missingImports)
            std::cout << "Unresolved " << symbol << '\n';
        missing += report.missingImports.size();
    }
    STONE_CHECK(!GetModuleHandleW(L"jvm.dll"));
    STONE_CHECK(missing == 0);
}

void InspectArtImage(const std::filesystem::path& image, const std::filesystem::path& cache)
{
    std::filesystem::create_directories(cache);
    const auto index = std::filesystem::absolute(cache / L"root-path.txt");
    RunTool({L"--output-file", index.wstring(), image.wstring(), cache.wstring()});
    const auto bytes = ReadFile(index);
    const auto staged = std::filesystem::path(std::u8string(bytes.begin(), bytes.end()));
    std::wcout << L"ART native probe files staged at " << staged.c_str() << L'\n';
    const auto reader = ArtRuntimeLibraries(staged);
    for (const auto* root :
         {"libart.so", "libartpalette-system.so", "libjavacore.so", "libopenjdkjvm.so", "libopenjdk.so"}) {
        const auto entry = std::string_view(root) == "libart.so" ? "JNI_CreateJavaVM" : "";
        const auto report = InspectAndroidElf(root, entry, reader);
        std::cout << root << ": inspected " << report.libraries << " ELF libraries, " << report.indirectRelocations
                  << " deferred indirect relocations.\n";
        for (const auto& symbol : report.missingImports)
            std::cout << "Unresolved " << symbol << '\n';
        if (!report.missingImports.empty()) {
            throw std::runtime_error(std::string(root) + " has " + std::to_string(report.missingImports.size()) +
                                     " unresolved ELF imports");
        }
    }
}
}

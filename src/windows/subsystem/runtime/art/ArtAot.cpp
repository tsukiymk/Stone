#include "ArtAot.h"
#include "ArtAotInput.h"
#include "ArtRuntime.h"
#include "../../framework/ArtFramework.h"
#include "../../filesystem/AndroidSystemFiles.h"
#include "../../../host/CommandLine.h"
#include "../../../host/WindowsPath.h"
#include <windows.h>
#include <bcrypt.h>
#include <array>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace stone::windows {
namespace {
namespace fs = std::filesystem;

struct Handle {
    HANDLE value;

    explicit Handle(HANDLE handle) : value(handle == INVALID_HANDLE_VALUE ? nullptr : handle)
    {
    }

    ~Handle()
    {
        if (value)
            CloseHandle(value);
    }
};

void Check(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

fs::path compilerPath, systemPath, dataPath;
std::string bootPath;
std::string instructionSet;
std::string bootImagePath;
std::mutex aotMutex;

unsigned CompilerThreads(std::string_view isa)
{
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    return isa == "arm64" ? std::clamp(system.dwNumberOfProcessors / 2, DWORD{2}, DWORD{8}) : 2;
}

fs::path GuestFile(std::string_view path)
{
    Check(!path.empty() && path.front() == '/', "AOT requires an absolute Android code path");
    return ResolveAndroidSystemFile(fs::path(std::u8string(path.begin() + 1, path.end())).generic_wstring());
}

std::wstring Wide(std::string_view text)
{
    return fs::path(std::u8string(text.begin(), text.end())).wstring();
}

std::string HashFiles(const std::vector<fs::path>& files, std::string_view prefix = {})
{
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    Check(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0,
          "Could not create AOT digest");
    const auto closeAlgorithm = [](void* value) {
        BCryptCloseAlgorithmProvider(value, 0);
    };
    const std::unique_ptr<void, decltype(closeAlgorithm)> algorithmOwner(algorithm, closeAlgorithm);
    Check(BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0, "Could not create AOT hash");
    const auto closeHash = [](void* value) {
        BCryptDestroyHash(value);
    };
    const std::unique_ptr<void, decltype(closeHash)> hashOwner(hash, closeHash);
    const auto add = [&](const char* bytes, size_t size) {
        Check(size <= ULONG_MAX && BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(bytes)),
                                                  static_cast<ULONG>(size), 0) >= 0,
              "Could not hash AOT input");
    };
    add(prefix.data(), prefix.size());
    std::array<char, 65536> bytes;
    for (const auto& file : files) {
        auto native = file;
        native.make_preferred();
        // Include boundaries so different boot JAR concatenations cannot alias.
        const auto length = fs::file_size(native);
        add(reinterpret_cast<const char*>(&length), sizeof(length));
        std::ifstream input(native, std::ios::binary);
        Check(bool(input), "Could not open AOT input");
        while (input.read(bytes.data(), bytes.size()) || input.gcount())
            add(bytes.data(), static_cast<size_t>(input.gcount()));
        Check(input.eof(), "Could not finish reading AOT input");
    }
    std::array<uint8_t, 32> digest{};
    Check(BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) >= 0,
          "Could not finish AOT digest");
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    for (auto byte : digest) {
        result += hex[byte >> 4];
        result += hex[byte & 15];
    }
    return result;
}

void Compile(const fs::path& compiler, const fs::path& data, const std::vector<std::wstring>& arguments,
             const fs::path& log, DWORD timeout = 31 * 60 * 1000)
{
    std::wstring command = stone::session::Quote(compiler.wstring());
    for (const auto& argument : arguments)
        command += L' ' + stone::session::Quote(argument);
    Check(command.size() < 32767, "AOT compiler command is too long");
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    Handle output(CreateFileW(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &security, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr));
    Handle input(
        CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING, 0, nullptr));
    Check(output.value && input.value, "Could not create AOT compiler log");
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    std::vector<uint8_t> storage(bytes);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    Check(InitializeProcThreadAttributeList(attributes, 1, 0, &bytes), "Could not configure AOT child handles");
    const auto release = [](LPPROC_THREAD_ATTRIBUTE_LIST value) {
        DeleteProcThreadAttributeList(value);
    };
    const std::unique_ptr<_PROC_THREAD_ATTRIBUTE_LIST, decltype(release)> owner(attributes, release);
    HANDLE inherited[]{output.value, input.value};
    Check(UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, sizeof(inherited),
                                    nullptr, nullptr),
          "Could not isolate AOT child handles");
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input.value;
    startup.StartupInfo.hStdOutput = startup.StartupInfo.hStdError = output.value;
    startup.lpAttributeList = attributes;
    Handle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    Check(job.value && SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits)),
          "Could not bind AOT child lifetime");
    PROCESS_INFORMATION process{};
    Check(CreateProcessW(compiler.c_str(), command.data(), nullptr, nullptr, TRUE,
                         CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr, data.c_str(),
                         &startup.StartupInfo, &process),
          "Could not start image AOT compiler");
    Handle child(process.hProcess), thread(process.hThread);
    if (!AssignProcessToJobObject(job.value, child.value)) {
        TerminateProcess(child.value, ERROR_CANCELLED);
        throw std::runtime_error("Could not isolate AOT child lifetime");
    }
    Check(ResumeThread(thread.value) != DWORD(-1), "Could not resume AOT compiler");
    DWORD code = 1;
    Check(WaitForSingleObject(child.value, timeout) == WAIT_OBJECT_0 && GetExitCodeProcess(child.value, &code) &&
              code == 0,
          "Image AOT compilation failed or timed out; see the application's dalvik-cache compiler log");
}
}

void ConfigureArtAotCache(const fs::path& system, const std::string& bootClassPath, const std::string& bootImage)
{
    std::vector<fs::path> inputs{system / "system/build.prop", system / "bin/dex2oat64"};
    std::vector<fs::path> libraries;
    for (const auto& entry : fs::directory_iterator(system / "lib64"))
        if (entry.is_regular_file() && entry.path().extension() == L".so")
            libraries.push_back(entry.path());
    Check(libraries.size() <= 512, "Too many ART cache image dependencies");
    std::sort(libraries.begin(), libraries.end());
    auto policy = "stone-apk-image-v1\n" + bootClassPath + '\n' + bootImage;
    for (const auto& library : libraries) {
        inputs.push_back(library);
        policy += '\n' + library.filename().string();
    }
    for (size_t first = 0; first < bootClassPath.size();) {
        const auto end = bootClassPath.find(':', first);
        inputs.push_back(
            GuestFile(std::string_view(bootClassPath).substr(first, end == bootClassPath.npos ? end : end - first)));
        if (end == bootClassPath.npos)
            break;
        first = end + 1;
    }
    if (!bootImage.empty()) {
        const fs::path image(bootImage);
        const auto isa = ArtImageArchitecture(system) == ElfImage::Machine::Arm64 ? "arm64" : "x86_64";
        for (const auto* extension : {".art", ".oat", ".vdex"}) {
            auto file = image.parent_path() / isa / image.filename();
            file.replace_extension(extension);
            inputs.push_back(GuestFile(file.generic_string()));
        }
    }
    SetAndroidArtCacheIdentity(HashFiles(inputs, policy));
}

void ConfigureArtAot(const fs::path& compiler, const fs::path& system, const fs::path& data, std::string bootClassPath,
                     std::string bootImage)
{
    Check(compilerPath.empty(), "AOT compilation was already configured");
    compilerPath = ExtendedWindowsPath(fs::canonical(compiler));
    systemPath = system;
    dataPath = data;
    bootPath = std::move(bootClassPath);
    bootImagePath = std::move(bootImage);
    instructionSet = ArtImageArchitecture(systemPath) == ElfImage::Machine::Arm64 ? "arm64" : "x86_64";
    ConfigureArtAotCache(systemPath, bootPath, bootImagePath);
    fs::create_directories(GuestFile("/data/dalvik-cache/" + instructionSet));
}

std::string PrepareArtBootAot(const fs::path& compiler, const fs::path& system, const fs::path& data,
                              const std::string& bootClassPath)
{
    const auto host = ExtendedWindowsPath(fs::canonical(compiler));
    const auto isa = ArtImageArchitecture(system) == ElfImage::Machine::Arm64 ? "arm64" : "x86_64";
    const auto threads = CompilerThreads(isa);
    const auto cache = ExtendedWindowsPath(data / "dalvik-cache/stone-boot");
    const auto directory = [](const fs::path& path) {
        fs::create_directories(path);
        const auto attributes = GetFileAttributesW(path.c_str());
        Check(attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT),
              "Boot AOT cache directories must not be reparse points");
    };
    directory(cache.parent_path());
    directory(cache);
    std::vector<fs::path> inputs{host, system / "bin/dex2oat64", system / "system/build.prop"};
    const auto imageClasses = (system / "system/etc/preloaded-classes").make_preferred();
    Check(fs::is_regular_file(imageClasses) && fs::file_size(imageClasses) <= 4 * 1024 * 1024,
          "Boot AOT requires the selected image's preloaded-classes list");
    inputs.push_back(imageClasses);
    std::vector<fs::path> libraries;
    for (const auto& entry : fs::directory_iterator(system / "lib64"))
        if (entry.is_regular_file() && entry.path().extension() == L".so")
            libraries.push_back(entry.path());
    Check(libraries.size() <= 512, "Too many boot AOT compiler dependencies");
    std::sort(libraries.begin(), libraries.end());
    inputs.insert(inputs.end(), libraries.begin(), libraries.end());
    std::vector<std::wstring> dex;
    std::vector<std::string> profiles;
    for (size_t first = 0; first < bootClassPath.size();) {
        const auto end = bootClassPath.find(':', first);
        const auto jar = bootClassPath.substr(first, end == bootClassPath.npos ? end : end - first);
        Check(dex.size() < 256 && jar.ends_with(".jar") && jar.find_first_of("\\\r\n") == jar.npos &&
                  (jar.starts_with("/system/") || jar.starts_with("/apex/") || jar.starts_with("/stone/code/")),
              "Invalid boot AOT class path");
        inputs.push_back(GuestFile(jar));
        dex.push_back(Wide("--dex-file=" + jar));
        const auto moduleEnd = jar.starts_with("/apex/") ? jar.find('/', 6) : std::string::npos;
        const auto profile = jar.starts_with("/system/") ? std::string("/system/etc/boot-image.prof")
                             : moduleEnd != jar.npos     ? jar.substr(0, moduleEnd) + "/etc/boot-image.prof"
                                                         : std::string{};
        if (!profile.empty() && std::find(profiles.begin(), profiles.end(), profile) == profiles.end()) {
            const auto file = (system / Wide(profile.substr(1))).make_preferred();
            if (fs::is_regular_file(file)) {
                Check(fs::file_size(file) <= 64 * 1024 * 1024, "Boot AOT profile is too large");
                inputs.push_back(file);
                profiles.push_back(profile);
            }
        }
        if (end == bootClassPath.npos)
            break;
        first = end + 1;
    }
    Check(!dex.empty() && !bootClassPath.ends_with(':'), "Empty boot AOT class path");
    Check(!profiles.empty(), "Boot AOT requires profiles from the selected image");
    const auto rendering = ArtHardwareRenderingEnabled() ? "true" : "false";
    auto policy = std::string("stone-boot-aot-v4\n") + isa +
                  "\nspeed\nsingle-image\nbase=70000000\nlz4\ndebug-info\ncopy-dex=false\nheap=512m\nthreads=" +
                  std::to_string(threads) + "\npreloaded-classes=/system/etc/preloaded-classes\n" + bootClassPath;
    policy += std::string("\nhardware-rendering=") + rendering;
    for (const auto& profile : profiles)
        policy += '\n' + profile;
    const auto identity = HashFiles(inputs, policy);
    Handle lock(CreateFileW((cache / (Wide(identity) + L".lock")).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    Check(lock.value != nullptr, "Another process is preparing this boot AOT cache");
    const auto index = cache / (Wide(identity) + L".index");
    const auto files = [isa](const fs::path& root) {
        return std::vector<fs::path>{root / isa / "boot.art", root / isa / "boot.oat", root / isa / "boot.vdex"};
    };
    const auto regular = [](const fs::path& file) {
        const auto attributes = GetFileAttributesW(file.c_str());
        return attributes != INVALID_FILE_ATTRIBUTES &&
               !(attributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY));
    };
    const auto safeGeneration = [&](std::string_view name) {
        if (!name.starts_with(identity + '.'))
            return false;
        const auto tail = name.substr(identity.size() + 1);
        const auto dot = tail.find('.');
        return dot != tail.npos && dot > 0 && dot + 1 < tail.size() && tail.find('.', dot + 1) == tail.npos &&
               tail.find_first_not_of("0123456789.") == tail.npos;
    };
    if (regular(index) && fs::file_size(index) <= 256) {
        std::ifstream saved(index);
        std::string generation;
        std::getline(saved, generation);
        if (safeGeneration(generation)) {
            const auto root = cache / Wide(generation);
            const auto artifacts = files(root);
            const auto marker = root / "identity";
            const auto rootAttributes = GetFileAttributesW(root.c_str());
            const auto isaAttributes = GetFileAttributesW((root / isa).c_str());
            if (rootAttributes != INVALID_FILE_ATTRIBUTES && isaAttributes != INVALID_FILE_ATTRIBUTES &&
                !(rootAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && !(isaAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                regular(marker) && fs::file_size(marker) <= 256 &&
                std::all_of(artifacts.begin(), artifacts.end(), [&](const auto& file) {
                    return regular(file) && fs::file_size(file) > 0;
                })) {
                std::ifstream verified(marker);
                std::string source, digest;
                std::getline(verified, source);
                std::getline(verified, digest);
                if (source == identity && digest == HashFiles(artifacts)) {
                    std::cerr << "[art-boot-aot] reused " << generation << '\n';
                    return "/data/dalvik-cache/stone-boot/" + generation + "/boot.art";
                }
            }
        }
    }
    const auto generation =
        identity + '.' + std::to_string(GetCurrentProcessId()) + '.' + std::to_string(GetTickCount64());
    const auto root = cache / Wide(generation);
    Check(fs::create_directory(root), "Could not create boot AOT generation");
    directory(root / isa);
    const auto guest = "/data/dalvik-cache/stone-boot/" + generation;
    const auto target = guest + '/' + isa + "/boot";
    std::vector<std::wstring> arguments{
        L"--system-directory", system.wstring(), L"--data-dir", data.wstring(), L"--",
        Wide("--image=" + target + ".art"), Wide("--oat-file=" + target + ".oat"),
        Wide("--oat-location=" + target + ".oat"), L"--instruction-set=" + Wide(isa), L"--base=0x70000000",
        L"--single-image", L"--compiler-filter=speed", L"--watchdog-timeout=1800000",
        L"--preloaded-classes=/system/etc/preloaded-classes", L"--generate-debug-info", L"--copy-dex-files=false",
        L"--image-format=lz4", L"--runtime-arg", L"-Xnoimage-dex2oat", L"--runtime-arg",
        Wide("-Xbootclasspath:" + bootClassPath), L"--runtime-arg",
        // Concurrent copying reserves twice the Java heap below 4GB.
        // Keep that reservation small enough for Windows' split low space.
        L"-Xmx512m", L"--runtime-arg", Wide(std::string("-Dstone.hardwareRendering=") + rendering),
        L"-j" + std::to_wstring(threads)};
    arguments.insert(arguments.end(), dex.begin(), dex.end());
    for (const auto& profile : profiles)
        arguments.push_back(Wide("--profile-file=" + profile));
    std::cerr << "[art-boot-aot] compiling " << generation << '\n';
    // Retain failed generations and logs for diagnosis; only the final index
    // makes a complete immutable set eligible for a later launch.
    Compile(host, data, arguments, root / "compile.log");
    const auto artifacts = files(root);
    Check(HashFiles(inputs, policy) == identity, "Boot AOT inputs changed during compilation");
    for (const auto& file : artifacts)
        Check(regular(file) && fs::file_size(file) > 0, "Incomplete boot AOT artifact set");
    {
        std::ofstream marker(root / "identity");
        marker << identity << '\n' << HashFiles(artifacts) << '\n';
        marker.close();
        Check(bool(marker), "Could not write boot AOT identity");
    }
    const auto pending = cache / (Wide(generation) + L".index");
    {
        std::ofstream output(pending);
        output << generation << '\n';
        output.close();
        Check(bool(output), "Could not write boot AOT index");
    }
    Check(MoveFileExW(pending.c_str(), index.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH),
          "Could not publish boot AOT generation");
    std::cerr << "[art-boot-aot] compiled " << generation << '\n';
    return guest + "/boot.art";
}

bool ArtStartupAotEnabled()
{
    char value[32]{};
    const auto length = GetEnvironmentVariableA("STONE_ART_APK_AOT_FILTER", value, sizeof(value));
    if (!length || (length == 5 && std::string_view(value, length) == "speed"))
        return false;
    Check(length < sizeof(value) && std::string_view(value, length) == "speed-profile",
          "STONE_ART_APK_AOT_FILTER must be speed or speed-profile");
    return true;
}

void PrepareArtAot(std::string_view apk, std::span<const std::string> startupClasses)
{
    const std::lock_guard guard(aotMutex);
    if (compilerPath.empty())
        return;
    Check(apk.ends_with(".apk") && apk.find_first_of("\\:\r\n") == apk.npos, "Invalid APK path for AOT");
    const auto source = GuestFile(apk);
    const auto attributes = GetFileAttributesW(source.c_str());
    Check(attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY),
          "AOT requires immutable APK code");
    Handle sourceLock(CreateFileW(source.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
    Check(sourceLock.value != nullptr, "Could not lock immutable APK AOT input");
    std::vector<fs::path> inputs{compilerPath, (systemPath / "bin/dex2oat64").make_preferred(),
                                 (systemPath / "lib64/libart.so").make_preferred(), source};
    const bool startup = ArtStartupAotEnabled();
    const auto filter = startup ? "speed-profile" : "speed";
    const auto profileText = startup ? BuildArtStartupProfile(startupClasses) : std::string{};
    auto profileSystem = systemPath;
    if (startup) {
        wchar_t selected[32768]{};
        const auto length = GetEnvironmentVariableW(L"STONE_ART_AOT_PROFILE_SYSTEM", selected, 32768);
        Check(length < 32768, "Profile compiler system path is too long");
        if (length)
            profileSystem = ExtendedWindowsPath(fs::canonical(selected));
        const auto profileTool = (profileSystem / "bin/profman").make_preferred();
        Check(fs::is_regular_file(profileTool),
              "Startup AOT requires profman; prepare the selected profile image with the current image tool");
        inputs.push_back(profileTool);
        std::vector<fs::path> dependencies;
        for (const auto& entry : fs::directory_iterator(profileSystem / "lib64"))
            if (entry.is_regular_file() && entry.path().extension() == L".so")
                dependencies.push_back(entry.path());
        Check(dependencies.size() <= 512, "Too many profile compiler dependencies");
        std::sort(dependencies.begin(), dependencies.end());
        inputs.insert(inputs.end(), dependencies.begin(), dependencies.end());
        inputs.push_back(profileSystem / "system/build.prop");
    }
    for (size_t first = 0; first < bootPath.size();) {
        const auto end = bootPath.find(':', first);
        inputs.push_back(GuestFile(std::string_view(bootPath).substr(first, end == bootPath.npos ? end : end - first)));
        if (end == bootPath.npos)
            break;
        first = end + 1;
    }
    if (!bootImagePath.empty()) {
        const fs::path image(bootImagePath);
        for (const auto* extension : {".art", ".oat", ".vdex"}) {
            auto file = image.parent_path() / instructionSet / image.filename();
            file.replace_extension(extension);
            inputs.push_back(GuestFile(file.generic_string()));
        }
    }
    const auto threads = CompilerThreads(instructionSet);
    const bool storedDex = instructionSet == "arm64";
    const auto cacheIdentity = "stone-aot-v5\n" + instructionSet + '\n' + filter +
                               "\ncopy-dex=false\nPCL[]\nheap=512m\nthreads=" + std::to_string(threads) + '\n' +
                               bootPath + '\n' + bootImagePath + '\n' + std::string(apk) +
                               (storedDex ? "\ncompiler-input=stored-dex-zip-v2-aligned" : "") + '\n' + profileText;
    const auto identity = HashFiles(inputs, cacheIdentity);
    std::string name(apk.substr(1));
    for (auto& ch : name)
        if (ch == '/')
            ch = '@';
    name += "@classes.dex";
    const auto directory = GuestFile("/data/dalvik-cache/" + instructionSet);
    fs::create_directories(directory);
    const auto oat = directory / Wide(name);
    auto vdex = oat;
    vdex.replace_extension(".vdex");
    const auto marker = fs::path(oat.wstring() + L".stone-aot");
    Handle lock(CreateFileW((oat.wstring() + L".lock").c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr));
    Check(lock.value != nullptr, "Another process is preparing this AOT cache");
    if (fs::is_regular_file(oat) && fs::is_regular_file(vdex) && fs::is_regular_file(marker)) {
        std::ifstream saved(marker);
        std::string previous, artifacts;
        std::getline(saved, previous);
        std::getline(saved, artifacts);
        if (previous == identity && artifacts == HashFiles({oat, vdex})) {
            std::cerr << "[art-aot] reused " << apk << '\n';
            return;
        }
    }
    const auto stage = directory / (L".stone-aot-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                    std::to_wstring(GetTickCount64()));
    Check(fs::create_directory(stage), "Could not create AOT staging directory");

    struct Staging {
        fs::path path;

        ~Staging()
        {
            std::error_code ignored;
            for (const auto* name :
                 {L"code.odex", L"code.vdex", L"identity", L"input.apk", L"startup.txt", L"startup.prof"}) {
                if (std::wstring_view(name) == L"input.apk" || std::wstring_view(name) == L"startup.prof")
                    SetFileAttributesW((path / name).c_str(), FILE_ATTRIBUTE_NORMAL);
                fs::remove(path / name, ignored);
            }
            fs::remove(path, ignored);
        }
    } staging{stage};

    const auto stageOat = stage / L"code.odex", stageVdex = stage / L"code.vdex";
    const auto snapshot = stage / L"input.apk";
    // Compiler children have their own mounts (and profman may use a different
    // image). Pass the physical /data path, not this process's cache alias.
    const auto guestStage = "/data/" + stage.lexically_relative(ExtendedWindowsPath(dataPath)).generic_string();
    if (storedDex) {
        const auto started = GetTickCount64();
        PrepareArtAotInput(source, snapshot);
        std::cerr << "[art-aot] prepared stored DEX input ms=" << GetTickCount64() - started << '\n';
    }
    Handle snapshotLock(
        storedDex ? CreateFileW(snapshot.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr)
                  : nullptr);
    Check(!storedDex || snapshotLock.value, "Could not lock APK AOT input snapshot");
    const auto compilerSource = storedDex ? guestStage + "/input.apk" : std::string(apk);
    const auto profile = stage / L"startup.prof";
    const auto profileDump = fs::path(oat.wstring() + L".profile.log");
    if (startup) {
        {
            std::ofstream text(stage / L"startup.txt", std::ios::binary);
            text << profileText;
            text.close();
            Check(bool(text), "Could not write startup AOT class profile");
            std::ofstream empty(profile, std::ios::binary);
            empty.close();
            Check(bool(empty), "Could not create startup AOT profile output");
        }
        Compile(compilerPath, dataPath,
                {L"--system-directory", profileSystem.wstring(), L"--data-dir", dataPath.wstring(), L"--tool",
                 L"profman", L"--", Wide("--create-profile-from=" + guestStage + "/startup.txt"),
                 Wide("--reference-profile-file=" + guestStage + "/startup.prof"), Wide("--apk=" + compilerSource),
                 Wide("--dex-location=" + std::string(apk))},
                profileDump);
        Check(fs::file_size(profile) > 0 && SetFileAttributesW(profile.c_str(), FILE_ATTRIBUTE_READONLY),
              "Could not seal startup AOT profile");
    }
    Handle profileLock(
        startup ? CreateFileW(profile.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr)
                : nullptr);
    Check(!startup || profileLock.value, "Could not lock startup AOT profile");
    if (startup) {
        Compile(compilerPath, dataPath,
                {L"--system-directory", profileSystem.wstring(), L"--data-dir", dataPath.wstring(), L"--tool",
                 L"profman", L"--", L"--dump-classes-and-methods",
                 Wide("--profile-file=" + guestStage + "/startup.prof"), Wide("--apk=" + compilerSource),
                 Wide("--dex-location=" + std::string(apk))},
                profileDump);
        std::ifstream dump(profileDump);
        std::string line;
        bool methods = false;
        while (std::getline(dump, line))
            if (line.starts_with('H') && line.find(";->") != line.npos && !line.ends_with("->*"))
                methods = true;
        Check(methods, "Startup AOT profile selected no hot APK methods");
        std::cerr << "[art-aot] prepared startup profile classes=" << startupClasses.size() << '\n';
    }
    const auto log = fs::path(oat.wstring() + L".compile.log");
    std::cerr << "[art-aot] compiling " << apk << '\n';
    std::vector<std::wstring> arguments{
        L"--system-directory",
        systemPath.wstring(),
        L"--data-dir",
        dataPath.wstring(),
        L"--",
        Wide("--dex-file=" + compilerSource),
        Wide("--dex-location=" + std::string(apk)),
        Wide("--oat-file=" + guestStage + "/code.odex"),
        Wide("--instruction-set=" + instructionSet),
        Wide(std::string("--compiler-filter=") + filter),
        L"--watchdog-timeout=1800000",
        L"--copy-dex-files=false",
        L"--generate-debug-info",
        L"--class-loader-context=PCL[]",
        Wide("--boot-image=" + (bootImagePath.empty() ? "/system/nonexistent.art" : bootImagePath)),
        L"--runtime-arg",
        L"-Xnoimage-dex2oat",
        L"--runtime-arg",
        Wide("-Xbootclasspath:" + bootPath),
        L"--runtime-arg",
        L"-Xmx512m",
        L"-j" + std::to_wstring(threads)};
    if (startup)
        arguments.push_back(Wide("--profile-file=" + guestStage + "/startup.prof"));
    Compile(compilerPath, dataPath, arguments, log);
    Check(HashFiles(inputs, cacheIdentity) == identity, "AOT inputs changed during compilation");
    const auto artifacts = HashFiles({stageOat, stageVdex});
    fs::remove(marker);
    Check(MoveFileExW(stageVdex.c_str(), vdex.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) &&
              MoveFileExW(stageOat.c_str(), oat.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH),
          "Could not publish AOT artifacts");
    const auto pending = stage / L"identity";
    {
        std::ofstream output(pending);
        output << identity << '\n' << artifacts << '\n';
        output.close();
        Check(bool(output), "Could not write AOT cache identity");
    }
    Check(MoveFileExW(pending.c_str(), marker.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH),
          "Could not publish AOT cache identity");
    std::cerr << "[art-aot] compiled " << apk << '\n';
}
}

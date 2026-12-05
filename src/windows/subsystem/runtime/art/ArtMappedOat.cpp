#include "ArtMappedOat.h"
#include "ArtGs.h"
#include "../../loader/ElfFormat.h"
#include <cstring>
#include <cstdio>
#include <map>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace stone::windows {
namespace {
std::mutex mappedMutex;
std::map<uintptr_t, std::weak_ptr<ArtMappedOat>> mappedCode, replacements;
}

ArtMappedOat::ArtMappedOat() = default;
ArtMappedOat::~ArtMappedOat() = default;

std::shared_ptr<ArtMappedOat> PrepareArtMappedOat(std::span<uint8_t> mapping, std::span<const uint8_t> file,
                                                  uint64_t fileOffset)
{
    elf::Elf64Ehdr header{};
    constexpr uint8_t magic[]{0x7f, 'E', 'L', 'F', 2, 1, 1};
    if (file.size() < sizeof(header))
        throw std::runtime_error("truncated mapped OAT ELF");
    std::memcpy(&header, file.data(), sizeof(header));
    if (std::memcmp(header.e_ident, magic, sizeof(magic)) || header.e_type != 3 || header.e_machine != 62 ||
        header.e_phentsize != sizeof(elf::Elf64Phdr) || !header.e_phnum || header.e_phnum > 1024 ||
        header.e_phoff > file.size() || header.e_phnum > (file.size() - header.e_phoff) / sizeof(elf::Elf64Phdr))
        throw std::runtime_error("invalid mapped x64 OAT ELF metadata");
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    uint64_t virtualBegin = 0;
    bool executable = false;
    for (unsigned index = 0; index < header.e_phnum; ++index) {
        elf::Elf64Phdr segment{};
        std::memcpy(&segment, file.data() + header.e_phoff + index * sizeof(segment), sizeof(segment));
        if (segment.p_type != 1 || !(segment.p_flags & 1))
            continue;
        const auto prefix = segment.p_offset % system.dwPageSize;
        if (segment.p_offset < prefix || segment.p_vaddr < prefix || segment.p_filesz > segment.p_memsz ||
            segment.p_offset > file.size() || segment.p_filesz > file.size() - segment.p_offset ||
            segment.p_memsz > UINT64_MAX - prefix - (system.dwPageSize - 1))
            throw std::runtime_error("invalid mapped OAT executable segment");
        const auto start = segment.p_offset - prefix;
        const auto size = (prefix + segment.p_memsz + system.dwPageSize - 1) / system.dwPageSize * system.dwPageSize;
        if (fileOffset >= start && fileOffset - start <= size && mapping.size() <= size - (fileOffset - start)) {
            if (executable)
                throw std::runtime_error("overlapping mapped OAT executable segments");
            if (segment.p_vaddr - prefix > UINT64_MAX - (fileOffset - start))
                throw std::runtime_error("mapped OAT address overflow");
            virtualBegin = segment.p_vaddr - prefix + fileOffset - start;
            executable = true;
        }
    }
    if (!executable || mapping.empty() || mapping.size() > UINTPTR_MAX - reinterpret_cast<uintptr_t>(mapping.data()) ||
        mapping.size() > UINT64_MAX - virtualBegin)
        throw std::runtime_error("OAT mapping is outside an executable ELF segment");
    std::vector<ElfDebugSymbol> functions;
    // OAT uses repeated names for deduplicated methods. Preserve every code
    // range rather than the name-indexed lookup used for symbol resolution.
    for (const auto& symbol : ElfCodeSymbols(file, true)) {
        if (!symbol.code || !symbol.size)
            continue;
        if (symbol.size > UINT64_MAX - symbol.address ||
            (symbol.address < virtualBegin && symbol.address + symbol.size > virtualBegin))
            throw std::runtime_error("OAT method crosses the executable mapping boundary");
        if (symbol.address >= virtualBegin && symbol.address - virtualBegin < mapping.size()) {
            if (symbol.size > mapping.size() - (symbol.address - virtualBegin))
                throw std::runtime_error("OAT method crosses the executable mapping boundary");
            functions.push_back(symbol);
        }
    }
    const std::lock_guard lock(mappedMutex);
    auto result = std::make_shared<ArtMappedOat>();
    result->begin = reinterpret_cast<uintptr_t>(mapping.data());
    result->end = result->begin + mapping.size();
    for (auto entry = mappedCode.begin(); entry != mappedCode.end();) {
        if (const auto owner = entry->second.lock()) {
            if (owner->begin < result->end && result->begin < owner->end)
                throw std::runtime_error("overlapping mapped OAT publication");
            ++entry;
        }
        else
            entry = mappedCode.erase(entry);
    }
    result->code = std::make_unique<ArtGsCode>(mapping, functions, virtualBegin);
    mappedCode.insert_or_assign(result->begin, result);
    std::erase_if(replacements, [](const auto& entry) {
        return entry.second.expired();
    });
    if (result->code->ReplacementCodeBegin())
        replacements.insert_or_assign(result->code->ReplacementCodeBegin(), result);
    std::fprintf(stderr, "[art-boot-aot] adapted mapped OAT methods=%zu GS=%zu address=%p bytes=%zu\n",
                 functions.size(), result->code->Size(), mapping.data(), mapping.size());
    return result;
}

bool DispatchArtMappedOatBreakpoint(uintptr_t address, CONTEXT& context)
{
    const std::lock_guard lock(mappedMutex);
    auto found = mappedCode.upper_bound(address);
    if (found == mappedCode.begin())
        return false;
    const auto owner = (--found)->second.lock();
    return owner && address < owner->end && owner->code->Dispatch(address, context);
}

bool RecoverArtMappedOatTlsLoad(CONTEXT& context)
{
    const std::lock_guard lock(mappedMutex);
    auto found = replacements.upper_bound(static_cast<uintptr_t>(context.Rip));
    if (found == replacements.begin())
        return false;
    const auto owner = (--found)->second.lock();
    return owner && context.Rip < owner->code->ReplacementCodeEnd() && owner->code->RecoverTlsLoad(context);
}
}

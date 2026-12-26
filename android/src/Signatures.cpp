// Adapted from BedrockTools (MIT, Copyright (c) 2026 RadiantByte). See THIRD_PARTY_NOTICES.md.
#include "Signatures.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <fstream>
#include <link.h>
#include <string>
#include <string_view>
#include <vector>

namespace radial::android {
namespace {

struct SignatureDefinition {
    SignatureId      id;
    std::string_view name;
    std::string_view pattern;
};

constexpr std::array<SignatureDefinition, SignatureCount> definitions{{
    {SignatureId::ClientInstanceVtableAddress, "ClientInstanceVtableAddress",
     "? ? ? ? ? ? ? 91 FC 03 13 AA ? ? ? 91 ? ? ? 91 68 02 00 F9 69 AA 01 A9 ? ? ? 91 ? ? ? 91 69 2A 06 A9"},
    {SignatureId::ClientInstanceUpdate, "ClientInstanceUpdate",
     "59 D0 3B D5 ? ? ? 52 F5 03 02 2A 28 17 40 F9 F4 03 01 2A F3 03 00 AA"},
    {SignatureId::ClientInstanceGetLocalPlayer, "ClientInstanceGetLocalPlayer",
     "? ? ? D1 ? ? ? A9 ? ? ? F9 ? ? ? 91 53 D0 3B D5 E8 03 00 AA ? ? ? 91 ? ? ? F9 ? ? ? 91 ? ? ? F8 ? ? ? ? ? ? ? 91 ? ? ? ? ? ? ? 36 ? ? ? 91 ? ? ? 52 ? ? ? ? ? ? ? ? E0 03 1F AA ? ? ? F9 ? ? ? F8 1F 01 09 EB ? ? ? 54 ? ? ? A9 ? ? ? F9 ? ? ? 91 C0 03 5F D6 ? ? ? ? C0 03 5F D6 C0 03 5F D6 ? ? ? A9 ? ? ? F9"},
    {SignatureId::ClientInstanceGetMinecraftGame, "ClientInstanceGetMinecraftGame",
     "? ? ? F9 C0 03 5F D6 ? ? ? D1 ? ? ? A9 ? ? ? F9 ? ? ? A9 ? ? ? 91 55 D0 3B D5 F3 03 02 AA F4 03 01 AA"},
    {SignatureId::ClientInstanceGetGuiScale, "ClientInstanceGetGuiScale",
     "? ? ? F9 ? ? ? F9 ? ? ? F9 20 00 1F D6 ? ? ? D1 ? ? ? FD ? ? ? A9 ? ? ? A9 ? ? ? 91 54 D0 3B D5 ? ? ? F9 ? ? ? F9"},
    {SignatureId::HudScreenControllerTick, "HudScreenControllerTick",
     "? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? A9 FD 03 00 91 ? ? ? D1 54 D0 3B D5 F5 03 00 AA ? ? ? F9 ? ? ? F8 ? ? ? ? ? ? ? F9 F3 03 00 2A E0 03 08 AA"},
    {SignatureId::ScreenModelSendChatMessage, "ScreenModelSendChatMessage",
     "? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? A9 FD 03 00 91 ? ? ? D1 59 D0 3B D5 ? ? ? 52 F4 03 01 AA ? ? ? F9 F3 03 00 AA ? ? ? 72 ? ? ? F8 ? ? ? F9"},
    {SignatureId::ScreenModelExecuteCommand, "ScreenModelExecuteCommand",
     "? ? ? D1 ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? 91 55 D0 3B D5 F3 03 01 AA F4 03 00 AA ? ? ? F9 ? ? ? F8 ? ? ? A9 F6 23 00 A9 ? ? ? ? ? ? ? 91 ? ? ? 52 ? ? ? ?"},
    {SignatureId::LevelGetRuntimeActorList, "LevelGetRuntimeActorList",
     "? ? ? F9 ? ? ? ? ? ? ? F9 ? ? ? B4 ? ? ? 39 ? ? ? 36 ? ? ? F9 C0 03 5F D6 ? ? ? ? ? ? ? 52 ? ? ? F9 ? ? ? 72 ? ? ? B9 ? ? ? F9"},
}};

constexpr std::size_t instructionSize = sizeof(std::uint32_t);
constexpr std::size_t bucketCount     = 1u << 16;

std::array<std::uintptr_t, SignatureCount> addresses{};

struct FixedByte {
    std::size_t  offset;
    std::uint8_t value;
};

struct Pattern {
    SignatureDefinition const* definition   = nullptr;
    std::size_t                size         = 0;
    std::size_t                anchorOffset = 0;
    std::uint32_t              anchor       = 0;
    bool                       hasAnchor    = false;
    std::vector<FixedByte>     fixedBytes;
};

std::uint16_t bucket(std::uint32_t word) { return static_cast<std::uint16_t>(word ^ (word >> 16)); }

// The anchor is the first fully fixed 4-byte instruction; matches are looked up by it.
Pattern compile(SignatureDefinition const& definition) {
    Pattern result{};
    result.definition        = &definition;
    std::uint32_t word       = 0;
    unsigned      fixedCount = 0;
    for (auto pattern = definition.pattern; !pattern.empty();) {
        auto const end   = pattern.find(' ');
        auto const token = pattern.substr(0, end);
        if (token != "?") {
            unsigned   value  = 0;
            auto const parsed = std::from_chars(token.data(), token.data() + token.size(), value, 16);
            if (parsed.ec != std::errc{} || parsed.ptr != token.data() + token.size() || value > 0xff) return {};
            result.fixedBytes.push_back({result.size, static_cast<std::uint8_t>(value)});
            word |= value << (8 * (result.size % instructionSize));
            ++fixedCount;
        }
        ++result.size;
        if (result.size % instructionSize == 0) {
            if (fixedCount == instructionSize && !result.hasAnchor) {
                result.anchor       = word;
                result.anchorOffset = result.size - instructionSize;
                result.hasAnchor    = true;
            }
            word       = 0;
            fixedCount = 0;
        }
        if (end == std::string_view::npos) break;
        pattern.remove_prefix(end + 1);
    }
    if (result.size % instructionSize != 0) return Pattern{};
    return result;
}

struct Scan {
    struct Segment {
        std::uintptr_t start;
        std::uint64_t  fileOffset;
        std::size_t    size;
    };

    explicit Scan(std::string_view name) : library(name), buckets(bucketCount) {
        for (auto const& definition : definitions) {
            auto pattern = compile(definition);
            if (pattern.hasAnchor) buckets[bucket(pattern.anchor)].push_back(std::move(pattern));
        }
    }

    void segment(std::uintptr_t start, std::size_t size) {
        auto const* bytes     = reinterpret_cast<std::uint8_t const*>(start);
        auto const  alignment = (instructionSize - start % instructionSize) % instructionSize;
        for (std::size_t offset = alignment; offset + instructionSize <= size; offset += instructionSize) {
            std::uint32_t word;
            std::memcpy(&word, bytes + offset, instructionSize);
            for (auto const& pattern : buckets[bucket(word)]) {
                auto const id = static_cast<std::size_t>(pattern.definition->id);
                if (duplicates[id] || word != pattern.anchor || offset < pattern.anchorOffset) continue;
                auto const first = offset - pattern.anchorOffset;
                if (pattern.size > size - first) continue;
                bool const hits = std::all_of(pattern.fixedBytes.begin(), pattern.fixedBytes.end(),
                                              [&](FixedByte const& byte) { return bytes[first + byte.offset] == byte.value; });
                if (!hits) continue;
                if (found[id]) {
                    // Ambiguous: refuse to guess between two matches.
                    duplicates[id] = true;
                    found[id]      = 0;
                    continue;
                }
                found[id] = start + first;
            }
        }
    }

    static int module(dl_phdr_info* info, std::size_t, void* data) {
        auto&                  scan     = *static_cast<Scan*>(data);
        std::string_view const path     = info->dlpi_name ? info->dlpi_name : "";
        auto const             filename = path.substr(path.find_last_of('/') + 1);
        if (path != scan.library && filename != scan.library) return 0;
        if (scan.filePath.empty() && !path.empty()) scan.filePath.assign(path);
        for (ElfW(Half) index = 0; index < info->dlpi_phnum; ++index) {
            auto const& header = info->dlpi_phdr[index];
            if (header.p_type != PT_LOAD || (header.p_flags & (PF_X | PF_R)) != (PF_X | PF_R)) continue;
            scan.segment(info->dlpi_addr + header.p_vaddr, header.p_filesz);
            scan.segments.push_back({info->dlpi_addr + header.p_vaddr, header.p_offset, header.p_filesz});
        }
        return 1;
    }

    // Another mod may have hooked a function before this mod enables, overwriting its prologue in memory. Rescan the
    // unmodified executable segments from the library file for anything the memory scan missed.
    void scanMissingFromFile() {
        bool anyMissing = false;
        for (std::size_t i = 0; i < SignatureCount; ++i) {
            if (!found[i]) {
                missing[i]    = true;
                duplicates[i] = false;
                anyMissing    = true;
            }
        }
        if (!anyMissing || filePath.empty() || segments.empty()) return;

        std::size_t maxPattern = 0;
        for (auto const& list : buckets)
            for (auto const& pattern : list) maxPattern = std::max(maxPattern, pattern.size);
        if (!maxPattern) return;

        constexpr std::size_t chunkSize = 4 * 1024 * 1024;
        std::ifstream         file(filePath, std::ios::binary);
        if (!file) return;
        std::vector<std::uint8_t> buffer;

        for (auto const& seg : segments) {
            auto const alignment = (instructionSize - seg.start % instructionSize) % instructionSize;
            for (std::size_t pos = alignment; pos < seg.size;) {
                auto const want      = std::min(chunkSize, seg.size - pos);
                auto const loadStart = pos > maxPattern ? pos - maxPattern : std::size_t{0};
                auto const loadEnd   = std::min(seg.size, pos + want + maxPattern);
                auto const loadSize  = loadEnd - loadStart;
                buffer.resize(loadSize);
                file.clear();
                file.seekg(static_cast<std::streamoff>(seg.fileOffset + loadStart), std::ios::beg);
                file.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(loadSize));
                auto const got = static_cast<std::size_t>(file.gcount());
                if (got) {
                    auto const end = std::min(seg.size, pos + want);
                    for (std::size_t wordOffset = pos; wordOffset + instructionSize <= end; wordOffset += instructionSize) {
                        if (wordOffset < loadStart || wordOffset - loadStart + instructionSize > got) continue;
                        std::uint32_t word;
                        std::memcpy(&word, buffer.data() + (wordOffset - loadStart), instructionSize);
                        for (auto const& pattern : buckets[bucket(word)]) {
                            auto const id = static_cast<std::size_t>(pattern.definition->id);
                            if (!missing[id] || duplicates[id] || word != pattern.anchor || wordOffset < pattern.anchorOffset) continue;
                            auto const first = wordOffset - pattern.anchorOffset;
                            if (first < loadStart) continue;
                            auto const rel = first - loadStart;
                            if (pattern.size > got - rel) continue;
                            bool const hits = std::all_of(pattern.fixedBytes.begin(), pattern.fixedBytes.end(),
                                                          [&](FixedByte const& byte) { return buffer[rel + byte.offset] == byte.value; });
                            if (!hits) continue;
                            if (found[id]) {
                                duplicates[id] = true;
                                found[id]      = 0;
                            } else {
                                found[id] = seg.start + first;
                            }
                        }
                    }
                }
                pos += want;
            }
        }
    }

    std::string_view                           library;
    std::string                                filePath;
    std::vector<Segment>                       segments;
    std::vector<std::vector<Pattern>>          buckets;
    std::array<std::uintptr_t, SignatureCount> found{};
    std::array<bool, SignatureCount>           duplicates{};
    std::array<bool, SignatureCount>           missing{};
};

} // namespace

bool resolveAll(std::string_view libraryName) {
    Scan scan(libraryName);
    dl_iterate_phdr(Scan::module, &scan);
    if (!std::all_of(scan.found.begin(), scan.found.end(), [](std::uintptr_t address) { return address != 0; }))
        scan.scanMissingFromFile();
    addresses = scan.found;
    return std::all_of(addresses.begin(), addresses.end(), [](std::uintptr_t address) { return address != 0; });
}

std::uintptr_t resolve(SignatureId id) noexcept {
    auto const index = static_cast<std::size_t>(id);
    return index < addresses.size() ? addresses[index] : 0;
}

std::string_view signatureName(SignatureId id) noexcept {
    auto const index = static_cast<std::size_t>(id);
    return index < definitions.size() ? definitions[index].name : std::string_view{"?"};
}

bool signatureRequired(SignatureId id) noexcept { return id != SignatureId::LevelGetRuntimeActorList; }

} // namespace radial::android

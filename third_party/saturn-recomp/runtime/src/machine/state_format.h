// SF3-PC-Origin: the snapshot envelope (ordinary game saves are unchanged).
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace state_format {
inline constexpr char kMagic[8] = {'S', 'A', 'T', 'S', 'T', 'A', 'T', 'E'};
inline constexpr uint32_t kLegacyVersion = 102;
inline constexpr uint32_t kVersion = 103; // room is required; old v102 readers must refuse this envelope
inline constexpr char kOther[] = "a dump in another format's version";
using Parts = std::map<std::string, std::vector<uint8_t>>;

inline const char* take_apart(const std::vector<uint8_t>& bytes, size_t from, Parts& parts) {
    if (from > bytes.size() || bytes.size() - from < sizeof kMagic + sizeof kVersion ||
        std::memcmp(bytes.data() + from, kMagic, sizeof kMagic)) return "not a dump";
    size_t at = from + sizeof kMagic + sizeof kVersion;
    uint32_t version;
    std::memcpy(&version, bytes.data() + from + sizeof kMagic, sizeof version);
    if (version != kLegacyVersion && version != kVersion) return kOther;
    Parts parsed;
    while (at < bytes.size()) {
        uint8_t n = bytes[at++];
        uint64_t size;
        if (!n || bytes.size() - at < n + sizeof size) return "cut short";
        std::string name(reinterpret_cast<const char*>(bytes.data() + at), n);
        std::memcpy(&size, bytes.data() + at + n, sizeof size);
        at += n + sizeof size;
        if (bytes.size() - at < size) return "cut short";
        if (!parsed.emplace(name, std::vector<uint8_t>(
                bytes.begin() + static_cast<std::ptrdiff_t>(at),
                bytes.begin() + static_cast<std::ptrdiff_t>(at + size))).second) return "duplicate part";
        at += static_cast<size_t>(size);
    }
    // v102 includes both pre-room dumps and upstream dumps which already wrote optional room.
    // v103 always preserves room. Reject an incomplete new envelope before mutating the machine.
    if (version == kVersion && parsed.find("room") == parsed.end()) return "no part room";
    parts.swap(parsed);
    return nullptr;
}
} // namespace state_format

// SF3-PC-Origin: canonical managed-package manifest (pure parser, no filesystem access).
// Keep the bounded format and namespace policy in sync with converter/package_manifest.py.
// Windows path/reparse/link/identity admission is separately required on every filesystem access.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <string>
#include <string_view>
#include <utility>

namespace update_manifest {
inline constexpr std::string_view kManifestPath = "package.manifest";
inline constexpr std::string_view kMagic = "SF3_MANAGED_MANIFEST_1";
inline constexpr std::size_t kMaxManifest = 64u << 10;
inline constexpr std::size_t kMaxPayload = 127; // 128 regular files including the manifest
inline constexpr std::uint64_t kExpanded = 300u << 20;
inline constexpr std::size_t kMaxPath = 240, kMaxComponents = 8;

struct Entry { std::string path, sha256; std::uint64_t size = 0; };
struct Manifest { std::string version, raw; std::map<std::string, Entry> files; };

// Only ASCII components and the six exact non-ASCII root documents are accepted.
// ASCII folding is therefore sufficient for virtual path collisions; disk checks
// must still use actual Windows identity/case (including short-name aliases).
inline std::string fold(std::string_view s) {
    std::string out(s);
    for (char& c : out) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    return out;
}
inline bool decimal(std::string_view s, std::uint64_t max, std::uint64_t& out) {
    if (s.empty() || (s.size() > 1 && s.front() == '0')) return false;
    std::uint64_t n = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        const unsigned d = static_cast<unsigned>(c - '0');
        if (n > max / 10 || (n == max / 10 && d > max % 10)) return false;
        n = n * 10 + d;
    }
    out = n;
    return true;
}
inline bool valid_version(std::string_view s) {
    for (unsigned i = 0; i < 3; ++i) {
        const auto at = s.find('.');
        if ((at == s.npos) != (i == 2)) return false;
        std::uint64_t n;
        if (!decimal(s.substr(0, at), 2147483647u, n)) return false;
        if (at != s.npos) s.remove_prefix(at + 1);
    }
    return true;
}
inline bool valid_sha(std::string_view s) {
    return s.size() == 64 && std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}
inline bool byte_less(std::string_view a, std::string_view b) {
    return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(),
        [](unsigned char x, unsigned char y) { return x < y; });
}

inline bool permitted_component(std::string_view s, bool font) {
    if (s.empty() || s.front() == '.' || s.back() == '.') return false;
    for (char c : s)
        if (!(c >= 'A' && c <= 'Z') && !(c >= 'a' && c <= 'z') &&
            !(c >= '0' && c <= '9') && c != '_' && c != '-' && c != '.') return false;
    const std::string low = fold(s);
    const std::string_view name(low);
    const auto stem = name.substr(0, name.find('.'));
    if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" ||
        stem == "conin$" || stem == "conout$" ||
        (stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) &&
         stem[3] >= '1' && stem[3] <= '9')) return false;
    if (name == "custom" || name == "mods" || name == "__pycache__" ||
        name == "settings.ini" || name == "shader-settings.ini" || name == "sf3-pc-origin.lock" ||
        name == "media.txt" || name == "meta.dat" || name == "raw.dat") return false;
    for (auto bad : {".tmp", ".new", ".rollback"}) {
        if (name.ends_with(bad) || name.find(std::string(bad) + '.') != name.npos) return false;
    }
    if (name.find(".stage-") != name.npos) return false;
    for (auto ext : {".sf3", ".faces", ".blood", ".bup", ".bin", ".wav", ".cue", ".iso", ".img", ".state", ".pic"}) {
        if (name.ends_with(ext) && !(font && s == "font12.bin")) return false;
    }
    return true;
}

inline bool allowed_path(std::string_view path) {
    if (path.empty() || path.size() > kMaxPath) return false;
    if (path == kManifestPath || path == "SF3-PC-Origin.exe") return true;
    // Exact UTF-8 bytes, expressed without relying on a compiler's execution charset.
    static constexpr std::string_view docs[] = {
        "\xe3\x82\xa4\xe3\x83\xb3\xe3\x82\xb9\xe3\x83\x88\xe3\x83\xbc\xe3\x83\xab\xe3\x82\xac\xe3\x82\xa4\xe3\x83\x89.txt",
        "\xe3\x83\xa9\xe3\x82\xa4\xe3\x82\xbb\xe3\x83\xb3\xe3\x82\xb9.txt",
        "\xe4\xbd\xbf\xe3\x81\x84\xe6\x96\xb9.txt",
        "\xe4\xbd\xbf\xe7\x94\xa8\xe8\xaa\xaa\xe6\x98\x8e.txt",
        "\xe5\xae\x89\xe8\xa3\x9d\xe8\xaa\xaa\xe6\x98\x8e.txt",
        "\xe6\x8e\x88\xe6\xac\x8a.txt",
    };
    for (auto n : docs) if (path == n) return true;
    static constexpr std::string_view game_metadata[] = {
        "games/sc1jp.json", "games/sc2jp.json", "games/sc3jp.json", "games/scpjp.json", "games/portraits.json"
    };
    for (auto n : game_metadata) if (path == n) return true;
    const auto slash = path.find('/');
    if (slash == path.npos) return false;
    const auto ns = path.substr(0, slash);
    if (ns != "converter" && ns != "lang" && ns != "licenses" &&
        ns != "shader_runtime" && ns != "shaders" && ns != "docs") return false;
    std::size_t count = 0;
    const bool font = path == "lang/font12.bin";
    for (;;) {
        const auto at = path.find('/');
        if (++count > kMaxComponents || !permitted_component(path.substr(0, at), font)) return false;
        if (at == path.npos) return true;
        path.remove_prefix(at + 1);
    }
}

// Recognize an ABI-shaped path even if its letters have a different case,
// so a second (or wrongly cased) DLL/ZIP/_pth cannot evade the bootstrap test.
inline unsigned abi_part(std::string_view folded, std::string_view& stem) {
    constexpr std::string_view prefix = "converter/python/python3";
    if (!folded.starts_with(prefix)) return 0;
    const auto rest = folded.substr(prefix.size());
    const auto dot = rest.find('.');
    if (dot < 1 || dot > 2 || dot == rest.npos) return 0;
    for (char c : rest.substr(0, dot)) if (c < '0' || c > '9') return 0;
    const auto ext = rest.substr(dot);
    const unsigned bit = ext == ".dll" ? 1 : ext == ".zip" ? 2 : ext == "._pth" ? 4 : 0;
    if (bit) stem = folded.substr(0, prefix.size() + dot);
    return bit;
}
inline bool bootstrap(const std::map<std::string, Entry>& files) {
    for (auto n : {"SF3-PC-Origin.exe", "converter/update.py", "converter/say.py", "converter/convert.py",
                   "converter/package_manifest.py", "converter/python/python.exe", "converter/python/python3.dll",
                   "converter/python/LICENSE.txt"}) if (!files.count(n)) return false;
    std::string abi;
    unsigned bits = 0;
    for (const auto& pair : files) {
        const auto& name = pair.first;
        const auto low = fold(name);
        std::string_view stem;
        if (const unsigned bit = abi_part(low, stem)) {
            if (name != low || (!abi.empty() && abi != stem) || (bits & bit)) return false;
            abi.assign(stem);
            bits |= bit;
        }
    }
    return bits == 7;
}

inline bool parse(std::string_view raw, Manifest& out) {
    if (raw.empty() || raw.size() > kMaxManifest || raw.back() != '\n') return false;
    std::size_t at = 0;
    auto line = [&](std::string_view& row) {
        if (at >= raw.size()) return false;
        const auto end = raw.find('\n', at);
        if (end == raw.npos) return false;
        row = raw.substr(at, end - at);
        at = end + 1;
        return true;
    };
    std::string_view row;
    if (!line(row) || row != kMagic ||
        !line(row) || row != "product=SF3-PC-Origin" ||
        !line(row) || row != "channel=hwakeye-mod-v" ||
        !line(row) || !row.starts_with("version=") || !valid_version(row.substr(8))) return false;
    Manifest parsed;
    parsed.version.assign(row.substr(8));
    std::uint64_t count;
    if (!line(row) || !row.starts_with("files=") || !decimal(row.substr(6), kMaxPayload, count)) return false;
    struct Alias { std::string spelling; bool file; };
    std::map<std::string, Alias> aliases; // model every ancestor directory as well as every file
    std::uint64_t total = raw.size(); // account for the manifest itself
    std::string_view previous;
    for (std::uint64_t i = 0; i < count; ++i) {
        if (!line(row)) return false;
        const auto tab = row.find('\t');
        if (tab != 64) return false;
        const auto sha = row.substr(0, tab);
        const auto next = row.find('\t', tab + 1);
        std::uint64_t size;
        if (!valid_sha(sha) || next == row.npos ||
            !decimal(row.substr(tab + 1, next - tab - 1), kExpanded, size) ||
            size > kExpanded - total) return false;
        const auto path = row.substr(next + 1);
        if (path == kManifestPath || !allowed_path(path) ||
            (i && !byte_less(previous, path))) return false;
        previous = path;
        total += size;
        for (std::size_t end = path.find('/');; end = path.find('/', end + 1)) {
            const bool file = end == path.npos;
            const auto prefix = path.substr(0, end);
            const auto [it, inserted] = aliases.emplace(fold(prefix), Alias{std::string(prefix), file});
            if (!inserted && (it->second.spelling != prefix || it->second.file != file || file))
                return false;
            if (file) break;
        }
        const auto key = std::string(path);
        if (!parsed.files.emplace(key, Entry{key, std::string(sha), size}).second) return false;
    }
    if (at != raw.size() || !bootstrap(parsed.files)) return false;
    parsed.raw.assign(raw);
    out = std::move(parsed);
    return true;
}
} // namespace update_manifest

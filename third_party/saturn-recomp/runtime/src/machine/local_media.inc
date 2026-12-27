// SF3-PC-Origin: read the converter's Media.txt map. No source image is opened.
// The ISO directories are served verbatim, so the BIOS and language hooks still
// see the original order, extents, names and file lengths.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <set>
#include "sf3_media.h"
#pragma comment(lib, "bcrypt.lib")

static bool program_identity(std::ifstream& in, const sf3_media::Title& title) {
    // SF3NAT01: parse only the bounded identity prefix; native.cpp still
    // validates the actual program and its CRC before executing any code.
    auto size = in.tellg();
    in.seekg(0);
    char magic[8];
    uint32_t crc, head, code, scenario;
    if (!in.read(magic, sizeof magic) || std::memcmp(magic, "SF3NAT01", 8) ||
        !in.read((char*)&crc, 4) || !in.read((char*)&head, 4) || !in.read((char*)&code, 4) ||
        size < 20 || uint64_t(head) + code + 20 != uint64_t(size) || head < 4 ||
        !in.read((char*)&scenario, 4) || scenario != uint32_t(title.scenario)) return false;
    uint32_t left = head - 4;
    auto str = [&](std::string_view want) {
        uint32_t n;
        if (left < 4 || !in.read((char*)&n, 4) || n != want.size() || n > left - 4) return false;
        left -= 4 + n;
        std::string value(n, '\0');
        return bool(in.read(value.data(), n)) && value == want;
    };
    return str(title.product) && str(title.version) && str(title.title) && str(title.id);
}

static bool matches_program(const std::string& path, const std::string& expected, const sf3_media::Title& title) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in || expected.size() != 64 || !program_identity(in, title)) return false;
    in.seekg(0);
    BCRYPT_ALG_HANDLE alg{};
    BCRYPT_HASH_HANDLE hash{};
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) return false;
    bool ok = BCRYPT_SUCCESS(BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0));
    uint8_t buffer[65536], digest[32];
    while (ok && in.read((char*)buffer, sizeof buffer).gcount())
        ok = BCRYPT_SUCCESS(BCryptHashData(hash, buffer, (ULONG)in.gcount(), 0));
    ok = ok && in.eof() && !in.bad() && BCRYPT_SUCCESS(BCryptFinishHash(hash, digest, sizeof digest, 0));
    if (hash) BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok) return false;
    const char* hex = "0123456789abcdef";
    for (size_t i = 0; i < sizeof digest; ++i)
        if (expected[2*i] != hex[digest[i] >> 4] || expected[2*i+1] != hex[digest[i] & 15]) return false;
    return true;
}

static bool read_at(std::ifstream& in, uint32_t at, uint8_t* dest, uint32_t size) {
    in.clear();
    return (bool)in.seekg(at).read((char*)dest, size);
}

// A WAV written by the exporter has just fmt and data, PCM16 stereo at 44100 Hz.
static bool check_wave(std::ifstream& in, uint32_t bytes) {
    uint8_t h[44];
    if (!read_at(in, 0, h, sizeof h)) return false;
    uint32_t riff, data;
    std::memcpy(&riff, h + 4, 4);
    std::memcpy(&data, h + 40, 4);
    const uint32_t format[] = {16, 1 | (2 << 16), 44100, 44100 * 4, 4 | (16 << 16)};
    return !std::memcmp(h, "RIFF", 4) && riff == bytes + 36 && data == bytes &&
           !std::memcmp(h + 8, "WAVEfmt ", 8) && !std::memcmp(h + 16, format, sizeof format) &&
           !std::memcmp(h + 36, "data", 4);
}

struct LocalMedia {
    // Slot 0 means no payload file. Unrecorded pregaps have no file and lie
    // outside the data track. Stored INDEX 00 frames live in the WAV.
    struct Sector {
        uint32_t file = 0, offset = 0, meta = 0;
        uint16_t count = 0, extra = 0;
    };
    std::vector<Sector> index;
    std::vector<std::string> paths{""};
    std::ifstream headers, metadata, payload;
    uint32_t data_end = 0, current = 0;

    bool read(uint32_t fad, uint8_t* raw) {
        if (fad < 150 || fad >= index.size()) return false;
        const Sector& s = index[fad];
        if (s.file && current != s.file) {
            if (payload.is_open()) payload.close();
            current = 0;
            payload.open(paths[s.file], std::ios::binary);
            if (!payload) return false;
            current = s.file;
        }
        if (fad >= data_end) return s.file && read_at(payload, s.offset, raw, 2352);
        cooked_header(fad, raw);
        if (headers.is_open()) {
            uint32_t at = (fad - 150) * 304;
            if (!read_at(headers, at, raw, 16) || !read_at(headers, at + 16, raw + 2064, 288)) return false;
        }
        return (!s.count || read_at(payload, s.offset, raw + 16, s.count)) &&
               (!s.extra || read_at(metadata, s.meta, raw + 16 + s.count, s.extra));
    }

    bool add_file(const std::string& path, uint32_t fad, uint32_t bytes, bool audio) {
        uint32_t stride = audio ? 2352 : 2048;
        if (bytes && (fad < (audio ? data_end : 150) ||
                      fad + (uint64_t(bytes) + stride - 1) / stride > (audio ? index.size() : data_end))) return false;
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in || in.tellg() != bytes + (audio ? 44 : 0) || (audio && !check_wave(in, bytes))) return false;
        paths.push_back(path);
        for (uint32_t pos = 0; pos < bytes; pos += stride) {
            Sector& s = index[fad++];
            if (s.file || s.extra) return false;
            s.file = (uint32_t)paths.size() - 1;
            s.offset = pos + (audio ? 44 : 0);
            s.count = (uint16_t)std::min(stride, bytes - pos);
        }
        return true;
    }

    bool add_metadata(uint32_t fad, uint32_t bytes, uint32_t offset) {
        if (fad < 150 || !bytes || uint64_t(offset) + bytes > uint64_t(data_end - 150) * 2048) return false;
        while (bytes) {
            if (fad >= data_end) return false;
            Sector& s = index[fad++];
            if (s.extra || s.count == 2048 || bytes < 2048u - s.count) return false;
            s.meta = offset;
            s.extra = 2048 - s.count;
            offset += s.extra;
            bytes -= s.extra;
        }
        return true;
    }
};

static bool is_media(const std::string& path) {
    return path.substr(path.find_last_of("/\\") + 1) == "Media.txt";
}

static bool data_path(std::string name, std::set<std::string>& names) {
    if (!name.starts_with("Data/") || name.find_first_of("\\:*?\"<>|") != std::string::npos) return false;
    for (char& c : name) {
        if (c < 32 || c > 126) return false;
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    }
    size_t pos = 5;
    for (;;) {
        size_t end = name.find('/', pos);
        auto part = name.substr(pos, end - pos);
        if (part.empty() || part.back() == '.' || part.back() == ' ') return false;
        auto stem = part.substr(0, part.find('.'));
        while (!stem.empty() && stem.back() == ' ') stem.pop_back();
        if (stem == "CON" || stem == "AUX" || stem == "PRN" || stem == "NUL" ||
            (stem.size() == 4 && (stem.starts_with("COM") || stem.starts_with("LPT")) &&
             stem.back() >= '0' && stem.back() <= '9')) return false;
        if (end == std::string::npos) return names.insert(name).second;
        pos = end + 1;
    }
}

static bool load_media(const std::string& path, Image& im, const sf3_media::Title*& found, int expected_scenario = 0,
                       const std::string& assets = {}) {
    std::string dir = path.substr(0, path.find_last_of("/\\") + 1);
    std::ifstream in(path);
    std::string line, tag, product, version, hash, junk;
    uint32_t stride, sectors;
    if (!std::getline(in, line)) return false;
    std::istringstream header(line);
    if (!(header >> tag >> product >> version >> im.leadout >> stride >> sectors >> hash) || header >> junk ||
        tag != "SF3MEDIA1" ||
        im.leadout > 450000 || im.leadout <= 166 || sectors < 17 || sectors > im.leadout - 150 ||
        (stride != 2048 && stride != 2352)) return false;
    const auto* title = sf3_media::by_product(product, version);
    if (!title || (expected_scenario && expected_scenario != title->scenario) ||
        !matches_program(dir + title->id + ".sf3", hash, *title)) return false;

    if (!assets.empty()) dir = assets + "/"; // recompile: only the program and manifest are staged
    im.local = std::make_unique<LocalMedia>();
    LocalMedia& media = *im.local;
    media.data_end = 150 + sectors;
    media.index.resize(im.leadout);
    if (stride == 2352) {
        media.headers.open(dir + "Raw.dat", std::ios::binary | std::ios::ate);
        if (!media.headers || media.headers.tellg() != sectors * 304) return false;
    }

    std::set<std::string> names;
    uint32_t next_track = 1, end = media.data_end, meta_size = 0;
    while (std::getline(in, line) && line != "END") {
        std::istringstream entry(line);
        uint32_t a, b, c;
        if (!(entry >> tag >> a >> b)) return false;
        if (tag == "T") {
            if (!(entry >> c) || a != im.tracks.size() + 1 || a > 99 || b >= im.leadout ||
                (a == 1 ? (b != 150 || c != 0) : (b <= im.tracks.back().fad || c != 1))) return false;
            im.tracks.push_back({(int)a, b, c != 0});
        } else if (tag == "D") {
            std::string name;
            if (entry.get() != ' ' || !std::getline(entry, name) || !data_path(name, names) ||
                !media.add_file(dir + name, a, b, false)) return false;
        } else if (tag == "A") {
            std::string wave;
            if (!(entry >> wave) || next_track >= im.tracks.size() ||
                wave != "Track" + std::to_string(next_track + 1) + ".wav" ||
                a < end || a > im.tracks[next_track].fad || b > im.leadout - a ||
                a + b <= im.tracks[next_track].fad || !media.add_file(dir + wave, a, b * 2352, true)) return false;
            ++next_track;
            end = a + b;
        } else if (tag == "M") {
            if (!(entry >> c) || c != meta_size || !media.add_metadata(a, b, c)) return false;
            meta_size += b;
        } else return false;
        if (entry >> junk) return false;
    }
    if (line != "END" || in.peek() != EOF || names.empty() || end != im.leadout ||
        next_track < 2 || next_track != im.tracks.size()) return false;
    media.metadata.open(dir + "Meta.dat", std::ios::binary | std::ios::ate);
    if (!media.metadata || media.metadata.tellg() != meta_size) return false;
    uint8_t raw[2352];
    if (!media.read(150, raw) || std::memcmp(raw + 16, "SEGA SEGASATURN ", 16) ||
        std::memcmp(raw + 16 + 0x20, title->ip, 16) ||
        !media.read(166, raw) || std::memcmp(raw + 16, "\1CD001", 6)) return false;
    found = title;
    return true;
}

// Called before native code is loaded, even before the global disc exists.
const sf3_media::Title* cdrom_validate_media(const std::string& media, const std::string& game, int expected_scenario) {
    Image candidate;
    const sf3_media::Title* title = nullptr;
    if (!is_media(media) || !load_media(media, candidate, title, expected_scenario)) return nullptr;
    std::string sibling = media.substr(0, media.find_last_of("/\\") + 1) + title->id + ".sf3";
    std::string actual = game;
    std::replace(sibling.begin(), sibling.end(), '\\', '/');
    std::replace(actual.begin(), actual.end(), '\\', '/');
    return sibling == actual ? title : nullptr;
}

// A local recompile changes only the program digest, never the sector map.
// Compare the two manifests before using the staged pair with live assets.
const sf3_media::Title* cdrom_validate_recompile(const std::string& live, const std::string& stage, int expected_scenario) {
    if (live.empty() || stage.empty() || !sf3_media::by_scenario(expected_scenario)) return nullptr;
    const std::string manifest = stage + "/Media.txt";
    std::ifstream old(live + "/Media.txt", std::ios::binary), fresh(manifest, std::ios::binary);
    std::string a, b;
    if (!std::getline(old, a) || !std::getline(fresh, b)) return nullptr;
    const size_t digest = a.rfind(' ') + 1;
    if (!digest || digest + 64 > a.size() || a.size() != b.size() ||
        a.compare(0, digest, b, 0, digest) || a.compare(digest + 64, std::string::npos, b, digest + 64)) return nullptr;
    while (std::getline(old, a)) {
        if (!std::getline(fresh, b) || a != b || old.eof() != fresh.eof()) return nullptr;
    }
    if (!old.eof() || old.bad() || fresh.peek() != EOF || fresh.bad()) return nullptr;
    Image candidate;
    const sf3_media::Title* title = nullptr;
    return load_media(manifest, candidate, title, expected_scenario, live) ? title : nullptr;
}

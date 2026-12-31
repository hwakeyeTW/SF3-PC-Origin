// Fixture-free checks of the actual native manifest parser.
// Optional single file argument: 0 accepted, 1 rejected, 2 test I/O/usage error.
// Used by Python's independent parser tests to check parity on synthetic bytes.
#include "../runtime/native/update_manifest.h"
#include <array>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

using update_manifest::Entry;
using update_manifest::Manifest;
using update_manifest::parse;
static int checks;
static void require(bool b, const char* what) {
    ++checks;
    if (!b) throw std::runtime_error(what);
}
static const std::string sha(64, 'a');

static std::vector<Entry> basic() {
    std::vector<Entry> out;
    for (auto name : {
        "SF3-PC-Origin.exe", "converter/update.py", "converter/say.py", "converter/convert.py",
        "converter/package_manifest.py", "converter/python/python.exe", "converter/python/python3.dll",
        "converter/python/LICENSE.txt", "converter/python/python313.dll", "converter/python/python313.zip",
        "converter/python/python313._pth"
    }) out.push_back({name, sha, 0});
    return out;
}
static std::string envelope(std::vector<Entry> files, std::string_view version = "1.2.3", bool sort = true) {
    if (sort) std::sort(files.begin(), files.end(), [](const Entry& a, const Entry& b) {
        return update_manifest::byte_less(a.path, b.path);
    });
    std::string out = "SF3_MANAGED_MANIFEST_1\nproduct=SF3-PC-Origin\nchannel=hwakeye-mod-v\nversion=";
    out += version;
    out += "\nfiles=" + std::to_string(files.size()) + '\n';
    for (auto& e : files) out += e.sha256 + '\t' + std::to_string(e.size) + '\t' + e.path + '\n';
    return out;
}
static void replace_once(std::string& s, const std::string& from, const std::string& to) {
    const auto at = s.find(from);
    if (at == s.npos) throw std::logic_error("test replacement not found");
    s.replace(at, from.size(), to);
}
static void accepted(std::string_view bytes, const char* what) {
    Manifest m;
    require(parse(bytes, m) && m.raw == bytes, what);
}
static void rejected(std::string_view bytes, const char* what) {
    Manifest m;
    m.version = "unchanged"; m.raw = "unchanged"; m.files.emplace("sentinel", Entry{"sentinel", sha, 1});
    require(!parse(bytes, m) && m.version == "unchanged" && m.raw == "unchanged" &&
            m.files.size() == 1 && m.files.begin()->first == "sentinel", what);
}
static void test_versions() {
    for (auto good : {"0.0.0", "2147483647.2147483647.2147483647", "1.22.333"})
        require(update_manifest::valid_version(good), "valid version refused");
    for (auto bad : {"", "1", "1.2", "1.2.3.4", "1.2.", ".1.2", "1..2", "01.2.3",
                     "1.02.3", "1.2.03", "2147483648.1.2", "1.2.99999999999",
                     "+1.2.3", "-1.2.3", "1.2.3 ", "1.2.3\n"})
        require(!update_manifest::valid_version(bad), "noncanonical version accepted");
    require(update_manifest::valid_sha(sha), "normal hash refused");
    require(!update_manifest::valid_sha(std::string(64, 'A')) &&
            !update_manifest::valid_sha(std::string(64, 'g')) &&
            !update_manifest::valid_sha(std::string(63, 'a')), "noncanonical hash accepted");
}
static void test_paths() {
    for (auto good : {
        "SF3-PC-Origin.exe", "package.manifest",
        "games/sc1jp.json", "games/sc2jp.json", "games/sc3jp.json", "games/scpjp.json", "games/portraits.json",
        "converter/new_module.py", "converter/python/python314.dll", "lang/font12.bin", "shader_runtime/new.dll",
        "shaders/Future_Preset-1.slangp", "licenses/new-notices.txt", "docs/a/b/c/d/e/f/file.txt",
        "\xe3\x82\xa4\xe3\x83\xb3\xe3\x82\xb9\xe3\x83\x88\xe3\x83\xbc\xe3\x83\xab\xe3\x82\xac\xe3\x82\xa4\xe3\x83\x89.txt",
        "\xe3\x83\xa9\xe3\x82\xa4\xe3\x82\xbb\xe3\x83\xb3\xe3\x82\xb9.txt",
        "\xe4\xbd\xbf\xe3\x81\x84\xe6\x96\xb9.txt",
        "\xe4\xbd\xbf\xe7\x94\xa8\xe8\xaa\xaa\xe6\x98\x8e.txt",
        "\xe5\xae\x89\xe8\xa3\x9d\xe8\xaa\xaa\xe6\x98\x8e.txt",
        "\xe6\x8e\x88\xe6\xac\x8a.txt",
    }) require(update_manifest::allowed_path(good), "permitted namespace path refused");
    for (auto bad : {
        "", ".", "..", "SF3-PC-Origin.exe/extra", "sf3-pc-origin.exe", "PACKAGE.MANIFEST", "unknown.txt",
        "games/sc1jp/Raw.dat", "games/imported/x.json", "games/unknown.json", "games/SC1JP.json",
        "discs/a", "saves/a", "logs/a", "screenshots/a", "update/a", "custom/a", "settings.ini", "shader-settings.ini",
        "/docs/x", "C:/docs/x", "docs\\x", "//docs/x", "docs//x", "docs/../x", "docs/./x",
        "Docs/x", "docs/x/", "docs/x.", "docs/.x", "docs/x ", "docs/x\ty", "docs/x\ny", "docs/x:y", "docs/SHORT~1.txt",
        "docs/CON", "docs/prn.txt", "docs/Aux/x", "docs/nUl", "docs/COM1.bin.txt", "docs/LPT9/x",
        "docs/conin$", "docs/conout$.txt", "docs/Custom/x", "docs/MODS/x", "docs/__pycache__/x.pyc",
        "docs/A.TMP", "docs/A.NEW.backup", "docs/a.rollback.bak", "docs/abc.stage-1/x", "docs/a.tmp.x",
        "docs/settings.ini", "docs/shader-settings.ini.tmp.2", "docs/SF3-PC-Origin.lock", "docs/MEDIA.TXT",
        "docs/Meta.dat", "docs/raw.dat", "docs/x.sf3", "docs/x.faces", "docs/x.blood", "docs/x.bup",
        "docs/x.bin", "lang/font12.BIN", "lang/nested/font12.bin", "lang/font12.bin/x", "docs/x.wav", "docs/x.cue",
        "docs/x.iso", "docs/x.img", "docs/x.state", "docs/x.pic", "docs/x.pic/other.txt",
        "docs/a/b/c/d/e/f/g/file.txt", "docs/\x80.txt", "docs/\xf0\x80\x80\x80.txt"
    }) require(!update_manifest::allowed_path(bad), "protected/invalid path accepted");
    require(update_manifest::allowed_path("docs/" + std::string(235, 'a')) &&
            !update_manifest::allowed_path("docs/" + std::string(236, 'a')), "path length limit");
    require(!update_manifest::allowed_path(std::string("docs/x\0y", 8)), "embedded NUL accepted");
}
static void test_envelopes() {
    auto files = basic();
    for (auto name : {"games/sc1jp.json", "games/portraits.json", "lang/font12.bin", "shaders/Future.slangp",
                      "licenses/new.txt", "docs/new.txt", "converter/python/_future.pyd"})
        files.push_back({name, sha, 1});
    const auto original = envelope(files);
    Manifest m;
    require(parse(original, m) && m.version == "1.2.3" && m.files.size() == files.size() &&
            m.files.at("docs/new.txt").path == "docs/new.txt" && m.files.at("docs/new.txt").sha256 == sha &&
            m.files.at("docs/new.txt").size == 1 && m.raw == original, "normal manifest parsed inaccurately");
    accepted(envelope(basic(), "0.0.0"), "valid minimum manifest refused");
    auto next = basic();
    for (auto& e : next)
        if (const auto at = e.path.find("python313."); at != e.path.npos) e.path.replace(at, 9, "python314");
    next.push_back({"shader_runtime/future.dll", sha, 42});
    accepted(envelope(next, "9.2.7"), "ABI replacement/new dependency refused");
    for (const auto& bad : {"product=OTHER", "channel=OTHER", "version=01.2.3"}) {
        auto bytes = original;
        const auto eq = std::string(bad).find('=');
        const std::string prefix = std::string(bad).substr(0, eq + 1);
        const auto start = bytes.find(prefix);
        const auto end = bytes.find('\n', start);
        bytes.replace(start, end - start, bad);
        rejected(bytes, "wrong field accepted");
    }
    auto bytes = original; replace_once(bytes, "SF3_MANAGED_MANIFEST_1", "SF3_MANAGED_MANIFEST_2");
    rejected(bytes, "wrong schema accepted");
    bytes = original; replace_once(bytes, "files=", "files=0"); rejected(bytes, "noncanonical count accepted");
    rejected(original.substr(0, original.size() - 1), "no final LF accepted");
    rejected(original + '\n', "extra blank row accepted");
    rejected("\xef\xbb\xbf" + original, "UTF-8 BOM accepted");
    bytes = original; replace_once(bytes, "\n", "\r\n"); rejected(bytes, "CRLF header accepted");
    bytes = original; replace_once(bytes, "\t0\t", "\t00\t"); rejected(bytes, "leading zero size accepted");
    bytes = original; replace_once(bytes, "\t0\t", "\t-1\t"); rejected(bytes, "negative size accepted");
    bytes = original; replace_once(bytes, "\t0\t", "\t99999999999999999999999\t"); rejected(bytes, "overflow size accepted");
    bytes = original; replace_once(bytes, sha, std::string(64, 'B')); rejected(bytes, "uppercase digest accepted");
    bytes = original; replace_once(bytes, "docs/new.txt\n", "docs/new.txt\tabc\n"); rejected(bytes, "trailing field accepted");
    rejected(original + std::string(65536, 'x'), "manifest byte cap ignored");
    rejected(envelope(files, "1.2.3", false), "unsorted rows accepted");
    auto check_add = [&](std::string name, const char* msg) {
        auto copy = basic(); copy.push_back({std::move(name), sha, 0}); rejected(envelope(copy), msg);
    };
    check_add("package.manifest", "manifest self row accepted");
    check_add("games/sc1jp/save.bup", "protected payload accepted");
    check_add("converter/update.py", "identical duplicate accepted");
    check_add("converter/UPDATE.py", "case duplicate accepted");
    check_add("converter/update.py/file", "file used as an ancestor accepted");
    check_add("converter/python", "directory used as a file accepted");
    check_add("converter/Python/extra.pyd", "directory case alias accepted");
    check_add("converter/python/python314.DLL", "case-disguised second ABI accepted");
    check_add("converter/python/python314.dll", "second ABI accepted");
    for (const auto& missing : basic()) {
        auto copy = basic();
        copy.erase(std::remove_if(copy.begin(), copy.end(), [&](const Entry& e){return e.path == missing.path;}), copy.end());
        rejected(envelope(copy), "missing bootstrap file accepted");
    }
    auto many = basic();
    while (many.size() < update_manifest::kMaxPayload) {
        many.push_back({"docs/extra" + std::to_string(many.size()) + ".txt", sha, 0});
    }
    accepted(envelope(many), "inclusive count bound refused");
    many.push_back({"docs/extra_max.txt", sha, 0});
    rejected(envelope(many), "payload count cap ignored");
    auto full = basic();
    full[0].size = update_manifest::kExpanded - envelope(full).size() - 16;
    full[0].size = update_manifest::kExpanded - envelope(full).size(); // digits stable at chosen limit
    require(full[0].size + envelope(full).size() == update_manifest::kExpanded, "test size setup");
    accepted(envelope(full), "inclusive expanded-size limit refused");
    ++full[0].size;
    rejected(envelope(full), "aggregate expanded-size cap ignored");
}
int main(int argc, char** argv) {
    if (argc == 2) {
        std::ifstream f(argv[1], std::ios::binary);
        if (!f) return 2;
        std::array<char, update_manifest::kMaxManifest + 1> bytes;
        f.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (f.bad()) return 2;
        Manifest m;
        return parse(std::string_view(bytes.data(), static_cast<std::size_t>(f.gcount())), m) ? 0 : 1;
    }
    if (argc != 1) return 2;
    try {
        test_versions(); test_paths(); test_envelopes();
        std::cout << "native manifest synthetic PASS (" << checks << " checks)\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "native manifest: " << e.what() << '\n';
        return 1;
    }
}

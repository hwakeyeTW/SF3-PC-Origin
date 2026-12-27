// Offline only. No socket, launcher entry point, environment override or
// downloaded executable is used. The test supplies transport and startup.
#include "update.h"
#ifdef SF3_UPDATE_TEST
#include "version.h"
#include "config.h"
#include "ui.h"
#include <bcrypt.h>
#include <io.h>
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <vector>
namespace fs = std::filesystem;
namespace {
const char* kLatest = "https://api.github.com/repos/hwakeyeTW/SF3-PC-Origin/releases/latest";
const char* kFiles = "https://github.com/hwakeyeTW/SF3-PC-Origin/releases/download/";
const char* kExe = "SF3-PC-Origin.exe";
const uint64_t kMost = 200u << 20;
std::wstring wide(const std::string& s) { std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0), 0); MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), (int)w.size()); return w; }
std::string narrow(const std::wstring& w) { std::string s(WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr), 0); WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), (int)s.size(), nullptr, nullptr); return s; }

// ---- GitHub's answer ----------------------------------------------------------------------------------------------
struct Json {
    std::string s;                              // a string's text, or a number's or a word's as it stands
    std::vector<std::pair<std::string, Json>> in;
    const Json& operator[](const char* k) const { static const Json none; for (auto& p : in) if (p.first == k) return p.second; return none; }
};
struct Reader {
    const char *p, *e;
    bool ok = true;
    void space() { while (p < e && std::strchr(" \t\r\n", *p)) ++p; }
    bool is(char c) { space(); if (p < e && *p == c) { ++p; return true; } return false; }
    unsigned hex() { unsigned v = 0; for (int i = 0; i < 4; ++i) { if (p >= e || !std::isxdigit((unsigned char)*p)) { ok = false; return 0; } v = v * 16 + (*p <= '9' ? *p - '0' : (*p | 32) - 'a' + 10); ++p; } return v; }
    std::string text() {
        std::string o;
        while (p < e && *p != '"') {
            if (*p != '\\') { o += *p++; continue; }
            if (++p >= e) break;
            char c = *p++;
            if (c == 'u') { std::wstring w(1, (wchar_t)hex()); if (w[0] >= 0xD800 && w[0] < 0xDC00 && e - p > 6 && p[0] == '\\' && p[1] == 'u') { p += 2; w += (wchar_t)hex(); } o += narrow(w); }
            else o += c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == 'b' || c == 'f' ? ' ' : c;
        }
        if (p >= e) ok = false; else ++p;
        return o;
    }
    Json value(int deep = 0) {
        Json j;
        if (deep > 32) { ok = false; return j; }
        if (is('"')) { j.s = text(); return j; }
        const bool object = is('{');
        if (object || is('[')) {
            const char end = object ? '}' : ']';
            if (is(end)) return j;
            do {
                std::string k;
                if (object) { if (!is('"')) { ok = false; break; } k = text(); if (!is(':')) { ok = false; break; } }
                j.in.emplace_back(k, value(deep + 1));
            } while (ok && is(','));
            if (!is(end)) ok = false;
            return j;
        }
        while (p < e && (std::isalnum((unsigned char)*p) || std::strchr("+-.", *p))) j.s += *p++;
        if (j.s.empty()) ok = false;
        return j;
    }
};
// Only stable releases are eligible. Do not enable CRT %n.
std::vector<int> numbers(std::string_view v) {
    std::vector<int> a;
    while (!v.empty() && a.size() < 3) {
        int n;
        auto end = v.data() + v.size();
        auto [p, ec] = std::from_chars(v.data(), end, n);
        if (ec != std::errc{} || v.front() == '-' || (v.front() == '0' && p != v.data() + 1)) return {};
        a.push_back(n);
        if (p == end && a.size() == 3) return a;
        if (p == end || *p != '.') return {};
        v.remove_prefix(p + 1 - v.data());
    }
    return {};
}
bool for_us(const std::string& body, const char* mark) {
    const std::string prefix = std::string("<!-- sf3:") + mark + " ";
    auto i = body.find(prefix);
    if (i == std::string::npos) return false;
    i += prefix.size();
    return numbers(SF3_VERSION) < numbers(body.substr(i, body.find(' ', i) - i));
}
std::wstring notes_of(std::string t) {                  // the part about what is new, as plain text
    t.erase(std::remove(t.begin(), t.end(), '\r'), t.end());
    for (size_t i; (i = t.find("<!--")) != std::string::npos;) { size_t e = t.find("-->", i); t.erase(i, e == std::string::npos ? e : e + 3 - i); }
    const std::string old = reinterpret_cast<const char*>(g_ui ? u8"旧バージョンからの更新" : u8"從舊版更新");
    auto part = [&](const char8_t* w) {                 // its heading says so in one language or the other
        size_t a = t.find("## ");
        while (a != std::string::npos && t.substr(a, t.find('\n', a) - a).find(reinterpret_cast<const char*>(w)) == std::string::npos) a = t.find("\n## ", a + 1) == std::string::npos ? std::string::npos : t.find("\n## ", a + 1) + 1;
        return a;
    };
    size_t a = g_ui ? part(u8"更新内容") : std::string::npos;
    if (a == std::string::npos) a = part(u8"更新內容");
    if (a != std::string::npos) { a = t.find('\n', a); a = a == std::string::npos ? t.size() : a + 1; t = t.substr(a, t.find("\n## ", a) - a); }
    std::string o, l;
    for (size_t i = 0; i <= t.size(); ++i) {
        if (i < t.size() && t[i] != '\n') { l += t[i]; continue; }
        for (const char* x : {"**", "`"}) for (size_t k; (k = l.find(x)) != std::string::npos;) l.erase(k, std::strlen(x));
        size_t k = l.find_first_not_of(' ');
        if (k != std::string::npos && l.compare(k, old.size(), old) != 0) {
            if (l.compare(k, 2, "- ") == 0) l = std::string(k ? reinterpret_cast<const char*>(u8"　　") : "") + reinterpret_cast<const char*>(u8"・") + l.substr(k + 2);
            o += l + "\r\n";
        }
        l.clear();
    }
    return wide(o.substr(0, 20000));
}
std::string asset(const std::string& version) { return "SF3-PC-Origin_fork-v" + version + ".zip"; }
bool allowed(const Release& r) {
    return numbers(r.version) > numbers(SF3_VERSION) &&
           r.url == kFiles + std::string("fork-v") + r.version + "/" + asset(r.version) &&
           r.size && r.size <= kMost && r.sha256.size() == 64 &&
           r.sha256.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos;
}
}
int update_look(const UpdateWork& work, Release& release) {
    release = {};
    std::string t;
    if (!work.get(kLatest, [&](const char* b, size_t n) { t.append(b, n); return t.size() < (4u << 20); })) return UPDATE_FAILED;
    Reader r{t.data(), t.data() + t.size()};
    const Json j = r.value();
    r.space();
    const std::string tag = j["tag_name"].s, body = j["body"].s;
    if (!r.ok || r.p != r.e || !tag.starts_with("fork-v") || numbers(tag.substr(6)).empty() ||
        j["draft"].s != "false" || j["prerelease"].s != "false") return UPDATE_FAILED;
    Release n;
    n.version = tag.substr(6);
    if (numbers(n.version) <= numbers(SF3_VERSION)) return UPDATE_NEWEST;
    for (auto& a : j["assets"].in) {
        if (a.second["name"].s != asset(n.version)) continue;
        const auto& size = a.second["size"].s;
        const auto& sum = a.second["digest"].s;
        auto [p, ec] = std::from_chars(size.data(), size.data() + size.size(), n.size);
        if (ec != std::errc{} || p != size.data() + size.size() || !sum.starts_with("sha256:") || !n.url.empty()) return UPDATE_FAILED;
        n.url = a.second["browser_download_url"].s;
        n.sha256 = sum.substr(7);
        if (!allowed(n)) return UPDATE_FAILED;
    }
    if (n.url.empty()) return UPDATE_FAILED;
    n.notes = notes_of(body); n.reconvert = for_us(body, "reconvert"); n.quicksaves = for_us(body, "quicksaves");
    release = n;
    return UPDATE_NEW;
}

namespace {
// ---- changing the files --------------------------------------------------------------------------------------------
struct Sha {
    BCRYPT_ALG_HANDLE a = nullptr; BCRYPT_HASH_HANDLE h = nullptr;
    Sha() { if (!BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) BCryptCreateHash(a, &h, nullptr, 0, nullptr, 0, 0); }
    ~Sha() { if (h) BCryptDestroyHash(h); if (a) BCryptCloseAlgorithmProvider(a, 0); }
    bool add(const char* p, size_t n) { return h && BCryptHashData(h, (PUCHAR)p, (ULONG)n, 0) == 0; }
    std::string end() { UCHAR d[32]; std::string s; if (!h || BCryptFinishHash(h, d, 32, 0)) return ""; char t[3]; for (UCHAR c : d) { std::snprintf(t, 3, "%02x", c); s += t; } return s; }
};
fs::path here() { return fs::path(wide(exe_dir())); }
bool move(const fs::path& a, const fs::path& b) {       // a virus scanner may hold a new file for a moment
    std::error_code ec;
    fs::create_directories(b.parent_path(), ec);
    for (int i = 0; i < 20; ++i) { if (MoveFileExW(a.c_str(), b.c_str(), MOVEFILE_WRITE_THROUGH)) return true; Sleep(100); }
    return false;
}
bool same(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    if (fs::file_size(a, ec) != fs::file_size(b, ec) || ec) return false;
    std::ifstream f(a, std::ios::binary), g(b, std::ios::binary);
    std::vector<char> x(1 << 16), y(1 << 16);
    while (f && g) { f.read(x.data(), x.size()); g.read(y.data(), y.size()); if (f.gcount() != g.gcount() || std::memcmp(x.data(), y.data(), (size_t)f.gcount())) return false; if (!f.gcount()) return true; }
    return f.eof() && g.eof();
}
// Reject junctions/symlinks on both the source and destination chains.
bool safe(const fs::path& name) {
    if (name.empty() || name.has_root_path()) return false;
    fs::path p = here();
    for (auto& part : name) {
        const auto& s = part.native();
        if (s.empty() || s.back() == '.' || s.back() == ' ' || s.find_first_of(L":\\/\r\n") != s.npos) return false;
        DWORD attr = GetFileAttributesW((p /= part).c_str());
        if (attr == INVALID_FILE_ATTRIBUTES) {
            DWORD e = GetLastError();
            if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND) return false;
        } else if (attr & FILE_ATTRIBUTE_REPARSE_POINT) return false;
    }
    return true;
}
struct Step { bool had; fs::path name; };
bool take_back(const std::vector<Step>& steps) {
    const fs::path d = here(), u = d / "update";
    for (size_t i = steps.size(); i--;) {
        const Step& s = steps[i];
        auto dest = d / s.name, fresh = u / "new" / s.name, old = u / "old" / s.name;
        if (!fs::exists(fresh) && !move(dest, fresh)) return false;
        if (s.had && fs::exists(old) && !move(old, dest)) return false;
    }
    return fs::remove(u / "swapping");
}
}

// Restore only an interrupted simulation, with the same path policy as unpacking.
bool update_begin(const std::function<bool()>& validate_journal) try {
    if (!safe("update/swapping") || !validate_journal()) return false;
    std::ifstream f(here() / "update/swapping", std::ios::binary);
    std::string line;
    if (!std::getline(f, line) || numbers(line) <= numbers(SF3_VERSION)) return false;
    std::vector<Step> steps;
    while (std::getline(f, line)) {
        if (!line.starts_with("R ") && !line.starts_with("N ")) return false;
        fs::path n(wide(line.substr(2)));
        if (!safe(n) || !safe("update/new" / n) || !safe("update/old" / n)) return false;
        steps.push_back({line[0] == 'R', n});
    }
    f.close();
    return !steps.empty() && steps.back().name == kExe && take_back(steps);
} catch (const fs::filesystem_error&) { return false; }

bool update_do(const UpdateWork& work, const Release& r) try {
    const fs::path d = here(), u = d / "update";
    // Never recycle a pre-existing scratch directory or remove player files.
    if (!allowed(r) || work.cancelled() || !fs::create_directory(u)) return false;
    FILE* f = _wfopen((u / "release.zip").c_str(), L"wbx");
    if (!f) return false;
    Sha sha;
    uint64_t got = 0;
    bool ok = work.get(r.url, [&](const char* p, size_t n) {
        if (work.cancelled() || n > r.size - got || std::fwrite(p, 1, n, f) != n || !sha.add(p, n)) return false;
        got += n;
        return true;
    });
    if (std::fclose(f) || !ok || got != r.size || _stricmp(sha.end().c_str(), r.sha256.c_str()) ||
        work.cancelled() || !work.unpack() || work.cancelled()) return false;

    std::vector<Step> steps;
    for (auto& e : fs::recursive_directory_iterator(u / "new")) {
        const auto n = e.path().lexically_relative(u / "new");
        if (!safe("update/new" / n) || !safe(n)) return false;
        if (e.is_directory()) continue;
        const bool had = fs::exists(d / n);
        if (had && !fs::is_regular_file(d / n)) return false;
        if (!had || !same(e.path(), d / n)) steps.push_back({had, n});
    }
    auto exe = std::find_if(steps.begin(), steps.end(), [](auto& s) { return s.name == kExe; });
    if (exe == steps.end()) return false;
    std::rotate(exe, exe + 1, steps.end());
    std::string text = r.version + "\n";
    for (auto& s : steps) text += (s.had ? "R " : "N ") + narrow(s.name.generic_wstring()) + "\n";
    f = _wfopen((u / "swapping.new").c_str(), L"wbx");
    bool put = f && std::fwrite(text.data(), 1, text.size(), f) == text.size() && !std::fflush(f) && !_commit(_fileno(f));
    if (f) put = !std::fclose(f) && put;
    if (!put || !move(u / "swapping.new", u / "swapping")) return false;

    for (auto& s : steps) {
        if (work.cancelled() || (s.had && !move(d / s.name, u / "old" / s.name)) ||
            !move(u / "new" / s.name, d / s.name)) {
            take_back(steps);
            return false;
        }
    }
    if (!work.started()) { take_back(steps); return false; }
    return fs::remove(u / "swapping");
} catch (const fs::filesystem_error&) { return false; }
#endif

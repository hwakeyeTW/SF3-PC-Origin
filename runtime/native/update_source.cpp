// Release source and bounded WinHTTP transport. There is no alternate production URL.
#include "update_source.h"
#include "version.h"
#include "ui.h"
#include <winhttp.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <set>
#include <string_view>
#include <vector>

namespace {
constexpr std::string_view kLatest = "https://api.github.com/repos/hwakeyeTW/SF3-PC-Origin/releases/latest";
constexpr std::string_view kFiles = "https://github.com/hwakeyeTW/SF3-PC-Origin/releases/download/";
// Parse both fields from the shipped tag; the packager also checks this full literal.
constexpr std::string_view kInstalledTag = SF3_TAG;
constexpr auto kTagPrefix = kInstalledTag.substr(0, sizeof(SF3_TAG_PREFIX) - 1);
constexpr auto kInstalledVersion = kInstalledTag.substr(kTagPrefix.size());
constexpr size_t kMeta = 4u << 20;
constexpr size_t kMost = 200u << 20;
constexpr size_t kLocation = 16384;

bool digit(char c) { return c >= '0' && c <= '9'; }
int hex_digit(char c) {
    if (digit(c)) return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
std::wstring wide(std::string_view s) {
    if (s.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0);
    if (!count) return {};
    std::wstring w(count, 0);
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), w.data(), count) == count ? w : L"";
}
void utf8(std::string& s, unsigned c) {
    if (c < 0x80) s += (char)c;
    else if (c < 0x800) { s += (char)(0xC0 | c >> 6); s += (char)(0x80 | (c & 63)); }
    else if (c < 0x10000) { s += (char)(0xE0 | c >> 12); s += (char)(0x80 | ((c >> 6) & 63)); s += (char)(0x80 | (c & 63)); }
    else { s += (char)(0xF0 | c >> 18); s += (char)(0x80 | ((c >> 12) & 63)); s += (char)(0x80 | ((c >> 6) & 63)); s += (char)(0x80 | (c & 63)); }
}

// JSON values keep their type: a string containing "false" is not a boolean.
// Reject duplicate object keys (including escape-equivalent spellings).
enum class Kind { String, Number, False, True, Null, Array, Object };
struct Json {
    Kind kind = Kind::Null;
    std::string s;
    std::vector<Json> array;
    std::vector<std::pair<std::string, Json>> object;
    const Json* field(std::string_view name) const {
        for (auto& p : object) if (p.first == name) return &p.second;
        return nullptr;
    }
    const Json* field(std::string_view name, Kind type) const {
        const Json* p = field(name);
        return p && p->kind == type ? p : nullptr;
    }
};
struct Reader {
    const char *p, *e;
    size_t nodes = 0;
    void space() { while (p != e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p; }
    bool is(char c) { space(); if (p == e || *p != c) return false; ++p; return true; }
    bool literal(std::string_view word) {
        if ((size_t)(e - p) < word.size() || std::string_view(p, word.size()) != word) return false;
        p += word.size(); return true;
    }
    bool hex4(unsigned& v) {
        if (e - p < 4) return false;
        v = 0;
        for (int i = 0; i < 4; ++i) { int n = hex_digit(*p++); if (n < 0) return false; v = v * 16 + n; }
        return true;
    }
    bool text(std::string& s) {
        while (p != e) {
            unsigned char c = *p++;
            if (c == '"') return true;
            if (c < 0x20) return false;
            if (c != '\\') { s += (char)c; continue; }
            if (p == e) return false;
            switch (*p++) {
            case '"': s += '"'; break;
            case '\\': s += '\\'; break;
            case '/': s += '/'; break;
            case 'b': s += '\b'; break;
            case 'f': s += '\f'; break;
            case 'n': s += '\n'; break;
            case 'r': s += '\r'; break;
            case 't': s += '\t'; break;
            case 'u': {
                unsigned v;
                if (!hex4(v)) return false;
                if (v >= 0xD800 && v <= 0xDBFF) {
                    if (!literal("\\u")) return false;
                    unsigned low;
                    if (!hex4(low) || low < 0xDC00 || low > 0xDFFF) return false;
                    v = 0x10000 + ((v - 0xD800) << 10) + (low - 0xDC00);
                } else if (v >= 0xDC00 && v <= 0xDFFF) return false;
                utf8(s, v); break;
            }
            default: return false;
            }
        }
        return false;
    }
    bool number(std::string& s) {
        const char* start = p;
        if (p != e && *p == '-') ++p;
        if (p == e || !digit(*p)) return false;
        if (*p++ != '0') while (p != e && digit(*p)) ++p;
        if (p != e && *p == '.') {
            ++p; if (p == e || !digit(*p)) return false;
            while (p != e && digit(*p)) ++p;
        }
        if (p != e && (*p == 'e' || *p == 'E')) {
            ++p; if (p != e && (*p == '+' || *p == '-')) ++p;
            if (p == e || !digit(*p)) return false;
            while (p != e && digit(*p)) ++p;
        }
        s.assign(start, p); return true;
    }
    bool value(Json& j, unsigned depth = 0) {
        space();
        if (p == e || depth > 32 || ++nodes > 32768) return false;
        if (is('"')) { j.kind = Kind::String; return text(j.s); }
        if (is('{')) {
            j.kind = Kind::Object;
            if (is('}')) return true;
            std::set<std::string> keys;
            do {
                std::string key; Json child;
                if (!is('"') || !text(key) || !keys.insert(key).second || !is(':') || !value(child, depth + 1)) return false;
                j.object.emplace_back(std::move(key), std::move(child));
            } while (is(','));
            return is('}');
        }
        if (is('[')) {
            j.kind = Kind::Array;
            if (is(']')) return true;
            do {
                Json child;
                if (!value(child, depth + 1)) return false;
                j.array.push_back(std::move(child));
            } while (is(','));
            return is(']');
        }
        if (literal("false")) { j.kind = Kind::False; return true; }
        if (literal("true")) { j.kind = Kind::True; return true; }
        if (literal("null")) { j.kind = Kind::Null; return true; }
        j.kind = Kind::Number; return number(j.s);
    }
};

// Use the same signed-integer version domain as the transaction journal.
using Version = std::array<int, 3>;
bool version(std::string_view s, Version& out) {
    for (size_t i = 0; i < out.size(); ++i) {
        const size_t n = s.find('.');
        if ((n == s.npos) != (i == out.size() - 1)) return false;
        const auto part = s.substr(0, n);
        if (part.empty() || !digit(part.front()) || (part.size() > 1 && part.front() == '0')) return false;
        const auto [end, err] = std::from_chars(part.data(), part.data() + part.size(), out[i]);
        if (err != std::errc{} || end != part.data() + part.size()) return false;
        if (n != s.npos) s.remove_prefix(n + 1);
    }
    return true;
}
std::string tag(std::string_view v) { return std::string(kTagPrefix) + std::string(v); }
std::string asset(std::string_view v) { return SF3_ASSET_PREFIX + tag(v) + ".zip"; }
std::string download(std::string_view v) { return std::string(kFiles) + tag(v) + "/" + asset(v); }
bool qualified(const Release& r, Version& v) {
    return version(r.version, v) && r.url == download(r.version) && r.size && r.size <= kMost &&
        r.sha256.size() == 64 && std::all_of(r.sha256.begin(), r.sha256.end(), [](char c) { return hex_digit(c) >= 0; });
}
bool cancelled(const std::function<bool()>& f) { return f && f(); }
bool for_us(const std::string& body, const char* mark, const Version& installed, const Version& released) {
    const std::string prefix = std::string("<!-- sf3:") + mark + " ";
    size_t i = body.find(prefix);
    if (i == std::string::npos) return false;
    i += prefix.size();
    const size_t end = body.find(" -->", i);
    Version threshold{};
    return end != std::string::npos && version(std::string_view(body).substr(i, end - i), threshold) && installed < threshold && threshold <= released;
}
std::wstring notes_of(const std::string& body) {
    std::string t;
    size_t i = 0;
    // These are plain text notes, not executable content.
    for (;;) {
        const size_t start = body.find("<!--", i);
        t.append(body, i, start == body.npos ? body.npos : start - i);
        if (start == body.npos) break;
        const size_t end = body.find("-->", start + 4);
        if (end == body.npos) break;
        i = end + 3;
    }
    t.erase(std::remove(t.begin(), t.end(), '\r'), t.end());
    const bool ja = g_ui != 0;
    const std::string_view old = reinterpret_cast<const char*>(ja ? u8"旧バージョンからの更新" : u8"從舊版更新");
    auto part = [&](const char8_t* w) {
        const auto heading = reinterpret_cast<const char*>(w);
        for (size_t a = 0; a < t.size();) {
            const size_t e = t.find('\n', a);
            const auto line = std::string_view(t).substr(a, e == t.npos ? t.npos : e - a);
            if (line.starts_with("## ") && line.find(heading) != line.npos) return a;
            if (e == t.npos) break;
            a = e + 1;
        }
        return t.npos;
    };
    size_t a = ja ? part(u8"更新内容") : t.npos;
    if (a == t.npos) a = part(u8"更新內容");
    if (a != t.npos) {
        a = t.find('\n', a);
        a = a == t.npos ? t.size() : a + 1;
        const size_t end = t.find("\n## ", a);
        t = t.substr(a, end == t.npos ? t.npos : end - a);
    }
    std::string o;
    for (size_t a = 0; a < t.size();) {
        const size_t end = t.find('\n', a);
        const auto line = std::string_view(t).substr(a, end == t.npos ? t.npos : end - a);
        std::string l;
        for (size_t k = 0; k < line.size();) {
            if (line[k] == '`') ++k;
            else if (line.substr(k, 2) == "**") k += 2;
            else l += line[k++];
        }
        const size_t k = l.find_first_not_of(' ');
        if (k != l.npos && l.compare(k, old.size(), old) != 0) {
            if (l.compare(k, 2, "- ") == 0)
                l = std::string(k ? reinterpret_cast<const char*>(u8"　　") : "") + reinterpret_cast<const char*>(u8"・") + l.substr(k + 2);
            o += l + "\r\n";
            if (o.size() > 80000) break;
        }
        if (end == t.npos) break;
        a = end + 1;
    }
    std::wstring w = wide(o);
    w.erase(std::remove_if(w.begin(), w.end(), [](wchar_t c) { return c < 32 && c != '\r' && c != '\n' && c != '\t'; }), w.end());
    if (w.size() > 20000) {
        w.resize(20000);
        if (w.back() >= 0xD800 && w.back() <= 0xDBFF) w.pop_back();
    }
    return w;
}

// Parse an absolute HTTPS URL without normalization. The host is checked separately;
// requests retain the signed CDN path and query exactly as received.
bool split_https(std::string_view u, std::string_view& host, std::string_view& path) {
    if (!u.starts_with("https://") || u.size() > kLocation) return false;
    for (size_t i = 0; i < u.size(); ++i) {
        const char c = u[i];
        if (!digit(c) && !(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') &&
            std::string_view("-._~:/?@!$&'()*+,;=%").find(c) == std::string_view::npos) return false;
        if (c == '%' && (i + 2 >= u.size() || hex_digit(u[i + 1]) < 0 || hex_digit(u[i + 2]) < 0)) return false;
    }
    u.remove_prefix(8);
    const size_t slash = u.find('/');
    if (!slash || slash == u.npos) return false;
    host = u.substr(0, slash); path = u.substr(slash);
    return path.size() > 1;
}
struct Net {
    HINTERNET h = nullptr;
    ~Net() { if (h) WinHttpCloseHandle(h); }
};
}

bool update_request_allowed(const std::string& url) {
    if (url == kLatest) return true;
    const std::string_view u = url;
    if (!u.starts_with(kFiles)) return false;
    const auto rest = u.substr(kFiles.size());
    if (!rest.starts_with(kTagPrefix)) return false;
    const size_t slash = rest.find('/');
    if (slash == rest.npos) return false;
    const auto v = rest.substr(kTagPrefix.size(), slash - kTagPrefix.size());
    Version parsed{};
    return version(v, parsed) && url == download(v);
}
bool update_redirect_allowed(const std::string& original, const std::string& next) {
    if (original == kLatest || !update_request_allowed(original)) return false;
    std::string_view host, path;
    return split_https(next, host, path) && (host == "release-assets.githubusercontent.com" || host == "objects.githubusercontent.com");
}

bool update_release_allowed(const Release& r) {
    Version installed{}, released{};
    return version(kInstalledVersion, installed) && qualified(r, released) && released > installed;
}
int update_look(const UpdateWork& work, Release& release) {
    release = {};
    if (cancelled(work.cancelled)) return UPDATE_CANCELLED;
    if (!work.get) return UPDATE_FAILED;
    std::string t;
    bool input_ok = true;
    const FetchResult result = work.get(std::string(kLatest), [&](const char* b, size_t n) {
        if (!input_ok || cancelled(work.cancelled) || n > kMeta - t.size() || (!b && n)) return input_ok = false;
        if (n) t.append(b, n);
        return true;
    });
    if (result == FetchResult::Cancelled || cancelled(work.cancelled)) return UPDATE_CANCELLED;
    if (!input_ok) return UPDATE_FAILED;
    if (result == FetchResult::NotFound && t.empty()) return UPDATE_NO_RELEASE;
    if (result != FetchResult::Ok || t.empty() || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, t.data(), (int)t.size(), nullptr, 0)) return UPDATE_FAILED;
    Reader parser{t.data(), t.data() + t.size()};
    Json j;
    if (!parser.value(j) || j.kind != Kind::Object) return UPDATE_FAILED;
    parser.space();
    if (parser.p != parser.e) return UPDATE_FAILED;
    const Json* name = j.field("tag_name", Kind::String);
    const Json* body = j.field("body");
    const Json* entries = j.field("assets", Kind::Array);
    Version installed{}, released{};
    if (!name || !name->s.starts_with(kTagPrefix) || !entries || !j.field("draft", Kind::False) || !j.field("prerelease", Kind::False) ||
        (body && body->kind != Kind::Null && body->kind != Kind::String) || !version(kInstalledVersion, installed)) return UPDATE_FAILED;
    Release n;
    n.version = name->s.substr(kTagPrefix.size());
    if (!version(n.version, released)) return UPDATE_FAILED;
    for (const auto& a : entries->array) {
        const auto* label = a.field("name", Kind::String);
        if (a.kind != Kind::Object || !label) return UPDATE_FAILED;
        if (label->s != asset(n.version)) continue;
        if (!n.url.empty()) return UPDATE_FAILED;
        const auto* size = a.field("size", Kind::Number);
        const auto* sum = a.field("digest", Kind::String);
        const auto* url = a.field("browser_download_url", Kind::String);
        if (!size || !sum || !sum->s.starts_with("sha256:") || !url) return UPDATE_FAILED;
        const auto [p, ec] = std::from_chars(size->s.data(), size->s.data() + size->s.size(), n.size);
        if (ec != std::errc{} || p != size->s.data() + size->s.size()) return UPDATE_FAILED;
        n.url = url->s; n.sha256 = sum->s.substr(7);
        if (!qualified(n, released)) return UPDATE_FAILED;
    }
    if (n.url.empty()) return UPDATE_FAILED;
    if (released == installed) return UPDATE_NEWEST;
    if (released < installed) return UPDATE_OLDER;
    if (body && body->kind == Kind::String) {
        n.notes = notes_of(body->s);
        n.reconvert = for_us(body->s, "reconvert", installed, released);
        n.quicksaves = for_us(body->s, "quicksaves", installed, released);
    }
    release = std::move(n);
    return UPDATE_NEW;
}

FetchResult update_fetch(const std::string& initial, const Take& take, const std::function<bool()>& stop) {
    if (cancelled(stop)) return FetchResult::Cancelled;
    if (!update_request_allowed(initial) || !take) return FetchResult::Failed;
    const bool metadata = initial == kLatest;
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + (metadata ? std::chrono::seconds(120) : std::chrono::seconds(1200));
    auto inactive = [&]() { return cancelled(stop) || Clock::now() >= deadline; };
    auto failure = [&]() { return cancelled(stop) ? FetchResult::Cancelled : FetchResult::Failed; };
    Net session;
    session.h = WinHttpOpen(L"SF3-PC-Origin", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    if (!session.h || !WinHttpSetTimeouts(session.h, 8000, 8000, 10000, 20000)) return failure();
    std::string url = initial;
    for (unsigned redirects = 0; redirects <= 3; ++redirects) {
        if (inactive()) return failure();
        std::string_view host, path;
        if (!split_https(url, host, path)) return FetchResult::Failed;
        const std::wstring server = wide(host), target = wide(path);
        Net connection, request;
        connection.h = WinHttpConnect(session.h, server.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (!connection.h || inactive()) return failure();
        request.h = WinHttpOpenRequest(connection.h, L"GET", target.c_str(), nullptr, nullptr, nullptr,
            WINHTTP_FLAG_SECURE | WINHTTP_FLAG_ESCAPE_DISABLE);
        DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER, features = WINHTTP_DISABLE_COOKIES;
        if (!request.h || !WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof policy) ||
            !WinHttpSetOption(request.h, WINHTTP_OPTION_DISABLE_FEATURE, &features, sizeof features) || inactive()) return failure();
        // Retain normal Windows certificate validation. No tokens or player information are sent.
        const wchar_t* headers = metadata ? L"Accept: application/vnd.github+json\r\n" : WINHTTP_NO_ADDITIONAL_HEADERS;
        if (!WinHttpSendRequest(request.h, headers, metadata ? (DWORD)-1 : 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            inactive() || !WinHttpReceiveResponse(request.h, nullptr) || inactive()) return failure();
        DWORD code = 0, bytes = sizeof code;
        if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &bytes, WINHTTP_NO_HEADER_INDEX)) return failure();
        if (code == 404 && metadata) return FetchResult::NotFound;
        if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
            if (metadata || redirects == 3) return FetchResult::Failed;
            std::array<wchar_t, kLocation + 1> location{};
            bytes = sizeof location;
            if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, location.data(), &bytes, WINHTTP_NO_HEADER_INDEX)) return failure();
            const auto end = std::find(location.begin(), location.end(), L'\0');
            if (end == location.end()) return FetchResult::Failed;
            url.clear();
            for (auto p = location.begin(); p != end; ++p) {
                if (*p > 127) return FetchResult::Failed;
                url += (char)*p;
            }
            if (!update_redirect_allowed(initial, url)) return FetchResult::Failed;
            continue;
        }
        if (code != 200) return failure();
        std::vector<char> block(65536);
        size_t total = 0, limit = metadata ? kMeta : kMost;
        for (;;) {
            DWORD got = 0;
            if (inactive() || !WinHttpReadData(request.h, block.data(), (DWORD)block.size(), &got) || inactive()) return failure();
            if (!got) return FetchResult::Ok;
            if (got > limit - total || !take(block.data(), got)) return failure();
            total += got;
        }
    }
    return failure();
}

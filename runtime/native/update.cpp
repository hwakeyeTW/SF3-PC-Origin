// Fork update transaction, used unchanged by both the player and the offline test adapter.
#include "update.h"
#include "version.h"
#include "config.h"
#include <bcrypt.h>
#include <io.h>
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <vector>
namespace fs = std::filesystem;
namespace {
constexpr wchar_t kExe[] = L"SF3-PC-Origin.exe";
constexpr wchar_t kDir[] = L"update";
constexpr char kOwner[] = "SF3-PC-Origin update transaction 1\n";
constexpr char kJournal[] = "SF3_UPDATE_TXN_1";
constexpr char kDone[] = "SF3_UPDATE_COMMITTED_1\n";
constexpr uint64_t kExpanded = 300u << 20;

std::wstring wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0);
    if (!n) return {};
    std::wstring w(n, 0);
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), w.data(), n)) return {};
    return w;
}
std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (!n) return {};
    std::string s(n, 0);
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr)) return {};
    return s;
}
fs::path actual_dir(const fs::path& d) {
    // Resolve the chosen installation directory, including legitimate aliases
    // in its ancestors. The guard then coordinates the same physical root.
    HANDLE h=CreateFileW(d.c_str(),FILE_READ_ATTRIBUTES,
       FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr);
    if(h==INVALID_HANDLE_VALUE) return {};
    wchar_t p[32768]; DWORD n=GetFinalPathNameByHandleW(h,p,(DWORD)std::size(p),FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
    CloseHandle(h);
    if(!n || n>=std::size(p)) return {};
    std::wstring path(p,n);
    if(path.size()<MAX_PATH) {
        if(path.starts_with(L"\\\\?\\UNC\\")) path=L"\\\\"+path.substr(8);
        else if(path.starts_with(L"\\\\?\\")) path.erase(0,4);
    }
    return fs::path(path);
}
fs::path here() {
    static const fs::path root=[] {
#ifdef SF3_UPDATE_TEST
        return actual_dir(fs::absolute(fs::path(wide(exe_dir()))).lexically_normal());
#else
        wchar_t p[32768];
        DWORD n=GetModuleFileNameW(nullptr,p,(DWORD)std::size(p));
        if(!n || n>=std::size(p)) return fs::path{};
        return actual_dir(fs::path(std::wstring(p,n)).parent_path());
#endif
    }();
    return root;
}
enum class Kind { Missing, File, Dir, Bad };
Kind kind(const fs::path& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) {
        DWORD e = GetLastError();
        return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? Kind::Missing : Kind::Bad;
    }
    if (a & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) return Kind::Bad;
    return a & FILE_ATTRIBUTE_DIRECTORY ? Kind::Dir : Kind::File;
}
// The installation root, every parent, and all accessed components must be ordinary
// files/directories; a link is not a missing file. Never recurse into a link.
bool safe(const fs::path& name) {
    const fs::path d = here();
    if (d.empty() || !d.is_absolute() || name.empty() || name.has_root_path()) return false;
    if (kind(d) != Kind::Dir) return false;

    fs::path p = d;
    for (const auto& part : name) {
        const auto& s = part.native();
        if (s.empty() || s == L"." || s == L".." || s.back() == L'.' || s.back() == L' ' ||
            s.find_first_of(L":\\/\r\n\t") != s.npos || kind(p /= part) == Kind::Bad) return false;
        if (p != d / name && kind(p) == Kind::File) return false;
    }
    return true;
}
bool parents(const fs::path& n) {
    auto p = n.parent_path();
    if (p.empty()) return true;
    if (!safe(p)) return false;
    std::error_code ec;
    fs::create_directories(here() / p, ec);
    return !ec && safe(p) && kind(here() / p) == Kind::Dir;
}
// Keep this exact inventory matched with converter/update.py. No journal or unpack
// callback is trusted to broaden the set. Variable names identify a Python ABI.
const std::set<std::wstring>& required() {
    static const auto files = []{
        std::set<std::wstring> f = {
            kExe, L"使用說明.txt", L"安裝說明.txt", L"使い方.txt", L"インストールガイド.txt", L"授權.txt", L"ライセンス.txt",
            L"lang/font12-OFL.txt", L"lang/font12.bin", L"games/portraits.json",
            L"converter/python/python.exe", L"converter/python/python3.dll", L"converter/python/LICENSE.txt",
            L"licenses/SF3-PC-Origin.txt", L"licenses/saturn-recomp.txt", L"licenses/saturn-recomp-third-party.txt",
            L"licenses/musashi.txt", L"licenses/softfloat.txt", L"licenses/font-ark-pixel-OFL.txt",
            L"licenses/font-cubic-11-OFL.txt", L"licenses/font-galmuri.txt", L"licenses/sfiii-native.txt"
        };
        for (auto t : {L"sc1jp",L"sc2jp",L"sc3jp",L"scpjp"}) {
            f.emplace(std::wstring(L"games/") + t + L".json");
            f.emplace(std::wstring(L"lang/") + t + L".zh-TW.txt");
        }
        for (auto t : {L"convert",L"analyze",L"emit",L"native",L"isa",L"image",L"media",L"faces",L"blood",L"portraits",L"update",L"say"})
            f.emplace(std::wstring(L"converter/") + t + L".py");
        return f;
    }();
    return files;
}
const std::wregex& python_name() {
    static const std::wregex p(L"converter/python/(python3[0-9]{1,2})\\.(dll|zip|_pth)");
    return p;
}
bool managed(const std::wstring& n) {
    if (required().count(n)) return true;
    static const std::set<std::wstring> optional = {
        L"converter/python/vcruntime140.dll", L"converter/python/vcruntime140_1.dll",
        L"converter/python/_socket.pyd", L"converter/python/select.pyd", L"converter/python/_multiprocessing.pyd",
        L"converter/python/_queue.pyd", L"converter/python/_overlapped.pyd", L"converter/python/_asyncio.pyd",
        L"converter/python/_ctypes.pyd", L"converter/python/unicodedata.pyd"
    };
    static const std::wregex ffi(L"converter/python/libffi[-0-9]*\\.dll");
    return optional.count(n) || std::regex_match(n, python_name()) || std::regex_match(n, ffi);
}
bool managed_dir(const std::wstring& n) {
    return n == L"games" || n == L"lang" || n == L"licenses" || n == L"converter" || n == L"converter/python";
}
bool complete(const std::set<std::wstring>& names) {
    if (!std::includes(names.begin(), names.end(), required().begin(), required().end())) return false;
    std::map<std::wstring, std::set<std::wstring>> abi;
    for (const auto& n : names) {
        if (!managed(n)) return false;
        std::wsmatch m;
        if (std::regex_match(n, m, python_name())) abi[m[1].str()].insert(m[2].str());
    }
    return abi.size() == 1 && abi.begin()->second == std::set<std::wstring>{L"dll",L"zip",L"_pth"};
}
std::vector<int> numbers(std::string_view v) {
    std::vector<int> a;
    for (int i = 0; i < 3; ++i) {
        if (v.empty() || v.front() < '0' || v.front() > '9') return {};
        int n = 0; auto end = v.data() + v.size();
        auto [p, ec] = std::from_chars(v.data(), end, n);
        if (ec != std::errc{} || (v.front() == '0' && p != v.data() + 1)) return {};
        a.push_back(n);
        if (p == end) return i == 2 ? a : std::vector<int>{};
        if (i == 2 || *p != '.') return {};
        v.remove_prefix(p + 1 - v.data());
    }
    return {};
}
struct Sha {
    BCRYPT_ALG_HANDLE a = nullptr; BCRYPT_HASH_HANDLE h = nullptr;
    Sha() { if (!BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) BCryptCreateHash(a, &h, nullptr, 0, nullptr, 0, 0); }
    ~Sha() { if (h) BCryptDestroyHash(h); if (a) BCryptCloseAlgorithmProvider(a, 0); }
    bool add(const char* p, size_t n) { return h && n <= MAXDWORD && BCryptHashData(h, (PUCHAR)p, (ULONG)n, 0) == 0; }
    std::string end() { UCHAR b[32]; std::string s; if (!h || BCryptFinishHash(h, b, 32, 0)) return {}; char t[3]; for (UCHAR c : b) { std::snprintf(t, 3, "%02x", c); s += t; } return s; }
};
bool hex(const std::string& s) {
    return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == s.npos;
}
std::string hash(const fs::path& n) {
    if (!safe(n) || kind(here() / n) != Kind::File) return {};
    std::ifstream f(here() / n, std::ios::binary);
    if (!f.is_open()) return {};
    Sha sha; char b[65536];
    while (f.read(b, sizeof b).gcount()) if (!sha.add(b, (size_t)f.gcount())) return {};
    return f.eof() && !f.bad() ? sha.end() : std::string{};
}
bool text_is(const fs::path& n, const std::string& t) {
    if (!safe(n) || kind(here() / n) != Kind::File) return false;
    std::ifstream f(here() / n, std::ios::binary);
    std::string b(t.size(), '\0');
    return f.read(b.data(), b.size()) && b == t && f.peek() == EOF && !f.bad();
}
bool put(const fs::path& n, const std::string& text, bool* created=nullptr) {
    if (created) *created=false;
    if (!safe(n) || kind(here() / n) != Kind::Missing) return false;
    FILE* f = _wfopen((here() / n).c_str(), L"wbx");
    if (!f) return false;
    if (created) *created=true;
    bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size() && !std::fflush(f) && !_commit(_fileno(f));
    return !std::fclose(f) && ok;
}
bool move_new(const fs::path& from, const fs::path& to) {
    return safe(from) && safe(to) && parents(to) && kind(here() / from) == Kind::File &&
           kind(here() / to) == Kind::Missing &&
           MoveFileExW((here() / from).c_str(), (here() / to).c_str(), MOVEFILE_WRITE_THROUGH);
}
bool erase_file(const fs::path& n) {
    if (!safe(n)) return false;
    auto k = kind(here() / n);
    return k == Kind::Missing || (k == Kind::File && DeleteFileW((here() / n).c_str()));
}
fs::path fresh(const fs::path& n) { return fs::path(kDir) / L"new" / n; }
fs::path old(const fs::path& n) { return fs::path(kDir) / L"old" / n; }
fs::path marker() { return fs::path(kDir) / L"owned"; }
fs::path journal() { return fs::path(kDir) / L"swapping"; }
fs::path committed() { return fs::path(kDir) / L"committed"; }
struct Inventory { std::vector<fs::path> files, dirs; };
bool collect(const fs::path& base, const fs::path& rel, Inventory& out) {
    fs::path n = rel.empty() ? base : base / rel;
    if (!safe(n) || kind(here() / n) != Kind::Dir) return false;
    std::error_code ec;
    fs::directory_iterator it(here() / n, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        const auto q = rel / it->path().filename(), full = base / q;
        if (!safe(full) || out.files.size() + out.dirs.size() >= 160) return false;
        auto k = kind(here() / full);
        if (k == Kind::Dir) {
            if (!managed_dir(q.generic_wstring()) || !collect(base, q, out)) return false;
            out.dirs.push_back(full);
        } else if (k == Kind::File && managed(q.generic_wstring())) out.files.push_back(full);
        else return false;
    }
    return !ec;
}
bool owned_inventory(Inventory& out) {
    if (!safe(kDir) || kind(here() / kDir) != Kind::Dir || !text_is(marker(), kOwner)) return false;
    std::error_code ec;
    fs::directory_iterator it(here() / kDir, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename(), n = fs::path(kDir) / name;
        if (!safe(n)) return false;
        auto k = kind(here() / n);
        if (k == Kind::Dir && (name == L"new" || name == L"old")) {
            if (!collect(n, {}, out)) return false;
            out.dirs.push_back(n);
        } else if (k == Kind::File &&
                   (name == L"owned" || name == L"release.zip" || name == L"swapping" ||
                    name == L"swapping.new" || name == L"committed" || name == L"committed.new")) {
            out.files.push_back(n);
        } else return false;
    }
    return !ec;
}
// No broad recursive deletion. Do a full preflight; keep the journal until
// known staged/backup files and directories have been removed successfully.
bool tidy() {
    Inventory a;
    if (!owned_inventory(a)) return false;
    for (auto& n : a.files) if (n != journal() && n != marker() && n != committed() && !erase_file(n)) return false;
    for (auto& n : a.dirs) {
        if (!safe(n) || (kind(here() / n) != Kind::Missing && !RemoveDirectoryW((here() / n).c_str()))) return false;
    }
    if (!erase_file(journal()) || !erase_file(committed()) || !erase_file(marker())) return false;
    return !!RemoveDirectoryW((here() / kDir).c_str());
}
struct Step { fs::path name; char op; std::string before, after; };
struct Plan { std::string from, to; std::vector<Step> steps; };
bool parse(Plan& p) {
    Inventory a;
    if (!owned_inventory(a) || !safe(journal()) || kind(here() / journal()) != Kind::File) return false;
    std::error_code ec;
    if (fs::file_size(here() / journal(), ec) > (64u << 10) || ec) return false;
    std::ifstream f(here() / journal(), std::ios::binary);
    std::string line;
    if (!std::getline(f,line) || line != kJournal || !std::getline(f,p.from) || !std::getline(f,p.to)) return false;
    auto from = numbers(p.from), to = numbers(p.to);
    if (from.empty() || to.empty() || from >= to) return false;
    std::set<std::wstring> names;
    while (std::getline(f,line)) {
        if (p.steps.size() >= 128 || line.size() < 4 || line[1] != '\t') return false;
        auto j=line.find('\t',2);
        if (j == line.npos) return false;
        auto k=line.find('\t',j+1);
        if (k == line.npos) return false;
        auto path=wide(line.substr(2,j-2));
        Step s{fs::path(path), line[0], line.substr(j+1,k-j-1), line.substr(k+1)};
        if (!managed(path) || !names.insert(path).second || !safe(s.name) || !safe(fresh(s.name)) || !safe(old(s.name)) ||
            !hex(s.after) || !(s.op == 'N' ? s.before == "-" :
               s.op == 'S' ? s.before == s.after :
               s.op == 'R' && hex(s.before) && s.before != s.after)) return false;
        p.steps.push_back(std::move(s));
    }
    return f.eof() && !f.bad() && complete(names) && !p.steps.empty() &&
           p.steps.back().name == kExe && p.steps.back().op == 'R';
}
bool all_after(const Plan& p) {
    for (const auto& s : p.steps) if (hash(s.name) != s.after) return false;
    return true;
}
bool all_before(const Plan& p) {
    for (const auto& s : p.steps)
        if (s.op == 'N' ? !safe(s.name) || kind(here() / s.name) != Kind::Missing : hash(s.name) != s.before) return false;
    return true;
}
bool finish_record() {
    if (text_is(committed(), kDone)) return true;
    fs::path temp = fs::path(kDir) / L"committed.new";
    if (kind(here() / temp) == Kind::File && !erase_file(temp)) return false;
    return put(temp,kDone) && move_new(temp,committed());
}
// Preflight all paths/hashes before rollback, then restore each file only if its
// state agrees with this exact journal. ReplaceFileW avoids a missing live EXE
// between rename steps on Windows. If a platform reports a partial replacement,
// retain the journal and old backup rather than overwriting an unknown file.
bool rollback(const Plan& p) {
    for (const auto& s : p.steps) {
        if (!safe(s.name) || !safe(old(s.name)) || !safe(fresh(s.name))) return false;
        auto k = kind(here() / s.name); auto live = hash(s.name), backup = hash(old(s.name));
        auto bk = kind(here() / old(s.name));
        if (bk != Kind::Missing && (s.op != 'R' || backup != s.before)) return false;
        if (s.op == 'N') {
            if (k != Kind::Missing && live != s.after) return false;
        } else if (live != s.before) {
            if (s.op != 'R' || backup != s.before ||
                (k != Kind::Missing && live != s.after)) return false;
        }
    }
    for (auto i=p.steps.rbegin(); i!=p.steps.rend(); ++i) {
        const auto& s=*i;
        if (s.op=='N') {
            if (kind(here()/s.name)==Kind::File && !erase_file(s.name)) return false;
        } else if (hash(s.name)!=s.before) {
            if (kind(here()/s.name)==Kind::Missing) {
                if (!move_new(old(s.name),s.name)) return false;
            } else {
                // ReplaceFileW can replace a mapped target but rejects a mapped
                // replacement (the original EXE executing this rollback).
                // A same-volume rename over the verified new file restores the
                // exact original atomically, without a missing launcher name.
                if (hash(s.name)!=s.after || hash(old(s.name))!=s.before ||
                    !MoveFileExW((here()/old(s.name)).c_str(), (here()/s.name).c_str(),
                                 MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) return false;
            }
        }
    }
    return all_before(p) && tidy();
}
bool recover() {
    if (!safe(kDir)) return false;
    if (kind(here()/kDir)==Kind::Missing) return true;
    Inventory a;
    if (!owned_inventory(a)) return false;  // foreign/unknown content stays untouched
    auto j=kind(here()/journal());
    if (j==Kind::Missing) {
        // No journal can legitimately own any old backup files. Preserve them
        // rather than guessing after an interrupted or manually altered state.
        for (auto& n : a.files) {
            auto q=n.lexically_relative(fs::path(kDir)/L"old");
            if(!q.empty() && *q.begin()!=L"..") return false;
        }
        return tidy();
    }
    Plan p;
    if (!parse(p)) return false;
    if (p.to==SF3_VERSION) {
        if (!all_after(p) || !finish_record()) return false;
        return tidy();
    }
    if (p.from!=SF3_VERSION || kind(here()/committed())!=Kind::Missing) return false;
    return rollback(p);
}

#ifndef SF3_UPDATE_TEST
struct Handle {
    HANDLE h=nullptr;
    Handle()=default;
    explicit Handle(HANDLE a):h(a){}
    Handle(const Handle&)=delete; Handle& operator=(const Handle&)=delete;
    ~Handle(){reset();}
    void reset(HANDLE a=nullptr){if(h && h!=INVALID_HANDLE_VALUE) CloseHandle(h);h=a;}
    explicit operator bool()const{return h && h!=INVALID_HANDLE_VALUE;}
};
struct Session {
    Handle file, parent, ready, proceed;
    bool allowed=false, handoff=false, held=false, exclusive=false;
    std::wstring message;
    // Created on demand: native.cpp invokes this before other translation-unit globals.
};
Session& session(){static auto* s=new Session;return *s;}
bool lock(bool exclusive) {
    auto& s=session();
    if (!s.file) {
        fs::path n=L"SF3-PC-Origin.lock";
        if(!safe(n)) return false;
        s.file.reset(CreateFileW((here()/n).c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,
          nullptr,OPEN_ALWAYS,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        if(!s.file || !GetFileInformationByHandle(s.file.h,&info) ||
           (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_DEVICE))) return false;
    }
    OVERLAPPED o{};
    if(!LockFileEx(s.file.h,LOCKFILE_FAIL_IMMEDIATELY|(exclusive?LOCKFILE_EXCLUSIVE_LOCK:0),0,1,0,&o)) return false;
    s.held=true; s.exclusive=exclusive; return true;
}
bool unlock() {
    auto& s=session();
    if(!s.held) return true;
    OVERLAPPED o{};
    if(!UnlockFileEx(s.file.h,0,1,0,&o)) return false;
    s.held=false; s.exclusive=false; return true;
}
bool acquire_normal() {
    // Normal launches with no interrupted update may coexist. Recovery must
    // exclude every running player/launcher, including a second launcher.
    if (!lock(false)) return false;
    if (!safe(kDir)) return false;
    if (kind(here()/kDir)==Kind::Missing) return true;
    // A foreign scratch may be unrelated to the program. Never use its data,
    // and allow normal launch; updating will refuse it. An owned journal,
    // however, must recover before any mutable product files are read.
    if (!text_is(marker(),kOwner)) {
        if (kind(here()/journal()) != Kind::Missing) return false;
        return true;
    }
    if (!unlock() || !lock(true)) return false;
    if (!recover()) {unlock();return false;}
    return unlock() && lock(false);
}
bool parse_handle(const char* arg,HANDLE& out) {
    std::string_view a(arg);
    uintptr_t v=0;
    auto [p,e]=std::from_chars(a.data(),a.data()+a.size(),v);
    if (e!=std::errc{} || p!=a.data()+a.size() || !v || v==(uintptr_t)INVALID_HANDLE_VALUE) return false;
    out=(HANDLE)v;
    DWORD flags=0;
    return GetHandleInformation(out,&flags) && (flags&HANDLE_FLAG_INHERIT);
}
bool handoff() {
    if (__argc != 5 || std::strcmp(__argv[1],"--update-handoff")) return false;
    HANDLE ph{},r{},go{};
    if (!parse_handle(__argv[2],ph) || !parse_handle(__argv[3],r) || !parse_handle(__argv[4],go) ||
        ph==r || ph==go || r==go || !GetProcessId(ph) || WaitForSingleObject(ph,0)!=WAIT_TIMEOUT) return false;
    wchar_t image[32768]; DWORD n=(DWORD)std::size(image);
    if (!QueryFullProcessImageNameW(ph,0,image,&n)) return false;
    fs::path parent_image(std::wstring(image,n));
    parent_image=actual_dir(parent_image.parent_path())/parent_image.filename();
    auto expected=here()/kExe, backup=here()/old(kExe);
    if (_wcsicmp(parent_image.c_str(),expected.c_str()) && _wcsicmp(parent_image.c_str(),backup.c_str())) return false;
    if (WaitForSingleObject(r,0)!=WAIT_TIMEOUT || WaitForSingleObject(go,0)!=WAIT_TIMEOUT) return false;
    Plan p;
    if (!parse(p) || p.to!=SF3_VERSION || !all_after(p) || kind(here()/committed())!=Kind::Missing) return false;
    auto& s=session(); s.parent.reset(ph);s.ready.reset(r);s.proceed.reset(go);s.handoff=true;
    SetHandleInformation(ph,HANDLE_FLAG_INHERIT,0);SetHandleInformation(r,HANDLE_FLAG_INHERIT,0);SetHandleInformation(go,HANDLE_FLAG_INHERIT,0);
    return true;
}
struct Child {
    Handle process, ready, proceed, parent;
    bool abort() {
        if (!process) return true;
        if (WaitForSingleObject(process.h,0)==WAIT_TIMEOUT && !TerminateProcess(process.h,2)) return false;
        return WaitForSingleObject(process.h,10000)==WAIT_OBJECT_0;
    }
    bool start() {
        SECURITY_ATTRIBUTES sa{sizeof sa,nullptr,TRUE};
        ready.reset(CreateEventW(&sa,TRUE,FALSE,nullptr));proceed.reset(CreateEventW(&sa,TRUE,FALSE,nullptr));
        HANDLE h=nullptr;
        if (!ready || !proceed || !DuplicateHandle(GetCurrentProcess(),GetCurrentProcess(),GetCurrentProcess(),
             &h,SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,TRUE,0)) return false;
        parent.reset(h);
        HANDLE list[]={parent.h,ready.h,proceed.h};
        SIZE_T bytes=0;InitializeProcThreadAttributeList(nullptr,1,0,&bytes);
        if(!bytes) return false;
        std::vector<unsigned char> mem(bytes);
        auto attrs=reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(mem.data());
        if(!InitializeProcThreadAttributeList(attrs,1,0,&bytes)) return false;
        STARTUPINFOEXW si{};si.StartupInfo.cb=sizeof si;si.lpAttributeList=attrs;
        PROCESS_INFORMATION pi{};
        const auto exe=here()/kExe;
        std::wstring args=L"\""+exe.wstring()+L"\" --update-handoff "+
          std::to_wstring((uintptr_t)parent.h)+L" "+std::to_wstring((uintptr_t)ready.h)+L" "+std::to_wstring((uintptr_t)proceed.h);
        bool ok=UpdateProcThreadAttribute(attrs,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,list,sizeof list,nullptr,nullptr)&&
          CreateProcessW(exe.c_str(),args.data(),nullptr,nullptr,TRUE,EXTENDED_STARTUPINFO_PRESENT,nullptr,here().c_str(),&si.StartupInfo,&pi);
        DeleteProcThreadAttributeList(attrs);
        if(!ok) return false;
        CloseHandle(pi.hThread);process.reset(pi.hProcess);
        HANDLE waits[]={process.h,ready.h};
        return WaitForMultipleObjects(2,waits,FALSE,30000)==WAIT_OBJECT_0+1;
    }
};
#else
struct Child {};
#endif
}
#ifndef SF3_UPDATE_TEST
bool update_startup() try {
    auto& s=session();
    if (__argc>1 && !std::strcmp(__argv[1],"--update-handoff")) s.allowed=handoff();
    else s.allowed=acquire_normal();
    if(!s.allowed) s.message=L"SF3-PC-Origin: active installation or unfinished update; see the update recovery instructions.";
    return s.allowed;
} catch (...) {return false;}
bool update_startup_allowed(){return session().allowed;}
bool update_handoff_pending(){return session().handoff;}
const std::wstring& update_startup_message(){return session().message;}
bool update_ready() try {
    auto& s=session();
    if(!s.handoff) return s.allowed;
    HANDLE waits[]={s.parent.h,s.proceed.h};
    if(!SetEvent(s.ready.h)) return false;
    DWORD a=WaitForMultipleObjects(2,waits,FALSE,45000);
    if((a!=WAIT_OBJECT_0 && a!=WAIT_OBJECT_0+1) || WaitForSingleObject(s.proceed.h,0)!=WAIT_OBJECT_0) return false;
    // Parent death alone is not commit authorization. Exit the handoff child
    // without touching data; a later ordinary startup can recover the journal.
    // Release of the lock and exit of the exact parent precede normal activity.
    if(WaitForSingleObject(s.parent.h,30000)!=WAIT_OBJECT_0) return false;
    s.parent.reset();s.ready.reset();s.proceed.reset();s.handoff=false;
    return s.allowed=acquire_normal();
} catch (...) {return false;}
#else
bool update_begin() try {return recover();} catch (...) {return false;}
#endif

bool update_do(const UpdateWork& work,const Release& r,std::wstring& error) {
    error.clear();
    auto fail=[&](const wchar_t* e){error=e;return false;};
    if (!update_release_allowed(r) || work.cancelled()) return fail(L"Invalid release or cancelled.");
#ifndef SF3_UPDATE_TEST
    if(!session().allowed || session().handoff || !session().held || session().exclusive || !unlock()) return fail(L"Installation is busy.");
    if(!lock(true)) {
        if(!lock(false)) session().allowed=false;
        return fail(L"Close the other game or launcher windows before updating.");
    }
    struct Guard {
        bool departing=false;
        ~Guard(){if(!departing && (!unlock() || !lock(false))) session().allowed=false;}
    } guard;
#endif
    bool owned=false, ready=false, committed_ok=false;
    Plan p;
    Child child;
    auto abort_child=[&](){
#ifdef SF3_UPDATE_TEST
        if (work.abort_started) work.abort_started();
        return true;
#else
        return child.abort();
#endif
    };
    auto restore=[&](){
        if (ready && !abort_child()) return false;
        if (!owned) return true;
        if (kind(here()/journal())==Kind::File) {Plan q;return parse(q)&&rollback(q);}
        return tidy();
    };
    auto stop=[&](const wchar_t* e){
        bool recovered=false;
        try {recovered=restore();}catch(...){}
        #ifndef SF3_UPDATE_TEST
        if (!recovered) session().allowed=false;
#endif
        if (work.committing) work.committing(false);
        return fail(recovered?e:L"Update interrupted; keep the backup and follow the recovery instructions.");
    };
    try {
        if(!safe(kDir)) return fail(L"Unsafe update directory.");
        if(kind(here()/kDir)!=Kind::Missing && !recover()) {
#ifndef SF3_UPDATE_TEST
            if(kind(here()/journal())!=Kind::Missing) session().allowed=false;
#endif
            return fail(L"Another or unfinished update is present.");
        }
        if(!CreateDirectoryW((here()/kDir).c_str(),nullptr)) return fail(L"Cannot create update directory.");
        bool marker_created=false;
        if(!put(marker(),kOwner,&marker_created)) {
            // This invocation exclusively created the directory. Clean only
            // our exclusively created marker and an otherwise empty directory.
            // Anything unknown is preserved for explicit recovery.
            if(marker_created) erase_file(marker());
            if(safe(kDir)) RemoveDirectoryW((here()/kDir).c_str());
            return fail(L"Cannot mark the new update directory; if retained, see recovery instructions.");
        }
        owned=true;
        fs::path zip=fs::path(kDir)/L"release.zip";
        FILE* f=_wfopen((here()/zip).c_str(),L"wbx");
        if(!f) return stop(L"Cannot create download.");
        Sha sha;uint64_t got=0;
        auto result=FetchResult::Failed;
        try {
            result=work.get(r.url,[&](const char* b,size_t n){
                if(work.cancelled() || n>r.size-got || std::fwrite(b,1,n,f)!=n || !sha.add(b,n)) return false;
                got+=n; if(work.progress) work.progress((int)(got*50/r.size));return true;
            });
        } catch (...) {}
        const bool written=!std::fflush(f)&&!_commit(_fileno(f)); const bool closed=!std::fclose(f);
        if(!written || !closed || result!=FetchResult::Ok || got!=r.size || _stricmp(sha.end().c_str(),r.sha256.c_str()))
            return stop(L"Download failed or did not match the release checksum.");
        if(work.cancelled() || !work.unpack(here()/zip,here()/kDir/L"new") || work.cancelled()) return stop(L"Cancelled or invalid update package.");
        Inventory inv;
        if(!collect(fs::path(kDir)/L"new",{},inv)) return stop(L"Unsafe extracted update.");
        std::set<std::wstring> names;uint64_t expanded=0;
        p.from=SF3_VERSION;p.to=r.version;
        for(const auto& file:inv.files) {
            auto n=file.lexically_relative(fs::path(kDir)/L"new");
            if(!names.insert(n.generic_wstring()).second || !safe(n) || !safe(old(n))) return stop(L"Invalid package inventory.");
            auto size=fs::file_size(here()/file);
            if(size>kExpanded-expanded) return stop(L"Update package too large.");
            expanded+=size;
            auto after=hash(file);
            if(!hex(after)) return stop(L"Cannot verify extracted file.");
            auto k=kind(here()/n);
            if(k!=Kind::File && k!=Kind::Missing) return stop(L"Unsafe destination.");
            auto before=k==Kind::File?hash(n):"-";
            if(before!="-"&&!hex(before)) return stop(L"Cannot verify existing file.");
            p.steps.push_back({n,before=="-"?'N':before==after?'S':'R',before,after});
        }
        auto exe=std::find_if(p.steps.begin(),p.steps.end(),[](auto& s){return s.name==kExe;});
        if(!complete(names) || exe==p.steps.end() || exe->op!='R' || work.cancelled()) return stop(L"Update package incomplete or cancelled.");
        std::rotate(exe,exe+1,p.steps.end());
        std::string t=std::string(kJournal)+"\n"+p.from+"\n"+p.to+"\n";
        for(auto& s:p.steps) t+=std::string(1,s.op)+"\t"+narrow(s.name.generic_wstring())+"\t"+s.before+"\t"+s.after+"\n";
        if (work.committing) work.committing(true);
        if(work.cancelled()) return stop(L"Cancelled.");
        fs::path temp=fs::path(kDir)/L"swapping.new";
        if(!put(temp,t)||!move_new(temp,journal())) return stop(L"Cannot write update journal.");
        for(const auto& s:p.steps) {
            if(s.op=='S')continue;
            if(!safe(s.name)||!safe(fresh(s.name))||!safe(old(s.name))||hash(fresh(s.name))!=s.after||!parents(s.name))
                return stop(L"Installation changed during update.");
            if(s.op=='N') {
                if(!move_new(fresh(s.name),s.name)) return stop(L"Cannot install file.");
            } else {
                if(hash(s.name)!=s.before||kind(here()/old(s.name))!=Kind::Missing||!parents(old(s.name))||
                   !ReplaceFileW((here()/s.name).c_str(),(here()/fresh(s.name)).c_str(),(here()/old(s.name)).c_str(),0,nullptr,nullptr))
                    return stop(L"Cannot replace file.");
            }
        }
        if(!all_after(p)) return stop(L"Installed files did not verify.");
#ifdef SF3_UPDATE_TEST
        ready=true;
        if(!work.started || !work.started()) return stop(L"New launcher did not start.");
#else
        ready=true;
        if(!child.start()) return stop(L"New launcher did not start.");
#endif
        if(!finish_record()) return stop(L"Cannot finalize update journal.");
        committed_ok=true;
#ifdef SF3_UPDATE_TEST
        if(!tidy()) return fail(L"Update committed; cleanup pending.");
#else
        // The exact new GUI waits while we release the lock and exit. It
        // finishes cleanup only after this process and mapped old EXE are gone.
        if(!unlock()) {session().allowed=false;return fail(L"Update committed; restart to finish.");}
        guard.departing=true;
        if(!SetEvent(child.proceed.h)) {session().allowed=false;return fail(L"Update committed; restart to finish.");}
#endif
        if(work.progress) work.progress(100);
        return true;
    }catch(...) {
        if(committed_ok) {
#ifndef SF3_UPDATE_TEST
            session().allowed=false;
#endif
            return fail(L"Update committed; restart to finish.");
        }
        return stop(L"Update failed.");
    }
}

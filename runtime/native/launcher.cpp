// SF3-PC-Origin - the first window of the player's build: the three scenarios and the Premium Disc, each made ready once from the player's own
// disc (a .cue image, or the real one in a drive, which is read into an image first), then started from here.
#include "sf3.h"
#include "config.h"
#include "saves_window.h"
#include "imported.h"
#include "version.h"
#include "ui.h"
#include "update.h"
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shobjidl.h>
#include <winioctl.h>
#include <ntddcdrm.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <cstdio>
#include <functional>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
using Microsoft::WRL::ComPtr;
#pragma comment(lib, "comctl32")

struct Title { const char *id, *product; const wchar_t *name, *sub; };
static const Title kTitles[4] = {{"sc1jp", "GS-9175", L"第一部　王都的巨神", L"辛比歐斯篇"}, {"sc2jp", "GS-9188", L"第二部　被盯上的神子", L"梅迪恩篇"},
                                 {"sc3jp", "GS-9203", L"第三部　冰壁的邪神宮", L"朱里安篇"}, {"scpjp", "6106979", L"特典光碟　Premium Disc", L"特別戰鬥・鑑賞・影片・第三部重繪頭像"}};
static HWND g_wnd, g_go[4], g_make[4], g_bar, g_stop, g_saves, g_update, g_other, g_all;
static HFONT g_big, g_font, g_small, g_button;
static int g_dpi = 96;
static std::atomic<int> g_done;                     // percent, -1 nothing going on
static std::atomic<bool> g_cancel;
static std::atomic<bool> g_update_committing;
static std::wstring g_text = L"";                   // through say() and said() only: the worker writes it, the window reads it
static std::mutex g_text_lock;
static bool g_closing, g_updating, g_installed[4];
enum { GO = 100, MAKE = 200, STOP = 300, SAVES = 301, UPDATE = 302, UPDATE_NOW = 303, UPDATE_AUTO = 308, MIGRATE = 650, REBUILD = 660, LANGUAGE = 304, ALL = 305, ALL_FILES = 306, ALL_DRIVES = 307, FILE_ = 400, DRIVE = 500,
       WM_DONE = WM_APP + 1, WM_COMMIT = WM_APP + 2, WM_ASK = WM_APP + 3, ASK_LATER = -1 };
static int px(int v) { return MulDiv(v, g_dpi, 96); }

static std::wstring wide(const std::string& s) { std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0), 0); MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), (int)w.size()); return w; }
static std::string narrow(const std::wstring& w) { std::string s(WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr), 0); WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), (int)s.size(), nullptr, nullptr); return s; }
static bool there(const std::string& p) { return GetFileAttributesW(wide(p).c_str()) != INVALID_FILE_ATTRIBUTES; }
static void say(const std::wstring& s) { std::lock_guard<std::mutex> l(g_text_lock); g_text = s; }
static std::wstring said() { std::lock_guard<std::mutex> l(g_text_lock); return g_text; }

// ---- the disc -----------------------------------------------------------------------------------------------------
struct Result { bool ok; std::wstring text, note, box; bool flaw = false; int which = -1; std::string staged; int lookup = -1; Release release; bool automatic = false, restarted = false; };      // note: what else make() has to say, flaw: and it is nothing good; box: in a message, whatever ok is
struct Run { bool on, logged; int which; double at, to; std::wstring head; };                       // several discs in one go: which one it is at, and its part of the bar
static Run g_run;                                                                                   // the worker's own
static void percent(int p) { g_done = g_run.on ? std::max((int)g_done, (int)(g_run.at + (g_run.to - g_run.at) * p / 100 + .001)) : p; }
static int title_of(const std::string& product) { for (int i = 0; i < 4; ++i) if (product == kTitles[i].product) return i; return -1; }
static std::string product_of(const std::vector<uint8_t>& ip) { if (std::memcmp(ip.data(), "SEGA SEGASATURN ", 16)) return ""; std::string s((const char*)&ip[0x20], 10); return s.substr(0, s.find_last_not_of(' ') + 1); }

static std::string bin_of_cue(const std::string& cue) {
    FILE* f = _wfopen(wide(cue).c_str(), L"rb");
    if (!f) return "";
    std::string t; char b[4096]; size_t n;
    while ((n = std::fread(b, 1, sizeof b, f)) > 0 && t.size() < 65536) t.append(b, n);
    std::fclose(f);
    size_t a = t.find('"'), e = t.find('"', a + 1);
    if (e == std::string::npos) return "";
    std::string bin = t.substr(a + 1, e - a - 1);
    if (!imported::path(bin).is_absolute()) bin = cue.substr(0, cue.find_last_of("/\\") + 1) + bin;
    if (!there(bin)) for (const char* x : {".img", ".BIN", ".bin"}) if (there(cue.substr(0, cue.rfind('.')) + x)) bin = cue.substr(0, cue.rfind('.')) + x;
    return bin;
}
static std::string text_of_cue(const std::string& cue) {                 // the first sectors of the image: which disc it is
    const std::string bin = bin_of_cue(cue);
    FILE* f = bin.empty() ? nullptr : _wfopen(wide(bin).c_str(), L"rb");
    if (!f) return "";
    std::vector<uint8_t> ip(256 + 16);
    std::fread(ip.data(), 1, ip.size(), f); std::fclose(f);
    if (std::memcmp(ip.data(), "SEGA", 4)) ip.erase(ip.begin(), ip.begin() + 16);
    return product_of(ip);
}

// For tests SF3_TEST_DRIVES=A|B stands for drives called 0, 1...: a cue, or a folder with one in it (without: an empty drive). Use the complete CUE.
static std::vector<std::string> split(const char* s) { std::vector<std::string> v(1); for (; *s; ++s) if (*s == '|') v.emplace_back(); else v.back() += *s; return v; }
static std::vector<wchar_t> drives() {
    std::vector<wchar_t> v;
    if (const char* s = std::getenv("SF3_TEST_DRIVES")) { for (size_t i = 0; i < split(s).size() && i < 10; ++i) v.push_back((wchar_t)(L'0' + i)); return v; }
    for (wchar_t c = L'A'; c <= L'Z'; ++c) if (GetDriveTypeW((std::wstring(1, c) + L":\\").c_str()) == DRIVE_CDROM) v.push_back(c);
    return v;
}
static std::string test_drive(wchar_t letter) {
    std::string p = split(std::getenv("SF3_TEST_DRIVES"))[letter - L'0'];
    if (GetFileAttributesW(wide(p).c_str()) & FILE_ATTRIBUTE_DIRECTORY) {
        WIN32_FIND_DATAW f;
        HANDLE h = FindFirstFileW(wide(p + "/*.cue").c_str(), &f);
        if (h == INVALID_HANDLE_VALUE) return "";
        FindClose(h);
        p += "/" + narrow(f.cFileName);
    }
    return p;
}
// Only the files created by this drive import are temporary.
struct Rip {
    std::string dir, id;
    ~Rip() {
        if (dir.empty()) return;
        for (auto suffix : {"-data.bin", "-music.bin", ".cue"})
            DeleteFileW(wide(dir + "/" + id + suffix).c_str());
        RemoveDirectoryW(wide(dir).c_str());
    }
};
// A real disc: the data track as it is, 2048 bytes a sector, the music raw, and a CUE that says where each track begins.
static Result read_drive(int selected, wchar_t letter, std::string& cue, int& which, Rip& rip, bool look = false) {
    which = -2;
    if (letter < L'A') {
        cue = test_drive(letter);
        which = title_of(text_of_cue(cue));
        if (which < 0 || (!look && selected != which)) return {false, T(L"請放入所選作品的日版光碟。")};
        return {true, L""};
    }
    const std::wstring dev = std::wstring(L"\\\\.\\") + letter + L":";
    HANDLE h = CreateFileW(dev.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {false, T(L"無法開啟光碟機")};
    struct Close { HANDLE h; ~Close() { CloseHandle(h); } } close{h};
    DWORD n;
    CDROM_TOC toc{};
    if (!DeviceIoControl(h, IOCTL_CDROM_READ_TOC, nullptr, 0, &toc, sizeof toc, &n, nullptr)) return {false, T(L"光碟機裡沒有可以讀取的光碟")};
    DeviceIoControl(h, FSCTL_ALLOW_EXTENDED_DASD_IO, nullptr, 0, nullptr, 0, &n, nullptr);
    auto lba = [&](int i) { const UCHAR* a = toc.TrackData[i].Address; return (uint32_t)((a[1] * 60 + a[2]) * 75 + a[3]) - 150; };
    const int tracks = toc.LastTrack - toc.FirstTrack + 1;
    uint32_t end = lba(tracks);
    GET_LENGTH_INFORMATION length{};                                       // an image that Windows shows as a drive: its table of contents is rounded
    if (tracks == 1 && DeviceIoControl(h, IOCTL_DISK_GET_LENGTH_INFO, nullptr, 0, &length, sizeof length, &n, nullptr)) end = (uint32_t)(length.Length.QuadPart / 2048);
    const uint32_t audio = tracks > 1 ? lba(1) : end;
    auto data = [&](uint32_t at, uint32_t count, uint8_t* to) {
        LARGE_INTEGER p; p.QuadPart = (LONGLONG)at * 2048;
        return SetFilePointerEx(h, p, nullptr, FILE_BEGIN) && ReadFile(h, to, count * 2048, &n, nullptr) && n == count * 2048;
    };
    std::vector<uint8_t> b(2352 * 32);
    if ((toc.TrackData[0].Control & 4) == 0 || !data(0, 16, b.data())) return {false, T(L"這不是遊戲光碟，或光碟無法讀取")};
    const std::string product = product_of(b);
    if (!look && !imported::accepts(selected, product)) return {false, T(L"請放入所選作品的日版光碟。")};
    which = -1;
    for (int i = 0; i < 4; ++i) if (product == kTitles[i].product) which = i;
    if (which < 0) return {false, T(L"這張光碟不是《光明力量III》日文版：") + wide(product)};
    if (look) return {true, L""};
    const auto* title = sf3_media::by_scenario(which + 1);
    if (title) {
        if (std::memcmp(b.data() + 0x20, title->ip, 16))
            return {false, T(L"光碟版本不符，請使用指定日版原盤。")};
        if (tracks < 2) return {false, T(L"光碟缺少音軌，請使用完整光碟。")};
        for (int i = 1; i < tracks; ++i)
            if (toc.TrackData[i].Control & 4) return {false, T(L"不支援此資料軌配置。")};
    }
    CreateDirectoryA((exe_dir() + "discs").c_str(), nullptr);
    std::string base = exe_dir() + "discs/" + kTitles[which].id;
    if (title) {
        auto dir = base + "-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64());
        if (!CreateDirectoryW(wide(dir).c_str(), nullptr)) return {false, T(L"無法建立暫存目錄")};
        rip.dir = dir;
        rip.id = title->id;
        base = dir + "/" + rip.id;
    }
    ULARGE_INTEGER room;
    if (GetDiskFreeSpaceExA(exe_dir().c_str(), &room, nullptr, nullptr) && room.QuadPart < (uint64_t)end * 2352 + (200u << 20)) return {false, T(L"硬碟空間不足，讀取光碟約需要 800 MB")};
    FILE *fd = std::fopen((base + "-data.bin").c_str(), "wb"), *fa = tracks > 1 ? std::fopen((base + "-music.bin").c_str(), "wb") : nullptr;
    struct Files { FILE *a, *b; ~Files() { if (a) std::fclose(a); if (b) std::fclose(b); } } files{fd, fa};
    if (!fd || (tracks > 1 && !fa)) return {false, T(L"無法在程式資料夾裡建立檔案")};
    uint32_t bad = 0;
    for (uint32_t at = 0; at < audio;) {
        if (g_cancel) return {false, L""};
        uint32_t c = std::min(16u, audio - at);
        if (!data(at, c, b.data()))
            for (uint32_t k = 0; k < c; ++k) {
                bool ok = false;
                for (int t = 0; t < 4 && !ok; ++t) ok = data(at + k, 1, &b[k * 2048]);
                if (ok) continue;
                if (title) return {false, T(L"資料軌讀取失敗，請檢查光碟。")};
                std::memset(&b[k * 2048], 0, 2048);
                if (at + k + 152 < audio) return {false, T(L"光碟有無法讀取的地方，請清潔光碟後再試")};     // the gap before the music holds nothing
            }
        if (std::fwrite(b.data(), 2048, c, fd) != c) return {false, T(L"寫入檔案失敗，請確認硬碟空間")};
        at += c;
        percent((int)((uint64_t)at * 60 / end));
    }
    for (uint32_t at = audio; at < end && fa;) {
        if (g_cancel) return {false, L""};
        uint32_t c = std::min(16u, end - at);
        RAW_READ_INFO r{};
        auto music = [&](uint32_t from, uint32_t count, uint8_t* to) {
            r.DiskOffset.QuadPart = (LONGLONG)from * 2048; r.SectorCount = count; r.TrackMode = CDDA;
            return DeviceIoControl(h, IOCTL_CDROM_RAW_READ, &r, sizeof r, to, count * 2352, &n, nullptr) && n == count * 2352;
        };
        if (!music(at, c, b.data()))
            for (uint32_t k = 0; k < c; ++k) {
                bool ok = false;
                for (int t = 0; t < 4 && !ok; ++t) ok = music(at + k, 1, &b[k * 2352]);
                if (!ok && title) return {false, T(L"音軌讀取失敗，請檢查光碟。")};
                if (!ok) { std::memset(&b[k * 2352], 0, 2352); ++bad; }                         // a moment of silence
            }
        if (std::fwrite(b.data(), 2352, c, fa) != c) return {false, T(L"寫入檔案失敗，請確認硬碟空間")};
        at += c;
        percent((int)((uint64_t)at * 60 / end));
    }
    FILE* f = std::fopen((base + ".cue").c_str(), "w");
    if (!f) return {false, T(L"無法在程式資料夾裡建立檔案")};
    std::fprintf(f, "FILE \"%s-data.bin\" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n", kTitles[which].id);
    if (fa) std::fprintf(f, "FILE \"%s-music.bin\" BINARY\n", kTitles[which].id);
    for (int i = 1; i < tracks; ++i) { uint32_t o = lba(i) - audio; std::fprintf(f, "  TRACK %02d AUDIO\n    INDEX 01 %02u:%02u:%02u\n", i + 1, o / 4500, o / 75 % 60, o % 75); }
    bool failed = std::ferror(f) != 0;
    failed |= std::fclose(f) != 0;
    failed |= std::fclose(fd) != 0;
    files.a = nullptr;
    if (fa) { failed |= std::fclose(fa) != 0; files.b = nullptr; }
    if (failed) return {false, T(L"寫入光碟資料失敗")};
    cue = base + ".cue";
    return {true, bad > 75 ? T(L"音樂有部分讀不到，會是無聲的") : L""};
}

// ---- the converter: its own copy of Python runs converter/*.py ------------------------------------------------------
static Result run_python(const std::string& args, int from, bool quiet = false) {
    const std::string dir = exe_dir();
    std::string py = dir + "converter/python/python.exe";
    if (!there(py)) return {false, T(L"找不到 converter 資料夾裡的轉換程式，請重新解壓縮完整的檔案")};
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE r, w;
    CreatePipe(&r, &w, &sa, 0);
    SetHandleInformation(r, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{sizeof si};
    si.dwFlags = STARTF_USESTDHANDLES; si.hStdOutput = si.hStdError = w;
    PROCESS_INFORMATION pi{};
    SetEnvironmentVariableW(L"SF3_UI", g_ui ? L"ja" : nullptr);                 // what it says when it fails (converter/say.py)
    std::wstring cmd = wide("\"" + py + "\" -X utf8 -B " + args);
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, wide(dir).c_str(), &si, &pi);
    CloseHandle(w);
    if (!ok) { CloseHandle(r); return {false, T(L"無法啟動轉換程式")}; }
    HANDLE g_job = CreateJobObjectW(nullptr, nullptr);             // so its helpers end with it
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(g_job, JobObjectExtendedLimitInformation, &li, sizeof li);
    AssignProcessToJobObject(g_job, pi.hProcess);
    ResumeThread(pi.hThread);
    std::string line, all, error, staged;
    char buf[512];
    DWORD n;
    auto wait = [&] {                                       // among several discs giving up does not wait until it says something again
        while (!g_cancel && PeekNamedPipe(r, nullptr, 0, nullptr, &n, nullptr) && !n) Sleep(20);
        if (g_cancel) TerminateJobObject(g_job, 1);
        return true;
    };
    while (wait() && ReadFile(r, buf, sizeof buf, &n, nullptr) && n) {
        all.append(buf, n);
        for (DWORD i = 0; i < n; ++i) {
            if (buf[i] != '\n') { line += buf[i]; continue; }
            int p;
            if (!quiet && std::sscanf(line.c_str(), "PROGRESS %d", &p) == 1) percent(from + p * (100 - from) / 100);
            if (line.rfind("ERROR ", 0) == 0) error = line.substr(6);
            if (line.rfind("STAGED ", 0) == 0) staged = line.substr(7, 32);
            line.clear();
        }
        if (g_cancel) TerminateJobObject(g_job, 1);
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess); CloseHandle(r); CloseHandle(g_job);
    if (g_cancel) return {false, L""};
    if (!code) { Result result{true, L""}; result.staged = staged; return result; }
    if (quiet) return {false, L""};
    CreateDirectoryA((dir + "logs").c_str(), nullptr);
    if (g_cancel) return {false, L""};
    if (FILE* f = std::fopen((dir + "logs/convert.txt").c_str(), g_run.on && g_run.logged ? "ab" : "wb")) {          // several discs: every failure of them
        if (g_run.on) { std::fprintf(f, "==== %s ====\r\n", narrow(T(kTitles[g_run.which].name)).c_str()); g_run.logged = true; }
        std::fwrite(all.data(), 1, all.size(), f); std::fclose(f);
    }
    while (!error.empty() && (error.back() == '\r' || error.back() == ' ')) error.pop_back();
    return {false, g_cancel ? L"" : !error.empty() ? wide(error) : T(L"轉換失敗，詳細紀錄在 logs\\convert.txt")};
}

static std::string quote(const std::string& s) { return " \"" + s + "\""; }
static std::string unique_id() {
    GUID id{};
    if (FAILED(CoCreateGuid(&id))) return {};
    char hex[33];
    for (int i = 0; i < 16; ++i) std::sprintf(hex + i*2, "%02x", ((unsigned char*)&id)[i]);
    return hex;
}

// Optional files never participate in the core transaction. Keep the two
// source directories open until the derived file has been checked and moved.
static bool overlay(int selected, const std::string& media, bool generate) {
    const auto base = exe_dir();
    const bool faces = selected == 2;
    auto target = imported::current(base, selected);
    int donor = 3;
    auto other = imported::current(base, donor);
    if (!faces && other.empty()) { donor = 2; other = imported::current(base, donor); }
    if (target.empty() || other.empty()) return generate;
    std::error_code error;
    if (!generate && !std::filesystem::equivalent(imported::path(media), imported::path(target + "Media.txt"), error)) return false;
    imported::DirectoryHold a, b;
    if (!a.open(imported::path(target).parent_path()) || !b.open(imported::path(other).parent_path())) return false;
    auto out = base + (faces ? "games/sc3jp.faces" : "games/sc2jp.blood");
    auto run = [&](bool check, const std::string& file) {
        return run_python(quote(base + (faces ? "converter/faces.py" : "converter/blood.py")) +
            (check ? " --check-local" : " --local") + quote(target + "Media.txt") +
            quote(other + "Media.txt") + quote(file), 99, true).ok;
    };
    if (there(out) && run(true, out)) return true;
    if (!generate || g_cancel) return false;
    auto id = unique_id(), stage = out + ".stage-" + id;
    return !id.empty() && !there(stage) && !there(stage + ".new") && run(false, stage) &&
           run(true, stage) && !g_cancel && imported::current(base, selected) == target &&
           imported::current(base, donor) == other &&
           MoveFileExW(wide(stage).c_str(), wide(out).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}
bool sf3_local_faces_ready(const std::string& media) { return overlay(2, media, false); }
bool sf3_local_blood_ready(const std::string& media) { return overlay(1, media, false); }

static Result completed(int i) {
    Result r{true, T(kTitles[i].name) + std::wstring(T(L"　轉換完成，可以開始遊戲了"))};
    if (i >= 2 && !overlay(2, "", true)) r.note = T(L"第三部的重繪頭像沒有做成");
    if (i >= 1 && !overlay(1, "", true)) {
        if (!r.note.empty()) r.note += L"；";
        r.note += T(L"第二部血雨部隊挑戰的造型沒有做成，會用原來的造型");
    }
    r.flaw = !r.note.empty();
    if (r.flaw) r.text += L"（" + r.note + L"）";
    return r;
}

static bool existing(int i) {
    return !imported::absent(imported::root(exe_dir(), i)) || !imported::legacy_current(exe_dir(), i).empty();
}

struct Commit { int selected; std::string id; bool replace, rebuild; };
static Result make(int i, std::string cue, wchar_t drive, bool replace, bool rebuild = false) {
    auto dir = exe_dir(), live = imported::root(dir, i);
    if (!imported::absent(imported::rollback(dir, i))) return {false, T(L"請先確認保留的匯入備份。")};
    int from = 0, which = -1;
    Rip rip;
    auto args = quote(dir + "converter/convert.py") + quote(dir + "games/" + kTitles[i].id + ".json");
    std::string id;
    if (rebuild) {
        id = unique_id();
        if (id.empty() || imported::current(dir, i) != live + "/") return {false, T(L"無法從本機資料重新編譯。")};
        args += " --recompile" + quote(live) + quote(imported::stage(dir, i, id));
    } else {
        if (drive) {
            say(g_run.head + T(L"正在讀取光碟，約需要 5 到 15 分鐘…"));
            auto r = read_drive(i, drive, cue, which, rip);
            if (!r.ok) return r;
            from = 60;
        }
        if (!imported::accepts(i, text_of_cue(cue))) return {false, T(L"請選擇所選作品的日版映像檔。")};
        args += quote(cue) + " --stage" + quote(live);
    }
    say(g_run.head + T(L"正在轉換　") + T(kTitles[i].name) + L" …");
    auto result = run_python(args, from);
    if (!result.ok) return result;
    if (!imported::valid_id(result.staged) || (rebuild && id != result.staged)) return {false, T(L"匯入未完成，請重新轉換。")};
    Commit job{i, result.staged, replace, rebuild};
    LRESULT ok;
    while ((ok = SendMessageW(g_wnd, WM_COMMIT, 0, (LPARAM)&job)) == ASK_LATER) Sleep(50);
    if (!ok) return {false, g_cancel ? L"" : T(L"無法完成轉換，請關閉遊戲並檢查資料與寫入權限。")};
    return completed(i);
}
// ---- several discs, one after another -------------------------------------------------------------------------------
static int ask(const std::wstring& text, UINT buttons) {               // by the window's thread; 0 or IDCANCEL when the window went away or the player gave up
    LRESULT a = IDCANCEL;
    while (!g_cancel && (a = SendMessageW(g_wnd, WM_ASK, buttons, (LPARAM)text.c_str())) == ASK_LATER) Sleep(50);
    return g_cancel ? IDCANCEL : (int)a;
}
static std::wstring count(const wchar_t* text, int a, int b = 0) { wchar_t s[200]; swprintf(s, 200, T(text), a, b); return s; }

static Result make_all(const std::vector<std::string>& cues, bool in_drives) {
    g_run = {true};
    struct End { ~End() { g_run = {}; } } end;
    struct Disc { bool found, done, planned, replace; std::string cue; wchar_t drive; std::wstring bad, note; } t[4]{};
    std::vector<std::wstring> odd;                                      // what was chosen and is not converted, and why
    bool missing_only = false, flaw = false, seen = false, offered = false;
    auto name = [](int i) { return std::wstring(T(kTitles[i].name)); };
    auto wanted = [&](int i) { return t[i].found && !t[i].done && !(missing_only && existing(i)); };
    for (int round = 0;; ++round) {
        for (auto& x : t) x.found = x.planned = false;
        if (in_drives) {
            say(T(L"正在查看光碟機裡的光碟…"));
            // A disc just put in needs its time until it can be read: look again for a while if there is a drive that says nothing.
            for (int second = 0; !g_cancel; ++second) {
                bool silent = false, any = false;
                for (wchar_t c : drives()) {
                    std::string cue; int which;
                    if (g_cancel) break;
                    Rip rip; read_drive(-1, c, cue, which, rip, true);
                    silent |= which == -2 && c >= L'A';
                    if (which >= 0 && !t[which].found) { t[which].found = true; t[which].drive = c; }
                }
                for (int i = 0; i < 4; ++i) any |= wanted(i);
                if (any || !silent || second >= 10) break;
                Sleep(1000);
            }
        } else for (auto& c : cues) {
            const std::string p = text_of_cue(c);
            const int i = title_of(p);
            const std::wstring file = wide(c.substr(c.find_last_of("/\\") + 1)) + L"：";
            if (i < 0) odd.push_back(file + (p.empty() ? T(L"無法讀取這個映像檔") : T(L"這不是《光明力量III》日文版的光碟：") + wide(p)));
            else if (t[i].found) odd.push_back(file + T(L"和另一個檔案是同一片光碟，只使用第一個"));
            else { t[i].found = true; t[i].cue = c; }
        }
        std::wstring already;
        for (int i = 0; i < 4; ++i) if ((t[i].replace = t[i].found && !t[i].done && existing(i))) already += name(i) + L"\n";
        if (!already.empty() && !missing_only) {
            const int a = ask(std::wstring(T(L"這些光碟已經轉換過了：")) + L"\n\n" + already + L"\n" + T(L"要連同這些再轉換一次嗎？\n\n是：全部重新轉換\n否：只轉換還沒有轉換的\n取消：不轉換"), MB_YESNOCANCEL | MB_ICONQUESTION | MB_DEFBUTTON3);
            if (a != IDYES && a != IDNO) return {false, L""};
            missing_only = a == IDNO;
        }
        int left = 0;                                                   // those of this look into the drives: whoever owns one disc is not told of four
        bool found = false;
        for (int i = 0; i < 4; ++i) { found |= t[i].found; if (t[i].planned = wanted(i)) ++left; }
        seen |= found;
        if (in_drives && !round && !found && !g_cancel) return {false, T(L"光碟機裡沒有找到《光明力量III》日文版的光碟")};
        const bool none = !left;
        const int total = left;
        int nth = 0;
        g_done = 0; g_run.to = 0;                                       // the next disc starts the bar again
        for (int i = 0; i < 4 && !g_cancel; ++i) {
            if (!t[i].planned) continue;
            const int rest = left--;
            ++nth;
            g_run.which = i; g_run.at = g_run.to; g_run.to = g_run.at + (100 - g_run.at) / rest;
            g_run.head = total > 1 ? L"（" + std::to_wstring(nth) + L"／" + std::to_wstring(total) + L"）" : L"";
            Result r = make(i, t[i].cue, t[i].drive, t[i].replace && !missing_only);
            if (!r.ok && g_cancel) break;
            const int w = r.which < 0 ? i : r.which;                    // another disc may lie in the drive by now
            t[i].planned = false;
            if (r.ok) { t[w].done = true; t[w].bad.clear(); t[w].note = r.note; flaw |= r.flaw; }
            else t[w].bad = r.text;
            percent(100);
        }
        if (!in_drives || g_cancel) break;
        std::wstring missing;
        for (int i = 0; i < 4; ++i) if (!t[i].done && !existing(i)) missing += name(i) + (t[i].bad.empty() ? L"" : L"（" + t[i].bad + L"）") + L"\n";
        if (missing.empty()) break;
        say(T(L"等待下一片光碟…"));
        offered = true;
        const std::wstring first = !none ? L"" : std::wstring(round ? T(L"光碟機裡沒有新的光碟。") : T(L"光碟機裡的光碟都已經轉換好了。")) + L"\n\n";
        if (ask(first + T(L"還沒有轉換的：") + L"\n\n" + missing + L"\n" + T(L"放入下一片後按「確定」繼續，不轉換了就按「取消」。"), MB_OKCANCEL | MB_ICONINFORMATION) != IDOK) break;
    }
    int done = 0, failed = 0;
    std::wstring lines, notes;
    for (int i = 0; i < 4; ++i) {
        const auto& x = t[i];
        done += x.done; failed += !x.bad.empty();
        if (x.done && !x.note.empty() && notes.find(x.note) == notes.npos) notes += (notes.empty() ? L"" : L"；") + x.note;
        if (x.done) lines += name(i) + L"：" + T(L"轉換完成") + (x.note.empty() ? L"" : L"（" + x.note + L"）") + L"\n";
        else if (!x.bad.empty()) lines += name(i) + L"：" + x.bad + L"\n";
        else if (x.planned) lines += name(i) + L"：" + T(L"已取消") + L"\n";
    }
    for (auto& o : odd) lines += o + L"\n";
    Result r{true, L""};
    r.text = g_cancel ? (done ? count(L"已取消，已經轉換好 %d 片", done) : T(L"已取消"))
           : failed ? count(L"轉換完成 %d 片，失敗 %d 片", done, failed)
           : done ? count(L"%d 片轉換完成，可以開始遊戲了", done)
           : !seen ? T(L"沒有可以轉換的光碟") : T(L"找到的光碟都已經轉換好了，可以開始遊戲了");
    if (failed || (!g_cancel && (flaw || !odd.empty()))) r.box = r.text + L"\n\n" + lines;
    else if (!g_cancel && !done && !offered) r.box = r.text;
    if (!g_cancel && !failed && !notes.empty()) r.text += L"（" + notes + L"）";
    return r;
}

// ---- the window ---------------------------------------------------------------------------------------------------
static void refresh() {
    const bool busy = g_done >= 0;
    for (int i = 0; i < 4; ++i) {
        if (!busy) {
            if (imported::recover(exe_dir(), i)) say(T(L"已恢復上次保留的有效匯入資料。"));
            g_installed[i] = !imported::current(exe_dir(), i).empty();
        }
        const bool ok = g_installed[i];
        EnableWindow(g_go[i], ok && !busy);
        EnableWindow(g_make[i], !busy);
        SetWindowTextW(g_make[i], ok ? T(L"重新轉換…") : T(L"從光碟轉換…"));
    }
    ShowWindow(g_bar, busy ? SW_SHOW : SW_HIDE); ShowWindow(g_stop, busy ? SW_SHOW : SW_HIDE); ShowWindow(g_saves, busy ? SW_HIDE : SW_SHOW); ShowWindow(g_all, busy ? SW_HIDE : SW_SHOW); ShowWindow(g_update, busy ? SW_HIDE : SW_SHOW);
    EnableWindow(g_other, !busy);
    InvalidateRect(g_wnd, nullptr, TRUE);
}
static void speak() {                               // everything in the language that is on
    auto font = [](HFONT& f, int size, int weight) { if (f) DeleteObject(f); f = CreateFontW(-px(size), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, ui_font()); };
    font(g_big, 24, 700); font(g_font, 17, 700); font(g_small, 13, 400); font(g_button, 14, 400);
    for (int i = 0; i < 4; ++i) SetWindowTextW(g_go[i], T(L"開始遊戲"));
    SetWindowTextW(g_stop, T(L"取消")); SetWindowTextW(g_saves, T(L"匯入存檔…")); SetWindowTextW(g_all, T(L"全部轉換…")); SetWindowTextW(g_update, T(L"檢查更新…"));
    SetWindowTextW(g_other, g_ui ? L"中文" : L"日本語");
    EnumChildWindows(g_wnd, [](HWND h, LPARAM) -> BOOL { SendMessageW(h, WM_SETFONT, (WPARAM)g_button, TRUE); return TRUE; }, 0);
    refresh();
}
static void work(std::function<Result()> f) {
    g_done = 0; g_cancel = false; say(T(L"準備中…"));
    SendMessageW(g_bar, PBM_SETPOS, 0, 0);
    refresh();
    SetTimer(g_wnd, 1, 100, nullptr);
    std::thread([=] { auto* r = new Result(f()); PostMessageW(g_wnd, WM_DONE, 0, (LPARAM)r); }).detach();
}
// The updater executes the bundled extractor before swapping any files. It
// must be cancellable and bounded independently of the disc converter.
static bool unpack_update(const std::filesystem::path& zip, const std::filesystem::path& to) {
    if (g_cancel) return false;
    const std::wstring dir = wide(exe_dir()), py = dir + L"converter/python/python.exe";
    std::wstring cmd = L"\"" + py + L"\" -I -X utf8 -B \"" + dir + L"converter/update.py\" \"" +
                       zip.wstring() + L"\" \"" + to.wstring() + L"\"";
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (!job) return false;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li)) { CloseHandle(job); return false; }
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(py.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED,
                        nullptr, zip.parent_path().c_str(), &si, &pi)) { CloseHandle(job); return false; }
    const bool assigned = AssignProcessToJobObject(job, pi.hProcess) != FALSE;
    bool ok = false;
    if (assigned && ResumeThread(pi.hThread) != (DWORD)-1) {
        const ULONGLONG deadline = GetTickCount64() + 300000;
        DWORD waited;
        while ((waited = WaitForSingleObject(pi.hProcess, 50)) == WAIT_TIMEOUT &&
               !g_cancel && GetTickCount64() < deadline) {}
        DWORD code = 1;
        ok = waited == WAIT_OBJECT_0 && !g_cancel && GetExitCodeProcess(pi.hProcess, &code) && code == 0;
    }
    if (!ok) {
        if (!assigned || !TerminateJobObject(job, 1)) TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, INFINITE);  // the transaction may not touch the stage while its writer is alive
    }
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess); CloseHandle(job);
    return ok;
}

static UpdateWork updater_work() {
    UpdateWork u{};
    u.cancelled = [] { return g_cancel.load(); };
    u.get = [](const std::string& url, const Take& take) { return update_fetch(url, take, [] { return g_cancel.load(); }); };
    u.unpack = unpack_update;
    u.progress = [](int p) { g_done = std::clamp(p, 0, 100); };
    u.committing = [](bool on) {
        g_update_committing = on;
        if (on) say(T(L"正在更換程式並啟動新版，請勿關閉…"));
    };
    return u;
}
static void begin_update_check(bool automatic = false) {
    if (g_done >= 0 || saves_window()) return;
    g_updating = true;
    work([=] {
        say(T(L"正在檢查更新…"));
        Result r{true, L""};
        r.automatic = automatic;
        r.lookup = update_look(updater_work(), r.release);
        return r;
    });
}
static void begin_update_install(Release release) {
    if (g_done >= 0 || saves_window()) return;
    g_updating = true;
    work([=] {
        say(T(L"正在下載、驗證及準備更新…"));
        std::wstring error;
        const bool ok = update_do(updater_work(), release, error);
        Result r{ok, L""};
        if (!ok && (!g_cancel || !update_startup_allowed())) {
            r.text = T(L"更新未完成，請稍後再試。");
            if (!error.empty()) r.text += L"\n\n" + std::wstring(T(L"技術資訊：")) + L"\n" + error;
        }
        r.restarted = ok;              // true only after the actual child is ready and the transaction is committed
        return r;
    });
}
static void update_offer(HWND w, const Result& r) {
    std::wstring message;
    switch (r.lookup) {
    case UPDATE_NEWEST: message = T(L"目前已是最新版。"); break;
    case UPDATE_OLDER: message = T(L"正式發行版本比目前版本舊，未進行更新。"); break;
    case UPDATE_NO_RELEASE: message = T(L"尚未有可下載的正式發行版本，無法判定是否為最新版。"); break;
    case UPDATE_CANCELLED: say(T(L"已取消")); refresh(); return;
    case UPDATE_NEW: {
        const auto& n = r.release;
        message = T(L"有新版 v") + wide(n.version);
        say(message); refresh();
        if (r.automatic && n.version == g_conf.update_skip) return;
        std::wstring info = message + L"\n" + T(L"下載大小約 ") + std::to_wstring((n.size + 1048575) / 1048576) + L" MB\n\n";
        if (n.reconvert) info += T(L"【注意】更新後請依發布說明，從本機資料重新編譯需要更新的作品。\n");
        if (n.quicksaves) info += T(L"【注意】舊即時存檔可能不相容，請先在遊戲內正常存檔。\n");
        info += T(L"請先保存遊戲進度並保留安裝備份。是否下載並安裝新版？");
        if (!n.notes.empty()) {
            // The release notes are data, not part of the consent question.
            // Bound their display and strip embedded control characters.
            info += L"\n\n" + std::wstring(T(L"發布說明摘要：")) + L"\n";
            unsigned lines = 0;
            size_t i = 0;
            for (; i < n.notes.size() && i < 1000 && lines < 12; ++i) {
                const wchar_t c = n.notes[i];
                if (c == L'\r') continue;
                if (c == L'\n') ++lines;
                if (c >= 32 || c == L'\n') info += c;
            }
            if (i < n.notes.size()) info += L"…";
        }
        if (MessageBoxW(w, info.c_str(), T(L"檢查更新…"), MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES)
            begin_update_install(n);
        return;
    }
    default: message = T(L"無法取得或驗證發行資訊，未進行更新。"); break;
    }
    say(message); refresh();
    if (!r.automatic) MessageBoxW(w, message.c_str(), T(L"檢查更新…"), MB_OK | MB_ICONINFORMATION);
}
static void update_menu() {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, UPDATE_NOW, T(L"立即檢查更新"));
    AppendMenuW(menu, MF_STRING | (g_conf.update_check ? MF_CHECKED : MF_UNCHECKED),
                UPDATE_AUTO, T(L"開啟程式時自動檢查新版"));
    RECT r{}; GetWindowRect(g_update, &r);
    const UINT chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN, r.left, r.bottom, 0, g_wnd, nullptr);
    DestroyMenu(menu);
    if (chosen == UPDATE_NOW) begin_update_check();
    else if (chosen == UPDATE_AUTO) { g_conf.update_check = !g_conf.update_check; config_save(); }
}

static void begin(int i, std::string cue, wchar_t drive) {
    bool replace = existing(i);
    if (replace && MessageBoxW(g_wnd, T(L"完整驗證後取代這部作品的現有匯入資料？存檔不變。"),
            T(L"重新匯入"), MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
    work([=] { return make(i, cue, drive, replace); });
}
static void begin_all(std::vector<std::string> cues, bool in_drives) { if (g_done < 0) work([=] { return make_all(cues, in_drives); }); }
static void pick(int i) {
    ComPtr<IFileOpenDialog> d;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&d)))) return;
    COMDLG_FILTERSPEC s{T(L"光碟映像（*.cue）"), L"*.cue"};
    d->SetFileTypes(1, &s);
    d->SetTitle((T(L"選擇你自己的光碟映像：") + std::wstring(T(kTitles[i].name))).c_str());
    ComPtr<IShellItem> it;
    PWSTR p;
    if (FAILED(d->Show(g_wnd)) || FAILED(d->GetResult(&it)) || FAILED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) return;
    begin(i, narrow(p), 0);
    CoTaskMemFree(p);
}
static void pick_all() {
    ComPtr<IFileOpenDialog> d;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&d)))) return;
    COMDLG_FILTERSPEC s{T(L"光碟映像（*.cue）"), L"*.cue"};
    d->SetFileTypes(1, &s);
    d->SetTitle(T(L"選擇你自己的光碟映像（可以一次選取多個）"));
    FILEOPENDIALOGOPTIONS o = 0;
    d->GetOptions(&o); d->SetOptions(o | FOS_ALLOWMULTISELECT);
    ComPtr<IShellItemArray> all;
    DWORD n = 0;
    if (FAILED(d->Show(g_wnd)) || FAILED(d->GetResults(&all)) || FAILED(all->GetCount(&n))) return;
    std::vector<std::string> cues;
    for (DWORD i = 0; i < n; ++i) {
        ComPtr<IShellItem> it;
        PWSTR p;
        if (SUCCEEDED(all->GetItemAt(i, &it)) && SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) { cues.push_back(narrow(p)); CoTaskMemFree(p); }
    }
    if (!cues.empty()) begin_all(cues, false);
}
static void source_menu(int i) {
    HMENU m = CreatePopupMenu();
    if (imported::can_migrate(exe_dir(), i))
        AppendMenuW(m, MF_STRING, MIGRATE + i, T(L"移轉既有匯入（不需要原光碟）…"));
    else if (g_installed[i])
        AppendMenuW(m, MF_STRING, REBUILD + i, T(L"從本機資料重新編譯…"));
    AppendMenuW(m, MF_STRING, FILE_ + i, T(L"選擇映像檔（.cue）…"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    const std::vector<wchar_t> found = drives();
    for (wchar_t c : found) AppendMenuW(m, MF_STRING, DRIVE + c, (T(L"讀取光碟機 ") + std::wstring(1, c) + T(L": 裡的光碟")).c_str());
    if (found.empty()) AppendMenuW(m, MF_STRING | MF_GRAYED, 1, T(L"（這台電腦沒有光碟機）"));
    RECT r;
    GetWindowRect(g_make[i], &r);
    int choice = TrackPopupMenu(m, TPM_RIGHTALIGN | TPM_RETURNCMD | TPM_NONOTIFY, r.right, r.bottom, 0, g_wnd, nullptr);
    DestroyMenu(m);
    if (choice == FILE_ + i) pick(i);
    else if (choice == REBUILD + i) SendMessageW(g_wnd, WM_COMMAND, choice, 0);
    else if (choice == MIGRATE + i) {
        if (MessageBoxW(g_wnd, T(L"移轉到新版資料夾？請先關閉遊戲。"), T(L"移轉匯入"),
                        MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES)
            work([=] { return imported::migrate(exe_dir(), i) ? completed(i) : Result{false, T(L"移轉失敗。")}; });
    } else for (auto c : found) if (choice == DRIVE + c) begin(i, "", c);
}
static void all_menu() {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, ALL_FILES, T(L"選擇多個映像檔（.cue）…"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    if (drives().empty()) AppendMenuW(m, MF_STRING | MF_GRAYED, 1, T(L"（這台電腦沒有光碟機）"));
    else AppendMenuW(m, MF_STRING, ALL_DRIVES, T(L"讀取所有光碟機裡的遊戲光碟"));
    RECT r;
    GetWindowRect(g_all, &r);
    TrackPopupMenu(m, TPM_LEFTALIGN, r.left, r.bottom, 0, g_wnd, nullptr);
    DestroyMenu(m);
}
bool sf3_start(const std::string& args) {                    // this program again
    wchar_t me[2048];
    GetModuleFileNameW(nullptr, me, 2048);
    std::wstring c = L"\"" + std::wstring(me) + L"\" " + wide(args);
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(me, c.data(), nullptr, nullptr, FALSE, 0, nullptr, wide(exe_dir()).c_str(), &si, &pi)) return false;
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return true;
}

static const int kW = 660, kRow = 78, kTop = 92, kFoot = kTop + 4 * kRow + 42, kH = kFoot + 60;      // kFoot: the row of buttons, what there is to say above it
static void paint(HDC d) {
    RECT all;
    GetClientRect(g_wnd, &all);
    auto fill = [&](RECT r, COLORREF c) { HBRUSH b = CreateSolidBrush(c); FillRect(d, &r, b); DeleteObject(b); };
    auto text = [&](int x, int y, int w, const std::wstring& s, HFONT f, COLORREF c, int h = 60) {
        RECT r{px(x), px(y), px(x + w), px(y + h)};
        SelectObject(d, f); SetTextColor(d, c);
        DrawTextW(d, s.c_str(), -1, &r, DT_NOPREFIX | DT_WORDBREAK | DT_END_ELLIPSIS);
    };
    SetBkMode(d, TRANSPARENT);
    fill(all, RGB(245, 246, 250));
    fill({0, 0, all.right, px(72)}, RGB(24, 38, 92));
    text(24, 12, 600, T(L"SF3-PC-Origin　光明力量III"), g_big, RGB(255, 255, 255));
    text(kW - 80, 20, 70, L"v" + wide(SF3_VERSION), g_small, RGB(196, 206, 240));
    text(24, 46, 600, T(L"非官方的 PC 轉換程式。每一片只要用你自己的光碟或映像檔轉換一次，之後直接開始遊戲"), g_small, RGB(196, 206, 240));
    for (int i = 0; i < 4; ++i) {
        const int y = kTop + i * kRow;
        fill({px(16), px(y), px(kW - 16), px(y + kRow - 10)}, RGB(255, 255, 255));
        const bool ok = g_installed[i];
        fill({px(16), px(y), px(20), px(y + kRow - 10)}, ok ? RGB(46, 125, 80) : RGB(170, 176, 196));
        text(34, y + 10, 330, T(kTitles[i].name), g_font, RGB(20, 24, 40));
        text(34, y + 38, 330, std::wstring(T(kTitles[i].sub)) + (ok ? T(L"　已可使用") : T(L"　尚未轉換")), g_small, ok ? RGB(46, 125, 80) : RGB(110, 116, 136));
    }
    text(20, kTop + 4 * kRow, kW - 40, said(), g_small, RGB(60, 66, 90), 38);
}
static bool g_leaving;                              // the question whether to cancel and leave is open
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT p;
        HDC d = BeginPaint(w, &p);
        RECT r; GetClientRect(w, &r);
        HDC o = CreateCompatibleDC(d); HBITMAP bm = CreateCompatibleBitmap(d, r.right, r.bottom); SelectObject(o, bm);
        paint(o);
        BitBlt(d, 0, 0, r.right, r.bottom, o, 0, 0, SRCCOPY);
        DeleteDC(o); DeleteObject(bm);
        EndPaint(w, &p);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_TIMER: {
        SendMessageW(g_bar, PBM_SETPOS, std::max(0, (int)g_done), 0);
        EnableWindow(g_stop, !g_update_committing);
        static std::wstring last;
        if (last != said()) { last = said(); InvalidateRect(w, nullptr, FALSE); }
        return 0;
    }
    case WM_DONE: {
        Result* r = (Result*)b;
        KillTimer(w, 1);
        g_done = -1;
        g_updating = false;
        if (r->restarted) { delete r; DestroyWindow(w); return 0; }
        if (!update_startup_allowed()) {
            // Recovery or lock transfer could not be confirmed. Do not
            // refresh/import, expose game actions or write settings now.
            std::wstring message = T(L"目前無法安全繼續使用此安裝，啟動器將關閉。請依安裝說明恢復。");
            if (!r->text.empty()) message += L"\n\n" + r->text;
            delete r;
            g_done = 0;  // keep ordinary WM_COMMAND actions disabled until exit
            g_update_committing = true;
            MessageBoxW(w, message.c_str(), L"SF3-PC-Origin", MB_OK | MB_ICONERROR);
            DestroyWindow(w);
            return 0;
        }
        if (g_closing) { delete r; DestroyWindow(w); return 0; }
        if (r->lookup >= 0) { update_offer(w, *r); delete r; return 0; }
        say(r->ok || !r->text.empty() ? r->text : T(L"已取消"));
        refresh();
        if (!r->box.empty()) MessageBoxW(w, r->box.c_str(), L"SF3-PC-Origin", MB_OK | MB_ICONINFORMATION);
        else if (!r->ok && !r->text.empty()) MessageBoxW(w, r->text.c_str(), L"SF3-PC-Origin", MB_OK | MB_ICONINFORMATION);
        delete r;
        return 0;
    }
    case WM_ASK:                                    // the worker has a question (ask), and waits; not on top of the one below, which has to be answered first
        if (g_leaving) return ASK_LATER;
        return g_cancel ? IDCANCEL : MessageBoxW(w, (const wchar_t*)b, L"SF3-PC-Origin", (UINT)a);
    case WM_COMMIT: {
        if (g_leaving) return ASK_LATER;
        if (g_cancel || g_closing) return FALSE;
        const auto& job = *(const Commit*)b;
        return job.rebuild ? imported::recompile(exe_dir(), job.selected, job.id)
                           : imported::publish(exe_dir(), job.selected, job.id, job.replace);
    }
    case WM_COMMAND: {
        int id = LOWORD(a);
        if (g_done >= 0 && id != STOP) return 0;
        if (id >= REBUILD && id < REBUILD + 4) {
            int i = id - REBUILD;
            if (MessageBoxW(w, T(L"使用現有資料重新編譯遊戲程式？請先關閉遊戲。"), T(kTitles[i].name),
                            MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES)
                work([=] { return make(i, "", 0, false, true); });
        } else if (id >= GO && id < GO + 4) {
            auto args = imported::start_args(exe_dir(), id - GO);
            if (!args.empty() && sf3_start(args)) DestroyWindow(w);
            else MessageBoxW(w, T(L"匯入資料不完整，請重新轉換。"), L"SF3-PC-Origin", MB_OK | MB_ICONERROR);
        } else if (id >= MAKE && id < MAKE + 4) source_menu(id - MAKE);
        else if (id == SAVES) saves_window_open(w);
        else if (id == UPDATE) update_menu();
        else if (id == LANGUAGE) {                  // the game follows; its own menu can set the two apart
            g_ui = g_conf.ui = !g_ui; g_conf.lang = !g_ui;
            config_save();
            say(L"");
            speak();
        }
        else if (id == STOP && !g_update_committing) { g_cancel = true; say(T(L"正在取消…")); }
        else if (id == ALL) all_menu();
        else if (id == ALL_FILES) pick_all();
        else if (id == ALL_DRIVES) begin_all({}, true);
        return 0;
    }
    case WM_CLOSE:
        if (g_update_committing) { MessageBeep(MB_ICONINFORMATION); return 0; }
        // During the updater's cancellable phase, closing cancels and waits.
        // An extra modal question could otherwise outlive a successful
        // handoff and keep the old process alive while the new one waits.
        if (g_updating && g_done >= 0) {
            g_cancel = true;
            g_closing = true;
            if (!g_update_committing) say(T(L"正在取消…"));
            return 0;
        }
        if (g_done >= 0) {
            g_leaving = true;
            const int a = MessageBoxW(w, T(L"還在進行中，要取消並離開嗎？"), L"SF3-PC-Origin", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
            g_leaving = false;
            if (a != IDYES) return 0;
        }
        if (g_update_committing) return 0; // it may have entered the swap while the confirmation was open
        g_cancel = true;
        if (g_done >= 0) { g_closing = true; return 0; }
        DestroyWindow(w);
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, m, a, b);
}

int sf3_update_startup_failure(int argc, char** argv) {
    const std::wstring detail = update_startup_message();
    std::wstring text = L"無法安全開啟此安裝。請關閉其他更新或遊戲程序，或依安裝說明恢復。\n"
                        L"このインストールを安全に開けません。他の更新やゲームを終了するか、ガイドに従い復旧してください。";
    if (!detail.empty()) text += L"\n\n" + detail;
    std::fprintf(stderr, "%s\n", narrow(text).c_str());
    bool diagnostic = false;
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--headless") || !std::strcmp(argv[i], "--coverage") ||
            !std::strcmp(argv[i], "--update-handoff")) diagnostic = true;
    if (!diagnostic) MessageBoxW(nullptr, text.c_str(), L"SF3-PC-Origin", MB_OK | MB_ICONERROR);
    return 2;
}
int sf3_launcher() {
    const bool handoff = update_handoff_pending();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (!handoff) config_load();
    g_done = -1;
    INITCOMMONCONTROLSEX ic{sizeof ic, ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&ic);
    WNDCLASSW c{};
    c.lpfnWndProc = proc; c.hInstance = GetModuleHandleW(nullptr); c.lpszClassName = L"SF3-PC-OriginLauncher"; c.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); c.hIcon = LoadIconW(c.hInstance, MAKEINTRESOURCEW(1));
    RegisterClassW(&c);
    g_dpi = (int)GetDpiForSystem();
    RECT r{0, 0, px(kW), px(kH)};
    const DWORD st = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    AdjustWindowRectExForDpi(&r, st, FALSE, 0, g_dpi);
    const int ww = r.right - r.left, wh = r.bottom - r.top;
    g_wnd = CreateWindowW(L"SF3-PC-OriginLauncher", L"SF3-PC-Origin", st, (GetSystemMetrics(SM_CXSCREEN) - ww) / 2, (GetSystemMetrics(SM_CYSCREEN) - wh) / 2, ww, wh, nullptr, nullptr, c.hInstance, nullptr);
    if (!g_wnd) return 2;
    auto button = [&](int id, int x, int y, int w, int h = 34) {
        return CreateWindowW(L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP, px(x), px(y), px(w), px(h), g_wnd, (HMENU)(INT_PTR)id, c.hInstance, nullptr);
    };
    for (int i = 0; i < 4; ++i) {
        const int y = kTop + i * kRow + 17;
        g_go[i] = button(GO + i, kW - 270, y, 108);
        g_make[i] = button(MAKE + i, kW - 154, y, 124);
    }
    g_bar = CreateWindowW(PROGRESS_CLASSW, nullptr, WS_CHILD, px(20), px(kFoot + 6), px(kW - 160), px(22), g_wnd, nullptr, c.hInstance, nullptr);
    g_stop = button(STOP, kW - 126, kFoot, 108);
    g_saves = button(SAVES, kW - 176, kFoot, 160);
    g_update = button(UPDATE, kW - 334, kFoot, 150);
    g_all = button(ALL, 20, kFoot, 160);
    g_other = button(LANGUAGE, kW - 176, 13, 84, 28);
    // The handoff process has created a real, hidden Launcher and its
    // controls, but the old updater still holds the installation exclusively.
    // It must not read or recover imports, write settings, or enable use yet.
    if (!g_bar || !g_stop || !g_saves || !g_update || !g_all || !g_other ||
        std::any_of(std::begin(g_go), std::end(g_go), [](HWND h) { return !h; }) ||
        std::any_of(std::begin(g_make), std::end(g_make), [](HWND h) { return !h; })) {
        DestroyWindow(g_wnd); return 2;
    }
    if (handoff) {
        if (!update_ready()) { DestroyWindow(g_wnd); return 2; }
        config_load();
    }
    say(update_startup_message());
    speak();
    ShowWindow(g_wnd, SW_SHOW);
    if (!handoff) {
        if (const char* s = std::getenv("SF3_LAUNCHER_CUE")) begin(0, s, 0);        // for tests
        if (const char* s = std::getenv("SF3_LAUNCHER_ALL")) begin_all(split(s), false);
        if (g_conf.update_check && g_done < 0) begin_update_check(true);
    }
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) if (!(saves_window() && IsDialogMessageW(saves_window(), &m)) && !IsDialogMessageW(g_wnd, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
    return 0;
}

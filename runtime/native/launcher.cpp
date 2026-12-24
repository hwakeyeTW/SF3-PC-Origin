// SF3-PC-Origin - the first window of the player's build: the three scenarios and the Premium Disc, each made ready once from the player's own
// disc (a .cue image, or the real one in a drive, which is read into an image first), then started from here.
#include "sf3.h"
#include "config.h"
#include "saves_window.h"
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
#include <filesystem>
#include "imported.h"
#include <string>
#include <thread>
#include <vector>
using Microsoft::WRL::ComPtr;
#pragma comment(lib, "comctl32")

struct Title { const char *id, *product; const wchar_t *name, *sub; };
static const Title kTitles[4] = {{"sc1jp", "GS-9175", L"第一部　王都的巨神", L"辛比歐斯篇"}, {"sc2jp", "GS-9188", L"第二部　被盯上的神子", L"梅迪恩篇"},
                                 {"sc3jp", "GS-9203", L"第三部　冰壁的邪神宮", L"朱里安篇"}, {"scpjp", "6106979", L"特典光碟　Premium Disc", L"特別戰鬥・鑑賞・影片・第三部重繪頭像"}};
static HWND g_wnd, g_go[4], g_make[4], g_bar, g_stop, g_saves;
static HFONT g_big, g_font, g_small;
static int g_dpi = 96;
static std::atomic<int> g_done;                     // percent, -1 nothing going on
static std::atomic<bool> g_cancel;
static std::wstring g_text = L"";

static bool g_closing;
enum { GO = 100, MAKE = 200, STOP = 300, SAVES = 301, FILE_ = 400, DRIVE = 500, MIGRATE = 600, WM_DONE = WM_APP + 1 };
static int px(int v) { return MulDiv(v, g_dpi, 96); }

static std::wstring wide(const std::string& s) { std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0), 0); MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), (int)w.size()); return w; }
static std::string narrow(const std::wstring& w) { std::string s(WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr), 0); WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), (int)s.size(), nullptr, nullptr); return s; }
static bool there(const std::string& p) { return GetFileAttributesW(wide(p).c_str()) != INVALID_FILE_ATTRIBUTES; }
static std::string made(int i) { return exe_dir() + "games/" + kTitles[i].id + ".sf3"; }

// ---- the disc -----------------------------------------------------------------------------------------------------
struct Result {
    bool ok;
    std::wstring text;
    std::string staged;
    int staged_title = -1;
    bool replace = false;
    // Optional portrait generation is separate from the already committed import.
    std::string faces_stage, faces_sc3, faces_premium;
};
static bool g_installed[4]; // validated on refresh, not on every WM_PAINT
static bool ready(int i) { return imported::migrated(i) ? g_installed[i] : there(made(i)); }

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
static std::string product_of(const std::vector<uint8_t>& ip) { if (std::memcmp(ip.data(), "SEGA SEGASATURN ", 16)) return ""; std::string s((const char*)&ip[0x20], 10); return s.substr(0, s.find_last_not_of(' ') + 1); }

// A real disc: the data track as it is, 2048 bytes a sector, the music raw, and a CUE that says where each track begins.
static Result read_drive(int selected, wchar_t letter, std::string& cue, int& which, Rip& rip) {
    const std::wstring dev = std::wstring(L"\\\\.\\") + letter + L":";
    HANDLE h = CreateFileW(dev.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {false, L"無法開啟光碟機"};
    struct Close { HANDLE h; ~Close() { CloseHandle(h); } } close{h};
    DWORD n;
    CDROM_TOC toc{};
    if (!DeviceIoControl(h, IOCTL_CDROM_READ_TOC, nullptr, 0, &toc, sizeof toc, &n, nullptr)) return {false, L"光碟機裡沒有可以讀取的光碟"};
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
    if ((toc.TrackData[0].Control & 4) == 0 || !data(0, 16, b.data())) return {false, L"這不是遊戲光碟，或光碟無法讀取"};
    const std::string product = product_of(b);
    if (!imported::accepts(selected, product)) return {false, L"請放入所選作品的日版光碟。"};
    which = -1;
    for (int i = 0; i < 4; ++i) if (product == kTitles[i].product) which = i;
    if (which < 0) return {false, L"這張光碟不是《光明力量III》日文版：" + wide(product)};
    const auto* title = sf3_media::by_scenario(which + 1);
    if (title) {
        if (std::memcmp(b.data() + 0x20, title->ip, 16))
            return {false, L"光碟版本不符，請使用指定日版原盤。"};
        if (tracks < 2) return {false, L"光碟缺少音軌，請使用完整光碟。"};
        for (int i = 1; i < tracks; ++i)
            if (toc.TrackData[i].Control & 4) return {false, L"不支援此資料軌配置。"};
    }
    CreateDirectoryA((exe_dir() + "discs").c_str(), nullptr);
    std::string base = exe_dir() + "discs/" + kTitles[which].id;
    if (title) {
        auto dir = base + "-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64());
        if (!CreateDirectoryW(wide(dir).c_str(), nullptr)) return {false, L"無法建立暫存目錄"};
        rip.dir = dir;
        rip.id = title->id;
        base = dir + "/" + rip.id;
    }
    ULARGE_INTEGER room;
    if (GetDiskFreeSpaceExA(exe_dir().c_str(), &room, nullptr, nullptr) && room.QuadPart < (uint64_t)end * 2352 + (200u << 20)) return {false, L"硬碟空間不足，讀取光碟約需要 800 MB"};
    FILE *fd = std::fopen((base + "-data.bin").c_str(), "wb"), *fa = tracks > 1 ? std::fopen((base + "-music.bin").c_str(), "wb") : nullptr;
    struct Files { FILE *a, *b; ~Files() { if (a) std::fclose(a); if (b) std::fclose(b); } } files{fd, fa};
    if (!fd || (tracks > 1 && !fa)) return {false, L"無法在程式資料夾裡建立檔案"};
    uint32_t bad = 0;
    for (uint32_t at = 0; at < audio;) {
        if (g_cancel) return {false, L""};
        uint32_t c = std::min(16u, audio - at);
        if (!data(at, c, b.data()))
            for (uint32_t k = 0; k < c; ++k) {
                bool ok = false;
                for (int t = 0; t < 4 && !ok; ++t) ok = data(at + k, 1, &b[k * 2048]);
                if (ok) continue;
                if (title) return {false, L"資料軌讀取失敗，請檢查光碟。"};
                std::memset(&b[k * 2048], 0, 2048);
                if (at + k + 152 < audio) return {false, L"光碟有無法讀取的地方，請清潔光碟後再試"};     // the gap before the music holds nothing
            }
        if (std::fwrite(b.data(), 2048, c, fd) != c) return {false, L"寫入檔案失敗，請確認硬碟空間"};
        at += c;
        g_done = (int)((uint64_t)at * 60 / end);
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
                if (!ok && title) return {false, L"音軌讀取失敗，請檢查光碟。"};
                if (!ok) { std::memset(&b[k * 2352], 0, 2352); ++bad; }                         // a moment of silence
            }
        if (std::fwrite(b.data(), 2352, c, fa) != c) return {false, L"寫入檔案失敗，請確認硬碟空間"};
        at += c;
        g_done = (int)((uint64_t)at * 60 / end);
    }
    FILE* f = std::fopen((base + ".cue").c_str(), "w");
    if (!f) return {false, L"無法在程式資料夾裡建立檔案"};
    std::fprintf(f, "FILE \"%s-data.bin\" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n", kTitles[which].id);
    if (fa) std::fprintf(f, "FILE \"%s-music.bin\" BINARY\n", kTitles[which].id);
    for (int i = 1; i < tracks; ++i) { uint32_t o = lba(i) - audio; std::fprintf(f, "  TRACK %02d AUDIO\n    INDEX 01 %02u:%02u:%02u\n", i + 1, o / 4500, o / 75 % 60, o % 75); }
    bool failed = std::ferror(f) != 0;
    failed |= std::fclose(f) != 0;
    failed |= std::fclose(fd) != 0;
    files.a = nullptr;
    if (fa) { failed |= std::fclose(fa) != 0; files.b = nullptr; }
    if (failed) return {false, L"寫入光碟資料失敗"};
    cue = base + ".cue";
    return {true, bad > 75 ? L"音樂有部分讀不到，會是無聲的" : L""};
}

// ---- the converter: its own copy of Python runs converter/*.py ------------------------------------------------------
static Result run_python(const std::string& args, int from, bool quiet = false) {
    const std::string dir = exe_dir();
    std::string py = dir + "converter/python/python.exe";
    if (!there(py)) return {false, L"找不到 converter 資料夾裡的轉換程式，請重新解壓縮完整的檔案"};
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE r, w;
    CreatePipe(&r, &w, &sa, 0);
    SetHandleInformation(r, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{sizeof si};
    si.dwFlags = STARTF_USESTDHANDLES; si.hStdOutput = si.hStdError = w;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = wide("\"" + py + "\" -X utf8 -B " + args);
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, wide(dir).c_str(), &si, &pi);
    CloseHandle(w);
    if (!ok) { CloseHandle(r); return {false, L"無法啟動轉換程式"}; }
    HANDLE g_job = CreateJobObjectW(nullptr, nullptr);             // so its helpers end with it
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(g_job, JobObjectExtendedLimitInformation, &li, sizeof li);
    AssignProcessToJobObject(g_job, pi.hProcess);
    ResumeThread(pi.hThread);
    std::string line, all, error, staged;
    char buf[512];
    DWORD n;
    while (ReadFile(r, buf, sizeof buf, &n, nullptr) && n) {
        all.append(buf, n);
        for (DWORD i = 0; i < n; ++i) {
            if (buf[i] != '\n') { line += buf[i]; continue; }
            int p;
            if (std::sscanf(line.c_str(), "PROGRESS %d", &p) == 1) g_done = from + p * (100 - from) / 100;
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
    if (!code) return {true, L"", staged};
    if (quiet) return {false, L""};
    CreateDirectoryA((dir + "logs").c_str(), nullptr);
    if (FILE* f = std::fopen((dir + "logs/convert.txt").c_str(), "wb")) { std::fwrite(all.data(), 1, all.size(), f); std::fclose(f); }
    while (!error.empty() && (error.back() == '\r' || error.back() == ' ')) error.pop_back();
    return {false, g_cancel ? L"" : !error.empty() ? wide(error) : L"轉換失敗，詳細紀錄在 logs\\convert.txt"};
}

static std::string face_args(const std::string& sc3, const std::string& premium, const std::string& out, bool check) {
    auto q = [](const std::string& s) { return " \"" + s + "\""; };
    return q(exe_dir() + "converter/faces.py") + (check ? " --check-local" : " --local") +
           q(sc3 + "Media.txt") + q(premium + "Media.txt") + q(out);
}

// On local Scenario 3 launches, a previously generated .faces is ready only
// if it exactly matches both validated current imports. Nothing is rewritten.
bool sf3_local_faces_ready(const std::string& media) {
    const std::string base = exe_dir(), out = base + "games/sc3jp.faces";
    if (!there(out)) return false;
    auto sc3 = imported::current(base, 2), premium = imported::current(base, 3);
    std::error_code error;
    if (sc3.empty() || premium.empty() || !std::filesystem::equivalent(media, sc3 + "Media.txt", error)) return false;
    imported::DirectoryHold a, p;
    if (!a.open(imported::path(sc3.substr(0, sc3.size()-1))) ||
        !p.open(imported::path(premium.substr(0, premium.size()-1)))) return false;
    return run_python(face_args(sc3, premium, out, true), 0, true).ok;
}

static std::string text_of_cue(const std::string& cue) {                 // the first sectors of the image: which disc it is
    std::string out;
    FILE* f = _wfopen(wide(cue).c_str(), L"rb");
    if (!f) return out;
    std::string t; char b[4096]; size_t n;
    while ((n = std::fread(b, 1, sizeof b, f)) > 0 && t.size() < 65536) t.append(b, n);
    std::fclose(f);
    size_t a = t.find('"'), e = t.find('"', a + 1);
    if (e == std::string::npos) return out;
    std::string bin = t.substr(a + 1, e - a - 1);
    if (!bin.empty() && bin[0] != '/' && bin[0] != '\\' && !(bin.size() > 1 && bin[1] == ':'))
        bin = cue.substr(0, cue.find_last_of("/\\") + 1) + bin;
    f = _wfopen(wide(bin).c_str(), L"rb");
    if (!f) for (const char* x : {".bin", ".BIN", ".img"}) if (!f) f = _wfopen(wide(cue.substr(0, cue.rfind('.')) + x).c_str(), L"rb");
    if (!f) return out;
    std::vector<uint8_t> ip(256 + 16);
    std::fread(ip.data(), 1, ip.size(), f); std::fclose(f);
    if (std::memcmp(ip.data(), "SEGA", 4)) ip.erase(ip.begin(), ip.begin() + 16);
    return product_of(ip);
}

static Result make(int selected, std::string cue, wchar_t drive, bool replace) {
    int which = -1, from = 0;
    Rip rip;
    std::wstring note;
    if (drive) {
        Result r = read_drive(selected, drive, cue, which, rip);
        if (!r.ok) return r;
        note = r.text; from = 60;
    } else {
        std::string p = text_of_cue(cue);
        if (!imported::accepts(selected, p)) return {false, L"請選擇所選作品的日版映像檔。"};
        for (int i = 0; i < 4; ++i) if (p == kTitles[i].product) which = i;
        if (which < 0) return {false, p.empty() ? L"無法讀取這個映像檔" : L"這不是《光明力量III》日文版的光碟：" + wide(p)};
    }

    const std::string dir = exe_dir();
    CreateDirectoryA((dir + "games").c_str(), nullptr);
    auto q = [](const std::string& s) { return " \"" + s + "\""; };
    const bool local = imported::migrated(which);
    Result r = run_python(q(dir + "converter/convert.py") + q(dir + "games/" + kTitles[which].id + ".json") + q(cue)
                          + (local ? " --stage" + q(imported::root(dir, which)) : q(made(which))), from);
    if (!r.ok) return r;
    if (local) {
        if (r.staged.empty()) return {false, L"匯入未完成，請重新轉換。"};
        return {true, kTitles[which].name + std::wstring(L"　已匯入，可以直接開始遊戲。"), r.staged, which, replace};
    }
    g_conf.discs[which] = cue;
    config_save();
    return {true, kTitles[which].name + std::wstring(L"　轉換完成，可以開始遊戲了") + (note.empty() ? L"" : L"（" + note + L"）")};
}

// ---- the window ---------------------------------------------------------------------------------------------------
static void refresh() {
    const bool busy = g_done >= 0;
    for (int i = 0; i < 4; ++i) {
        if (!busy && imported::migrated(i)) {
            // Only the fixed verified rollback may be restored, and only
            // if a previous replacement left no live directory.
            if (imported::recover(exe_dir(), i))
                g_text = std::wstring(kTitles[i].name) + L"　已恢復上次保留的有效匯入資料。";
            g_installed[i] = !imported::current(exe_dir(), i).empty();
        }
        const bool ok = ready(i);
        EnableWindow(g_go[i], ok && !busy);
        EnableWindow(g_make[i], !busy);
        SetWindowTextW(g_make[i], ok ? L"重新轉換…" : L"從光碟轉換…");
    }
    ShowWindow(g_bar, busy ? SW_SHOW : SW_HIDE); ShowWindow(g_stop, busy ? SW_SHOW : SW_HIDE); ShowWindow(g_saves, busy ? SW_HIDE : SW_SHOW);
    InvalidateRect(g_wnd, nullptr, TRUE);
}
// Starts only after the core media pointer has been published. A failed or
// cancelled optional portrait job cannot roll back or misreport that import.
static bool begin_faces(const Result& imported_result) {
    const auto base = exe_dir();
    auto sc3 = imported::current(base, 2), premium = imported::current(base, 3);
    if (sc3.empty() || premium.empty()) return false;
    const std::string out = base + "games/sc3jp.faces";
    if (there(out) && sf3_local_faces_ready(sc3 + "Media.txt")) return false;
    // Stable media paths can be replaced by another import; keep this
    // optional intermediate next to the final file, not inside either root.
    const std::string stage = out + ".stage-" + std::to_string(GetCurrentProcessId()) + "-" +
                              std::to_string(GetTickCount64());
    if (there(stage) || there(stage + ".new")) return false;
    const auto core = imported_result.text;
    g_done = 99;
    g_text = core + L"；正在製作可選重繪頭像…";
    refresh();
    SetTimer(g_wnd, 1, 100, nullptr);
    std::thread([=] {
        const auto p = run_python(face_args(sc3, premium, stage, false), 99);
        Result* r = new Result{true, core};
        if (p.ok) {
            r->faces_stage = stage;
            r->faces_sc3 = sc3;
            r->faces_premium = premium;
        } else r->text += g_cancel ? L"；已取消重繪頭像製作" : L"；重繪頭像未完成，作品仍可遊玩";
        PostMessageW(g_wnd, WM_DONE, 0, (LPARAM)r);
    }).detach();
    return true;
}

static void begin(int selected, std::string cue, wchar_t drive) {
    bool replace = false;
    if (imported::migrated(selected)) {
        const auto base = exe_dir();
        if (!imported::absent(imported::rollback(base, selected))) {
            MessageBoxW(g_wnd, L"有上次保留的匯入備份。請先確認備份及現有資料，程式不會自動刪除。",
                        L"SF3-PC-Origin", MB_OK | MB_ICONWARNING);
            return;
        }
        replace = !imported::absent(imported::root(base, selected)) ||
                  !imported::legacy_current(base, selected).empty();
        if (replace && MessageBoxW(g_wnd, L"要重新匯入並取代這部作品的現有匯入資料嗎？\n"
                    L"轉換與完整驗證成功才會取代；既有存檔不變。請先關閉正在玩的同部作品。",
                    L"重新匯入", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
    }
    g_done = 0; g_cancel = false; g_text = drive ? L"正在讀取光碟並轉換，約需要 5 到 15 分鐘…" : L"正在轉換映像檔…";
    refresh();
    SetTimer(g_wnd, 1, 100, nullptr);
    std::thread([=] { auto* r = new Result(make(selected, cue, drive, replace)); PostMessageW(g_wnd, WM_DONE, 0, (LPARAM)r); }).detach();
}
static void pick(int i) {
    ComPtr<IFileOpenDialog> d;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&d)))) return;
    COMDLG_FILTERSPEC s{L"光碟映像（*.cue）", L"*.cue"};
    d->SetFileTypes(1, &s);
    d->SetTitle((L"選擇你自己的光碟映像：" + std::wstring(kTitles[i].name)).c_str());
    ComPtr<IShellItem> it;
    PWSTR p;
    if (FAILED(d->Show(g_wnd)) || FAILED(d->GetResult(&it)) || FAILED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) return;
    begin(i, narrow(p), 0);
    CoTaskMemFree(p);
}
static void source_menu(int i) {
    HMENU m = CreatePopupMenu();
    if (imported::can_migrate(exe_dir(), i)) {
        AppendMenuW(m, MF_STRING, MIGRATE + i, L"移轉既有匯入（不需要原光碟）…");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    }
    AppendMenuW(m, MF_STRING, FILE_ + i, L"選擇映像檔（.cue）…");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    int found = 0;
    for (wchar_t c = L'A'; c <= L'Z'; ++c) {
        std::wstring root = std::wstring(1, c) + L":\\";
        if (GetDriveTypeW(root.c_str()) != DRIVE_CDROM) continue;
        ++found;
        AppendMenuW(m, MF_STRING, DRIVE + c, (L"讀取光碟機 " + std::wstring(1, c) + L": 裡的光碟").c_str());
    }
    if (!found) AppendMenuW(m, MF_STRING | MF_GRAYED, 1, L"（這台電腦沒有光碟機）");
    RECT r;
    GetWindowRect(g_make[i], &r);
    int choice = TrackPopupMenu(m, TPM_RIGHTALIGN | TPM_RETURNCMD | TPM_NONOTIFY, r.right, r.bottom, 0, g_wnd, nullptr);
    DestroyMenu(m);
    if (choice == MIGRATE + i) {
        if (MessageBoxW(g_wnd, L"將這部原已驗證的有效匯入目錄移至新的簡化位置？\n"
                       L"不需要光碟，不會取代另一份資料，也不會修改存檔。請先關閉正在玩的同部作品。",
                       L"移轉匯入", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
        g_cancel = false;
        if (!imported::migrate(exe_dir(), i)) {
            MessageBoxW(g_wnd, L"無法移轉匯入。請先關閉正在玩的同部作品並確認資料及寫入權限。",
                        L"SF3-PC-Origin", MB_OK | MB_ICONERROR);
        } else {
            g_text = std::wstring(kTitles[i].name) + L"　已移轉，可以開始遊戲。";
            if (i >= 2 && begin_faces({true, g_text})) return;
        }
        refresh();
    } else if (choice == FILE_ + i) pick(i);
    else if (choice >= DRIVE + 'A' && choice <= DRIVE + 'Z') begin(i, "", (wchar_t)(choice - DRIVE));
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

static const int kW = 660, kRow = 78, kTop = 92, kH = kTop + 4 * kRow + 84;
static void paint(HDC d) {
    RECT all;
    GetClientRect(g_wnd, &all);
    auto fill = [&](RECT r, COLORREF c) { HBRUSH b = CreateSolidBrush(c); FillRect(d, &r, b); DeleteObject(b); };
    auto text = [&](int x, int y, int w, const std::wstring& s, HFONT f, COLORREF c) {
        RECT r{px(x), px(y), px(x + w), px(y + 60)};
        SelectObject(d, f); SetTextColor(d, c);
        DrawTextW(d, s.c_str(), -1, &r, DT_NOPREFIX | DT_WORDBREAK | DT_END_ELLIPSIS);
    };
    SetBkMode(d, TRANSPARENT);
    fill(all, RGB(245, 246, 250));
    fill({0, 0, all.right, px(72)}, RGB(24, 38, 92));
    text(24, 12, 600, L"SF3-PC-Origin　光明力量III", g_big, RGB(255, 255, 255));
    text(24, 46, 600, L"非官方的 PC 轉換程式。每一片只要用你自己的光碟或映像檔轉換一次，之後直接開始遊戲", g_small, RGB(196, 206, 240));
    for (int i = 0; i < 4; ++i) {
        const int y = kTop + i * kRow;
        fill({px(16), px(y), px(kW - 16), px(y + kRow - 10)}, RGB(255, 255, 255));
        const bool ok = ready(i);
        fill({px(16), px(y), px(20), px(y + kRow - 10)}, ok ? RGB(46, 125, 80) : RGB(170, 176, 196));
        text(34, y + 10, 330, kTitles[i].name, g_font, RGB(20, 24, 40));
        text(34, y + 38, 330, std::wstring(kTitles[i].sub) + (ok ? L"　已可使用" : L"　尚未轉換"), g_small, ok ? RGB(46, 125, 80) : RGB(110, 116, 136));
    }
    text(20, kTop + 4 * kRow + (g_done >= 0 ? 0 : 6), g_done >= 0 ? kW - 40 : kW - 210, g_text, g_small, RGB(60, 66, 90));
}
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
        static std::wstring last;
        if (last != g_text) { last = g_text; InvalidateRect(w, nullptr, FALSE); }
        return 0;
    }
    case WM_DONE: {
        Result* r = (Result*)b;
        KillTimer(w, 1);
        if (g_closing) { delete r; DestroyWindow(w); return 0; }
        g_done = -1;
        if (!r->staged.empty()) {
            if (g_cancel) *r = {false, L""};
            else if (!imported::publish(exe_dir(), r->staged_title, r->staged, r->replace))
                *r = {false, L"無法完成匯入。請先關閉正在玩的同部作品、確認寫入權限或保留的備份後重試。"};
            else {
                if (!imported::absent(imported::rollback(exe_dir(), r->staged_title)))
                    r->text += L"；舊備份已保留，請自行確認。";
                if (r->staged_title >= 2 && begin_faces(*r)) { delete r; return 0; }
            }
        }
        if (!r->faces_stage.empty()) {
            // Atomic publish only after success, while both validated pointers
            // still select the inputs. Keep the old .faces on every failure.
            imported::DirectoryHold a, p;
            const bool ok = !g_cancel && imported::current(exe_dir(), 2) == r->faces_sc3 &&
                            imported::current(exe_dir(), 3) == r->faces_premium &&
                            a.open(imported::path(r->faces_sc3.substr(0, r->faces_sc3.size()-1))) &&
                            p.open(imported::path(r->faces_premium.substr(0, r->faces_premium.size()-1))) &&
                            // Stable names alone do not prove the two inputs
                            // still have the same content. Check this exact
                            // staged result against the two held active roots.
                            run_python(face_args(r->faces_sc3, r->faces_premium, r->faces_stage, true), 0, true).ok &&
                            MoveFileExW(imported::path(r->faces_stage).c_str(),
                                        imported::path(exe_dir() + "games/sc3jp.faces").c_str(),
                                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
            r->text += ok ? L"；第三部已可在「畫面」選單切換重繪頭像" :
                           g_cancel ? L"；已取消重繪頭像製作" : L"；重繪頭像未完成，作品仍可遊玩";
        }
        g_text = r->ok || !r->text.empty() ? r->text : L"已取消";
        refresh();
        if (!r->ok && !r->text.empty()) MessageBoxW(w, r->text.c_str(), L"SF3-PC-Origin", MB_OK | MB_ICONINFORMATION);
        delete r;
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(a);
        if (id >= GO && id < GO + 4) {
            if (imported::migrated(id - GO)) {
                const int selected = id - GO;
                auto args = imported::start_args(exe_dir(), selected);
                if (args.empty())
                    MessageBoxW(w, L"匯入檔案不完整，請重新轉換這部作品。", L"SF3-PC-Origin", MB_OK | MB_ICONERROR);
                else if (sf3_start(args)) DestroyWindow(w);
                return 0;
            }
            const std::string disc = g_conf.discs[id - GO];
            if (disc.empty() || !there(disc)) { MessageBoxW(w, L"找不到轉換時使用的映像檔，請按「重新轉換」再選一次。", L"SF3-PC-Origin", MB_OK | MB_ICONINFORMATION); return 0; }
            if (sf3_start("--game \"" + made(id - GO) + "\"")) DestroyWindow(w);
        } else if (id >= MAKE && id < MAKE + 4) source_menu(id - MAKE);
        else if (id == SAVES) saves_window_open(w);
        else if (id == STOP) { g_cancel = true; g_text = L"正在取消…"; }
        return 0;
    }
    case WM_CLOSE:
        if (g_done >= 0 && MessageBoxW(w, L"還在轉換，要取消並離開嗎？", L"SF3-PC-Origin", MB_YESNO | MB_ICONQUESTION) != IDYES) return 0;
        g_cancel = true;
        if (g_done >= 0) { g_closing = true; return 0; }
        DestroyWindow(w);
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, m, a, b);
}

int sf3_launcher() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    config_load();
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
    auto font = [](int size, int weight) { return CreateFontW(-px(size), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft JhengHei UI"); };
    g_big = font(24, 700); g_font = font(17, 700); g_small = font(13, 400);
    HFONT f = font(14, 400);
    auto button = [&](int id, const wchar_t* s, int x, int y, int w) {
        HWND b = CreateWindowW(L"BUTTON", s, WS_CHILD | WS_VISIBLE | WS_TABSTOP, px(x), px(y), px(w), px(34), g_wnd, (HMENU)(INT_PTR)id, c.hInstance, nullptr);
        SendMessageW(b, WM_SETFONT, (WPARAM)f, 0);
        return b;
    };
    for (int i = 0; i < 4; ++i) {
        const int y = kTop + i * kRow + 17;
        g_go[i] = button(GO + i, L"開始遊戲", kW - 270, y, 108);
        g_make[i] = button(MAKE + i, L"", kW - 154, y, 124);
    }
    g_bar = CreateWindowW(PROGRESS_CLASSW, nullptr, WS_CHILD, px(20), px(kTop + 4 * kRow + 30), px(kW - 160), px(22), g_wnd, nullptr, c.hInstance, nullptr);
    g_stop = button(STOP, L"取消", kW - 126, kTop + 4 * kRow + 24, 108);
    g_saves = button(SAVES, L"匯入存檔…", kW - 176, kTop + 4 * kRow + 24, 160);
    refresh();
    ShowWindow(g_wnd, SW_SHOW);
    if (const char* s = std::getenv("SF3_LAUNCHER_CUE")) begin(0, s, 0);        // for tests
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) if (!(saves_window() && IsDialogMessageW(saves_window(), &m)) && !IsDialogMessageW(g_wnd, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
    return 0;
}

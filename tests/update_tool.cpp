// Offline test adapter. Never contact a server or execute the simulated new EXE.
#include "../runtime/native/update.h"
#include "../runtime/native/update_source.h"
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <vector>
namespace fs = std::filesystem;

volatile int g_ui;
std::string exe_dir() {
    const std::wstring w=fs::current_path().wstring();
    int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,w.data(),(int)w.size(),nullptr,0,nullptr,nullptr);
    std::string s(n,'\0');
    if(n) WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,w.data(),(int)w.size(),s.data(),n,nullptr,nullptr);
    return s + "/";
}
namespace {
const std::string latest = "https://api.github.com/repos/hwakeyeTW/SF3-PC-Origin/releases/latest";
const std::string asset = "https://github.com/hwakeyeTW/SF3-PC-Origin/releases/download/hwakeye-mod-v1.0.1/SF3-PC-Origin-hwakeye-mod-v1.0.1.zip";

// Fixture-owned paths only; Windows paths cannot contain literal double quotes.
bool unpack(const wchar_t* python, const wchar_t* script, const fs::path& zip, const fs::path& to) {
    std::wstring command = std::wstring(L"\"") + python + L"\" -B \"" + script +
        L"\" \"" + zip.wstring() + L"\" \"" + to.wstring() + L"\"";
    STARTUPINFOW si{sizeof(si)}; PROCESS_INFORMATION pi{};
    if (!CreateProcessW(python, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return false;
    CloseHandle(pi.hThread);
    const DWORD wait = WaitForSingleObject(pi.hProcess, 60000);
    if (wait == WAIT_TIMEOUT) { TerminateProcess(pi.hProcess, 1); WaitForSingleObject(pi.hProcess, INFINITE); }
    DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code); CloseHandle(pi.hProcess);
    return wait == WAIT_OBJECT_0 && code == 0;
}

bool policy() {
    int errors = 0;
    auto check = [&](bool got, bool want, const std::string& label) {
        if(got != want) { ++errors; std::cerr << label << "\n"; }
    };
    check(update_request_allowed(latest), true, "metadata");
    check(update_request_allowed(asset), true, "asset");
    for (const auto& url : std::vector<std::string>{
        latest + "?x=1", asset + "?x=1", "http" + asset.substr(5),
        "https://github.com/Chienlin1014/SF3-PC-Origin/releases/download/hwakeye-mod-v1.0.1/SF3-PC-Origin-hwakeye-mod-v1.0.1.zip",
        "https://release-assets.githubusercontent.com/path?sig=abc",
        "https://github.com/hwakeyeTW/SF3-PC-Origin/releases/download/hwakeye-mod-v01.0.1/SF3-PC-Origin-hwakeye-mod-v01.0.1.zip",
        "https://github.com/hwakeyeTW/SF3-PC-Origin/releases/download/hwakeye-mod-v1.0.1/SF3-PC-Origin-hwakeye-mod-v1.0.2.zip",
        "https://github.com/hwakeyeTW/SF3-PC-Origin/releases/download/fork-v1.0.1/SF3-PC-Origin_fork-v1.0.1.zip",
        "https://github.com/hwakeyeTW/SF3-PC-Origin/releases/download/hwakeye-mod-v1.0.1/SF3-PC-Origin_fork-v1.0.1.zip",
        "https://github.com/hwakeyeTW/SF3-PC-Origin/releases/download/hwakeye-mod-v1.0.1/SF3-PC-Origin_hwakeye-mod-v1.0.1.zip",
        "https://github.com/hwakeyeTW/SF3-PC-Origin/releases/download/fork-v1.0.1/SF3-PC-Origin-hwakeye-mod-v1.0.1.zip"})
        check(update_request_allowed(url), false, url);
    const std::string cdn="https://release-assets.githubusercontent.com/path?sig=a%2Bb&expires=123";
    check(update_redirect_allowed(asset,cdn),true,"approved CDN");
    check(update_redirect_allowed(asset,"https://objects.githubusercontent.com/path?sig=x"),true,"approved legacy CDN");
    check(update_redirect_allowed(latest,cdn),false,"metadata redirect");
    check(update_redirect_allowed(cdn,cdn),false,"not original asset");
    for (const auto& url : std::vector<std::string>{
        "http://release-assets.githubusercontent.com/path?sig=x",
        "https://release-assets.githubusercontent.com.evil.test/path?sig=x",
        "https://release-assets.githubusercontent.com@evil.test/path?sig=x",
        "https://release-assets.githubusercontent.com:443/path",
        "https://release-assets.githubusercontent.com/path#frag",
        "https://release-assets.githubusercontent.com/path?bad=%xz",
        "https://release-assets.githubusercontent.com\x5c@evil.test/path",
        "https://github.com/hwakeyeTW/SF3-PC-Origin/"})
        check(update_redirect_allowed(asset,url),false,url);
    return errors == 0;
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 4 || !fs::is_regular_file(".update-fixture")) return 1;
    const std::wstring mode = argv[3];
    if (mode == L"policy") return policy() ? 0 : 8;
    if (mode == L"recover" || mode == L"recover-new" || mode.starts_with(L"recover-cut-") || mode.starts_with(L"recover-r3-"))
        return update_begin([&](const char* where){
            std::wstring w(where,where+std::strlen(where));
            if(mode==L"recover-cut-"+w || (mode==L"recover-r3-cut-api"&&w==L"rollback-exe-fallback-api") ||
               (mode==L"recover-r3-cut-before-reopen"&&w==L"rollback-before-reopen"))std::exit(9);
        },(mode==L"recover-new"||mode.starts_with(L"recover-r3-"))?"1.0.2":nullptr,
        [&](const char* op){
            std::string_view w=op;
            if(!mode.starts_with(L"recover-r3-"))return 0;
            if(w=="exe-move"&&mode!=L"recover-r3-other")return 1;
            if(w=="other-move"&&mode==L"recover-r3-other")return 1;
            if(w=="exe-replace"){
                std::ofstream("fallback-called").put('1');
                if(mode==L"recover-r3-no-progress")return 1;
                if(mode==L"recover-r3-partial")return 2;
            }
            return 0;
        }) ? 0 : 2;
    if (mode == L"look-ja") g_ui = 1;
    UpdateWork work;
    int downloads=0;
    bool unpacked=false, committing=false, bad_progress=false;
    work.get = [&](const std::string& url, const Take& take) {
        const bool info = url == latest;
        if (!info && !update_request_allowed(url)) return FetchResult::Failed;
        if (info) {
            if (mode == L"no-release") return FetchResult::NotFound;
            if (mode == L"check-cancel") return FetchResult::Cancelled;
            if (mode == L"check-fail") return FetchResult::Failed;
        } else {
            std::ofstream("download-called").put('1');
            ++downloads;
        }
        std::ifstream f(info ? "release.json" : "payload.zip", std::ios::binary);
        char bytes[128];
        while (f.read(bytes, sizeof bytes).gcount()) {
            if (!take(bytes, (size_t)f.gcount()))
                return work.cancelled() ? FetchResult::Cancelled : FetchResult::Failed;
        }
        if (info && mode == L"no-release-with-body") return FetchResult::NotFound;
        return f.eof() ? FetchResult::Ok : FetchResult::Failed;
    };
    work.cancelled = [&] { return (mode == L"cancel" && downloads) ||
        (mode == L"cancel-unpacked" && unpacked) || (mode == L"cancel-boundary" && committing) || (mode == L"cancel-commit" && committing && fs::exists("update/swapping")); };
    work.unpack = [&](const fs::path& zip, const fs::path& to) {
        std::ofstream("unpack-called").put('1');
        bool ok=unpack(argv[1],argv[2],zip,to);
        if(ok&&mode.starts_with(L"stage-")){
            const auto staged=to/L"games/sc1jp.json";
            if(mode==L"stage-modified")std::ofstream(staged,std::ios::binary|std::ios::trunc)<<"tampered";
            else if(mode==L"stage-missing"){if(!fs::remove(staged))return false;}
            else if(mode==L"stage-extra")std::ofstream(to/L"unknown.txt",std::ios::binary)<<"unknown";
            else if(mode==L"stage-hardlink"){
                if(!fs::remove(staged)||!CreateHardLinkW(staged.c_str(),L"settings.ini",nullptr))return false;
            }
        }
        unpacked=ok; return ok;
    };
    work.progress = [&](int v) { if(v<0 || v>100) bad_progress=true; };
    work.committing = [&](bool value) { committing=value; };
    work.started = [&] {
        if (mode == L"interrupt") std::exit(9);
        if (mode == L"cancel-commit" && !work.cancelled()) return false;
        return mode != L"broken" && mode != L"cut-rollback-step";
    };
    work.abort_started = [] {};
    work.admission_refused=[](bool block,bool reopen){std::ofstream("admission-refused")<<block<<reopen;};
    work.cutpoint=[&](const char* where){
        std::wstring w(where,where+std::strlen(where));
        if(mode==L"cut-"+w || (mode.starts_with(L"partial-")&&w==L"partial-replace"))std::exit(9);
    };
    work.partial_replace=[&](const char* where){std::wstring w(where,where+std::strlen(where));return mode==L"partial-"+w;};
    Release release;
    const auto status = update_look(work, release);
    if (status != UPDATE_NEW) {
        switch (status) {
        case UPDATE_NEWEST: return 3;
        case UPDATE_FAILED: return 4;
        case UPDATE_NO_RELEASE: return 5;
        case UPDATE_CANCELLED: return 6;
        case UPDATE_OLDER: return 7;
        default: return 8;
        }
    }
    if (mode == L"look" || mode == L"look-ja") {
        std::cout << release.version << ' ' << release.reconvert << ' ' << release.quicksaves << "\n";
        return 0;
    }
    std::wstring error;
    HANDLE held=INVALID_HANDLE_VALUE;
    if(mode==L"swap-locked") {
        held=CreateFileW(L"games/sc1jp.json",GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(held==INVALID_HANDLE_VALUE) return 8;
    }
    const bool ok=update_do(work,release,error);
    if(held!=INVALID_HANDLE_VALUE) CloseHandle(held);
    if(bad_progress) return 8;
    if(!ok)std::wcerr << error << L"\n";
    return ok ? 0 : 2;
}

// Offline test adapter. Never execute the simulated new EXE.
#define SF3_UPDATE_TEST
#include "../runtime/native/update.cpp"
#include <process.h>
volatile int g_ui;
std::string exe_dir() { return narrow(fs::current_path().wstring()) + "/"; }

int wmain(int argc, wchar_t** argv) {
    if (argc != 4 || !fs::exists(".update-fixture")) return 1;
    const std::wstring mode = argv[3];
    if (mode == L"recover")
        return update_begin([&] { return !_wspawnl(_P_WAIT, argv[1], argv[1], L"-B", argv[2], L"--journal", L"update/swapping", nullptr); }) ? 0 : 2;
    UpdateWork work;
    int downloads = 0;
    work.get = [&](const std::string& url, const Take& take) {
        bool info = url == "https://api.github.com/repos/hwakeyeTW/SF3-PC-Origin/releases/latest";
        if (!info && url != "https://github.com/hwakeyeTW/SF3-PC-Origin/releases/download/fork-v0.2.0/SF3-PC-Origin_fork-v0.2.0.zip") return false;
        std::ifstream f(info ? "release.json" : "payload.zip", std::ios::binary);
        char block[128];
        while (f.read(block, sizeof block).gcount()) {
            if (!take(block, f.gcount())) return false;
            if (!info) ++downloads;
        }
        return f.eof();
    };
    work.cancelled = [&] {
        if (fs::exists("update/old")) {
            if (mode == L"interrupt") std::exit(9);
            if (mode == L"rollback") return true;
        }
        return mode == L"cancel" && downloads;
    };
    work.unpack = [&] { return !_wspawnl(_P_WAIT, argv[1], argv[1], L"-B", argv[2], L"update/release.zip", L"update/new", nullptr); };
    work.started = [&] { return mode != L"broken"; };
    Release release;
    auto status = update_look(work, release);
    if (status != UPDATE_NEW) return status == UPDATE_NEWEST ? 3 : 4;
    return update_do(work, release) ? 0 : 2;
}

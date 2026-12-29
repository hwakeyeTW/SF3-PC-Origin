// The player's release updater. Test-only adapters are excluded from the player build.
#pragma once
#include <windows.h>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

struct Release {
    std::string version, url, sha256;
    uint64_t size = 0;
    std::wstring notes;
    bool reconvert = false, quicksaves = false;
};

enum { UPDATE_NEWEST, UPDATE_NEW, UPDATE_FAILED, UPDATE_NO_RELEASE, UPDATE_CANCELLED, UPDATE_OLDER };
enum class FetchResult { Ok, NotFound, Cancelled, Failed };
using Take = std::function<bool(const char*, size_t)>;
using Fetch = std::function<FetchResult(const std::string&, const Take&)>;

struct UpdateWork {
    Fetch get;
    std::function<bool()> cancelled;
    std::function<bool(const std::filesystem::path&, const std::filesystem::path&)> unpack;
    std::function<void(int)> progress;
    std::function<void(bool)> committing;
#ifdef SF3_UPDATE_TEST
    // The offline fixture exercises the same transaction logic, without executing its synthetic EXE.
    std::function<bool()> started;
    std::function<void()> abort_started;
    std::function<void(const char*)> cutpoint;
    std::function<bool(const char*)> partial_replace;
    std::function<void(bool,bool)> admission_refused;
#endif
};

int update_look(const UpdateWork&, Release&);
bool update_release_allowed(const Release&);
FetchResult update_fetch(const std::string&, const Take&, const std::function<bool()>& cancelled);
bool update_do(const UpdateWork&, const Release&, std::wstring& error);

// Process-local startup and handoff. Every native entry acquires its installation's guard
// before loading game/media state. A restarted launcher calls ready after initialization.
bool update_startup();
bool update_startup_allowed();
bool update_handoff_pending();
bool update_ready();
const std::wstring& update_startup_message();

#ifdef SF3_UPDATE_TEST
bool update_begin(const std::function<void(const char*)>& hook={},const char* running=nullptr,
                  const std::function<int(const char*)>& fault={});
#endif

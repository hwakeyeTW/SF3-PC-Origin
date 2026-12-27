// One stable directory per supported title. Old generations are read only
// when the stable directory (and any interrupted replacement) is absent.
#pragma once
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <string>
#include "sf3_media.h"

namespace imported {
namespace fs = std::filesystem;
inline bool migrated(int selected) { return sf3_media::by_scenario(selected + 1) != nullptr; }

inline std::string root(const std::string& base, int selected) {
    const auto* t = sf3_media::by_scenario(selected + 1);
    return t ? base + "games/" + t->id : std::string{};
}
inline std::string legacy_root(const std::string& base, int selected) {
    const auto* t = sf3_media::by_scenario(selected + 1);
    return t ? base + "games/imported/" + t->id + "/" + t->version : std::string{};
}
inline std::string rollback(const std::string& base, int selected) { return root(base, selected) + ".rollback"; }
inline bool valid_id(const std::string& id) {
    return id.size() == 32 && id.find_first_not_of("0123456789abcdef") == std::string::npos;
}
inline std::string stage(const std::string& base, int selected, const std::string& id) {
    return migrated(selected) && valid_id(id) ? root(base, selected) + ".stage-" + id : std::string{};
}

inline fs::path path(const std::string& s) { return fs::u8path(s); }
enum class Presence { missing, present, inaccessible };
inline Presence presence(const std::string& p) {
    if (p.empty()) return Presence::inaccessible;
    if (GetFileAttributesW(path(p).c_str()) != INVALID_FILE_ATTRIBUTES) return Presence::present;
    DWORD e = GetLastError();
    return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? Presence::missing : Presence::inaccessible;
}
inline bool absent(const std::string& p) { return presence(p) == Presence::missing; }
inline bool plain_directory(const std::string& p) {
    DWORD a = GetFileAttributesW(path(p).c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) && !(a & FILE_ATTRIBUTE_REPARSE_POINT);
}

// The reader opens Data lazily. Hold the actual media directory (including
// a legacy directory) for the lifetime of a game, without delete sharing.
class DirectoryHold {
    HANDLE h = INVALID_HANDLE_VALUE;
public:
    DirectoryHold() = default;
    DirectoryHold(const DirectoryHold&) = delete;
    DirectoryHold& operator=(const DirectoryHold&) = delete;
    ~DirectoryHold() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
    bool open(const fs::path& dir, bool exclusive = false) {
        if (h != INVALID_HANDLE_VALUE) return false;
        // Attribute-only access does not establish the necessary Windows
        // share reservation; ask for directory-list access as well.
        h = CreateFileW(dir.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | (exclusive ? DELETE : 0),
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        return h != INVALID_HANDLE_VALUE;
    }
};

inline std::string program(const std::string& dir, int selected) {
    const auto* t = sf3_media::by_scenario(selected + 1);
    return t ? dir + t->id + ".sf3" : std::string{};
}
inline bool accepts(int selected, const std::string& product) {
    const auto* t = sf3_media::by_scenario(selected + 1);
    return !t || product == t->product;
}
inline std::string validated_directory(const std::string& dir, int selected) {
    if (dir.empty() || !migrated(selected)) return {};
    const auto prefix = dir + "/";
    return cdrom_validate_media(prefix + "Media.txt", program(prefix, selected), selected + 1) ? prefix : std::string{};
}
inline std::string legacy_current(const std::string& base, int selected) {
    if (!migrated(selected)) return {};
    const auto root = legacy_root(base, selected);
    std::ifstream f(path(root + "/current.txt"), std::ios::binary);
    std::string id;
    if (!std::getline(f, id) || f.bad() || f.peek() != EOF) return {};
    if (!id.empty() && id.back() == '\r') id.pop_back();
    return valid_id(id) ? validated_directory(root + "/" + id, selected) : std::string{};
}
inline std::string current(const std::string& base, int selected) {
    if (!migrated(selected)) return {};
    const auto live = root(base, selected);
    if (!absent(live)) return validated_directory(live, selected); // invalid live never falls back
    if (!absent(rollback(base, selected))) return {};               // restore it explicitly first
    return legacy_current(base, selected);
}
inline bool move_directory(const std::string& from, const std::string& to) {
    return plain_directory(from) && absent(to) &&
           MoveFileExW(path(from).c_str(), path(to).c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
}

// A prior interrupted replacement is recoverable if the live name was
// never published. Never overwrite an existing live root or remove any
// pre-existing rollback; validation is the same as a normal launch.
inline bool recover(const std::string& base, int selected) {
    if (!migrated(selected)) return false;
    const auto live = root(base, selected), back = rollback(base, selected);
    if (!absent(live) || absent(back) || validated_directory(back, selected).empty()) return false;
    if (!move_directory(back, live)) return false;
    if (!validated_directory(live, selected).empty()) return true;
    move_directory(live, back);
    return false;
}
inline bool can_migrate(const std::string& base, int selected) {
    return migrated(selected) && absent(root(base, selected)) && absent(rollback(base, selected)) &&
           !legacy_current(base, selected).empty();
}
// Called only after explicit user confirmation; old marker and other old
// generations remain untouched. A held source directory cannot be renamed.
inline bool migrate(const std::string& base, int selected) {
    if (!can_migrate(base, selected)) return false;
    auto old = legacy_current(base, selected);
    if (old.empty()) return false;
    old.pop_back();
    const auto live = root(base, selected);
    if (!move_directory(old, live)) return false;
    if (!validated_directory(live, selected).empty()) return true;
    move_directory(live, old);
    return false;
}

inline void remove_replaced(const std::string& back) {
    // Do not traverse reparse points when retiring the exact old root
    // that this confirmed replacement just moved to its rollback sibling.
    if (!plain_directory(back)) return;
    std::error_code error;
    fs::recursive_directory_iterator it(path(back), fs::directory_options::none, error), end;
    for (; !error && it != end; it.increment(error)) {
        const DWORD attr = GetFileAttributesW(it->path().c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_REPARSE_POINT)) return;
    }
    if (!error) fs::remove_all(path(back), error);
}

// Only this invocation's newly created rollback may be removed after an
// explicitly confirmed replacement has been fully validated. A previous
// leftover rollback blocks any further replacement until the user resolves it.
template<class Move>
inline bool publish_with_move(const std::string& base, int selected, const std::string& id, bool replace, Move move) {
    const auto fresh = stage(base, selected, id);
    if (fresh.empty() || validated_directory(fresh, selected).empty()) return false;
    const auto live = root(base, selected), back = rollback(base, selected);
    if (!absent(back)) return false;
    const bool old = !absent(live);
    if ((old || !legacy_current(base, selected).empty()) && !replace) return false;
    const bool old_verified = old && !validated_directory(live, selected).empty();
    if (old && !move(live, back)) return false;
    if (!move(fresh, live)) {
        if (old) move(back, live);
        return false;
    }
    if (validated_directory(live, selected).empty()) {
        move(live, fresh);
        if (old) move(back, live);
        return false;
    }
    if (old_verified) remove_replaced(back);  // keep an unrecognized old root
    return true;
}
inline bool publish(const std::string& base, int selected, const std::string& id, bool replace = false) {
    return publish_with_move(base, selected, id, replace, move_directory);
}

// Recompile only the program and index. Hold the directory exclusively
// against games or another publisher, and keep the original pair until
// the new one has passed the same validation as a normal launch.
template<class Move>
inline bool recompile_with_move(const std::string& base, int selected, const std::string& id, Move move) {
    const auto live = root(base, selected), fresh = stage(base, selected, id);
    DirectoryHold lock;
    if (fresh.empty() || !plain_directory(live) || !plain_directory(fresh) || !absent(rollback(base, selected)) ||
        !lock.open(path(live), true) || validated_directory(live, selected).empty() ||
        !cdrom_validate_recompile(live, fresh, selected + 1)) return false;
    const std::string names[] = {std::string(sf3_media::by_scenario(selected + 1)->id) + ".sf3", "Media.txt"};
    int saved = 0, installed = 0;
    for (const auto& name : names) {
        if (!move(live + "/" + name, fresh + "/old-" + name)) break;
        ++saved;
    }
    if (saved == 2) for (const auto& name : names) {
        if (!move(fresh + "/" + name, live + "/" + name)) break;
        ++installed;
    }
    if (installed == 2 && !validated_directory(live, selected).empty()) {
        for (const auto& name : names) DeleteFileW(path(fresh + "/old-" + name).c_str());
        RemoveDirectoryW(path(fresh).c_str());
        return true;
    }
    // Never replace an unexpected file on restore. Old files that cannot
    // be restored (e.g. device failure) stay in the staging directory.
    while (installed) {
        const auto& name = names[--installed];
        move(live + "/" + name, fresh + "/" + name);
    }
    while (saved) {
        const auto& name = names[--saved];
        move(fresh + "/old-" + name, live + "/" + name);
    }
    return false;
}
inline bool recompile(const std::string& base, int selected, const std::string& id) {
    return recompile_with_move(base, selected, id, [](const auto& from, const auto& to) {
        return MoveFileExW(path(from).c_str(), path(to).c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
    });
}

inline std::string start_args(const std::string& base, int selected) {
    const auto dir = current(base, selected);
    return dir.empty() ? std::string{} : "--game \"" + program(dir, selected) + "\" --media \"" + dir + "Media.txt\"";
}

enum class SwitchDecision { same, unavailable, cancelled, selected };
template<class Confirm>
inline SwitchDecision choose_switch(const std::string& base, int running_scenario, int selected, Confirm confirm) {
    if (selected + 1 == running_scenario) return SwitchDecision::same;
    if (current(base, selected).empty()) return SwitchDecision::unavailable;
    if (!confirm()) return SwitchDecision::cancelled;
    return current(base, selected).empty() ? SwitchDecision::unavailable : SwitchDecision::selected;
}
} // namespace imported

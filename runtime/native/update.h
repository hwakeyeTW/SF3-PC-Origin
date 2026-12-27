// The release channel is not live. No updater entry point in a player build.
#pragma once
#ifdef SF3_UPDATE_TEST
#include <windows.h>
#include <functional>
#include <string>
struct Release { std::string version, url, sha256; uint64_t size = 0; std::wstring notes; bool reconvert = false, quicksaves = false; };
enum { UPDATE_NEWEST, UPDATE_NEW, UPDATE_FAILED };
using Take = std::function<bool(const char*, size_t)>;
struct UpdateWork {
    std::function<bool(const std::string& url, const Take&)> get;
    std::function<bool()> cancelled;
    std::function<bool()> unpack;
    std::function<bool()> started;
};
int update_look(const UpdateWork&, Release&);
bool update_do(const UpdateWork&, const Release&);
bool update_begin(const std::function<bool()>& validate_journal);
#endif

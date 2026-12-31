#pragma once
#include <filesystem>
#include <map>
#include <string>
#include <vector>
inline constexpr const char* kSlangRevision="16d0b66f03744185bdeb674e068f7702047942e6";
struct SlangProfile {
    bool enabled = false;
    bool writable = true; // unsupported/corrupt existing profile is never overwritten
    std::vector<std::string> other;
    std::map<std::string,float> values;
};
SlangProfile slang_profile_load(const std::filesystem::path& root);
bool slang_profile_save(const std::filesystem::path& root, const SlangProfile& profile);

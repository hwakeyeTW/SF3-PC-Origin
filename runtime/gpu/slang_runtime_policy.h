#pragma once
#include <cstdint>

// Pure decision; the caller establishes direct, trusted System32 file evidence.
// Loader errors by themselves do not identify a missing CRT.
enum class SlangFailure { None, General, Package, ModuleIdentity, RuntimeMissing, RuntimeOld, CompilerMissing, Loader, Abi };
enum class SlangDependency { Unknown, Present, Missing, Old };
inline constexpr wchar_t kSlangRuntimeDownload[] = L"https://aka.ms/vc14/vc_redist.x64.exe";
inline constexpr uint64_t kSlangMinimumRuntime = (14ull<<48)|(44ull<<32)|(35207ull<<16);
inline constexpr SlangFailure slang_classify_loader(uint32_t error, SlangDependency crt, SlangDependency compiler) {
    // ERROR_MOD_NOT_FOUND=126; ERROR_PROC_NOT_FOUND=127.
    if (error == 126 && crt == SlangDependency::Missing && compiler == SlangDependency::Present)
        return SlangFailure::RuntimeMissing;
    if ((error == 126 || error == 127) && crt == SlangDependency::Old && compiler == SlangDependency::Present)
        return SlangFailure::RuntimeOld;
    if (error == 126 && compiler == SlangDependency::Missing && crt == SlangDependency::Present)
        return SlangFailure::CompilerMissing;
    return SlangFailure::Loader;
}
inline constexpr bool slang_runtime_help(SlangFailure f) {
    return f == SlangFailure::RuntimeMissing || f == SlangFailure::RuntimeOld;
}

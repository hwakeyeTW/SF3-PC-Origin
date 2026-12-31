#pragma once
#include <d3d11.h>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "slang_runtime_policy.h"

enum class SlangPhase { Original, Loading, Compiling, Ready, Active, Failed };
struct SlangParam {
    std::string id, description;
    float initial=0, minimum=0, maximum=0, step=0, value=0;
};
struct SlangStatus {
    SlangPhase phase=SlangPhase::Original;
    bool requested=false, active=false;
    uint64_t generation=0, compile_count=0;
    std::string error;
    SlangFailure failure=SlangFailure::None;
    uint32_t win32_error=0;
    std::vector<SlangParam> params;
};
// All public methods are render-owner only. Worker never touches immediate context.
class SlangAdapter {
public:
    SlangAdapter();
    ~SlangAdapter();
    SlangAdapter(const SlangAdapter&)=delete;
    SlangAdapter& operator=(const SlangAdapter&)=delete;
    bool open(ID3D11Device*, ID3D11DeviceContext*, const std::filesystem::path& root);
    void request(bool enabled, const std::map<std::string,float>& values={});
    SlangStatus status() const;
    bool set_param(uint64_t generation,const std::string& id,float value,bool exact_default=false);
    ID3D11ShaderResourceView* render(ID3D11ShaderResourceView*,UINT sw,UINT sh,UINT tw,UINT th,uint64_t field,bool allow_activate=true);
    // Report unavailable capability without leaving a request pending.
    void unavailable(const char* reason);
    void shutdown();
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

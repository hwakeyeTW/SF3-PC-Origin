#include "slang_profile.h"
#include <windows.h>
#include <charconv>
#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>
#include <iomanip>
#include <locale>
static bool valid_id(const std::string& id) {
    if (id.empty() || id.size()>64) return false;
    for (char c : id) if (!((c>='A'&&c<='Z') || (c>='a'&&c<='z') || (c>='0'&&c<='9') || c=='_')) return false;
    return true;
}
static SlangProfile readonly_profile() { SlangProfile p; p.writable=false; return p; }
SlangProfile slang_profile_load(const std::filesystem::path& root) {
    const auto file=root/L"shader-settings.ini"; std::error_code ec;
    auto bytes=std::filesystem::file_size(file,ec);
    if(ec) { std::error_code check; bool exists=std::filesystem::exists(file,check); return !check && !exists ? SlangProfile{} : readonly_profile(); }
    if(bytes>16384) return readonly_profile();
    std::ifstream in(file, std::ios::binary);
    SlangProfile p; std::string line, version, preset, revision;
    if(!in) return readonly_profile();
    std::map<std::string,bool> seen; size_t total=0;
    while (std::getline(in,line)) {
        total+=line.size()+1; if (total>16384 || line.size()>256) return readonly_profile();
        if (!line.empty() && line.back()=='\r') line.pop_back();
        auto eq=line.find('='); if (eq==std::string::npos) { p.other.push_back(line);continue; }
        auto key=line.substr(0,eq), value=line.substr(eq+1);
        if (key=="version" || key=="preset" || key=="revision") {
            if (seen[key]) return readonly_profile(); seen[key]=true;
            (key=="version"?version:key=="preset"?preset:revision)=value;
        } else if (key.rfind("param.",0)==0) {
            auto id=key.substr(6); if (!valid_id(id) || seen[key]) return readonly_profile(); seen[key]=true;
            float v=0; const auto r=std::from_chars(value.data(),value.data()+value.size(),v);
            if (r.ec!=std::errc() || r.ptr!=value.data()+value.size() || !std::isfinite(v)) return readonly_profile();
            if (p.values.size()>=64) return readonly_profile(); p.values.emplace(id,v);
        } else p.other.push_back(line);
    }
    if (in.bad() || version!="1" || revision!=kSlangRevision || (preset!="original" && preset!="crt-lottes")) return readonly_profile();
    p.enabled=preset=="crt-lottes"; return p;
}
bool slang_profile_save(const std::filesystem::path& root, const SlangProfile& p) {
    if (!p.writable || p.values.size()>64 || !slang_profile_load(root).writable) return false;
    std::ostringstream out; out.imbue(std::locale::classic());
    out<<"version=1\npreset="<<(p.enabled?"crt-lottes":"original")<<"\nrevision="<<kSlangRevision<<"\n"<<std::setprecision(std::numeric_limits<float>::max_digits10);
    for (const auto& [id,value]:p.values) { if (!valid_id(id) || !std::isfinite(value)) return false; out<<"param."<<id<<'='<<value<<'\n'; }
    for(const auto& line:p.other) { if(line.size()>256 || line.find_first_of("\r\n")!=std::string::npos) return false;out<<line<<'\n'; }
    const auto bytes=out.str(); if(bytes.size()>16384) return false; auto target=root/L"shader-settings.ini";
    auto temp=root/(L"shader-settings.ini.tmp."+std::to_wstring(GetCurrentProcessId())+L"."+std::to_wstring(GetTickCount64()));
    HANDLE f=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(f==INVALID_HANDLE_VALUE) return false; DWORD wrote=0;
    bool ok=WriteFile(f,bytes.data(),(DWORD)bytes.size(),&wrote,nullptr) && wrote==bytes.size() && FlushFileBuffers(f);
    CloseHandle(f); if (ok) ok=MoveFileExW(temp.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=0;
    if(!ok) DeleteFileW(temp.c_str()); return ok;
}

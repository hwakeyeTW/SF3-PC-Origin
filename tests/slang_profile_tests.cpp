#include "slang_profile.h"
#include <fstream>
#include <cstdio>
#include <cmath>
static int failures;
static void check(bool yes,const char* name){if(!yes){++failures;std::printf("FAIL %s\n",name);}}
int wmain(int argc,wchar_t** argv){
    if(argc!=2)return 2; std::filesystem::path root=argv[1];
    if(std::filesystem::exists(root))return 2; std::filesystem::create_directory(root);
    const auto path=root/L"shader-settings.ini";
    auto put=[&](const std::string& s){std::ofstream f(path,std::ios::binary|std::ios::trunc);f<<s<<"revision="<<kSlangRevision<<"\n";};
    check(!slang_profile_load(root).enabled,"missing off");
    SlangProfile a; a.enabled=true;a.values={{"hardScan",-7.0f},{"warpX",.031f},{"brightBoost",1.05f}};
    check(slang_profile_save(root,a),"first atomic save"); auto b=slang_profile_load(root);
    check(b.enabled && b.values==a.values,"exact float round trip");
    a.enabled=false;check(slang_profile_save(root,a),"replace atomically"); b=slang_profile_load(root);
    check(!b.enabled && b.values==a.values,"original retains values");
    put("version=1\npreset=crt-lottes\nunknown=ignored\nparam.hardScan=-8\n");
    b=slang_profile_load(root);check(b.enabled && b.values.at("hardScan")==-8,"unknown safe");
    check(slang_profile_save(root,b),"save recognized profile");{std::ifstream f(path);std::string contents((std::istreambuf_iterator<char>(f)),{});check(contents.find("unknown=ignored")!=std::string::npos,"unknown preserved");}
    for(auto s:{"version=2\npreset=crt-lottes\n","version=1\npreset=path\n","version=1\nversion=1\npreset=crt-lottes\n","version=1\npreset=crt-lottes\nparam.x=nan\n","version=1\npreset=crt-lottes\nparam.x=inf\n","version=1\npreset=crt-lottes\nparam.x=2junk\n","version=1\npreset=crt-lottes\nparam.x=1\nparam.x=2\n","version=1\npreset=crt-lottes\nparam.../x=2\n"}){
        put(s);auto i=slang_profile_load(root);check(!i.enabled && !i.writable && !slang_profile_save(root,i),"invalid read-only off");
    }
    {std::ofstream f(path,std::ios::binary|std::ios::trunc);f<<"version=1\npreset=crt-lottes\nrevision=unknown\n";}
    b=slang_profile_load(root); check(!b.enabled && !b.writable && !slang_profile_save(root,b),"unknown revision read-only");
    put(std::string(17000,'x'));check(!slang_profile_load(root).enabled,"size bounded");
    a.enabled=true;a.values["bad/path"]=1;check(!slang_profile_save(root,a),"reject invalid id save");
    check(std::filesystem::file_size(path)>17000,"invalid save leaves prior bytes");
    std::printf("slang-profile tests: %s\n",failures?"FAIL":"PASS");return failures?1:0;
}

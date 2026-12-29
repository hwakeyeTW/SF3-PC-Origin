#define WIN32_LEAN_AND_MEAN
#define LIBRA_RUNTIME_D3D11
#include "slang_adapter.h"
#include "../../third_party/librashader/librashader.h"
#include <windows.h>
#include <bcrypt.h>
#include <tlhelp32.h>
#include <winver.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#pragma comment(lib,"bcrypt.lib")
#pragma comment(lib,"version.lib")
using Microsoft::WRL::ComPtr;
namespace fs=std::filesystem;
namespace {
struct Handle {
    HANDLE h=INVALID_HANDLE_VALUE;
    Handle()=default;
    explicit Handle(HANDLE x):h(x){}
    ~Handle(){if(h!=INVALID_HANDLE_VALUE)CloseHandle(h);}
    Handle(const Handle&)=delete; Handle& operator=(const Handle&)=delete;
};
struct ErrorMode {
    DWORD old=0; bool ok=SetThreadErrorMode(SEM_FAILCRITICALERRORS|SEM_NOOPENFILEERRORBOX,&old)!=FALSE;
    ~ErrorMode(){if(ok)SetThreadErrorMode(old,nullptr);}
};
bool plain(const fs::path& p, bool directory) {
    auto a=GetFileAttributesW(p.c_str());
    return a!=INVALID_FILE_ATTRIBUTES && !(a&FILE_ATTRIBUTE_REPARSE_POINT) &&
        bool(a&FILE_ATTRIBUTE_DIRECTORY)==directory;
}
bool fixed_file(const fs::path& root,const fs::path& relative) {
    if(!root.is_absolute()||relative.is_absolute()||!plain(root,true))return false;
    auto p=root;
    for(auto i=relative.begin();i!=relative.end();++i) {
        if(*i==L"."||*i==L".."||i->empty())return false;
        p/=*i; if(!plain(p,std::next(i)!=relative.end()))return false;
    }
    return true;
}
// Keep deny-write/delete handles open through load/preset parsing. The catalog's
// fixed hashes authorize bytes, not arbitrary paths or executable modules.
bool verified(const fs::path& root,const fs::path& rel,Handle& file,uint64_t bytes,const char* hex,bool pe=false) {
    if(!fixed_file(root,rel))return false;
    file.h=CreateFileW((root/rel).c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if(file.h==INVALID_HANDLE_VALUE)return false;
    BY_HANDLE_FILE_INFORMATION info{}; LARGE_INTEGER size{};
    if(!GetFileInformationByHandle(file.h,&info)||info.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)||
       !GetFileSizeEx(file.h,&size)||uint64_t(size.QuadPart)!=bytes)return false;
    BCRYPT_ALG_HANDLE alg=nullptr; BCRYPT_HASH_HANDLE hash=nullptr;
    std::array<unsigned char,32> result{}; std::array<unsigned char,32768> buf{};
    bool good=BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0 &&
              BCryptCreateHash(alg,&hash,nullptr,0,nullptr,0,0)>=0;
    uint64_t total=0; DWORD n=0;
    while(good) {
        if(!ReadFile(file.h,buf.data(),DWORD(buf.size()),&n,nullptr)){good=false;break;}
        if(!n)break;
        total+=n; good=total<=bytes&&BCryptHashData(hash,buf.data(),n,0)>=0;
    }
    good=good&&total==bytes&&BCryptFinishHash(hash,result.data(),DWORD(result.size()),0)>=0;
    if(hash)BCryptDestroyHash(hash); if(alg)BCryptCloseAlgorithmProvider(alg,0);
    std::string digest; for(unsigned char c:result){digest+="0123456789abcdef"[c>>4];digest+="0123456789abcdef"[c&15];}
    if(!good||digest!=hex)return false;
    if(!pe)return true;
    LARGE_INTEGER pos{}; IMAGE_DOS_HEADER dos{}; DWORD sig=0; IMAGE_FILE_HEADER fh{}; WORD magic=0;
    if(!SetFilePointerEx(file.h,pos,nullptr,FILE_BEGIN)||!ReadFile(file.h,&dos,sizeof dos,&n,nullptr)||n!=sizeof dos||
       dos.e_magic!=IMAGE_DOS_SIGNATURE||dos.e_lfanew<LONG(sizeof dos)||uint64_t(dos.e_lfanew)+sizeof sig+sizeof fh+sizeof magic>bytes)return false;
    pos.QuadPart=dos.e_lfanew;
    return SetFilePointerEx(file.h,pos,nullptr,FILE_BEGIN)&&ReadFile(file.h,&sig,sizeof sig,&n,nullptr)&&n==sizeof sig&&sig==IMAGE_NT_SIGNATURE&&
        ReadFile(file.h,&fh,sizeof fh,&n,nullptr)&&n==sizeof fh&&fh.Machine==IMAGE_FILE_MACHINE_AMD64&&(fh.Characteristics&IMAGE_FILE_DLL)&&fh.SizeOfOptionalHeader>=sizeof magic&&
        ReadFile(file.h,&magic,sizeof magic,&n,nullptr)&&n==sizeof magic&&magic==IMAGE_NT_OPTIONAL_HDR64_MAGIC;
}
std::string utf8(const fs::path& p) {
    auto w=p.wstring(); int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,w.data(),int(w.size()),nullptr,0,nullptr,nullptr);
    std::string s(n,0); if(n)WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,w.data(),int(w.size()),s.data(),n,nullptr,nullptr);
    return s;
}
constexpr auto dll_rel=L"shader_runtime/librashader.dll";
constexpr auto preset_rel=L"shaders/screen/crt-lottes/crt/crt-lottes.slangp";
constexpr auto source_rel=L"shaders/screen/crt-lottes/crt/shaders/crt-lottes.slang";
bool metadata(const SlangParam& p) {
    return !p.id.empty()&&p.id.size()<=96&&p.description.size()<=256&&
        std::all_of(p.id.begin(),p.id.end(),[](char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_';})&&
        std::isfinite(p.initial)&&std::isfinite(p.minimum)&&std::isfinite(p.maximum)&&std::isfinite(p.step)&&
        p.minimum<=p.initial&&p.initial<=p.maximum&&p.step>0;
}
bool value_ok(const SlangParam& p,float value) {
    if(!std::isfinite(value)||value<p.minimum||value>p.maximum)return false;
    if(value==p.initial || value==p.maximum)return true; // defaults and the inclusive endpoint may be off-grid
    double n=(double(value)-p.minimum)/p.step;
    return std::abs(n-std::round(n))<=1e-4;
}
// Compare the module actually returned by Windows to the held verified file.
// This checks identity, not whether arbitrary earlier code could already have run.
bool same_identity(HANDLE expected, HMODULE module) {
    wchar_t path[32768];
    DWORD n=GetModuleFileNameW(module,path,DWORD(std::size(path)));
    if(!n||n>=std::size(path))return false;
    Handle actual(CreateFileW(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,
                              OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    BY_HANDLE_FILE_INFORMATION a{},b{};
    return actual.h!=INVALID_HANDLE_VALUE && GetFileInformationByHandle(expected,&a) &&
        GetFileInformationByHandle(actual.h,&b) && !(b.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)) &&
        a.dwVolumeSerialNumber==b.dwVolumeSerialNumber && a.nFileIndexHigh==b.nFileIndexHigh && a.nFileIndexLow==b.nFileIndexLow;
}
constexpr const wchar_t* system_deps[]={L"msvcp140.dll",L"vcruntime140.dll",L"vcruntime140_1.dll",L"d3dcompiler_47.dll"};
fs::path system_dir() {
    wchar_t p[32768];UINT n=GetSystemDirectoryW(p,UINT(std::size(p)));
    return n && n<std::size(p)?fs::path(p):fs::path{};
}
bool module_identities(HANDLE expected, const fs::path& sys, bool require_loaded) {
    if(sys.empty())return false;
    Handle snap(CreateToolhelp32Snapshot(TH32CS_SNAPMODULE,GetCurrentProcessId()));
    if(snap.h==INVALID_HANDLE_VALUE)return false;
    MODULEENTRY32W e{};e.dwSize=sizeof e;
    if(!Module32FirstW(snap.h,&e))return false;
    bool own=false;std::array<bool,4> found{};
    do {
        if(CompareStringOrdinal(e.szModule,-1,L"librashader.dll",-1,TRUE)==CSTR_EQUAL) {
            if(!same_identity(expected,e.hModule))return false;
            own=true;
        }
        for(size_t i=0;i<std::size(system_deps);++i)if(CompareStringOrdinal(e.szModule,-1,system_deps[i],-1,TRUE)==CSTR_EQUAL) {
            Handle dep(CreateFileW((sys/system_deps[i]).c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,
                                   OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            if(dep.h==INVALID_HANDLE_VALUE||!same_identity(dep.h,e.hModule))return false;
            found[i]=true;
        }
    }while(Module32NextW(snap.h,&e));
    if(GetLastError()!=ERROR_NO_MORE_FILES)return false;
    return !require_loaded||(own&&std::all_of(found.begin(),found.end(),[](bool x){return x;}));
}
SlangDependency system_dependency(const fs::path& path,bool crt) {
    DWORD flags=GetFileAttributesW(path.c_str());
    if(flags==INVALID_FILE_ATTRIBUTES) {
        DWORD err=GetLastError();
        return err==ERROR_FILE_NOT_FOUND||err==ERROR_PATH_NOT_FOUND?SlangDependency::Missing:SlangDependency::Unknown;
    }
    if(flags&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))return SlangDependency::Unknown;
    if(!crt)return SlangDependency::Present;
    DWORD ignored=0,n=GetFileVersionInfoSizeW(path.c_str(),&ignored);
    if(!n||n>1024*1024)return SlangDependency::Unknown;
    std::vector<unsigned char> info(n);
    if(!GetFileVersionInfoW(path.c_str(),0,n,info.data()))return SlangDependency::Unknown;
    VS_FIXEDFILEINFO* ver=nullptr;UINT len=0;
    if(!VerQueryValueW(info.data(),L"\\",reinterpret_cast<void**>(&ver),&len)||
       !ver||len<sizeof *ver||ver->dwSignature!=0xfeef04bd)return SlangDependency::Unknown;
    uint64_t actual=(uint64_t(ver->dwFileVersionMS)<<32)|ver->dwFileVersionLS;
    return actual<kSlangMinimumRuntime?SlangDependency::Old:SlangDependency::Present;
}
SlangDependency system_crt(const fs::path& sys) {
    bool missing=false,unknown=false,old=false;
    for(size_t i=0;i<3;++i) {
        auto d=system_dependency(sys/system_deps[i],true);
        missing|=d==SlangDependency::Missing;unknown|=d==SlangDependency::Unknown;old|=d==SlangDependency::Old;
    }
    return missing?SlangDependency::Missing:unknown?SlangDependency::Unknown:old?SlangDependency::Old:SlangDependency::Present;
}
struct Api {
    HMODULE dll=nullptr; Handle file; SlangFailure failure=SlangFailure::Package; uint32_t win32_error=0;
#define API(n) decltype(&n) n=nullptr
    API(libra_instance_api_version); API(libra_instance_abi_version);API(libra_preset_create_with_options);
    API(libra_preset_free);API(libra_preset_get_runtime_params);API(libra_preset_free_runtime_params);API(libra_preset_get_param);
    API(libra_d3d11_filter_chain_create_deferred);API(libra_d3d11_filter_chain_frame);API(libra_d3d11_filter_chain_get_active_pass_count);
    API(libra_d3d11_filter_chain_set_param);API(libra_d3d11_filter_chain_get_param);API(libra_d3d11_filter_chain_free);
    API(libra_error_free);
#undef API
    ~Api(){if(dll)FreeLibrary(dll);}
    bool open(const fs::path& root) {
        if(!verified(root,dll_rel,file,7806464,"2989939b157683b1e578ead3753bb59ddc11b626a59be1b0176b888effea715d",true))return false;
        auto sys=system_dir();
        failure=SlangFailure::ModuleIdentity;
        if(!module_identities(file.h,sys,false))return false;
        ErrorMode mode;if(!mode.ok){failure=SlangFailure::Loader;win32_error=GetLastError();return false;}
        dll=LoadLibraryExW((root/dll_rel).c_str(),nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!dll) {
            win32_error=GetLastError();
            failure=slang_classify_loader(win32_error,system_crt(sys),system_dependency(sys/system_deps[3],false));
            return false;
        }
        if(!same_identity(file.h,dll)||!module_identities(file.h,sys,true))return false;
        failure=SlangFailure::Abi;
#define LOAD(n) n=reinterpret_cast<decltype(n)>(GetProcAddress(dll,#n));if(!n)return false
        LOAD(libra_instance_api_version);LOAD(libra_instance_abi_version);if(libra_instance_api_version()!=5||libra_instance_abi_version()!=2)return false;
        LOAD(libra_preset_create_with_options);LOAD(libra_preset_free);LOAD(libra_preset_get_runtime_params);LOAD(libra_preset_free_runtime_params);LOAD(libra_preset_get_param);
        LOAD(libra_d3d11_filter_chain_create_deferred);LOAD(libra_d3d11_filter_chain_frame);LOAD(libra_d3d11_filter_chain_get_active_pass_count);
        LOAD(libra_d3d11_filter_chain_set_param);LOAD(libra_d3d11_filter_chain_get_param);LOAD(libra_d3d11_filter_chain_free);LOAD(libra_error_free);
#undef LOAD
        failure=SlangFailure::None;return true;
    }
    bool ok(libra_error_t e){if(!e)return true;libra_error_free(&e);return false;}
};
struct Chain {
    std::unique_ptr<Api> api; libra_d3d11_filter_chain_t chain=nullptr;
    ComPtr<ID3D11CommandList> init;
    std::vector<SlangParam> params;
    ~Chain(){if(chain)api->ok(api->libra_d3d11_filter_chain_free(&chain));}
    enum class SetResult { Applied, Rejected, Uncertain };
    SetResult set(SlangParam& p,float v){
        if(!value_ok(p,v))return SetResult::Rejected;
        auto& a=*api;float actual=0,old=p.value;
        if(a.ok(a.libra_d3d11_filter_chain_set_param(&chain,p.id.c_str(),v))&&
           a.ok(a.libra_d3d11_filter_chain_get_param(&chain,p.id.c_str(),&actual))&&actual==v){p.value=v;return SetResult::Applied;}
        // A failed setter/getter can leave the chain changed. Prove rollback before reuse.
        actual=0;
        if(a.ok(a.libra_d3d11_filter_chain_set_param(&chain,p.id.c_str(),old))&&
           a.ok(a.libra_d3d11_filter_chain_get_param(&chain,p.id.c_str(),&actual))&&actual==old)return SetResult::Rejected;
        return SetResult::Uncertain;
    }
};
struct Job { uint64_t generation;std::map<std::string,float> values; };
struct Result { uint64_t generation=0;std::unique_ptr<Chain> chain;std::string error; SlangFailure failure=SlangFailure::General; uint32_t win32_error=0; };
}
struct SlangAdapter::Impl {
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    fs::path root;
    mutable std::mutex mu; std::condition_variable cv;
    std::optional<Job> queued;std::optional<Result> result;
    std::thread worker;bool stop=false;uint64_t gen=0,count=0;
    SlangPhase phase=SlangPhase::Original; bool requested=false;
    std::string error; SlangFailure failure=SlangFailure::None; uint32_t win32_error=0;
    std::unique_ptr<Chain> active;
    ComPtr<ID3D11Texture2D> scratch;ComPtr<ID3D11RenderTargetView> rtv;ComPtr<ID3D11ShaderResourceView> srv;
    UINT width=0,height=0;
    void publish_phase(uint64_t g,SlangPhase s) {
        std::lock_guard lock(mu);if(!stop&&g==gen&&requested)phase=s;
    }
    Result compile(Job job) {
        Result r; r.generation=job.generation;
        r.error="runtime or preset failed verification";
        auto c=std::make_unique<Chain>();c->api=std::make_unique<Api>();auto& a=*c->api;
        Handle preset_file,source_file;
        // Verify all fixed package inputs before dependency diagnosis.
        r.failure=SlangFailure::Package;
        if(!verified(root,preset_rel,preset_file,94,"51bdf93aa6e3dd8605bf1c2b19af1f511672b53f3551d8de1041e02a7bbf9610")||
           !verified(root,source_rel,source_file,9540,"e382eec413c2acf5d03cce65d447347553032acf2e550826d0142a9c51d559ef"))return r;
        if(!a.open(root)){r.failure=a.failure;r.win32_error=a.win32_error;
            r.error="shader runtime load rejected";return r;}
        r.failure=SlangFailure::General;publish_phase(job.generation,SlangPhase::Compiling);
        {std::lock_guard lock(mu);++count;}
        auto path=utf8(root/preset_rel);libra_shader_preset_t preset=nullptr;
        r.error="preset creation or metadata failed";
        if(path.empty()||!a.ok(a.libra_preset_create_with_options(path.c_str(),nullptr,nullptr,&preset))) {if(preset)a.ok(a.libra_preset_free(&preset));return r;}
        libra_preset_param_list_t list{};
        if(!a.ok(a.libra_preset_get_runtime_params(&preset,&list))){a.ok(a.libra_preset_free(&preset));return r;}
        bool valid=list.length==13;
        if(valid)for(uint64_t i=0;i<list.length;++i) {
            const auto& x=list.parameters[i]; SlangParam p{x.name?x.name:"",x.description?x.description:"",x.initial,x.minimum,x.maximum,x.step,x.initial};
            if(!a.ok(a.libra_preset_get_param(&preset,p.id.c_str(),&p.initial))) {valid=false;break;}
            p.value=p.initial;
            if(!metadata(p)||std::any_of(c->params.begin(),c->params.end(),[&](auto& y){return p.id==y.id;})){valid=false;break;}
            c->params.push_back(p);
        }
        valid=a.ok(a.libra_preset_free_runtime_params(list))&&valid;
        if(!valid){a.ok(a.libra_preset_free(&preset));return r;}
        ComPtr<ID3D11DeviceContext> dc;
        if(FAILED(dev->CreateDeferredContext(0,&dc))){a.ok(a.libra_preset_free(&preset));r.error="deferred context failed";return r;}
        filter_chain_d3d11_opt_t opt{};opt.version=5;opt.force_no_mipmaps=true;opt.disable_cache=true;
        r.error="shader compilation or initialization failed";
        if(!a.ok(a.libra_d3d11_filter_chain_create_deferred(&preset,dev.Get(),dc.Get(),&opt,&c->chain))){if(preset)a.ok(a.libra_preset_free(&preset));return r;}
        if(FAILED(dc->FinishCommandList(FALSE,&c->init)))return r;
        // Initialization command list is submitted on render owner before first draw.
        uint32_t passes=0;
        if(!a.ok(a.libra_d3d11_filter_chain_get_active_pass_count(&c->chain,&passes))||passes!=1)return r;
        // Bad/missing profile values never block a known-good default.
        for(auto& p:c->params)if(auto i=job.values.find(p.id);i!=job.values.end()&&value_ok(p,i->second)){
            if(c->set(p,i->second)!=Chain::SetResult::Applied){r.error="shader parameter initialization failed";return r;}
        }
        r.chain=std::move(c);r.error.clear();r.failure=SlangFailure::None;return r;
    }
    void run(){
        SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
        for(;;){
            std::optional<Job> job;
            {std::unique_lock lock(mu);cv.wait(lock,[&]{return stop||queued.has_value();});if(stop)return;job=std::move(queued);queued.reset();}
            Result out;
            try{out=compile(std::move(*job));}catch(...){out.generation=job->generation;out.error="shader worker failed";}
            {std::lock_guard lock(mu);if(!stop&&requested&&out.generation==gen){
                phase=out.chain?SlangPhase::Ready:SlangPhase::Failed;error=out.error;failure=out.failure;win32_error=out.win32_error;result=std::move(out);
            }}
        }
    }
    void fail(std::string message){std::lock_guard lock(mu);phase=SlangPhase::Failed;error=std::move(message);failure=SlangFailure::General;win32_error=0;}
    void drop_scratch(){srv.Reset();rtv.Reset();scratch.Reset();width=height=0;}
    bool target(UINT w,UINT h){
        if(scratch&&width==w&&height==h)return true;
        drop_scratch();
        D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.MipLevels=d.ArraySize=1;
        d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.SampleDesc.Count=1;d.Usage=D3D11_USAGE_DEFAULT;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        if(FAILED(dev->CreateTexture2D(&d,nullptr,&scratch))||FAILED(dev->CreateRenderTargetView(scratch.Get(),nullptr,&rtv))||
           FAILED(dev->CreateShaderResourceView(scratch.Get(),nullptr,&srv))){drop_scratch();return false;}
        width=w;height=h;return true;
    }
    bool draw(Chain& c,ID3D11ShaderResourceView* in,uint64_t field){
        ComPtr<ID3D11DeviceContext> dc;
        if(FAILED(dev->CreateDeferredContext(0,&dc)))return false;
        const float black[4]={0,0,0,1};dc->ClearRenderTargetView(rtv.Get(),black);
        frame_d3d11_opt_t opt{};opt.version=5;opt.frame_direction=1;opt.total_subframes=1;opt.current_subframe=1;opt.frames_per_second=60;
        if(!c.api->ok(c.api->libra_d3d11_filter_chain_frame(&c.chain,dc.Get(),size_t(field),in,rtv.Get(),nullptr,nullptr,&opt)))return false;
        ComPtr<ID3D11CommandList> commands;
        if(FAILED(dc->FinishCommandList(FALSE,&commands)))return false;
        ctx->ExecuteCommandList(commands.Get(),TRUE);
        return SUCCEEDED(dev->GetDeviceRemovedReason());
    }
};
SlangAdapter::SlangAdapter()=default;
SlangAdapter::~SlangAdapter(){shutdown();}
bool SlangAdapter::open(ID3D11Device* dev,ID3D11DeviceContext* ctx,const fs::path& root){
    shutdown();
    try{p_=std::make_unique<Impl>();
        if(!dev||!ctx||(dev->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED)||!root.is_absolute())return false;
        p_->dev=dev;p_->ctx=ctx;p_->root=root;
        p_->worker=std::thread([p=p_.get()]{p->run();});return true;}catch(...){shutdown();return false;}
}
void SlangAdapter::request(bool enabled,const std::map<std::string,float>& values){
    if(!p_) { if(enabled)unavailable("shader device unavailable");return; } auto& p=*p_;
    if(enabled&&!p.worker.joinable()){unavailable("shader device unavailable");return;}
    // Same selected preset is reused; an explicit new request after failure retries it.
    std::optional<Result> retired;
    {std::lock_guard lock(p.mu);
        if(enabled&&p.requested&&p.phase!=SlangPhase::Failed)return;
        ++p.gen;p.requested=enabled;p.error.clear();p.failure=SlangFailure::None;p.win32_error=0;retired=std::move(p.result);p.result.reset();p.queued.reset();
        if(enabled){p.phase=SlangPhase::Loading;p.queued=Job{p.gen,values};}
        else p.phase=SlangPhase::Original;
    }
    if(!enabled){p.active.reset();p.drop_scratch();}
    else p.cv.notify_one();
}
SlangStatus SlangAdapter::status() const {
    SlangStatus s;if(!p_)return s;auto& p=*p_;
    {std::lock_guard lock(p.mu);s.phase=p.phase;s.requested=p.requested;s.generation=p.gen;s.compile_count=p.count;s.error=p.error;s.failure=p.failure;s.win32_error=p.win32_error;}
    s.active=bool(p.active);if(p.active)s.params=p.active->params;return s;
}
bool SlangAdapter::set_param(uint64_t generation,const std::string& id,float value,bool exact_default){
    if(!p_||!p_->active)return false;auto& p=*p_;
    {std::lock_guard lock(p.mu);if(generation!=p.gen||p.phase!=SlangPhase::Active)return false;}
    for(auto& x:p.active->params)if(x.id==id){
        if(exact_default&&value!=x.initial)return false;
        auto result=p.active->set(x,value);
        if(result==Chain::SetResult::Uncertain){p.active.reset();p.drop_scratch();p.fail("shader parameter rollback unconfirmed");}
        return result==Chain::SetResult::Applied;
    }
    return false;
}
ID3D11ShaderResourceView* SlangAdapter::render(ID3D11ShaderResourceView* in,UINT sw,UINT sh,UINT tw,UINT th,uint64_t field,bool allow_activate){
    if(!p_||!in)return nullptr;auto& p=*p_;std::optional<Result> ready;
    {std::lock_guard lock(p.mu);if(!p.requested)return nullptr;if(allow_activate && p.result){ready=std::move(p.result);p.result.reset();}}
    if(!ready&&!p.active)return nullptr;
    // Conservative budget: input plus two full-target images; one-pass graph, no feedback/history/LUT.
    if(!sw||!sh||!tw||!th||sw>4096||sh>4096||tw>4096||th>4096||
       4ull*(uint64_t(sw)*sh+2ull*tw*th)>128ull*1024*1024){
        p.active.reset();p.drop_scratch();
        {std::lock_guard lock(p.mu);++p.gen;p.queued.reset();p.result.reset();p.phase=SlangPhase::Failed;p.error="shader size or memory budget exceeded";p.failure=SlangFailure::General;p.win32_error=0;}
        return nullptr;
    }
    if(!p.target(tw,th)){p.active.reset();p.drop_scratch();p.fail("shader target allocation failed");return nullptr;}
    if(ready&&ready->chain){
        p.ctx->ExecuteCommandList(ready->chain->init.Get(),TRUE);ready->chain->init.Reset();
        if(SUCCEEDED(p.dev->GetDeviceRemovedReason())&&p.draw(*ready->chain,in,field)){
            p.active=std::move(ready->chain);
            {std::lock_guard lock(p.mu);p.phase=SlangPhase::Active;p.error.clear();p.failure=SlangFailure::None;p.win32_error=0;}
            return p.srv.Get();
        }
        p.fail("shader trial rendering failed");
    }
    if(p.active){
        if(p.draw(*p.active,in,field))return p.srv.Get();
        p.active.reset();p.fail("active shader rendering failed");
    }
    p.drop_scratch();return nullptr;
}
void SlangAdapter::unavailable(const char* reason){
    if(!p_)p_=std::make_unique<Impl>();
    auto& p=*p_;std::optional<Result> retired;
    {std::lock_guard lock(p.mu);++p.gen;p.requested=true;p.queued.reset();
        retired=std::move(p.result);p.result.reset();p.phase=SlangPhase::Failed;p.error=reason?reason:"shader unavailable";p.failure=SlangFailure::General;p.win32_error=0;}
    p.active.reset();p.drop_scratch();
}
void SlangAdapter::shutdown(){
    if(!p_)return;auto& p=*p_;
    {std::lock_guard lock(p.mu);p.stop=true;++p.gen;p.queued.reset();}
    p.cv.notify_one();if(p.worker.joinable())p.worker.join();
    p_.reset();
}

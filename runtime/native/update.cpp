// Fork update transaction, used unchanged by both the player and the offline test adapter.
#include "update.h"
#include "update_manifest.h"
#include "version.h"
#include "config.h"
#include <bcrypt.h>
#include <io.h>
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <vector>
namespace fs = std::filesystem;
namespace {
constexpr wchar_t kExe[] = L"SF3-PC-Origin.exe";
constexpr wchar_t kDir[] = L"update";
constexpr char kOwner[] = "SF3-PC-Origin update transaction 2\n";
constexpr char kJournal[] = "SF3_UPDATE_TXN_2";
constexpr char kDone[] = "SF3_UPDATE_COMMITTED_2\n";
constexpr wchar_t kManifest[] = L"package.manifest";
constexpr size_t kManifestCap = 64u << 10, kJournalCap = 512u << 10;
constexpr uint64_t kExpanded = 300u << 20;

std::wstring wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0);
    if (!n) return {};
    std::wstring w(n, 0);
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), w.data(), n)) return {};
    return w;
}
std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (!n) return {};
    std::string s(n, 0);
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr)) return {};
    return s;
}
fs::path actual_dir(const fs::path& d) {
    // Resolve the chosen installation directory, including legitimate aliases
    // in its ancestors. The guard then coordinates the same physical root.
    HANDLE h=CreateFileW(d.c_str(),FILE_READ_ATTRIBUTES,
       FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr);
    if(h==INVALID_HANDLE_VALUE) return {};
    wchar_t p[32768]; DWORD n=GetFinalPathNameByHandleW(h,p,(DWORD)std::size(p),FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
    CloseHandle(h);
    if(!n || n>=std::size(p)) return {};
    std::wstring path(p,n);
    if(path.size()<MAX_PATH) {
        if(path.starts_with(L"\\\\?\\UNC\\")) path=L"\\\\"+path.substr(8);
        else if(path.starts_with(L"\\\\?\\")) path.erase(0,4);
    }
    return fs::path(path);
}
fs::path here() {
    static const fs::path root=[] {
#ifdef SF3_UPDATE_TEST
        return actual_dir(fs::absolute(fs::path(wide(exe_dir()))).lexically_normal());
#else
        wchar_t p[32768];
        DWORD n=GetModuleFileNameW(nullptr,p,(DWORD)std::size(p));
        if(!n || n>=std::size(p)) return fs::path{};
        return actual_dir(fs::path(std::wstring(p,n)).parent_path());
#endif
    }();
    return root;
}
enum class Kind { Missing, File, Dir, Bad };
Kind kind(const fs::path& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) {
        DWORD e = GetLastError();
        return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? Kind::Missing : Kind::Bad;
    }
    if (a & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) return Kind::Bad;
    return a & FILE_ATTRIBUTE_DIRECTORY ? Kind::Dir : Kind::File;
}
// The installation root, every parent, and all accessed components must be ordinary
// files/directories; a link is not a missing file. Never recurse into a link.
bool safe(const fs::path& name) {
    const fs::path d = here();
    if (d.empty() || !d.is_absolute() || name.empty() || name.has_root_path()) return false;
    if (kind(d) != Kind::Dir) return false;

    fs::path p = d;
    for (const auto& part : name) {
        const auto& s = part.native();
        if (s.empty() || s == L"." || s == L".." || s.back() == L'.' || s.back() == L' ' ||
            s.find_first_of(L":\\/\r\n\t*?\"<>|") != s.npos || kind(p /= part) == Kind::Bad) return false;
        if (kind(p) != Kind::Missing) {
            WIN32_FIND_DATAW f{};
            HANDLE h=FindFirstFileW(p.c_str(),&f);
            if(h==INVALID_HANDLE_VALUE) return false;
            FindClose(h);
            if(s!=f.cFileName || (f.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DEVICE))) return false;
        }
        if (p != d / name && kind(p) == Kind::File) return false;
    }
    return true;
}
bool parents(const fs::path& n) {
    auto p = n.parent_path();
    if (p.empty()) return true;
    if (!safe(p)) return false;
    std::error_code ec;
    fs::create_directories(here() / p, ec);
    return !ec && safe(p) && kind(here() / p) == Kind::Dir;
}
std::vector<int> numbers(std::string_view v) {
    std::vector<int> a;
    for (int i = 0; i < 3; ++i) {
        if (v.empty() || v.front() < '0' || v.front() > '9') return {};
        int n = 0; auto end = v.data() + v.size();
        auto [p, ec] = std::from_chars(v.data(), end, n);
        if (ec != std::errc{} || (v.front() == '0' && p != v.data() + 1)) return {};
        a.push_back(n);
        if (p == end) return i == 2 ? a : std::vector<int>{};
        if (i == 2 || *p != '.') return {};
        v.remove_prefix(p + 1 - v.data());
    }
    return {};
}
struct Sha {
    BCRYPT_ALG_HANDLE a = nullptr; BCRYPT_HASH_HANDLE h = nullptr;
    Sha() { if (!BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) BCryptCreateHash(a, &h, nullptr, 0, nullptr, 0, 0); }
    ~Sha() { if (h) BCryptDestroyHash(h); if (a) BCryptCloseAlgorithmProvider(a, 0); }
    bool add(const char* p, size_t n) { return h && n <= MAXDWORD && BCryptHashData(h, (PUCHAR)p, (ULONG)n, 0) == 0; }
    std::string end() { UCHAR b[32]; std::string s; if (!h || BCryptFinishHash(h, b, 32, 0)) return {}; char t[3]; for (UCHAR c : b) { std::snprintf(t, 3, "%02x", c); s += t; } return s; }
};
bool hex(const std::string& s) {
    return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == s.npos;
}
using update_manifest::Entry;
using update_manifest::Manifest;
struct Proof { uint64_t size=0; std::string sha="-"; };
bool same(const Proof& a,const Proof& b) { return a.size==b.size && a.sha==b.sha; }
bool absent(const Proof& a) { return a.sha=="-"; }
Proof proof_of(std::string_view b) { Sha h; if(!h.add(b.data(),b.size())) return {0,{}}; return {b.size(),h.end()}; }
Proof proof_of(const Entry& e) { return {e.size,e.sha256}; }
struct ReadHandle {
    HANDLE h=INVALID_HANDLE_VALUE;
    ~ReadHandle(){if(h!=INVALID_HANDLE_VALUE)CloseHandle(h);}
};
bool read_file(const fs::path& n,Proof& proof,std::string* data=nullptr,size_t cap=kExpanded) {
    if(!safe(n) || kind(here()/n)!=Kind::File) return false;
    ReadHandle f;
    f.h=CreateFileW((here()/n).c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
                    FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
    BY_HANDLE_FILE_INFORMATION info{};
    if(f.h==INVALID_HANDLE_VALUE || !GetFileInformationByHandle(f.h,&info) ||
       (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_DEVICE)) ||
       info.nNumberOfLinks!=1) return false;
    uint64_t size=(uint64_t(info.nFileSizeHigh)<<32)|info.nFileSizeLow;
    if(size>cap) return false;
    if(data) {data->clear();data->reserve((size_t)size);}
    Sha sha; char buf[65536];uint64_t total=0;
    for(;;) {
        DWORD got=0;
        if(!ReadFile(f.h,buf,sizeof buf,&got,nullptr))return false;
        if(!got)break;
        if(got>size-total || !sha.add(buf,got))return false;
        total+=got;if(data)data->append(buf,got);
    }
    BY_HANDLE_FILE_INFORMATION last{};
    if(total!=size || !GetFileInformationByHandle(f.h,&last) || last.nNumberOfLinks!=1 ||
       CompareFileTime(&last.ftLastWriteTime,&info.ftLastWriteTime) ||
       last.nFileSizeHigh!=info.nFileSizeHigh || last.nFileSizeLow!=info.nFileSizeLow ||
       !safe(n)) return false;
    ReadHandle again;
    again.h=CreateFileW((here()/n).c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                       nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    BY_HANDLE_FILE_INFORMATION identity{};
    if(again.h==INVALID_HANDLE_VALUE||!GetFileInformationByHandle(again.h,&identity)||
       identity.dwVolumeSerialNumber!=info.dwVolumeSerialNumber||identity.nFileIndexHigh!=info.nFileIndexHigh||
       identity.nFileIndexLow!=info.nFileIndexLow||identity.nNumberOfLinks!=1||
       (identity.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DEVICE|FILE_ATTRIBUTE_DIRECTORY)))return false;
    proof={size,sha.end()};return hex(proof.sha);
}
bool matches(const fs::path& n,const Proof& want) {
    if(absent(want))return safe(n) && kind(here()/n)==Kind::Missing;
    Proof got;return read_file(n,got,nullptr,(size_t)want.size) && same(got,want);
}
bool regular(const fs::path& n) {
    if(!safe(n)||kind(here()/n)!=Kind::File)return false;
    ReadHandle f;f.h=CreateFileW((here()/n).c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    BY_HANDLE_FILE_INFORMATION i{};
    return f.h!=INVALID_HANDLE_VALUE && GetFileInformationByHandle(f.h,&i) &&
        !(i.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DEVICE)) && i.nNumberOfLinks==1;
}
bool text_is(const fs::path& n, const std::string& t) {
    Proof got;std::string b;
    return read_file(n,got,&b,t.size()) && b==t;
}
bool read_manifest(const fs::path& n,Manifest& m) {
    Proof p;std::string raw;
    return read_file(n,p,&raw,kManifestCap)&&update_manifest::parse(raw,m);
}
fs::path name_path(const std::string& s) {return fs::path(wide(s));}
bool put(const fs::path& n, const std::string& text, bool* created=nullptr) {
    if (created) *created=false;
    if (!safe(n) || kind(here() / n) != Kind::Missing) return false;
    FILE* f = _wfopen((here() / n).c_str(), L"wbx");
    if (!f) return false;
    if (created) *created=true;
    bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size() && !std::fflush(f) && !_commit(_fileno(f));
    return !std::fclose(f) && ok;
}
bool move_new(const fs::path& from, const fs::path& to) {
    return safe(from) && safe(to) && parents(to) && regular(from) &&
           kind(here() / to) == Kind::Missing &&
           MoveFileExW((here() / from).c_str(), (here() / to).c_str(), MOVEFILE_WRITE_THROUGH);
}
bool erase_file(const fs::path& n) {
    if (!safe(n)) return false;
    auto k = kind(here() / n);
    return k == Kind::Missing || (k == Kind::File && regular(n) && DeleteFileW((here() / n).c_str()));
}
fs::path fresh(const fs::path& n) { return fs::path(kDir) / L"new" / n; }
fs::path old(const fs::path& n) { return fs::path(kDir) / L"old" / n; }
fs::path marker() { return fs::path(kDir) / L"owned"; }
fs::path journal() { return fs::path(kDir) / L"swapping"; }
fs::path committed() { return fs::path(kDir) / L"committed"; }
using Files = std::map<fs::path,Proof>;
struct Step { fs::path name; char op; Proof before,after; };
struct Plan { Manifest from,to; std::vector<Step> steps; std::string bytes; };
struct Inventory { std::vector<fs::path> files,dirs; };
std::string fold(std::string s) {
    for(char& c:s)if(c>='A'&&c<='Z')c=char(c-'A'+'a');
    return s;
}
std::string row(const Step& s) {
    auto part=[](const Proof& p){return absent(p)?std::string("-\t-"):std::to_string(p.size)+"\t"+p.sha;};
    return std::string(1,s.op)+"\t"+narrow(s.name.generic_wstring())+"\t"+part(s.before)+"\t"+part(s.after)+"\n";
}
bool make_plan(Plan& p) {
    auto from=numbers(p.from.version),to=numbers(p.to.version);
    if(from.empty()||to.empty()||from>=to)return false;
    // Check aliases and file/directory collisions across the two independently
    // valid inventories (including case-only ancestor changes).
    std::map<std::string,std::string> spellings;
    std::set<std::string> leaves,dirs;
    for(auto m:{&p.from,&p.to})for(const auto& [name,e]:m->files) {
        auto n=name;
        for(bool leaf=true;;leaf=false) {
            auto k=fold(n);
            auto [i,new_name]=spellings.emplace(k,n);
            if(!new_name&&i->second!=n)return false;
            if(leaf){if(dirs.count(k))return false;leaves.insert(k);}
            else {if(leaves.count(k))return false;dirs.insert(k);}
            auto cut=n.rfind('/');if(cut==std::string::npos)break;n.resize(cut);
        }
    }
    std::set<std::string> names;
    for(auto m:{&p.from,&p.to})for(const auto& [name,e]:m->files)names.insert(name);
    p.steps.clear();
    auto make=[&](const std::string& name) {
        auto a=p.from.files.find(name),b=p.to.files.find(name);
        Proof before=a==p.from.files.end()?Proof{}:proof_of(a->second);
        Proof after=b==p.to.files.end()?Proof{}:proof_of(b->second);
        return Step{name_path(name),absent(before)?'N':absent(after)?'D':same(before,after)?'S':'R',before,after};
    };
    for(const auto& name:names)if(name!="SF3-PC-Origin.exe")p.steps.push_back(make(name));
    auto oldm=proof_of(p.from.raw),newm=proof_of(p.to.raw);if(!hex(oldm.sha)||!hex(newm.sha)||same(oldm,newm))return false;
    p.steps.push_back({kManifest,'R',oldm,newm});
    auto exe=make("SF3-PC-Origin.exe");
    if(exe.op!='R')return false;
    p.steps.push_back(exe);
    if(p.steps.size()>256)return false;
    p.bytes=std::string(kJournal)+"\n"+std::to_string(p.from.raw.size())+"\n"+std::to_string(p.to.raw.size())+"\n"+
       p.from.raw+p.to.raw;
    for(auto& step:p.steps)p.bytes+=row(step);
    return p.bytes.size()<=kJournalCap;
}
bool owned() {return safe(kDir)&&kind(here()/kDir)==Kind::Dir&&text_is(marker(),kOwner);}
bool parse(Plan& p) {
    Proof h;std::string raw;
    if(!owned()||!read_file(journal(),h,&raw,kJournalCap))return false;
    size_t at=0;
    auto line=[&](std::string_view& x){
        auto end=raw.find('\n',at);if(end==raw.npos)return false;
        x=std::string_view(raw).substr(at,end-at);at=end+1;return true;
    };
    std::string_view tag,a,b;size_t na=0,nb=0;
    auto length=[](std::string_view x,size_t& n){
        auto [p,e]=std::from_chars(x.data(),x.data()+x.size(),n);
        return e==std::errc{}&&p==x.data()+x.size()&&n>0&&n<=kManifestCap&&std::to_string(n)==x;
    };
    if(!line(tag)||tag!=kJournal||!line(a)||!length(a,na)||!line(b)||!length(b,nb)||
       na>raw.size()-at||nb>raw.size()-at-na)return false;
    if(!update_manifest::parse(std::string_view(raw).substr(at,na),p.from)||
       !update_manifest::parse(std::string_view(raw).substr(at+na,nb),p.to)||!make_plan(p))return false;
    return p.bytes==raw;
}
std::string done_text(const Plan& p) {return std::string(kDone)+proof_of(p.bytes).sha+"\n";}
bool all_after(const Plan& p) {
    for(const auto& s:p.steps)if(!matches(s.name,s.after))return false;
    return true;
}
bool all_before(const Plan& p) {
    for(const auto& s:p.steps)if(!matches(s.name,s.before))return false;
    return true;
}
Files manifest_files(const Manifest& m) {
    Files files;for(const auto& [n,e]:m.files)files.emplace(name_path(n),proof_of(e));
    files.emplace(kManifest,proof_of(m.raw));return files;
}
bool validate_current(Manifest& m,std::wstring& issue) {
    if(!read_manifest(kManifest,m)||m.version!=SF3_VERSION) {
        issue=L"Package manifest missing or invalid; install the official package into a new folder.";return false;
    }
    for(const auto& [n,want]:manifest_files(m))if(!matches(n,want)){
        issue=L"Missing, modified or unsafe managed file: "+n.generic_wstring()+L". Use a clean official package.";return false;
    }
    return true;
}
// Embedded Python uses its pinned _pth and -I; unknown code-bearing files or
// packages in the interpreter's own directory could shadow module/DLL loads.
// Refuse, but never remove them. Unlisted ordinary notes remain untouched.
bool bootstrap_clear(const Manifest& m) {
    const auto files=manifest_files(m);
    const fs::path base=L"converter/python";
    if(!safe(base)||kind(here()/base)!=Kind::Dir)return false;
    std::set<fs::path> ancestors;
    for(const auto& [n,p]:files)for(auto d=n.parent_path();!d.empty();d=d.parent_path())ancestors.insert(d);
    size_t visited=0;
    std::function<bool(const fs::path&)> inspect=[&](const fs::path& d){
        std::error_code ec;fs::directory_iterator i(here()/d,ec),end;
        for(;!ec&&i!=end;i.increment(ec)){
            auto n=d/i->path().filename();
            if(++visited>2304||!safe(n))return false;
            auto k=kind(here()/n);
            if(k==Kind::Dir){if(!ancestors.count(n)||!inspect(n))return false;continue;}
            if(k!=Kind::File)return false;
            if(files.count(n))continue;
            auto ext=fold(narrow(n.extension().wstring()));
            if(ext==".dll"||ext==".pyd"||ext==".py"||ext==".pyc"||ext==".zip"||ext=="._pth"||ext==".exe")return false;
        }
        return !ec;
    };
    if(!inspect(base))return false;
    for(auto n:{L"converter/say",L"converter/say.pyc",L"converter/package_manifest",L"converter/package_manifest.pyc"})
        if(!safe(n)||kind(here()/n)!=Kind::Missing)return false;
    return true;
}
bool collect(const fs::path& base,const fs::path& rel,const Files& allowed,const std::set<fs::path>& dirs,
             Inventory& out,bool verify) {
    const fs::path n=rel.empty()?base:base/rel;
    if(!safe(n)||kind(here()/n)!=Kind::Dir)return false;
    std::error_code ec;fs::directory_iterator i(here()/n,ec),end;
    for(;!ec&&i!=end;i.increment(ec)){
        auto q=rel/i->path().filename(),full=base/q;
        if(!safe(full)||out.files.size()+out.dirs.size()>=2304)return false;
        auto k=kind(here()/full);
        if(k==Kind::Dir){if(!dirs.count(q)||!collect(base,q,allowed,dirs,out,verify))return false;out.dirs.push_back(full);}
        else if(k==Kind::File){
            auto a=allowed.find(q);
            if(a==allowed.end()||!regular(full)||(verify&&!matches(full,a->second)))return false;
            out.files.push_back(full);
        }else return false;
    }
    return !ec;
}
bool collect_base(const fs::path& base,const Files& allowed,Inventory& out,bool verify,bool exact=false){
    if(!safe(base))return false;
    if(kind(here()/base)==Kind::Missing)return !exact;
    std::set<fs::path> dirs;
    for(const auto& [n,p]:allowed)for(auto d=n.parent_path();!d.empty();d=d.parent_path())dirs.insert(d);
    size_t start=out.files.size();
    if(!collect(base,{},allowed,dirs,out,verify))return false;
    if(exact&&out.files.size()-start!=allowed.size())return false;
    out.dirs.push_back(base);return true;
}
fs::path scratch(const wchar_t* n) {return fs::path(kDir)/n;}
bool scratch_inventory(const Plan* p,Inventory& out,bool exact_stage=false) {
    if(!owned())return false;
    Files stages,backups;
    bool verify=p!=nullptr,residual=false;
    if(p){
        stages=manifest_files(p->to);
        for(const auto& s:p->steps)if(s.op=='R'||s.op=='D')backups.emplace(s.name,s.before);
    }else {
        Manifest m;auto mf=fresh(kManifest),tmp=fresh(L"package.manifest.new");
        if(!safe(mf)||!safe(tmp))return false;
        if(kind(here()/mf)==Kind::File){
            if(!read_manifest(mf,m)||kind(here()/tmp)!=Kind::Missing)return false;
            stages=manifest_files(m);
        }else if(kind(here()/mf)!=Kind::Missing)return false;
        else if(kind(here()/tmp)==Kind::File)stages.emplace(L"package.manifest.new",Proof{});
        else if(kind(here()/tmp)!=Kind::Missing)return false;
        // Prejournal cleanup only: no payload in a backup directory.
        if(kind(here()/scratch(L"old"))!=Kind::Missing)return false;
        // A residual committed marker may exist only after all payload dirs
        // and journal were removed. Never guess a missing journal with backups.
        if(kind(here()/committed())!=Kind::Missing){
            residual=true;Proof h;std::string v;
            if(kind(here()/scratch(L"new"))!=Kind::Missing||!read_file(committed(),h,&v,128)||
               !v.starts_with(kDone)||v.size()!=std::strlen(kDone)+65||v.back()!='\n'||
               !hex(v.substr(std::strlen(kDone),64)))return false;
        }
    }
    std::error_code ec;fs::directory_iterator i(here()/kDir,ec),end;
    for(;!ec&&i!=end;i.increment(ec)){
        auto name=i->path().filename(),n=fs::path(kDir)/name;
        if(!safe(n)||(residual&&name!=L"owned"&&name!=L"committed"))return false;
        auto k=kind(here()/n);
        if(k==Kind::Dir && name==L"new"){if(!collect_base(n,stages,out,verify,exact_stage))return false;}
        else if(k==Kind::Dir && name==L"old"){if(!p||!collect_base(n,backups,out,true))return false;}
        else if(k==Kind::File && regular(n) &&
           (name==L"owned"||name==L"release.zip"||name==L"swapping"||name==L"swapping.new"||name==L"committed"||name==L"committed.new")){
            if(!p&&name==L"swapping")return false;
            out.files.push_back(n);
        }else return false;
    }
    return !ec&&(!exact_stage||kind(here()/scratch(L"new"))==Kind::Dir);
}
void cut(const char* where);
bool tidy(const Plan* p=nullptr) {
    Inventory a;
    if(!scratch_inventory(p,a))return false;
    // Journal disappears only after payload/backup dirs. Commit marker remains
    // until after journal deletion: a crash can't reinterpret commit as rollback.
    Files verified;
    if(p){
        for(const auto& [n,proof]:manifest_files(p->to))verified.emplace(fresh(n),proof);
        for(const auto& step:p->steps)if(step.op=='R'||step.op=='D')verified.emplace(old(step.name),step.before);
    }
    for(auto& n:a.files)if(n!=journal()&&n!=marker()&&n!=committed()){
        auto v=verified.find(n);
        if((v!=verified.end()&&!matches(n,v->second))||!erase_file(n))return false;
        cut("cleanup-step");
    }
    for(auto& n:a.dirs)if(!safe(n)||(kind(here()/n)!=Kind::Missing&&!RemoveDirectoryW((here()/n).c_str())))return false;
    if(!erase_file(journal()))return false;cut("cleanup-journal");
    if(!erase_file(committed()))return false;cut("cleanup-marker");
    if(!erase_file(marker()))return false;
    return !!RemoveDirectoryW((here()/kDir).c_str());
}
bool finish_record(const Plan& p) {
    if(kind(here()/committed())!=Kind::Missing)return false;
    auto temp=scratch(L"committed.new");
    if(kind(here()/temp)==Kind::File&&!erase_file(temp))return false;
    return put(temp,done_text(p))&&move_new(temp,committed());
}
#ifdef SF3_UPDATE_TEST
std::function<void(const char*)> cutpoint;
std::function<int(const char*)> recovery_fault;
#endif
void cut(const char* where) {
#ifdef SF3_UPDATE_TEST
    if(cutpoint)cutpoint(where);
#else
    (void)where;
#endif
}
enum class RollbackOutcome { Complete, RestoredNeedsReopen, Hold };
bool exe_tuple(const Plan& p,const Step& s,const Proof& live,const Proof& backup,const Proof& staged) {
    Inventory inv;
    return s.name==kExe&&s.op=='R'&&safe(committed())&&kind(here()/committed())==Kind::Missing&&
           scratch_inventory(&p,inv)&&matches(s.name,live)&&matches(old(s.name),backup)&&matches(fresh(s.name),staged);
}
// Recovery-only alternate replacement of a mapped new executable. The slot
// already has a known meaning in this exact journal; do not overwrite it,
// even if its existing bytes match the new executable.
bool restore_mapped_exe(const Plan& p,const Step& s) {
    const Proof none{};
    if(!exe_tuple(p,s,s.after,s.before,none)||!parents(fresh(s.name))||
       !exe_tuple(p,s,s.after,s.before,none))return false;
#ifdef SF3_UPDATE_TEST
    int inject=recovery_fault?recovery_fault("exe-replace"):0;
    if(inject==2){
        // Synthetic partial 1177 shape: old still in backup, new displaced,
        // live name missing. The real missing-name recovery runs below.
        if(!move_new(s.name,fresh(s.name)))return false;
    }else if(inject==0)
#endif
    {
        // No unsupported ReplaceFileW write-through flag. Classify only by
        // verified bytes and absence, not BOOL or a partial-failure code.
        ReplaceFileW((here()/s.name).c_str(),(here()/old(s.name)).c_str(),
                     (here()/fresh(s.name)).c_str(),0,nullptr,nullptr);
    }
    cut("rollback-exe-fallback-api");
    if(exe_tuple(p,s,s.before,none,s.after))return true;
    if(exe_tuple(p,s,none,s.before,s.after)){
        if(!move_new(old(s.name),s.name))return false;
        cut("rollback-exe-partial-restored");
        return exe_tuple(p,s,s.before,none,s.after);
    }
    return false;
}
RollbackOutcome rollback(const Plan& p,bool recovering=false,std::string_view running=SF3_VERSION) {
    constexpr auto hold=RollbackOutcome::Hold;
    Inventory a;
    if(!safe(committed())||kind(here()/committed())!=Kind::Missing||!scratch_inventory(&p,a))return hold;
    for(const auto& s:p.steps){
        if(!safe(s.name)||!safe(old(s.name))||!safe(fresh(s.name)))return hold;
        auto k=kind(here()/s.name),bk=kind(here()/old(s.name));
        const bool before=matches(s.name,s.before),after=matches(s.name,s.after),missing=k==Kind::Missing;
        if(bk!=Kind::Missing&&((s.op!='R'&&s.op!='D')||!matches(old(s.name),s.before)))return hold;
        if(s.op=='N'){if(!missing&&!after)return hold;}
        else if(s.op=='S'){if(!before)return hold;}
        else if(!before&&(!matches(old(s.name),s.before)||(!missing&&!after)))return hold;
    }
    for(auto i=p.steps.rbegin();i!=p.steps.rend();++i){
        const auto& s=*i;
        if(s.op=='N'){
            if(!matches(s.name,s.before)&&(!matches(s.name,s.after)||!erase_file(s.name)))return hold;
        }else if(!matches(s.name,s.before)){
            if(!matches(old(s.name),s.before))return hold;
            if(kind(here()/s.name)==Kind::Missing){if(!move_new(old(s.name),s.name))return hold;}
            else {
                if(!matches(s.name,s.after))return hold;
                bool moved=false;
#ifdef SF3_UPDATE_TEST
                if(!recovery_fault||!recovery_fault(s.name==kExe?"exe-move":"other-move"))
#endif
                moved=!!MoveFileExW((here()/old(s.name)).c_str(),(here()/s.name).c_str(),
                                   MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
                if(!moved){
                    if(!recovering||running!=p.to.version||s.op!='R'||s.name!=kExe||
                       &s!=&p.steps.back()||!restore_mapped_exe(p,s))return hold;
                }
            }
        }
        cut("rollback-step");
    }
    Inventory final;
    if(!all_before(p)||!safe(committed())||kind(here()/committed())!=Kind::Missing||
       !scratch_inventory(&p,final))return hold;
    // The known displaced new EXE may still be mapped by this process. All
    // live old bytes are restored, but leave the exact uncommitted journal
    // and its remaining owned scratch intact until a correct old startup.
    if(recovering&&running==p.to.version&&running!=p.from.version&&
       matches(fresh(kExe),p.steps.back().after)){
        cut("rollback-before-reopen");
        return RollbackOutcome::RestoredNeedsReopen;
    }
    return tidy(&p)?RollbackOutcome::Complete:hold;
}
bool recover(bool* reopen=nullptr,std::string_view running=SF3_VERSION,bool* pending=nullptr) {
    if(reopen)*reopen=false;
    if(pending)*pending=false;
    if(!safe(kDir))return false;
    if(kind(here()/kDir)==Kind::Missing)return true;
    if(!owned())return false;
    auto j=kind(here()/journal());
    if(j==Kind::Missing){
        Manifest m;bool installed=read_manifest(kManifest,m);
        if(installed)for(const auto& [n,want]:manifest_files(m))if(!matches(n,want)){installed=false;break;}
        if(kind(here()/committed())!=Kind::Missing&&!installed)return false;
        if(!tidy())return false;
        if(installed&&m.version!=running){if(reopen)*reopen=true;return false;}
        return true;
    }
    Plan p;
    if(!parse(p))return false;
    const bool committed_exists=kind(here()/committed())!=Kind::Missing;
    if(committed_exists){
        if(!text_is(committed(),done_text(p))||!all_after(p)||!tidy(&p))return false;
        if(p.to.version!=running){if(reopen)*reopen=true;return false;}
        return true;
    }
    auto result=rollback(p,true,running);
    if(result==RollbackOutcome::RestoredNeedsReopen){
        if(reopen)*reopen=true;if(pending)*pending=true;return false;
    }
    if(result!=RollbackOutcome::Complete)return false;
    if(p.from.version!=running){if(reopen)*reopen=true;return false;}
    return true;
}

constexpr wchar_t kReopen[] = L"The installation version changed. Close and reopen SF3-PC-Origin before continuing.";
constexpr wchar_t kPendingReopen[] = L"The previous installation files are restored. Cleanup is pending. Close and reopen SF3-PC-Origin to finish recovery.";
bool installed_version_mismatch(std::string_view running=SF3_VERSION) {
    Manifest m;
    return read_manifest(kManifest,m)&&m.version!=running;
}
struct Admission { bool allow,block,reopen,pending=false; };
Admission update_admission() try {
    if(!safe(kDir))return {false,false,false};
    if(kind(here()/kDir)!=Kind::Missing){
        bool reopen=false,pending=false;
        if(!recover(&reopen,SF3_VERSION,&pending)){
            // Recovery may remove the journal before detecting a mapped-image
            // version mismatch; never infer permission from its absence.
            reopen=reopen||installed_version_mismatch();
            return {false,reopen||kind(here()/journal())!=Kind::Missing||
                                kind(here()/committed())!=Kind::Missing,reopen,pending};
        }
    }
    // Another cooperating updater may have completed during a lock upgrade.
    // Even if an unrelated managed file is now invalid, a valid manifest is
    // enough to detect a stale running version and prohibit further use.
    if(installed_version_mismatch())return {false,true,true};
    return {true,false,false};
} catch (...) {return {false,true,false};}
#ifndef SF3_UPDATE_TEST
struct Handle {
    HANDLE h=nullptr;
    Handle()=default;
    explicit Handle(HANDLE a):h(a){}
    Handle(const Handle&)=delete; Handle& operator=(const Handle&)=delete;
    ~Handle(){reset();}
    void reset(HANDLE a=nullptr){if(h && h!=INVALID_HANDLE_VALUE) CloseHandle(h);h=a;}
    explicit operator bool()const{return h && h!=INVALID_HANDLE_VALUE;}
};
struct Session {
    Handle file, parent, ready, proceed;
    bool allowed=false, handoff=false, held=false, exclusive=false;
    std::wstring message;
    // Created on demand: native.cpp invokes this before other translation-unit globals.
};
Session& session(){static auto* s=new Session;return *s;}
bool lock(bool exclusive) {
    auto& s=session();
    if (!s.file) {
        fs::path n=L"SF3-PC-Origin.lock";
        if(!safe(n)) return false;
        s.file.reset(CreateFileW((here()/n).c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,
          nullptr,OPEN_ALWAYS,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        if(!s.file || !GetFileInformationByHandle(s.file.h,&info) ||
           (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_DEVICE)) || info.nNumberOfLinks!=1) return false;
    }
    OVERLAPPED o{};
    if(!LockFileEx(s.file.h,LOCKFILE_FAIL_IMMEDIATELY|(exclusive?LOCKFILE_EXCLUSIVE_LOCK:0),0,1,0,&o)) return false;
    s.held=true; s.exclusive=exclusive; return true;
}
bool unlock() {
    auto& s=session();
    if(!s.held) return true;
    OVERLAPPED o{};
    if(!UnlockFileEx(s.file.h,0,1,0,&o)) return false;
    s.held=false; s.exclusive=false; return true;
}
bool running_version_allowed() {
    if(!installed_version_mismatch())return true;
    auto& s=session();s.allowed=false;s.message=kReopen;return false;
}
bool reacquire_normal_lock() try {
    if(!lock(false)||!running_version_allowed())return false;
    // A different updater could also have left recovery work while the lock
    // was released. Do not return to normal UI activity across that gap.
    if(!safe(journal())||!safe(committed())||kind(here()/journal())!=Kind::Missing||
       kind(here()/committed())!=Kind::Missing){
        auto& s=session();s.allowed=false;
        s.message=L"An update requires recovery. Reopen SF3-PC-Origin before continuing.";
        return false;
    }
    return true;
} catch (...) {session().allowed=false;return false;}
bool acquire_normal() {
    auto& s=session();
    // Normal launches with no interrupted update may coexist. Recovery must
    // exclude every running player/launcher, including a second launcher.
    if (!lock(false)) return false;
    if (!safe(kDir)) return false;
    if (kind(here()/kDir)==Kind::Missing) return running_version_allowed();
    // A foreign scratch may be unrelated to the program. Never use its data,
    // and allow normal launch; updating will refuse it. An owned journal,
    // however, must recover before any mutable product files are read.
    if (!text_is(marker(),kOwner)) {
        if (kind(here()/journal()) != Kind::Missing) return false;
        return running_version_allowed();
    }
    if (!unlock() || !lock(true)) return false;
    bool reopen=false,pending=false;
    if (!recover(&reopen,SF3_VERSION,&pending)) {
        if(!reopen&&kind(here()/journal())==Kind::Missing&&kind(here()/scratch(L"old"))==Kind::Missing&&
           kind(here()/committed())==Kind::Missing&&owned()) {
            Manifest m;std::wstring issue;if(validate_current(m,issue))return unlock()&&reacquire_normal_lock();
        }
        if(reopen) s.message=pending?kPendingReopen:kReopen;
        unlock();return false;
    }
    return unlock() && reacquire_normal_lock();
}
bool parse_handle(const char* arg,HANDLE& out) {
    std::string_view a(arg);
    uintptr_t v=0;
    auto [p,e]=std::from_chars(a.data(),a.data()+a.size(),v);
    if (e!=std::errc{} || p!=a.data()+a.size() || !v || v==(uintptr_t)INVALID_HANDLE_VALUE) return false;
    out=(HANDLE)v;
    DWORD flags=0;
    return GetHandleInformation(out,&flags) && (flags&HANDLE_FLAG_INHERIT);
}
bool handoff() {
    if (__argc != 5 || std::strcmp(__argv[1],"--update-handoff")) return false;
    HANDLE ph{},r{},go{};
    if (!parse_handle(__argv[2],ph) || !parse_handle(__argv[3],r) || !parse_handle(__argv[4],go) ||
        ph==r || ph==go || r==go || !GetProcessId(ph) || WaitForSingleObject(ph,0)!=WAIT_TIMEOUT) return false;
    wchar_t image[32768]; DWORD n=(DWORD)std::size(image);
    if (!QueryFullProcessImageNameW(ph,0,image,&n)) return false;
    fs::path parent_image(std::wstring(image,n));
    parent_image=actual_dir(parent_image.parent_path())/parent_image.filename();
    auto expected=here()/kExe, backup=here()/old(kExe);
    if (_wcsicmp(parent_image.c_str(),expected.c_str()) && _wcsicmp(parent_image.c_str(),backup.c_str())) return false;
    if (WaitForSingleObject(r,0)!=WAIT_TIMEOUT || WaitForSingleObject(go,0)!=WAIT_TIMEOUT) return false;
    Plan p;
    Inventory inv;
    if (!parse(p) || p.to.version!=SF3_VERSION || !all_after(p) || !scratch_inventory(&p,inv) || kind(here()/committed())!=Kind::Missing) return false;
    auto& s=session(); s.parent.reset(ph);s.ready.reset(r);s.proceed.reset(go);s.handoff=true;
    SetHandleInformation(ph,HANDLE_FLAG_INHERIT,0);SetHandleInformation(r,HANDLE_FLAG_INHERIT,0);SetHandleInformation(go,HANDLE_FLAG_INHERIT,0);
    return true;
}
struct Child {
    Handle process, ready, proceed, parent;
    bool abort() {
        if (!process) return true;
        if (WaitForSingleObject(process.h,0)==WAIT_TIMEOUT && !TerminateProcess(process.h,2)) return false;
        return WaitForSingleObject(process.h,10000)==WAIT_OBJECT_0;
    }
    bool start() {
        SECURITY_ATTRIBUTES sa{sizeof sa,nullptr,TRUE};
        ready.reset(CreateEventW(&sa,TRUE,FALSE,nullptr));proceed.reset(CreateEventW(&sa,TRUE,FALSE,nullptr));
        HANDLE h=nullptr;
        if (!ready || !proceed || !DuplicateHandle(GetCurrentProcess(),GetCurrentProcess(),GetCurrentProcess(),
             &h,SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,TRUE,0)) return false;
        parent.reset(h);
        HANDLE list[]={parent.h,ready.h,proceed.h};
        SIZE_T bytes=0;InitializeProcThreadAttributeList(nullptr,1,0,&bytes);
        if(!bytes) return false;
        std::vector<unsigned char> mem(bytes);
        auto attrs=reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(mem.data());
        if(!InitializeProcThreadAttributeList(attrs,1,0,&bytes)) return false;
        STARTUPINFOEXW si{};si.StartupInfo.cb=sizeof si;si.lpAttributeList=attrs;
        PROCESS_INFORMATION pi{};
        const auto exe=here()/kExe;
        std::wstring args=L"\""+exe.wstring()+L"\" --update-handoff "+
          std::to_wstring((uintptr_t)parent.h)+L" "+std::to_wstring((uintptr_t)ready.h)+L" "+std::to_wstring((uintptr_t)proceed.h);
        bool ok=UpdateProcThreadAttribute(attrs,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,list,sizeof list,nullptr,nullptr)&&
          CreateProcessW(exe.c_str(),args.data(),nullptr,nullptr,TRUE,EXTENDED_STARTUPINFO_PRESENT,nullptr,here().c_str(),&si.StartupInfo,&pi);
        DeleteProcThreadAttributeList(attrs);
        if(!ok) return false;
        CloseHandle(pi.hThread);process.reset(pi.hProcess);
        HANDLE waits[]={process.h,ready.h};
        return WaitForMultipleObjects(2,waits,FALSE,30000)==WAIT_OBJECT_0+1;
    }
};
#else
struct Child {};
#endif
}
#ifndef SF3_UPDATE_TEST
bool update_startup() try {
    auto& s=session();
    if (__argc>1 && !std::strcmp(__argv[1],"--update-handoff")) s.allowed=handoff();
    else s.allowed=acquire_normal();
    if(!s.allowed && s.message.empty()) s.message=L"SF3-PC-Origin: active installation or unfinished update; see the update recovery instructions.";
    return s.allowed;
} catch (...) {return false;}
bool update_startup_allowed(){return session().allowed;}
bool update_handoff_pending(){return session().handoff;}
const std::wstring& update_startup_message(){return session().message;}
bool update_ready() try {
    auto& s=session();
    if(!s.handoff) return s.allowed;
    HANDLE waits[]={s.parent.h,s.proceed.h};
    if(!SetEvent(s.ready.h)) return false;
    DWORD a=WaitForMultipleObjects(2,waits,FALSE,45000);
    if((a!=WAIT_OBJECT_0 && a!=WAIT_OBJECT_0+1) || WaitForSingleObject(s.proceed.h,0)!=WAIT_OBJECT_0) return false;
    // Parent death alone is not commit authorization. Exit the handoff child
    // without touching data; a later ordinary startup can recover the journal.
    // Release of the lock and exit of the exact parent precede normal activity.
    if(WaitForSingleObject(s.parent.h,30000)!=WAIT_OBJECT_0) return false;
    s.parent.reset();s.ready.reset();s.proceed.reset();s.handoff=false;
    return s.allowed=acquire_normal();
} catch (...) {return false;}
#else
bool update_begin(const std::function<void(const char*)>& hook,const char* running,const std::function<int(const char*)>& fault) try {cutpoint=hook;recovery_fault=fault;return recover(nullptr,running?running:SF3_VERSION);} catch (...) {return false;}
#endif

bool update_do(const UpdateWork& work,const Release& r,std::wstring& error) {
    error.clear();
#ifdef SF3_UPDATE_TEST
    cutpoint=work.cutpoint;recovery_fault={};
#endif
    auto fail=[&](const wchar_t* e){error=e;return false;};
    if (!update_release_allowed(r) || work.cancelled()) return fail(L"Invalid release or cancelled.");
#ifndef SF3_UPDATE_TEST
    if(!session().allowed || session().handoff || !session().held || session().exclusive || !unlock()) return fail(L"Installation is busy.");
    if(!lock(true)) {
        if(!reacquire_normal_lock()) session().allowed=false;
        return fail(!session().allowed&&!session().message.empty()?session().message.c_str():
                    L"Close the other game or launcher windows before updating.");
    }
    struct Guard {
        std::wstring& error;
        bool departing=false;
        ~Guard(){
            try {
                if(!departing && (!unlock() || !reacquire_normal_lock())) {
                    session().allowed=false;
                    if(!session().message.empty())error=session().message;
                }
            } catch (...) {session().allowed=false;}
        }
    } guard{error};
#endif
    bool owned=false, ready=false, committed_ok=false;
    Plan p;
    Child child;
    auto abort_child=[&](){
#ifdef SF3_UPDATE_TEST
        if (work.abort_started) work.abort_started();
        return true;
#else
        return child.abort();
#endif
    };
    auto restore=[&](){
        if (ready && !abort_child()) return false;
        if (!owned) return true;
        if (kind(here()/journal())==Kind::File) {Plan q;return parse(q)&&rollback(q)==RollbackOutcome::Complete;}
        return tidy();
    };
    auto stop=[&](const wchar_t* e){
        bool recovered=false;
        try {recovered=restore();}catch(...){}
        #ifndef SF3_UPDATE_TEST
        if (!recovered) session().allowed=false;
#endif
        if (work.committing) work.committing(false);
        return fail(recovered?e:L"Update interrupted; keep the backup and follow the recovery instructions.");
    };
    try {
        const auto admission=update_admission();
        if(!admission.allow) {
#ifndef SF3_UPDATE_TEST
            if(admission.block)session().allowed=false;
            if(admission.reopen)session().message=admission.pending?kPendingReopen:kReopen;
#else
            if(work.admission_refused)work.admission_refused(admission.block,admission.reopen);
#endif
            return fail(admission.reopen?(admission.pending?kPendingReopen:kReopen):L"Another, unsafe or unfinished update is present.");
        }
        std::wstring issue;
        if(!validate_current(p.from,issue)) {error=issue;return false;}
        if(!bootstrap_clear(p.from))return fail(L"Unknown or unsafe file in update bootstrap. Keep your files and use a clean package.");
        if(!CreateDirectoryW((here()/kDir).c_str(),nullptr)) return fail(L"Cannot create update directory.");
        bool marker_created=false;
        if(!put(marker(),kOwner,&marker_created)) {
            // This invocation exclusively created the directory. Clean only
            // our exclusively created marker and an otherwise empty directory.
            // Anything unknown is preserved for explicit recovery.
            if(marker_created) erase_file(marker());
            if(safe(kDir)) RemoveDirectoryW((here()/kDir).c_str());
            return fail(L"Cannot mark the new update directory; if retained, see recovery instructions.");
        }
        owned=true;
        fs::path zip=fs::path(kDir)/L"release.zip";
        FILE* f=_wfopen((here()/zip).c_str(),L"wbx");
        if(!f) return stop(L"Cannot create download.");
        Sha sha;uint64_t got=0;
        auto result=FetchResult::Failed;
        try {
            result=work.get(r.url,[&](const char* b,size_t n){
                if(work.cancelled() || n>r.size-got || std::fwrite(b,1,n,f)!=n || !sha.add(b,n)) return false;
                got+=n; if(work.progress) work.progress((int)(got*50/r.size));return true;
            });
        } catch (...) {}
        const bool written=!std::fflush(f)&&!_commit(_fileno(f)); const bool closed=!std::fclose(f);
        if(!written || !closed || result!=FetchResult::Ok || got!=r.size || _stricmp(sha.end().c_str(),r.sha256.c_str()))
            return stop(L"Download failed or did not match the release checksum.");
        // Validate the installed bootstrap again after download, before any
        // invocation of live Python. Nothing supplied by a new archive runs.
        Manifest check;
        if(!validate_current(check,issue)||check.raw!=p.from.raw||!bootstrap_clear(check))
            return stop(L"Installed package changed before extraction.");
        if(work.cancelled() || !work.unpack(here()/zip,here()/kDir/L"new") || work.cancelled()) return stop(L"Cancelled or invalid update package.");
        if(!read_manifest(fresh(kManifest),p.to)||p.to.version!=r.version||!make_plan(p))
            return stop(L"Invalid package manifest or path/layout change; use a fresh package.");
        Inventory inv;
        if(kind(here()/scratch(L"old"))!=Kind::Missing||kind(here()/journal())!=Kind::Missing||
           kind(here()/committed())!=Kind::Missing||!scratch_inventory(&p,inv,true))return stop(L"Unsafe or incomplete extracted update.");
        // Strict ownership: every old file is exactly its installed manifest
        // bytes and every new-only destination is absent, regardless of content.
        for(const auto& s:p.steps)if(!matches(s.name,s.before)||!safe(old(s.name))||!safe(fresh(s.name))){
            auto e=L"Managed file changed or unowned destination exists: "+s.name.generic_wstring()+L". Use a clean package.";
            return stop(e.c_str());
        }
        if(work.cancelled())return stop(L"Cancelled.");
        if(work.committing)work.committing(true);
        if(work.cancelled())return stop(L"Cancelled.");
        fs::path temp=scratch(L"swapping.new");
        if(!put(temp,p.bytes)||!move_new(temp,journal()))return stop(L"Cannot write update journal.");
        cut("journal");
        for(const auto& s:p.steps){
            if(!matches(s.name,s.before)||!safe(old(s.name))||!safe(fresh(s.name))||
               !matches(old(s.name),Proof{}))return stop(L"Installation changed during update.");
            if(!absent(s.after)&&!matches(fresh(s.name),s.after))return stop(L"Invalid staged file.");
            if(s.op=='S')continue;
            if(s.op=='N'){
                if(!move_new(fresh(s.name),s.name))return stop(L"Cannot install file.");
                cut("N");
            }else if(s.op=='D'){
                if(!move_new(s.name,old(s.name)))return stop(L"Cannot retire old managed file.");
                cut("D");
            }else {
                if(!parents(old(s.name)))return stop(L"Cannot create backup directory.");
#ifdef SF3_UPDATE_TEST
                if(work.partial_replace && work.partial_replace(s.name==kExe?"exe":s.name==kManifest?"manifest":"R")){
                    if(!move_new(s.name,old(s.name)))return stop(L"Cannot simulate partial replacement.");
                    cut("partial-replace");
                    return stop(L"Simulated partial replacement.");
                }
#endif
                if(!ReplaceFileW((here()/s.name).c_str(),(here()/fresh(s.name)).c_str(),
                    (here()/old(s.name)).c_str(),0,nullptr,nullptr))
                    return stop(L"Cannot replace file.");
                cut(s.name==kManifest?"manifest":s.name==kExe?"exe":"R");
            }
            if(!matches(s.name,s.after))return stop(L"Installed file did not verify.");
        }
        if(!all_after(p)) return stop(L"Installed files did not verify.");
        cut("before-ready");
#ifdef SF3_UPDATE_TEST
        ready=true;
        if(!work.started || !work.started()) return stop(L"New launcher did not start.");
#else
        ready=true;
        if(!child.start()) return stop(L"New launcher did not start.");
#endif
        cut("after-ready");
        Inventory final_inventory;
        if(!all_after(p)||!scratch_inventory(&p,final_inventory)||!finish_record(p)) return stop(L"Cannot finalize update journal.");
        committed_ok=true;
        cut("committed");
#ifdef SF3_UPDATE_TEST
        if(!tidy(&p)) return fail(L"Update committed; cleanup pending.");
#else
        // The exact new GUI waits while we release the lock and exit. It
        // finishes cleanup only after this process and mapped old EXE are gone.
        if(!unlock()) {session().allowed=false;return fail(L"Update committed; restart to finish.");}
        guard.departing=true;
        if(!SetEvent(child.proceed.h)) {session().allowed=false;return fail(L"Update committed; restart to finish.");}
#endif
        if(work.progress) work.progress(100);
        return true;
    }catch(...) {
        if(committed_ok) {
#ifndef SF3_UPDATE_TEST
            session().allowed=false;
#endif
            return fail(L"Update committed; restart to finish.");
        }
        return stop(L"Update failed.");
    }
}

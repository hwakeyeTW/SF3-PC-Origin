#include "slang_runtime_policy.h"
#include <cstdio>
#include <cwchar>
#include <initializer_list>
int main(){
    using D=SlangDependency;using F=SlangFailure;
    unsigned count=0;
    // Complete Cartesian matrix over direct evidence and expected failure classes.
    for(unsigned error: {126u,127u,193u,1114u,5u,0u}) {
        for(D crt:{D::Unknown,D::Present,D::Missing,D::Old})
            for(D compiler:{D::Unknown,D::Present,D::Missing,D::Old}) {
                F expected=F::Loader;
                if(error==126&&crt==D::Missing&&compiler==D::Present)expected=F::RuntimeMissing;
                if((error==126||error==127)&&crt==D::Old&&compiler==D::Present)expected=F::RuntimeOld;
                if(error==126&&crt==D::Present&&compiler==D::Missing)expected=F::CompilerMissing;
                if(slang_classify_loader(error,crt,compiler)!=expected)return 1;
                ++count;
            }
    }
    for(F reason:{F::None,F::General,F::Package,F::ModuleIdentity,F::RuntimeMissing,F::RuntimeOld,F::CompilerMissing,F::Loader,F::Abi}){
        if(slang_runtime_help(reason)!=(reason==F::RuntimeMissing||reason==F::RuntimeOld))return 2;
        ++count;
    }
    if(std::wcscmp(kSlangRuntimeDownload,L"https://aka.ms/vc14/vc_redist.x64.exe"))return 3;
    if(kSlangMinimumRuntime!=((14ull<<48)|(44ull<<32)|(35207ull<<16)))return 4;
    std::printf("PASS %u classifier/copy eligibility and two fixed contracts (no OS changes)\n",count+2);return 0;
}

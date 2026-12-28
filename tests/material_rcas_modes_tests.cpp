// CPU-only fixed selector, stage scheduling, actual AMD RCAS constants and cache key contract.
#include "../runtime/gpu/material2d_core.h"
#include <algorithm>
#include <cassert>
#include <bit>
#include <cmath>
#include <cstdio>
#define A_CPU 1
#include "../third_party/fidelityfx-fsr1/ffx_a.h"
#include "../third_party/fidelityfx-fsr1/ffx_fsr1.h"

int main() {
    namespace m=material_filter;
    static_assert(m::Original==0 && m::Scale2x==1 && m::Mmpx==2 && m::Easu==3 &&
                  m::RcasWeak==4 && m::RcasMedium==5 && m::RcasStrong==6 && m::Count==7);
    int checks=0; auto check=[&](bool b) { assert(b); ++checks; };
    for(int mode=-1;mode<=7;++mode) {
        check(m::active(mode)==(mode>=1&&mode<=6));
        for(int factor:{2,4}) {
            check(m::sharpen_stage(mode,factor,2)==(mode>=4&&mode<=6&&factor==2));
            check(m::sharpen_stage(mode,factor,4)==(mode>=4&&mode<=6&&factor==4));
        }
    }
    const float stops[]={1.0f,0.5f,0.2f};
    const float weights[]={0.5f,0.70710678f,0.87055056f};
    for(int i=0;i<3;++i) {
        check(m::rcas_stop(i+4)==stops[i]);
        uint32_t c[4]={}; FsrRcasCon(c,m::rcas_stop(i+4));
        check(std::abs(std::bit_cast<float>(c[0])-weights[i])<0.000001f);
        check(c[2]==0&&c[3]==0);
    }
    Vdp1Shape s{};s.size=8|(8u<<16);s.mode=5<<3;
    std::vector<uint8_t> v(0x80000);
    for(size_t i=0;i<64;++i){v[2*i]=0x80;v[2*i+1]=0x1f;}
    material2d::Key keys[7][2];
    for(int mode=-1;mode<=7;++mode)for(int j=0;j<2;++j){
        material2d::Key k;
        check(material2d::make_key(s,v,mode,2<<j,k)==m::active(mode));
        if(!m::active(mode)) continue;
        check(k.algorithm==unsigned(mode)&&k.factor==(2u<<j));
        material2d::Pixels p;
        check(material2d::decode(k,p)&&p.size()==64&&p.front()==0xff0000f8);
        for(int prior=1;prior<mode;++prior){
            check(!(keys[prior][j]==k));
            check(material2d::hash(keys[prior][j])!=material2d::hash(k));
        }
        if(j){check(!(keys[mode][0]==k));check(material2d::hash(keys[mode][0])!=material2d::hash(k));}
        keys[mode][j]=std::move(k);
    }
    std::printf("Material RCAS modes/keys/AMD constants PASS %d\n",checks);
}

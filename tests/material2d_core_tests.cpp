// Synthetic material-core tests; contains no game bytes or game fingerprints.
#include "../runtime/gpu/material2d_core.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <set>
using namespace material2d;
static uint64_t fnv(const Pixels& p) {
    uint64_t h=14695981039346656037ull;
    for(auto v:p)for(int i=0;i<4;++i)h=(h^uint8_t(v>>(8*i)))*1099511628211ull;
    return h;
}
static Vdp1Shape sprite(uint32_t format=5) {
    Vdp1Shape s{};s.size=8|(2u<<16);s.mode=format<<3;s.tex=0x2000;
    s.a[0]=s.d[0]=0;s.b[0]=s.c[0]=7;s.a[1]=s.b[1]=0;s.c[1]=s.d[1]=1;
    return s;
}
int main() {
    int checks=0;auto test=[&](bool ok){assert(ok);++checks;};
    auto s=sprite();test(eligible(s,2));test(!eligible(s,1));
    auto q=s;q.mode|=1u<<16;test(eligible(q,2));q.c[0]--;test(!eligible(q,2));
    for(auto bit:{1u<<23,1u<<26,1u<<27,1u<<28,1u<<15,1u<<12,1u<<8,1u,2u,4u}) {
        q=s;q.mode|=bit;test(!eligible(q,2));
    }
    for(unsigned kind:{2,3,4}){q=s;q.mode|=kind<<16;test(!eligible(q,2));}
    q=s;q.size=0;test(!eligible(q,2));
    q=s;q.mode=6<<3;test(!eligible(q,2));
    std::vector<uint8_t> v(0x80000);
    auto write=[&](uint32_t a,uint16_t x){v[a&0x7ffff]=uint8_t(x>>8);v[(a+1)&0x7ffff]=uint8_t(x);};
    constexpr uint32_t red=0xff0000f8,green=0xff00f800,blue=0xfff80000;
    std::array<uint16_t,16> words{0x801f,0,0x7fff,0x83e0,0x7fff,0xfc00,0x801f,0xfc00,0xfc00,0x801f,0x83e0,0xfc00,0x801f,0x83e0,0xfc00,0x801f};
    s.mode|=1<<22;
    for(size_t i=0;i<words.size();++i)write(s.tex+uint32_t(i*2),words[i]);
    Key key;Pixels p;test(make_key(s,v,1,2,key));test(decode(key,p));
    test(p.size()==16&&p[0]==red&&p[1]==0&&p[2]==0&&p[3]==green&&p[4]==0&&p[5]==0&&p[6]==0&&p[7]==0&&p[8]==blue);
    q=s;q.mode|=1u<<20;Key flip;test(make_key(q,v,1,2,flip)&&decode(flip,p));
    test(p[0]==blue&&p[1]==red&&p[2]==blue&&p[3]==0&&p[4]==green&&p[5]==0&&p[6]==0&&p[7]==0);
    q=s;q.mode|=1u<<21;test(make_key(q,v,1,2,flip)&&decode(flip,p)&&p[0]==blue&&p[8]==red);
    q=s;q.mode|=0x80;test(make_key(q,v,1,2,flip)&&!decode(flip,p)); // ECD draws non-direct stop code
    q=s;q.mode|=0x40;test(make_key(q,v,1,2,flip)&&!decode(flip,p)); // SPD draws zero non-direct word
    q=s;q.tex=0x7fff8;
    for(size_t i=0;i<words.size();++i)write(q.tex+uint32_t(i*2),words[i]);
    Key alias;test(make_key(q,v,1,2,alias)&&alias==key&&hash(alias)==hash(key)); // byte identity, address-free, wrap exact
    write(q.tex,0xfc00);test(make_key(q,v,1,2,alias)&&!(alias==key));
    q=s;test(make_key(q,v,2,2,alias)&&!(alias==key));test(make_key(q,v,1,4,alias)&&!(alias==key));
    // LUT may resolve direct RGB; unused non-direct entries do not matter.
    q=sprite(1);q.colour=0x500; q.mode|=0x40|0x80;
    for(unsigned i=0;i<8;++i)v[q.tex+i]=0x12;
    write(q.colour*8+2,0x801f);write(q.colour*8+4,0x83e0);
    Key lut;test(make_key(q,v,1,2,lut)&&decode(lut,p)&&p[0]==red&&p[1]==green);
    write(q.colour*8+4,0x0020);test(make_key(q,v,1,2,alias)&&!(alias==lut)&&!decode(alias,p));
    // Actual MSB banked tokens allowed, low bank bits not part of key.
    q=sprite(4);q.colour=0x8000;for(unsigned i=0;i<16;++i)v[q.tex+i]=31;
    test(make_key(q,v,1,2,key)&&decode(key,p)&&p[0]==red);
    q.colour=0x8003;test(make_key(q,v,1,2,alias)&&alias==key);
    q.colour=0x0000;test(!eligible(q,2));
    // Palette/MMPX parity goldens independently generated from the prior
    // reviewed NumPy Listings 3-4 implementation on this synthetic pattern.
    constexpr uint32_t pal[]={0,0xff102030,0xff4080a0,0xffd0e0f0,0xff40a020,0xff203050};
    Pixels pat(19*17);for(int y=0;y<17;++y)for(int x=0;x<19;++x)pat[y*19+x]=pal[(x+y)%7?((x/3)+(y/2)+(x*y)%3)%6:(x+y)%6];
    auto ep=scale2x(pat,19,17),mp=mmpx(pat,19,17);
    test(fnv(ep)==0x6a8ba92433891865ull);test(fnv(scale2x(ep,38,34))==0x1a4b1269d958cae5ull);
    test(fnv(mp)==0x4abe7613301e7198ull);test(fnv(mmpx(mp,38,34))==0x650153175e20f8a5ull);
    std::set<uint32_t> src(std::begin(pal),std::end(pal));
    for(auto* o:{&ep,&mp})test(std::all_of(o->begin(),o->end(),[&](auto c){return src.contains(c);}));
    Pixels ext{red,0,0,0,0,blue};test(extend_opaque(ext,3,2));
    test(ext[0]==red&&ext[5]==blue&&std::all_of(ext.begin(),ext.end(),[](auto c){return c==red||c==blue;}));
    Pixels none(6);test(!extend_opaque(none,3,2));
    Shelf sh;Rect a,b,c;test(sh.reserve(kAtlas/2,kAtlas/2,a)&&sh.reserve(kAtlas/2,kAtlas/2,b));
    test(a.x==0&&b.x==kAtlas/2&&a.y==b.y&&sh.reserve(kAtlas,kAtlas/2,c)&&c.y==kAtlas/2);
    auto saved=sh;test(!sh.reserve(1,1,c)&&sh.x==saved.x&&sh.y==saved.y&&sh.row==saved.row);
    test(!sh.reserve(kAtlas+1,16,c));sh={};test(sh.reserve(64,64,c)&&c.x==0&&c.y==0);
    std::printf("Material 2D core checks PASS %d\n",checks);
}

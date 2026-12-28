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
    q.colour=0x0000;test(eligible(q,2)&&!make_key(q,v,1,2,alias)); // requires stable VDP2 context
    // Synthetic 256-bank sprite RGB555 CRAM mode1, with homogeneous active colour calc.
    std::vector<uint32_t> regs(256*72);std::vector<uint8_t> cram(4096);
    auto set_line=[&](int line,int off,uint16_t val){
        auto& word=regs[size_t(line)*72+(off>>2)];
        word=(off&2)?(word&0xffff0000u)|val:(word&0x0000ffffu)|(uint32_t(val)<<16);
    };
    auto setreg=[&](int off,uint16_t val){for(int line=0;line<256;++line)set_line(line,off,val);};
    auto setpal=[&](unsigned at,uint16_t val){cram[at]=uint8_t(val>>8);cram[at+1]=uint8_t(val);};
    setreg(0x00,0x8000);setreg(0x0e,0x1000);setreg(0xe0,0x3020);setreg(0xe6,0x40);setreg(0xec,0x40);
    setreg(0xf0,4);setreg(0x100,7);
    setpal(2050,0x801f);setpal(2052,0x83e0);setpal(2,0xfc00);
    auto ctx=palette_context(regs,cram,240,true);test(ctx.valid);
    IndexedColor decoded;test(indexed_color(ctx,1,decoded)&&decoded.rgba==red&&decoded.priority==4&&decoded.ratio==7&&decoded.calc);
    test(!indexed_color(ctx,0,decoded)&&!indexed_color(ctx,2046,decoded)&&!indexed_color(ctx,0x8001,decoded));
    for(unsigned j=0;j<16;++j)v[q.tex+j]=uint8_t(1+j%2);
    Key index;test(make_key(q,v,1,2,index,&ctx)&&index.palette.valid&&decode(index,p)&&p[0]==red&&p[1]==green);
    unsigned physical=0;
    test(indexed_color(ctx,1,decoded,&physical)&&physical==1025);
    test(index.dependencies.count()==2&&index.dependencies[1025]&&index.dependencies[1026]);
    // An unrelated physical word changes the full snapshot, but neither
    // colour key nor live indexed dependencies. Exact referenced value still matters.
    setpal(2054,0x8755);auto other=palette_context(regs,cram,240,true);
    test(other!=ctx&&make_key(q,v,1,2,alias,&other)&&alias==index&&hash(alias)==hash(index));
    test(!dependencies_changed(ctx,other,index.dependencies)&&decode(alias,p)&&p[0]==red&&p[1]==green);
    test(dependencies_changed(ctx,{},index.dependencies)&&!dependencies_changed(ctx,{},PaletteDependencies{}));
    auto semantic=ctx;semantic.regs[6]^=1;test(dependencies_changed(ctx,semantic,index.dependencies));
    setpal(2054,0);

    // The same source bytes and same source address must not hit stale colours.
    setpal(2050,0xfc00);auto changed=palette_context(regs,cram,240,true);
    test(changed.valid&&changed!=ctx&&make_key(q,v,1,2,alias,&changed)&&!(alias==index)&&hash(alias)!=hash(index)&&decode(alias,p)&&p[0]==blue);
    test(dependencies_changed(ctx,changed,index.dependencies));
    setpal(2050,0x801f);
    auto changed_cram=palette_context(regs,cram,240,true);test(changed_cram==ctx);
    // Palette MSB changes calc under CS3; mixed calc cannot pass.
    setpal(2052,0x03e0);auto mixed=palette_context(regs,cram,240,true);
    test(make_key(q,v,1,2,alias,&mixed)&&!decode(alias,p));setpal(2052,0x83e0);
    // Mode0 aliases high palette bank addresses; mode1 preserves the high bit.
    setreg(0x0e,0);auto mode0=palette_context(regs,cram,240,true);
    test(mode0.valid&&indexed_color(mode0,1,decoded)&&decoded.rgba==blue);
    test(make_key(q,v,1,2,alias,&mode0)&&alias.dependencies.count()==2&&alias.dependencies[1]&&alias.dependencies[2]&&!alias.dependencies[1025]);
    setreg(0x0e,0x2000);test(!palette_context(regs,cram,240,true).valid);setreg(0x0e,0x1000);
    test(!palette_context(regs,cram,240,false).valid);
    // Only sampled source tokens count: second end-code and flip order
    // discard different tokens without inventing palette references.
    for(unsigned k=3;k<=5;++k)setpal(2048+2*k,0xfc00);
    auto endsctx=palette_context(regs,cram,240,true);
    const uint8_t code[]{1,0,255,2,255,3,4,5,1,1,1,1,1,1,1,1};
    std::copy(std::begin(code),std::end(code),v.begin()+q.tex);
    auto e=q;e.mode|=1u<<22;
    test(make_key(e,v,1,2,alias,&endsctx)&&decode(alias,p)&&alias.dependencies.count()==2&&alias.dependencies[1025]&&alias.dependencies[1026]);
    e.mode|=1u<<20;test(make_key(e,v,1,2,alias,&endsctx)&&decode(alias,p)&&alias.dependencies.count()==5&&alias.dependencies[1029]);
    for(unsigned j=0;j<16;++j)v[q.tex+j]=uint8_t(1+j%2);
    for(unsigned k=3;k<=5;++k)setpal(2048+2*k,0);

    for(int off:{0x00,0x0e,0xe0,0xe2,0xe6,0xec,0xf0,0xf2,0xf4,0xf6,0x100,0x102,0x104,0x106}){
        uint32_t oldword=regs[239*72+(off>>2)];uint16_t oldreg=uint16_t((off&2)?oldword:oldword>>16);
        set_line(239,off,oldreg^1);
        test(!palette_context(regs,cram,240,true).valid);
        set_line(239,off,oldreg);
    }
    // Unrelated display layer change does not invalidate the palette context.
    set_line(239,0x20,1);test(palette_context(regs,cram,240,true)==ctx);set_line(239,0x20,0);
    setreg(0xf0,0);auto zero=palette_context(regs,cram,240,true);test(!indexed_color(zero,1,decoded));
    setreg(0xf0,4);setreg(0xe0,2);auto flag=palette_context(regs,cram,240,true);test(!indexed_color(flag,0x8001,decoded));
    // Type8 puts priority in raw bit7. Distinct ranks within one art texture
    // reject rather than filter across semantic priority boundaries.
    setreg(0xe0,0x3008);setreg(0xf0,0x0304);auto mixed_rank=palette_context(regs,cram,240,true);
    v[q.tex]=1;v[q.tex+1]=129;test(make_key(q,v,1,2,alias,&mixed_rank)&&!decode(alias,p));
    // Type9 puts colour-calc ratio in raw bit6. Distinct ratios reject too.
    setreg(0xe0,0x3009);setreg(0xf0,4);setreg(0x100,0x0907);auto mixed_ratio=palette_context(regs,cram,240,true);
    v[q.tex]=1;v[q.tex+1]=65;test(make_key(q,v,1,2,alias,&mixed_ratio)&&!decode(alias,p));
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
    // Ordinary NBG0 across two tiles: compare decoded pixels, alpha, palette, page and flips.
    std::fill(regs.begin(),regs.end(),0);std::fill(v.begin(),v.end(),0);std::fill(cram.begin(),cram.end(),0);
    setreg(0,0x8010);setreg(0x0e,0x1000);setreg(0x20,1);setreg(0x28,0x10);setreg(0x30,0x8000);
    setreg(0x40,2);setreg(0x78,1);setreg(0x7c,1);setreg(0xe4,4);
    write(0x4000,2);write(0x4002,4);v[64+6]=1;v[64+7]=2;v[128]=2;v[129]=1;
    setpal(2050,0x801f);setpal(2052,0x83e0);
    auto fg=[&](){return foreground(regs,v,cram,16,8,p);};
    test(fg()&&p.size()==128&&p[5]==0&&p[6]==red&&p[7]==green&&p[8]==green&&p[9]==red&&p[10]==0);
    setpal(2052,0xfc00);test(fg()&&p[7]==blue&&p[8]==blue);
    write(0x4000,0x0402);test(fg()&&p[0]==blue&&p[1]==red);
    write(0x4000,0x0802);test(fg()&&p[112+7]==blue);
    write(0x4000,0x0c02);test(fg()&&p[112]==blue);
    setreg(0x30,0xc000);write(0x4000,2);test(fg()&&p[7]==blue);
    for(const auto& [reg,initial,invalid]:std::vector<std::array<int,3>>{
        {0,0x8010,0x8050},{0xe,0x1000,0x2000},{0x20,1,0x101},{0x20,1,0x21},{0x22,0,1},
        {0x28,0x10,0x12},{0x28,0x10,0x11},{0x30,0xc000,0},{0x70,0,1},{0x76,0,0x100},
        {0x78,1,2},{0x9a,0,1},{0xea,0,1},{0xee,0,2}}){
        setreg(reg,invalid);test(!fg());setreg(reg,initial);
    }
    set_line(7,0xe4,0);test(!fg());set_line(7,0xe4,4);test(fg());
    // Priority/window/color offset stay in normal composition and are NOT source colour.
    set_line(7,0xd0,0xc);set_line(7,0xf8,5);set_line(7,0x110,1);test(fg());
    std::fill(v.begin()+64,v.begin()+192,1);test(!fg()); // opaque plane
    std::fill(v.begin()+64,v.begin()+192,0);test(!fg()); // empty plane

    std::printf("Material 2D core checks PASS %d\n",checks);
}

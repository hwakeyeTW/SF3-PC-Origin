// CPU source decode and colour-selection implementations for the material cache.
// MMPX: Morgan McGuire and Mara Gagiu, JCGT 10(2), Listings 3--4.
// Derived from the prior reviewed NumPy expression of the published rules;
// MIT notice: third_party/mmpx/LICENSE.txt. Scale2x independently expressed from
// Andrea Mazzoleni's published four-neighbour specification.
#include "material2d_core.h"
#include <algorithm>
#include <array>
#include <cassert>

namespace material2d {
static constexpr std::array<uint16_t,14> palette_regs={0x00,0x0E,0xE0,0xE2,0xE6,0xEC,0xF0,0xF2,0xF4,0xF6,0x100,0x102,0x104,0x106};
PaletteContext palette_context(const std::vector<uint32_t>& lines,const std::vector<uint8_t>& cram,int height,bool enabled) {
    PaletteContext c;
    if(!enabled||height<1||height>512||cram.size()!=4096||lines.size()<72)return {};
    auto R=[&](int y,uint16_t off){uint32_t v=lines[size_t(y)*72+(off>>2)];return uint16_t((off&2)?v:v>>16);};
    int per_line=(R(0,0)>>6&3)==3?2:1;
    const int n=(height+per_line-1)/per_line;
    if(n>256||lines.size()<size_t(n)*72)return {};
    for(size_t i=0;i<palette_regs.size();++i){
        uint16_t off=palette_regs[i],v=R(0,off);
        c.regs[i]=v;
        for(int y=1;y<n;++y)if(R(y,off)!=v)return {};
    }
    // This narrow sprite-bank route is for RGB555 C-RAM modes 0 and 1.
    if((c.regs[1]>>12&3)>=2)return {};
    c.cram=cram;c.valid=true;return c;
}
bool dependencies_changed(const PaletteContext& old,const PaletteContext& next,const PaletteDependencies& deps) {
    if(deps.none())return false;
    if(!old.valid||!next.valid||old.regs!=next.regs||old.cram.size()!=4096||next.cram.size()!=4096)return true;
    if(old.cram==next.cram)return false;
    for(unsigned i=0;i<2048;++i)if(deps[i]&&(old.cram[2*i]!=next.cram[2*i]||old.cram[2*i+1]!=next.cram[2*i+1]))return true;
    return false;
}
static bool reduce_palette(Key&);
uint64_t hash(const Key& k) {
    uint64_t h = 14695981039346656037ull;
    auto byte=[&](uint8_t b){h=(h^b)*1099511628211ull;};
    for(uint32_t v:{k.size,k.mode,k.bank,k.algorithm,k.factor}) for(int i=0;i<4;++i) byte(uint8_t(v>>(i*8)));
    for(auto b:k.raw) byte(b);
    for(auto b:k.lut) byte(b);
    byte(uint8_t(k.palette.valid));
    if(k.palette.valid){for(auto v:k.palette.regs){byte(uint8_t(v));byte(uint8_t(v>>8));}for(auto b:k.palette.cram)byte(b);}
    return h;
}
bool eligible(const Vdp1Shape& s, int scale) {
    unsigned kind=s.mode>>16&15, format=s.mode>>3&7;
    bool upright=s.a[0]==s.d[0] && s.b[0]==s.c[0] && s.a[1]==s.b[1] && s.c[1]==s.d[1];
    if (scale<2 || (kind!=0 && !(kind==1 && upright)) || format>5 ||
        !(s.size&0xFFFF) || !(s.size>>16)) return false;
    // Exclude water, translated glyph, legacy 3D, MSB-only, HSS, mesh,
    // VDP1 mix and Gouraud. Unknown semantic UI art is not a separate class.
    if(s.mode&((1u<<23)|(1u<<26)|(3u<<27)|0x9107u)) return false;
    // Format4 may use the explicitly validated indexed sprite-bank route.
    // Other banked formats are still direct-only in this release.
    if(format!=1 && format!=4 && format!=5 && !(s.colour&0x8000)) return false;
    return true;
}
bool make_key(const Vdp1Shape& s,const std::vector<uint8_t>& vram,int algorithm,int factor,Key& k,const PaletteContext* palette) {
    if(!eligible(s,factor) || vram.size()!=0x80000 || !material_filter::active(algorithm) || (factor!=2&&factor!=4)) return false;
    unsigned w=s.size&0xFFFF,h=s.size>>16,format=s.mode>>3&7;
    if(w>504||h>255||w*factor>kAtlas||h*factor>kAtlas) return false;
    k={};k.size=s.size;k.mode=s.mode&0x0070FFFFu;k.algorithm=algorithm;k.factor=factor;
    size_t n=size_t(w)*h;
    n=format<2?(n+1)/2:format<5?n:n*2;
    k.raw.resize(n);
    for(size_t i=0;i<n;++i) k.raw[i]=vram[(s.tex+i)&0x7FFFF];
    if(format==1) {
        k.lut.resize(32);
        for(size_t i=0;i<32;++i) k.lut[i]=vram[((size_t)s.colour*8+i)&0x7FFFF];
    } else if(format==0) k.bank=s.colour&0xFFF0;
    else if(format==2) k.bank=s.colour&0xFFC0;
    else if(format==3) k.bank=s.colour&0xFF80;
    else if(format==4) {
        k.bank=s.colour&0xFF00;
        if(!(k.bank&0x8000)) {
            if(!palette||!palette->valid)return false;
            k.palette=*palette;
            // Canonicalize actually sampled words without weakening decode.
            // Unresolvable tokens retain the full snapshot and fail decode;
            // homogeneous composition semantics are still checked in decode.
            reduce_palette(k);
        }
    }
    return true;
}
static uint32_t rgb(uint16_t c) {
    return 0xff000000u | ((c&31)<<3) | ((c>>5&31)<<11) | ((c>>10&31)<<19);
}
bool foreground(const std::vector<uint32_t>& lines,const std::vector<uint8_t>& vram,
                const std::vector<uint8_t>& cram,int w,int h,Pixels& out) {
    if(w<=0||w>352||h<=0||h>256||vram.size()!=0x80000||cram.size()!=4096||
       lines.size()<size_t(h)*72)return false;
    auto R=[&](int y,unsigned o){unsigned v=lines[size_t(y)*72+(o>>2)];return (o&2?v:v>>16)&65535;};
    // These masks describe only source geometry, colour lookup and native resolution.
    // Windows, priority and mix remain the compositor's raw-dot decisions.
    struct Reg { unsigned o,mask; };
    constexpr Reg regs[]={{0,0x80c7},{0xe,0x3000},{0x20,0x121},{0x22,1},{0x28,0x7f},
        {0x30,0xffff},{0x3a,3},{0x3c,7},{0x40,63},{0x70,0x7ff},{0x72,0xff00},
        {0x74,0x7ff},{0x76,0xff00},{0x78,7},{0x7a,0xff00},{0x7c,7},{0x7e,0xff00},
        {0x9a,15},{0xe4,7},{0xea,3},{0xee,3}};
    const auto v=[&](unsigned o){return R(0,o);};
    if(!(v(0)&0x8000)||(v(0)&0xc6)||(v(0xe)&0x2000)||(v(0x20)&0x121)!=1||
       (v(0x22)&1)||(v(0x28)&0x7f)!=0x10||!(v(0x30)&0x8000)||(v(0x9a)&15)||
       ((v(0x70)|v(0x74))&0x7ff)||((v(0x72)|v(0x76)|v(0x7a)|v(0x7e))&0xff00)||
       (v(0x78)&7)!=1||(v(0x7c)&7)!=1||((v(0xea)|v(0xee))&3))return false;
    for(auto r:regs){unsigned a=v(r.o)&r.mask;
        for(int y=1;y<h;++y)if((R(y,r.o)&r.mask)!=a)return false;}
    const unsigned pnc=v(0x30),sup=pnc&31,ram=(v(0xe)>>12)&3;
    const bool wide=(pnc&0x4000)!=0;
    // Stationary unit mapping, native area fits in the first 512x512 map page.
    const unsigned page=(((v(0x3c)&7)<<6 | (v(0x40)&63))&~(v(0x3a)&3))*8192;
    unsigned pal[2048];for(unsigned i=0;i<2048;++i){
        unsigned n=(i&1023)+(ram==1?(i&1024):0),v=cram[n*2]<<8|cram[n*2+1];pal[i]=rgb(v);}
    const unsigned offset=(v(0xe4)&7)<<8;unsigned filled=0;out.resize(size_t(w)*h);
    for(int y=0;y<h;++y)for(int bx=0;bx<w;bx+=8){
        unsigned a=(page+unsigned(((y>>3)*64+(bx>>3))*2))&0x7fffe;
        unsigned n=vram[a]<<8|vram[a+1];
        unsigned base=(wide?((sup&28)<<10)|(n&0xfff):(sup<<10)|(n&0x3ff))*32;
        base+=unsigned(!wide&&(n&0x800)?7-(y&7):y&7)*8;
        unsigned bank=offset+((n>>12&7)<<8);
        for(int j=0;j<8 && bx+j<w;++j) {
            unsigned ix=vram[(base+unsigned(!wide&&(n&0x400)?7-j:j))&0x7ffff];
            out[size_t(y)*w+bx+j]=ix?pal[(bank+ix)&2047]:0;
            filled+=ix!=0;
        }
    }
    // Do not apply this foreground route to an opaque normal background or a blank plane.
    return filled && filled<out.size();
}
bool indexed_color(const PaletteContext& c,uint16_t token,IndexedColor& result,unsigned* physical_word) {
    if(!c.valid||c.cram.size()!=4096)return false;
    const unsigned mode=c.regs[1]>>12&3,spctl=c.regs[2],type=spctl&15;
    if(mode>=2||((spctl>>5&1)&&(token&0x8000)&&type<8))return false; // direct is not indexed
    static constexpr int pri_at[16]={14,13,14,13,13,12,12,12,7,7,6,0,7,7,6,0};
    static constexpr int pri_n [16]={2,3,1,2,2,3,3,3,1,1,2,0,1,1,2,0};
    static constexpr int cc_at [16]={11,11,11,11,10,11,10,9,0,6,0,6,0,6,0,6};
    static constexpr int cc_n  [16]={3,2,3,2,3,1,2,3,0,1,0,2,0,1,0,2};
    static constexpr int dc_n  [16]={11,11,11,11,10,11,10,9,7,6,6,6,8,8,8,8};
    auto mask=[](int n){return (1u<<n)-1;};
    unsigned dc=token&mask(dc_n[type]),pi=token>>pri_at[type]&mask(pri_n[type]),ci=token>>cc_at[type]&mask(cc_n[type]);
    bool flag=type>=2&&type<8&&(token&0x8000);
    unsigned pri=c.regs[6+(pi>>1)]>>((pi&1)*8)&7;
    if(!dc||dc==mask(dc_n[type])-1||flag||!pri)return false;
    unsigned ix=((c.regs[4]>>4&7)<<8)+dc;
    unsigned at=(ix&0x3ff)*2+(mode==1?(ix&0x400)*2:0);
    uint16_t pal=uint16_t(c.cram[at]<<8|c.cram[at+1]);
    unsigned cn=spctl>>8&7,cs=spctl>>12&3;
    bool calc=(c.regs[5]>>6&1)&&(cs==0?pri<=cn:cs==1?pri==cn:cs==2?pri>=cn:bool(pal>>15));
    unsigned ratio=c.regs[10+(ci>>1)]>>((ci&1)*8)&31;
    result={rgb(pal),uint8_t(pri),uint8_t(ratio),calc};
    if(physical_word)*physical_word=at/2;
    return true;
}
// The same raw-centre traversal serves exact palette dependencies and colour
// decode. In particular, SPD, ECD, second end-code and flip semantics must not
// disagree: FSR may sample any valid decoded source dot in its footprint.
static bool valid_source(const Key& k) {
    unsigned w=k.w(),h=k.h(),fmt=k.mode>>3&7;size_t n=size_t(w)*h;
    return w&&h&&w<=504&&h<=255&&fmt<=5&&k.raw.size()==(fmt<2?(n+1)/2:fmt<5?n:n*2)&&
        (fmt!=1||k.lut.size()==32)&&(!k.palette.valid||(fmt==4&&!(k.bank&0x8000)));
}
template<class Fn> static bool visit_texels(const Key& k,Fn&& visit) {
    if(!valid_source(k))return false;
    unsigned w=k.w(),h=k.h(),fmt=k.mode>>3&7;
    bool flipx=k.mode>>20&1,flipy=k.mode>>21&1,spd=k.mode>>6&1,ecd=k.mode>>7&1,ends=k.mode>>22&1;
    unsigned stop=fmt<2?15:fmt<5?255:0x7fff;
    bool any=false;
    for(unsigned y=0;y<h;++y) {
        unsigned sy=flipy?h-1-y:y,seen=0;
        for(unsigned x=0;x<w;++x) {
            unsigned sx=flipx?w-1-x:x;size_t i=size_t(sy)*w+sx;
            unsigned v=fmt<2?(k.raw[i>>1]>>(i&1?0:4))&15:fmt<5?k.raw[i]:(k.raw[i*2]<<8)|k.raw[i*2+1];
            if(!spd&&!v)continue;
            if(!ecd&&v==stop){++seen;continue;}
            if(!ecd&&ends&&seen>=2)continue;
            uint16_t c=uint16_t(v);
            switch(fmt) {
                case 0:c=uint16_t(k.bank|v);break;
                case 1:c=uint16_t(k.lut[v*2]<<8|k.lut[v*2+1]);break;
                case 2:c=uint16_t(k.bank|(v&63));break;
                case 3:c=uint16_t(k.bank|(v&127));break;
                case 4:c=uint16_t(k.bank|v);break;
            }
            if(!visit(size_t(y)*w+x,c))return false;
            any=true;
        }
    }
    return any;
}
static bool reduce_palette(Key& k) {
    // Format4's bank is fixed and index is one byte, hence only 256 distinct
    // tokens ever need validation. Keep full snapshot if decode is unsupported.
    PaletteDependencies deps;
    std::bitset<256> seen;
    if(!visit_texels(k,[&](size_t,uint16_t token){
        if(seen[token&255])return true;
        IndexedColor color;unsigned word=0;
        if(!indexed_color(k.palette,token,color,&word))return false;
        seen.set(token&255);deps.set(word);return true;
    }))return false;
    k.dependencies=deps;
    for(unsigned i=0;i<2048;++i)if(!deps[i])k.palette.cram[2*i]=k.palette.cram[2*i+1]=0;
    return true;
}
bool decode(const Key& k,Pixels& out) {
    if(!valid_source(k))return false;
    out.assign(size_t(k.w())*k.h(),0);
    IndexedColor first;bool any=false;
    const bool ok=visit_texels(k,[&](size_t at,uint16_t c){
        uint32_t rgba=0;
        if(k.palette.valid) {
            IndexedColor indexed;
            if(!indexed_color(k.palette,c,indexed)||
               (any&&(first.priority!=indexed.priority||first.ratio!=indexed.ratio||first.calc!=indexed.calc)))return false;
            if(!any)first=indexed;
            rgba=indexed.rgba;
        } else {
            // Never treat an unresolved indexed priority token as RGB.
            if(!(c&0x8000))return false;
            rgba=rgb(c);
        }
        out[at]=rgba;any=true;return true;
    });
    if(!ok)out.clear();
    return ok;
}
static uint32_t pixel(const Pixels& p,int w,int h,int x,int y) {
    return p[size_t(std::clamp(y,0,h-1))*w+std::clamp(x,0,w-1)];
}
static void store(Pixels& o,int w,int x,int y,uint32_t j,uint32_t k,uint32_t l,uint32_t m) {
    size_t at=size_t(y*2)*(2*w)+x*2;
    o[at]=j;o[at+1]=k;o[at+2*w]=l;o[at+2*w+1]=m;
}
Pixels scale2x(const Pixels& p,int w,int h) {
    if(w<=0||h<=0||p.size()!=size_t(w)*h)return {};
    Pixels o(size_t(w)*h*4);
    for(int y=0;y<h;++y)for(int x=0;x<w;++x){
        auto E=p[size_t(y)*w+x], B=pixel(p,w,h,x,y-1), D=pixel(p,w,h,x-1,y), F=pixel(p,w,h,x+1,y), H=pixel(p,w,h,x,y+1);
        bool b=B!=H&&D!=F;
        store(o,w,x,y,b&&D==B?D:E,b&&B==F?F:E,b&&D==H?D:E,b&&H==F?F:E);
    }
    return o;
}
static unsigned lum(uint32_t p) {
    return (1+(p&255)+(p>>8&255)+(p>>16&255))*(256-(p>>24));
}
Pixels mmpx(const Pixels& p,int w,int h) {
    if(w<=0||h<=0||p.size()!=size_t(w)*h)return {};
    Pixels o(size_t(w)*h*4);
    for(int y=0;y<h;++y)for(int x=0;x<w;++x) {
        auto s=[&](int i,int j){return pixel(p,w,h,x+i,y+j);};
        uint32_t a=s(-1,-1),b=s(0,-1),c=s(1,-1),d=s(-1,0),e=s(0,0),f=s(1,0),g=s(-1,1),hh=s(0,1),i=s(1,1);
        uint32_t P=s(0,-2),Q=s(-2,0),R=s(2,0),S=s(0,2),J=e,K=e,L=e,M=e;
        auto corner=[&](uint32_t& dest,uint32_t side,uint32_t arm,uint32_t os,uint32_t oa,uint32_t diag,uint32_t o1,uint32_t o2,uint32_t far1,uint32_t far2) {
            auto el=lum(e),vl=lum(side);
            if(side==arm&&side!=os&&side!=oa&&(el>=vl||e==diag)&&(e==diag||e==o1||e==o2)&&(el<vl||diag!=side||e!=far1||e!=far2))dest=side;
        };
        corner(J,d,b,hh,f,a,c,g,P,Q);corner(K,b,f,d,hh,c,a,i,P,R);
        corner(L,hh,d,f,b,g,a,i,S,Q);corner(M,f,hh,b,d,i,c,g,R,S);
        auto line=[&](uint32_t& u,uint32_t& v,uint32_t col,uint32_t ca,uint32_t cb,uint32_t cc,uint32_t cd,uint32_t ni,uint32_t nj,uint32_t far){
            if(e!=col&&e==ca&&e==cb&&e==cc&&e==cd&&col==ni&&col==nj&&col!=far)u=v=col;
        };
        line(K,M,f,c,i,d,Q,b,hh,s(3,0));line(J,L,d,a,g,f,R,b,hh,s(-3,0));
        line(L,M,hh,g,i,b,P,d,f,s(0,3));line(J,K,b,a,c,hh,S,d,f,s(0,-3));
        auto dark=[&](uint32_t& u,uint32_t& v,uint32_t col,uint32_t n1,uint32_t n2,uint32_t n3,uint32_t n4,uint32_t d1,uint32_t d2,uint32_t d3,uint32_t d4){
            if(lum(col)<lum(e)&&e==n1&&e==n2&&e==n3&&e==n4&&e!=d1&&e!=d2&&e!=d3&&e!=d4)u=v=col;
        };
        dark(J,K,b,g,hh,i,S,a,d,c,f);dark(L,M,hh,a,b,c,P,d,g,i,f);
        dark(K,M,f,a,d,g,Q,b,c,i,hh);dark(J,L,d,c,f,i,R,b,a,g,hh);
        auto pair=[&](uint32_t& dest,uint32_t value,uint32_t v,uint32_t opp,uint32_t diag1,uint32_t diag2,uint32_t match1,uint32_t match2,uint32_t match3,uint32_t anti1,uint32_t anti2) {
            if(v!=opp&&v!=e&&v!=diag1&&v!=diag2&&v==match1&&v==match2&&v==match3&&v!=anti1&&v!=anti2)dest=value;
        };
        pair(L,M,hh,b,a,c,g,f,R,d,s(2,-1));pair(M,L,hh,b,a,c,i,d,Q,f,s(-2,-1));
        pair(J,K,b,hh,i,g,a,f,R,d,s(2,1));pair(K,J,b,hh,i,g,c,d,Q,f,s(-2,1));
        pair(J,L,d,f,i,c,a,hh,S,b,s(1,2));pair(L,J,d,f,i,c,g,b,P,hh,s(1,-2));
        pair(K,M,f,d,a,g,c,hh,S,b,s(-1,2));pair(M,K,f,d,a,g,i,b,P,hh,s(-1,-2));
        store(o,w,x,y,J,K,L,M);
    }
    return o;
}
bool extend_opaque(Pixels& p,int w,int h) {
    if(w<=0||h<=0||p.size()!=size_t(w)*h)return false;
    std::vector<size_t> q;q.reserve(p.size());
    for(size_t i=0;i<p.size();++i)if(p[i]>>24)q.push_back(i);
    if(q.empty())return false;
    auto push=[&](size_t to,size_t from){if(!(p[to]>>24)){p[to]=p[from];q.push_back(to);}};
    for(size_t n=0;n<q.size();++n){
        size_t i=q[n];int x=int(i%w),y=int(i/w);
        if(x)push(i-1,i);if(x+1<w)push(i+1,i);if(y)push(i-w,i);if(y+1<h)push(i+w,i);
    }
    return true;
}
bool Shelf::reserve(int w,int h,Rect& r) {
    if(w<=0||h<=0||w>kAtlas||h>kAtlas)return false;
    int xx=x,yy=y,rr=row;
    if(xx+w>kAtlas){xx=0;yy+=rr;rr=0;}
    if(yy+h>kAtlas)return false;
    r={xx,yy,w,h};x=xx+w;y=yy;row=std::max(rr,h);return true;
}
}

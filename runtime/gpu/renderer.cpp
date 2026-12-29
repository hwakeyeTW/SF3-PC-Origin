#include "renderer.h"
#include "sf3.h"
#include "saturn.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include "vdp2_main.h"
#include "vdp2_smooth.h"
#include "vdp1_main.h"
#include "vdp1_smooth.h"
#define HR(x) do { HRESULT hr_ = (x); if (FAILED(hr_)) { std::fprintf(stderr, "renderer: %s -> %08lX\n", #x, (unsigned long)hr_); return false; } } while (0)

struct FrameCB { int scale, fb_scale, width, height, left, hide, water, side, texture, ground, indexed_material, foreground_factor; };
static_assert(sizeof(FrameCB)==48);

bool Renderer::buffer(Ptr<ID3D11Buffer>& b, Ptr<ID3D11ShaderResourceView>& v, uint32_t bytes, uint32_t stride) {
    D3D11_BUFFER_DESC d{bytes, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0,
                        (UINT)(stride ? D3D11_RESOURCE_MISC_BUFFER_STRUCTURED : D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS), stride};
    HR(dev_->CreateBuffer(&d, nullptr, &b));
    D3D11_SHADER_RESOURCE_VIEW_DESC s{};
    s.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    s.Format = stride ? DXGI_FORMAT_UNKNOWN : DXGI_FORMAT_R32_TYPELESS;
    s.BufferEx.NumElements = bytes / (stride ? stride : 4);
    s.BufferEx.Flags = stride ? 0 : D3D11_BUFFEREX_SRV_FLAG_RAW;
    HR(dev_->CreateShaderResourceView(b.Get(), &s, &v));
    return true;
}

bool Renderer::open(ID3D11Device* d, ID3D11DeviceContext* c) {
    if(dev_&&(dev_!=d||ctx_!=c)) {
        // Device-owned retained framebuffers cannot survive reopening.
        fb_scale_=0;w_=h_=sw_=sh_=0;shapes_n_=tiles_n_=0;
        for(auto& deps:palette_live_) deps.reset(); palette_context_={};
        letters_.begin(d,c,"",1); // drop any previous device-owned font sheet
    }
    dev_ = d; ctx_ = c;
    auto shader = [&](const char* name, const void* ours, size_t size, Microsoft::WRL::ComPtr<ID3D11ComputeShader>& to) {
        std::vector<char> code;
        if (const char* f = std::getenv(name)) {            // another build of the shader, for finding faults
            code.resize(4 << 20);
            size_t n = 0;
            if (FILE* h = std::fopen(f, "rb")) { n = std::fread(code.data(), 1, code.size(), h); std::fclose(h); }
            ours = code.data(); size = n;
        }
        return d->CreateComputeShader(ours, size, nullptr, &to);
    };
    HR(shader("SF3_VDP2_CSO", g_vdp2_main, sizeof g_vdp2_main, vdp2_));
    HR(shader("SF3_VDP2_SMOOTH_CSO", g_vdp2_smooth, sizeof g_vdp2_smooth, vdp2_smooth_));
    HR(shader("SF3_VDP1_CSO", g_vdp1_main, sizeof g_vdp1_main, vdp1_));
    HR(shader("SF3_VDP1_SMOOTH_CSO", g_vdp1_smooth, sizeof g_vdp1_smooth, vdp1_smooth_));
    D3D11_BUFFER_DESC b1{32, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    HR(d->CreateBuffer(&b1, nullptr, &cb1_));
    if (!buffer(tex_, tex_v_, 0x80000, 0)) return false;
    D3D11_BUFFER_DESC b{sizeof(FrameCB), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    HR(d->CreateBuffer(&b, nullptr, &cb_));
    return buffer(vram_, vram_v_, 0x80000, 0) && buffer(cram_, cram_v_, 0x1000, 0) && buffer(regs_, regs_v_, 256 * kLineWords * 4, 4);
}

// What a game draws over the whole picture, to clear it, darken it or make it flash, covers the wide one too.
void widen(Vdp1Shape& s, int side) {
    int kind = s.mode >> 16 & 15;
    if (kind == 1 && s.a[0] == s.d[0] && s.b[0] == s.c[0] && s.a[1] == s.b[1] && s.c[1] == s.d[1]) {
        // A glow: a small character made as wide as the picture, which moves with somebody. Where it reaches an edge
        // of the original picture it goes on.
        int lo = std::min(s.a[0], s.b[0]), hi = std::max(s.a[0], s.b[0]);
        if (hi - lo >= 300 && std::abs(s.c[1] - s.a[1]) > 3 * (int)(s.size >> 16)) {
            if (lo <= 0) s.mode |= 1u << 24;
            if (hi >= s.sys[0]) s.mode |= 1u << 25;
            if (s.mode >> 24 & 3) return;
        }
    }
    if (kind > 2 || (kind < 2 && (s.size & 0xFFFF) > 16)) return;           // a real picture keeps its shape
    int32_t* v[4] = {s.a, s.b, s.c, s.d};
    if (!kind) { s.b[0] = s.c[0]; s.b[1] = s.a[1]; s.d[0] = s.a[0]; s.d[1] = s.c[1]; }
    int lo = std::min(s.a[0], s.c[0]), hi = std::max(s.a[0], s.c[0]);
    if (lo > 0 || lo < -8 || hi < s.sys[0] || hi > s.sys[0] + 8) return;
    for (auto* p : v) if (p[0] != lo && p[0] != hi) return;
    if (s.a[0] == s.b[0] ? s.c[0] != s.d[0] : s.a[0] != s.d[0] || s.b[0] != s.c[0]) return;
    for (auto* p : v) p[0] += p[0] == lo ? -side : side;
}

// Clear only stale material overrides when a live setting changes. Do not
// erase a translated glyph's fractional coverage or the real VDP1 framebuffer.
void Renderer::clear_material_markers(int scale,bool indexed_only,unsigned fb_mask) {
    int c[8]={scale,kSide,512/8,0,indexed_only?2:1,0,0,0};
    ctx_->UpdateSubresource(cb1_.Get(),0,nullptr,c,0,0);
    ctx_->CSSetShader(vdp1_.Get(),nullptr,0);
    ctx_->CSSetConstantBuffers(0,1,cb1_.GetAddressOf());
    for(int i=0;i<3;++i)if((fb_mask&(1u<<i)) && fine_u_[i]) {
        ID3D11UnorderedAccessView* u[2]={nullptr,fine_u_[i].Get()};
        ctx_->CSSetUnorderedAccessViews(0,2,u,nullptr);
        ctx_->Dispatch(512*scale/8,256*scale/8,1);
        ID3D11UnorderedAccessView* none[2]={};
        ctx_->CSSetUnorderedAccessViews(0,2,none,nullptr);
    }
}

bool Renderer::framebuffer(int i, int scale) {
    D3D11_TEXTURE2D_DESC d{(UINT)(512 * scale), (UINT)(256 * scale), 1, 1, DXGI_FORMAT_R32_UINT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0, 0};
    HR(dev_->CreateTexture2D(&d, nullptr, &fb_[i]));
    HR(dev_->CreateUnorderedAccessView(fb_[i].Get(), nullptr, &fb_u_[i]));
    HR(dev_->CreateTexture2D(&d, nullptr, &fine_[i]));
    HR(dev_->CreateUnorderedAccessView(fine_[i].Get(), nullptr, &fine_u_[i]));
    HR(dev_->CreateShaderResourceView(fine_[i].Get(), nullptr, &fine_v_[i]));
    HR(dev_->CreateShaderResourceView(fb_[i].Get(), nullptr, &fb_v_[i]));
    const UINT zero[4] = {};
    ctx_->ClearUnorderedAccessViewUint(fb_u_[i].Get(), zero);
    ctx_->ClearUnorderedAccessViewUint(fine_u_[i].Get(), zero);
    palette_live_[i].reset(); open_[i]=false;
    return true;
}

// VDP1's two actual framebuffers plus the isolated generated picture, at output resolution.
bool Renderer::passes(Vdp1Stream& s, int scale, int side,unsigned palette_clear) {
    const int across = 512 / 8, down = 256 / 8;
    const bool fresh = scale != fb_scale_;
    if (fresh) {                   // the framebuffers start empty; the next list fills them
        for (int i = 0; i < 3; ++i) {
            fb_[i].Reset(); fb_u_[i].Reset(); fb_v_[i].Reset();
            fine_[i].Reset(); fine_u_[i].Reset(); fine_v_[i].Reset();
            palette_live_[i].reset(); open_[i]=false;
        }
        fb_scale_ = scale;
        if (!framebuffer(0, scale) || !framebuffer(1, scale)) return false;
    }
    const int material_mode = scale>=2 && material_filter::active(texture2d) ? texture2d : 0;
    if(fresh) { for(auto& deps:palette_live_) deps.reset(); }
    else if(material_mode_!=material_mode) {
        clear_material_markers(scale,false,7); for(auto& deps:palette_live_) deps.reset();
    } else if(palette_clear) {
        // Unlike a global CRAM comparison, these are actual dependencies of
        // retained RGB markers in the affected framebuffer(s), even if hidden.
        clear_material_markers(scale,true,palette_clear);
        for(unsigned i=0;i<3;++i)if(palette_clear&(1u<<i))palette_live_[i].reset();
        ++indexed_clears_;
    }
    material_mode_=material_mode;
    material2d_.select(dev_,ctx_,material_mode,scale);
    std::vector<uint32_t> list;
    for (Vdp1Pass& p : s.passes) {
        if(p.fb<0 || p.fb>=3 || p.from < -1 || p.from>=3 || p.from==p.fb ||
           (p.from>=0 && !fb_[p.from])) return false;
        if(p.from>=0 && fb_[p.from]) {
            if(!fb_[p.fb] && !framebuffer(p.fb,scale)) return false;
            ctx_->CopyResource(fb_[p.fb].Get(),fb_[p.from].Get());
            ctx_->CopyResource(fine_[p.fb].Get(),fine_[p.from].Get());
            open_[p.fb]=open_[p.from];
            palette_live_[p.fb]=palette_live_[p.from];
        }
        if (p.shapes.empty()) continue;
        if (!fb_[p.fb] && !framebuffer(p.fb, scale)) return false;
        if (p.vram) open_[p.fb] = fill;
        if (fill && p.bottom) bars_open(p);
        // Only an explicit whole emulated framebuffer fill is a proven
        // dependency retirement. Partial/uncertain overwrites keep the union.
        // Clear indexed markers beyond the current wide extent as well, so a
        // later viewport expansion cannot expose a marker from before the fill.
        const bool whole_fill=std::any_of(p.shapes.begin(),p.shapes.end(),[](const Vdp1Shape& z){
            return (z.mode>>16&15)==4&&!(z.mode & (1u<<29))&&z.a[0]<=0&&z.a[1]<=0&&z.c[0]>=511&&z.c[1]>=255;
        });
        if(whole_fill&&palette_live_[p.fb].any()) {
            clear_material_markers(scale,true,1u<<p.fb);palette_live_[p.fb].reset();
        }
        material2d::PaletteDependencies accepted;
        material2d_.prepare(p,palette_context_,&accepted);
        palette_live_[p.fb]|=accepted; // never tied to atlas eviction/rebinding
        bool fonts = !font.empty() && letters_.begin(dev_, ctx_, font, scale);
        bins_.resize((size_t)across * down);
        for (auto& b : bins_) b.clear();
        for (uint32_t i = 0; i < p.shapes.size(); ++i) {
            const bool half = p.shapes[i].mode >> 29 & 1;       // of a picture in between: in half dots, and widened already
            if (side && !half) widen(p.shapes[i], side);
            if (texture == 2 && p.shapes[i].mode >> 27 & 1) p.shapes[i].mode += 1u << 27;
            if (Vdp1Shape& t = p.shapes[i]; t.mode >> 26 & 1) {
                int at[2], look = (int)t.sink[1];
                if (fonts && letters_.place((int)t.sink[0], (int)t.sink[2], bold || (look & 1), at)) { t.sink[0] = (float)at[0]; t.sink[1] = (float)at[1]; t.sink[2] = (float)(look >> 1 & 1); t.mode &= ~(15u << 16); }
                else t.mode &= ~(1u << 26);
            }
            const Vdp1Shape& q = p.shapes[i];
            int kind = q.mode >> 16 & 15;
            int x0 = std::min(q.a[0], q.c[0]), x1 = std::max(q.a[0], q.c[0]), y0 = std::min(q.a[1], q.c[1]), y1 = std::max(q.a[1], q.c[1]);
            if (kind == 3) { x0 = std::min(q.a[0], q.b[0]); x1 = std::max(q.a[0], q.b[0]); y0 = std::min(q.a[1], q.b[1]); y1 = std::max(q.a[1], q.b[1]); }
            else if (kind != 4 && kind != 0) {
                x0 = std::min({x0, q.b[0], q.d[0]}); x1 = std::max({x1, q.b[0], q.d[0]}); y0 = std::min({y0, q.b[1], q.d[1]}); y1 = std::max({y1, q.b[1], q.d[1]});
            }
            if (half) { x0 >>= 1; y0 >>= 1; x1 = (x1 + 1) >> 1; y1 = (y1 + 1) >> 1; }
            if (kind != 4) y1 = std::min(y1, q.sys[1]);
            if (q.mode >> 24 & 1) x0 = -side;
            if (q.mode >> 25 & 1) x1 = q.sys[0] + side;
            if (kind != 4) x1 = std::min(x1, q.sys[0] + side);
            else { if (x0 <= 0) x0 = -side; if (x1 >= 319) x1 += side; }
            x0 += kSide; x1 += kSide;           // the framebuffer has room before dot 0
            x0 = std::max(x0, 0) / 8; y0 = std::max(y0, 0) / 8;
            if (x1 < 0 || y1 < 0) continue;
            x1 = std::min(x1 / 8, across - 1); y1 = std::min(y1 / 8, down - 1);
            for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) bins_[(size_t)y * across + x].push_back(i);
        }
        list.assign(bins_.size() * 2, 0);
        for (size_t i = 0; i < bins_.size(); ++i) {
            list[i * 2] = (uint32_t)list.size();
            list.insert(list.end(), bins_[i].begin(), bins_[i].end());
            list[i * 2 + 1] = (uint32_t)list.size();
        }
        if (p.shapes.size() > shapes_n_) {
            shapes_.Reset(); shapes_v_.Reset();
            shapes_n_ = (uint32_t)p.shapes.size() * 2;
            if (!buffer(shapes_, shapes_v_, shapes_n_ * sizeof(Vdp1Shape), sizeof(Vdp1Shape))) return false;
        }
        if (list.size() > tiles_n_) {
            tiles_.Reset(); tiles_v_.Reset();
            tiles_n_ = (uint32_t)list.size() * 2;
            if (!buffer(tiles_, tiles_v_, tiles_n_ * 4, 4)) return false;
        }
        D3D11_BOX box{0, 0, 0, (UINT)(p.shapes.size() * sizeof(Vdp1Shape)), 1, 1};
        ctx_->UpdateSubresource(shapes_.Get(), 0, &box, p.shapes.data(), 0, 0);
        box.right = (UINT)list.size() * 4;
        ctx_->UpdateSubresource(tiles_.Get(), 0, &box, list.data(), 0, 0);
        if (p.vram) ctx_->UpdateSubresource(tex_.Get(), 0, nullptr, p.vram->data(), 0, 0);
        int c[8] = {scale, kSide, across, side, 0, 0, 0, 0};
        ctx_->UpdateSubresource(cb1_.Get(), 0, nullptr, c, 0, 0);
        ID3D11ShaderResourceView* v[5] = {tex_v_.Get(), shapes_v_.Get(), tiles_v_.Get(), fonts ? letters_.view() : nullptr, material2d_.view()};
        ID3D11UnorderedAccessView* u[2] = {fb_u_[p.fb].Get(), fine_u_[p.fb].Get()};
        ctx_->CSSetShader((texture ? vdp1_smooth_ : vdp1_).Get(), nullptr, 0);
        ctx_->CSSetShaderResources(0, 5, v);
        ctx_->CSSetUnorderedAccessViews(0, 2, u, nullptr);
        ctx_->CSSetConstantBuffers(0, 1, cb1_.GetAddressOf());
        ctx_->Dispatch((UINT)((352 + 2 * kSide) * scale + 7) / 8, (UINT)(240 * scale + 7) / 8, 1);     // what a picture can show of it
        ID3D11UnorderedAccessView* nu[2] = {};
        ctx_->CSSetUnorderedAccessViews(0, 2, nu, nullptr);
        // The next material miss may write the atlas and run another compute
        // kernel; unbind its SRV before an upload/copy.
        ID3D11ShaderResourceView* no_atlas=nullptr;
        ctx_->CSSetShaderResources(4,1,&no_atlas);
    }
    s.passes.clear();
    return true;
}

// Which rotation parameters (1 A, 2 B) show a ground in perspective: those with a coefficient a line for both ways, whose
// inverse grows evenly down the picture. The game's flat pictures (menus, titles) have a table too, but of 1.000 to
// 0.998; the ground of a camera that looks almost straight down differs by 5 % from top to bottom.
static int ground_of(const VideoState& s) {
    int found = 0;
    const int h = std::min(s.height, 240);
    for (int n = 0; n < 2; ++n) {
        float inv[240]; int first = -1, last = -1;
        for (int y = 0; y < h; ++y) {
            inv[y] = 0;
            auto R = [&](int o) { uint32_t v = s.regs[(size_t)y * kLineWords + o / 4]; return (o & 2) ? v & 0xFFFF : v >> 16; };
            auto V = [&](uint32_t a) { const uint8_t* p = &s.vram[a & 0x7FFFC]; return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; };
            uint32_t on = R(0x20), mode = R(0xB0) & 3, ctl = R(0xB4) >> (n * 8);
            if (!(on & 0x10 && (mode >= 2 || mode == (uint32_t)n)) && !(on & 0x20 && n)) continue;
            if ((ctl & 1) == 0 || (ctl & 12) || (R(0x22) >> 4 & 1)) continue;      // no table, for one way only, or a mosaic
            uint32_t t = (((R(0xBC) & 7) << 16 | (R(0xBE) & 0xFFFE)) * 2 & 0x7FF7F) + n * 0x80;
            double ka = (V(t + 0x54) >> 6) / 1024.0 + (int32_t)(V(t + 0x58) << 6) / 64 / 65536.0 * y;
            uint32_t i = (R(0xB6) >> (n * 8) & 7) << 16 | ((uint32_t)(int64_t)std::floor(ka) & 0xFFFF), v;
            bool words = ctl & 2;
            if (R(0x0E) >> 15) { const uint8_t* p = &s.cram[0x800 | (words ? i * 2 & 0x7FC : i * 4 & 0x7FC)]; v = (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
            else v = V(i * (words ? 2 : 4));
            if (words && !(i & 1)) v >>= 16;
            if (words ? v >> 15 & 1 : v >> 31) continue;                    // nothing is shown on this line
            float k = words ? (int32_t)(v << 17) / 131072 / 1024.0f : (int32_t)(v << 8) / 256 / 65536.0f;
            if (k <= 0) continue;
            inv[y] = 1 / k;
            if (first < 0) first = y;
            last = y;
        }
        // the lines at the horizon may hold anything, so not only all of them are tried but also the lower three quarters
        for (int i = 0; i < 3 && last - first >= 8; ++i, first += (last - first) / 4) {
            float a = inv[first], b = inv[last], mid = inv[(first + last) / 2];
            float want = a + (b - a) * ((first + last) / 2 - first) / (last - first);
            if (a && std::abs(b - a) > 0.02f * std::max(a, b) && mid && std::abs(mid - want) < 0.25f * std::abs(b - a)) { found |= 1 << n; break; }
        }
    }
    return found;
}

bool Renderer::keep(VideoState& s, int scale, int side) {
    if(s.epoch!=epoch_) {
        // A loaded state can have the very next field number. None of the
        // previous GPU raw/fine frames or generated slot belongs to the new state.
        epoch_=s.epoch; fb_scale_=0; palette_context_={};
        for(auto& deps:palette_live_) deps.reset();
    }
    // The authentic pass is retained before drawing a generated image. Validate
    // palette dependencies for the actual source of every pass, including slot2.
    auto palette=material2d::palette_context(s.regs,s.cram,s.height,
        s.own_sprites&&scale>=2&&material_filter::active(texture2d));
    unsigned palette_clear=0;
    if(palette!=palette_context_)for(unsigned i=0;i<3;++i)
        if(material2d::dependencies_changed(palette_context_,palette,palette_live_[i]))palette_clear|=1u<<i;
    palette_context_=std::move(palette);
    return passes(s.vdp1,scale,std::min(side,kSide),palette_clear);
}

bool Renderer::draw(VideoState& s, int scale, int left, int right, int hide) {
    int w = (left + s.width + right) * scale, h = s.height * scale;
    if(!keep(s,scale,std::max(left,right))) return false;
    if(s.own_sprites && (s.shown<0 || s.shown>=3 || !fb_[s.shown])) return false;
    if (w <= 0 || h <= 0) return true;
    if (w != w_ || h != h_) {
        out_.Reset(); out_uav_.Reset(); out_srv_.Reset();
        D3D11_TEXTURE2D_DESC d{(UINT)w, (UINT)h, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0, 0};
        HR(dev_->CreateTexture2D(&d, nullptr, &out_));
        HR(dev_->CreateUnorderedAccessView(out_.Get(), nullptr, &out_uav_));
        HR(dev_->CreateShaderResourceView(out_.Get(), nullptr, &out_srv_));
        w_ = w; h_ = h;
    }
    if (!s.own_sprites && (s.sprite_w != sw_ || s.sprite_h != sh_)) {
        sprite_.Reset(); sprite_v_.Reset();
        D3D11_TEXTURE2D_DESC d{(UINT)s.sprite_w, (UINT)s.sprite_h, 1, 1, DXGI_FORMAT_R16_UINT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        HR(dev_->CreateTexture2D(&d, nullptr, &sprite_));
        HR(dev_->CreateShaderResourceView(sprite_.Get(), nullptr, &sprite_v_));
        sw_ = s.sprite_w; sh_ = s.sprite_h;
    }
    ctx_->UpdateSubresource(vram_.Get(), 0, nullptr, s.vram.data(), 0, 0);
    ctx_->UpdateSubresource(cram_.Get(), 0, nullptr, s.cram.data(), 0, 0);
    ctx_->UpdateSubresource(regs_.Get(), 0, nullptr, s.bottom && s.own_sprites && open_[s.shown] ? bars_open(s) : s.regs.data(), 0, 0);
    if (!s.own_sprites) ctx_->UpdateSubresource(sprite_.Get(), 0, nullptr, s.sprite.data(), (UINT)s.sprite_w * 2, 0);
    auto* foreground=(hide&1)?nullptr:material2d_.foreground(s.regs,s.vram,s.cram,s.width,s.height);
    FrameCB c{scale, s.own_sprites ? scale : 1, s.width, s.height, left, hide, water, s.own_sprites ? kSide : 0, texture, texture ? ground_of(s) : 0, palette_context_.valid?1:0,foreground?(scale>=4?4:2):0};
    ctx_->UpdateSubresource(cb_.Get(), 0, nullptr, &c, 0, 0);
    ID3D11ShaderResourceView* v[6] = {vram_v_.Get(), cram_v_.Get(), regs_v_.Get(), s.own_sprites ? fb_v_[s.shown].Get() : sprite_v_.Get(), s.own_sprites ? fine_v_[s.shown].Get() : nullptr,foreground};
    ctx_->CSSetShader((c.ground ? vdp2_smooth_ : vdp2_).Get(), nullptr, 0);
    ctx_->CSSetShaderResources(0, 6, v);
    ctx_->CSSetUnorderedAccessViews(0, 1, out_uav_.GetAddressOf(), nullptr);
    ctx_->CSSetConstantBuffers(0, 1, cb_.GetAddressOf());
    ctx_->Dispatch((UINT)(w + 7) / 8, (UINT)(h + 7) / 8, 1);
    ID3D11ShaderResourceView* nv[6] = {};
    ID3D11UnorderedAccessView* nu = nullptr;
    ctx_->CSSetShaderResources(0, 6, nv);
    ctx_->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
    return true;
}

// Opt-in headless QA readback. No normal render or settings path writes this.
bool Renderer::material_probe(const VideoState& s,const char* path) {
    auto count=material2d_.stats();
    if(auto* f=std::fopen((std::string(path)+".material.stats").c_str(),"w")) {
        std::fprintf(f,"own_sprites=%d\nhits=%llu\nuploads=%llu\nrejected=%llu\nfull=%llu\nresets=%llu\nfailures=%llu\nentries=%zu\nkey_bytes=%zu\n",
            int(s.own_sprites),(unsigned long long)count.hits,(unsigned long long)count.uploads,
            (unsigned long long)count.rejected,(unsigned long long)count.full,(unsigned long long)count.resets,
            (unsigned long long)count.failures,material2d_.entries(),material2d_.key_bytes());
        std::fprintf(f,"indexed_context=%d\nindexed_hits=%llu\nindexed_uploads=%llu\nindexed_clears=%llu\n",
            int(palette_context_.valid),(unsigned long long)count.indexed_hits,(unsigned long long)count.indexed_uploads,(unsigned long long)indexed_clears_);
        std::fprintf(f,"foreground_hits=%llu\nforeground_uploads=%llu\n",(unsigned long long)count.foreground_hits,(unsigned long long)count.foreground_uploads);
        if(std::fclose(f)!=0)return false;
    } else return false;
    if(!s.own_sprites)return true;
    D3D11_TEXTURE2D_DESC d{}; fb_[s.shown]->GetDesc(&d);
    d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> staging;HR(dev_->CreateTexture2D(&d,nullptr,&staging));
    std::vector<uint32_t> words(size_t(d.Width)*d.Height*2);
    ID3D11Texture2D* from[2]={fb_[s.shown].Get(),fine_[s.shown].Get()};
    for(int i=0;i<2;++i){
        ctx_->CopyResource(staging.Get(),from[i]);
        D3D11_MAPPED_SUBRESOURCE m{};HR(ctx_->Map(staging.Get(),0,D3D11_MAP_READ,0,&m));
        for(UINT y=0;y<d.Height;++y) {
            auto* row=static_cast<const uint8_t*>(m.pData)+size_t(y)*m.RowPitch;
            std::memcpy(words.data()+(size_t(i)*d.Height+y)*d.Width,row,size_t(d.Width)*4);
        }
        ctx_->Unmap(staging.Get(),0);
    }
    auto* f=std::fopen((std::string(path)+".material.bin").c_str(),"wb");
    if(!f)return false;
    uint32_t wh[2]={d.Width,d.Height};
    bool ok=std::fwrite(wh,sizeof(uint32_t),2,f)==2&&std::fwrite(words.data(),sizeof(uint32_t),words.size(),f)==words.size();
    return std::fclose(f)==0&&ok;
}

bool Renderer::read(Frame& f) {
    D3D11_TEXTURE2D_DESC d;
    out_->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> t;
    HR(dev_->CreateTexture2D(&d, nullptr, &t));
    ctx_->CopyResource(t.Get(), out_.Get());
    D3D11_MAPPED_SUBRESOURCE m;
    HR(ctx_->Map(t.Get(), 0, D3D11_MAP_READ, 0, &m));
    f.w = w_; f.h = h_; f.px.resize((size_t)w_ * h_);
    for (int y = 0; y < h_; ++y)
        for (int x = 0; x < w_; ++x) {
            const uint8_t* p = (const uint8_t*)m.pData + y * m.RowPitch + x * 4;
            f.px[(size_t)y * w_ + x] = p[0] << 16 | p[1] << 8 | p[2];
        }
    ctx_->Unmap(t.Get(), 0);
    return true;
}

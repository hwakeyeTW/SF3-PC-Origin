// Bounded immutable material atlas. One atlas per Renderer; never stores game
// file names, writes source VRAM, or depends on a persistent VRAM address.
#pragma once
#include "material2d_core.h"
#include "fsr1_filter.h"
#include <d3d11.h>
#include <wrl/client.h>

class Material2dCache {
public:
    struct Stats {
        uint64_t hits=0, uploads=0, rejected=0, full=0, resets=0, failures=0;
        uint64_t indexed_hits=0,indexed_uploads=0,foreground_hits=0,foreground_uploads=0;
    };
    void select(ID3D11Device*, ID3D11DeviceContext*, int mode, int scale);
    bool prepare(Vdp1Pass&,const material2d::PaletteContext&,material2d::PaletteDependencies* = nullptr); // accepted indexed dependencies
    ID3D11ShaderResourceView* view() const { return mode_?view_.Get():nullptr; }
    // A source-colour texture for NBG0, or null: callers must never reuse a previous frame's view on failure.
    ID3D11ShaderResourceView* foreground(const std::vector<uint32_t>& lines,const std::vector<uint8_t>& vram,
                                         const std::vector<uint8_t>& cram,int w,int h);
    Stats stats() const { return stats_; }
    size_t key_bytes() const { return key_bytes_; }
    size_t entries() const { return entries_.size(); }
private:
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    struct Entry { material2d::Key key; material2d::Rect rect; uint64_t hash=0; size_t charge=0; };
    enum class Outcome { Ok, Unsupported, Full, Failed };
    void clear();
    Outcome bind(Vdp1Shape&, const std::vector<uint8_t>&, const material2d::PaletteContext&,material2d::PaletteDependencies&);
    bool store(ID3D11Texture2D*,const material2d::Key&, const material2d::Rect&, material2d::Pixels);
    bool image(int,int,const uint32_t*,Ptr<ID3D11Texture2D>&,Ptr<ID3D11ShaderResourceView>&);
    ID3D11Device* dev_=nullptr;
    ID3D11DeviceContext* ctx_=nullptr;
    Ptr<ID3D11Texture2D> atlas_;
    Ptr<ID3D11ShaderResourceView> view_;
    // A single owned foreground output. Mode/device/factor changes invalidate it;
    // exact native RGBA + dimensions check palette, tile contents and tilemap changes.
    Ptr<ID3D11Texture2D> plane_;
    Ptr<ID3D11ShaderResourceView> plane_view_;
    material2d::Pixels plane_pixels_,plane_next_;
    int plane_w_=0,plane_h_=0;
    Fsr1Filter fsr_;
    bool fsr_tried_=false;
    int mode_=0, factor_=0;
    // Shelf allocation is bounded. If a pass no longer fits and previous pass
    // entries crowd the atlas, rebuild once BEFORE submitting any shape.
    material2d::Shelf shelf_;
    std::vector<Entry> entries_;
    size_t key_bytes_=0;
    Stats stats_;
};

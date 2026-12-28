// Source-only 2D material decode and integer upscalers. No game-specific identity.
#pragma once
#include "vdp1.h"
#include <cstdint>
#include <cstddef>
#include <vector>
#include <array>

namespace material2d {
using Pixels = std::vector<uint32_t>; // packed RGBA8, transparent canonical zero
constexpr uint32_t kMarked = 1u << 29;
constexpr uint32_t kFineMark = 0x100;
constexpr int kAtlas = 2048;
constexpr size_t kKeyLimit = 8u * 1024 * 1024;
constexpr size_t kEntryLimit = 256;

// Relevant VDP2 state must be the same across every displayed scanline.
// Canonical invalid context contains no palette; an exact equality change
// invalidates retained palette-dependent colour markers.
struct PaletteContext {
    bool valid=false;
    std::array<uint16_t,14> regs{};
    std::vector<uint8_t> cram;
    bool operator==(const PaletteContext&) const = default;
};
PaletteContext palette_context(const std::vector<uint32_t>& lines,const std::vector<uint8_t>& cram,int height,bool enabled);
struct IndexedColor {
    uint32_t rgba=0;
    uint8_t priority=0,ratio=0;
    bool calc=false;
};
bool indexed_color(const PaletteContext&,uint16_t token,IndexedColor&);

struct Key {
    uint32_t size = 0, mode = 0, bank = 0, algorithm = 0, factor = 0;
    std::vector<uint8_t> raw, lut;
    PaletteContext palette;
    bool operator==(const Key&) const = default;
    size_t bytes() const { return sizeof(Key) + raw.size() + lut.size() + palette.cram.size(); }
    int w() const { return size & 0xFFFF; }
    int h() const { return size >> 16; }
};
uint64_t hash(const Key&);
bool eligible(const Vdp1Shape&, int scale);
bool make_key(const Vdp1Shape&, const std::vector<uint8_t>& vram, int mode, int factor, Key&, const PaletteContext* palette=nullptr);
bool decode(const Key&, Pixels&); // all drawn texels must resolve to a supported colour
// One ordinary NBG0 plane, decoded at native resolution across map-cell boundaries.
// Returns only a stable, transparent 8bpp tiled foreground; never final composited colour.
bool foreground(const std::vector<uint32_t>& lines,const std::vector<uint8_t>& vram,
                const std::vector<uint8_t>& cram,int width,int height,Pixels& out);
Pixels scale2x(const Pixels&, int w, int h);
Pixels mmpx(const Pixels&, int w, int h);
bool extend_opaque(Pixels&, int w, int h); // colour only, original mask never changed

struct Rect { int x=0,y=0,w=0,h=0; };
struct Shelf {
    int x=0,y=0,row=0;
    bool reserve(int w, int h, Rect&);
};
}

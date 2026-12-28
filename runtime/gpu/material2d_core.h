// Source-only 2D material decode and integer upscalers. No game-specific identity.
#pragma once
#include "vdp1.h"
#include <cstdint>
#include <cstddef>
#include <vector>

namespace material2d {
using Pixels = std::vector<uint32_t>; // packed RGBA8, transparent canonical zero
constexpr uint32_t kMarked = 1u << 29;
constexpr uint32_t kFineMark = 0x100;
constexpr int kAtlas = 2048;
constexpr size_t kKeyLimit = 8u * 1024 * 1024;
constexpr size_t kEntryLimit = 256;

struct Key {
    uint32_t size = 0, mode = 0, bank = 0, algorithm = 0, factor = 0;
    std::vector<uint8_t> raw, lut;
    bool operator==(const Key&) const = default;
    size_t bytes() const { return sizeof(Key) + raw.size() + lut.size(); }
    int w() const { return size & 0xFFFF; }
    int h() const { return size >> 16; }
};
uint64_t hash(const Key&);
bool eligible(const Vdp1Shape&, int scale);
bool make_key(const Vdp1Shape&, const std::vector<uint8_t>& vram, int mode, int factor, Key&);
bool decode(const Key&, Pixels&); // all drawn texels must resolve to direct RGB555
Pixels scale2x(const Pixels&, int w, int h);
Pixels mmpx(const Pixels&, int w, int h);
bool extend_opaque(Pixels&, int w, int h); // colour only, original mask never changed

struct Rect { int x=0,y=0,w=0,h=0; };
struct Shelf {
    int x=0,y=0,row=0;
    bool reserve(int w, int h, Rect&);
};
}

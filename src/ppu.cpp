#include "ppu.hpp"
#include "state.hpp"

#include <algorithm>
#include <cstring>

namespace {

// front-to-back layer order per mode, as (layer, priority) -> depth.
// layer 0-3 = BG1-BG4, 4 = OBJ. Higher depth wins.
struct DepthTable { uint8_t depth[5][4]; };

constexpr DepthTable kMode0 = {{{8, 11, 0, 0}, {7, 10, 0, 0}, {2, 5, 0, 0}, {1, 4, 0, 0}, {3, 6, 9, 12}}};
constexpr DepthTable kMode1 = {{{6, 9, 0, 0}, {5, 8, 0, 0}, {1, 3, 0, 0}, {0, 0, 0, 0}, {2, 4, 7, 10}}};
constexpr DepthTable kMode1Hi = {{{5, 8, 0, 0}, {4, 7, 0, 0}, {1, 10, 0, 0}, {0, 0, 0, 0}, {2, 3, 6, 9}}};
constexpr DepthTable kMode2 = {{{3, 7, 0, 0}, {1, 5, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {2, 4, 6, 8}}};
constexpr DepthTable kMode6 = {{{2, 5, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {1, 3, 4, 6}}};
constexpr DepthTable kMode7 = {{{2, 2, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {1, 3, 4, 5}}};
constexpr DepthTable kMode7Ext = {{{3, 3, 0, 0}, {1, 5, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {2, 4, 6, 7}}};

// OBJ sizes (width, height) for small/large by OBSEL bits 5-7
constexpr uint8_t kObjSize[8][2][2] = {
    {{8, 8}, {16, 16}}, {{8, 8}, {32, 32}}, {{8, 8}, {64, 64}}, {{16, 16}, {32, 32}},
    {{16, 16}, {64, 64}}, {{32, 32}, {64, 64}}, {{16, 32}, {32, 64}}, {{16, 32}, {32, 32}},
};

inline int sext13(int v) { return (v & 0x1000) ? (v | ~0x1FFF) : (v & 0x1FFF); }
inline int clip10(int v) { return (v & 0x2000) ? (v | ~0x3FF) : (v & 0x3FF); }

inline uint16_t directColor(uint8_t p, uint8_t pal) {
    const int r = ((p & 0x07) << 2) | ((pal & 1) << 1);
    const int g = ((p & 0x38) >> 1) | (pal & 2);
    const int b = ((p & 0xC0) >> 3) | (pal & 4);
    return (uint16_t)(r | (g << 5) | (b << 10));
}

// each bit of a plane byte moved to the low bit of its own byte, leftmost pixel first
struct Spread {
    uint64_t v[256];
    constexpr Spread() : v() {
        for (int b = 0; b < 256; ++b)
            for (int i = 0; i < 8; ++i)
                if (b & (0x80 >> i)) v[b] |= 1ull << (i * 8);
    }
};
constexpr Spread kSpread;

// one row of an 8-pixel character, 2/4/8 bits per pixel, a byte per pixel
inline uint64_t rowBits(const uint16_t* vram, uint32_t char_word, int row, int bpp) {
    uint64_t v = 0;
    for (int pair = 0; pair < bpp / 2; ++pair) {
        const uint16_t w = vram[(char_word + (uint32_t)pair * 8 + (uint32_t)row) & 0x7FFF];
        v |= kSpread.v[w & 0xFF] << (pair * 2);
        v |= kSpread.v[w >> 8] << (pair * 2 + 1);
    }
    return v;
}

inline void decodeRow(const uint16_t* vram, uint32_t char_word, int row, int bpp, uint8_t out[8]) {
    const uint64_t v = rowBits(vram, char_word, row, bpp);
    for (int i = 0; i < 8; ++i) out[i] = (uint8_t)(v >> (i * 8));
}

// 5-bit color channel at brightness 0-15, widened to 8 bits
struct Levels {
    uint8_t v[16][32];
    constexpr Levels() : v() {
        for (int b = 0; b < 16; ++b)
            for (int c = 0; c < 32; ++c) {
                const int s = (c * b + 7) / 15;
                v[b][c] = (uint8_t)((s << 3) | (s >> 2));
            }
    }
};
constexpr Levels kLevels;

} // namespace

uint32_t PPU::toARGB(uint16_t c) {
    const uint32_t r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
    return 0xFF000000u | (((r << 3) | (r >> 2)) << 16) | (((g << 3) | (g >> 2)) << 8) | ((b << 3) | (b >> 2));
}

PPU::PPU() : framebuffer((std::size_t)kWidth * kHeight, 0xFF000000u), rawbuffer((std::size_t)kWidth * kHeight, 0u) { reset(); }

void PPU::reset() {
    vram.fill(0);
    cgram.fill(0);
    oam.fill(0);
    std::fill(framebuffer.begin(), framebuffer.end(), 0xFF000000u);
    std::fill(rawbuffer.begin(), rawbuffer.end(), 0u);
    hires_rows.fill(false);
    frame_hires = false;
    display = 0x80;
    obsel = 0;
    oam_base = oam_addr = 0;
    oam_rotate = false;
    oam_latch = 0;
    bgmode = mosaic = 0;
    for (auto& b : bg) b = Background{};
    scroll_prev = hscroll_prev = 0;
    vmain = 0;
    vram_addr = 0;
    vram_prefetch = 0;
    m7sel = 0;
    m7reg.fill(0);
    m7hofs = m7vofs = 0;
    m7_latch = 0;
    cgram_addr = 0;
    cgram_high = false;
    cgram_latch = 0;
    w12sel = w34sel = wobjsel = 0;
    std::memset(wh, 0, sizeof wh);
    wbglog = wobjlog = 0;
    tm = ts = tmw = tsw = 0;
    cgwsel = cgadsub = 0;
    fixed = 0;
    setini = 0;
    mpy = 0;
    ppu1_bus = ppu2_bus = 0;
    latched_h = latched_v = 0;
    counter_latched = false;
    hcount_high = vcount_high = false;
    in_vblank = false;
    field = false;
    stat_time_over = stat_range_over = false;
    mosaic_origin = 1;
    cur_line = cur_x = 0;
    line_active = false;
    sprites_dirty = false;
}

uint16_t PPU::vramMapped() const {
    const uint16_t a = vram_addr;
    switch ((vmain >> 2) & 3) {
    case 1: return (uint16_t)(((a & 0xFF00) | ((a & 0x001F) << 3) | ((a >> 5) & 7)) & 0x7FFF);
    case 2: return (uint16_t)(((a & 0xFE00) | ((a & 0x003F) << 3) | ((a >> 6) & 7)) & 0x7FFF);
    case 3: return (uint16_t)(((a & 0xFC00) | ((a & 0x007F) << 3) | ((a >> 7) & 7)) & 0x7FFF);
    default: return (uint16_t)(a & 0x7FFF);
    }
}

void PPU::prefetchVRAM() {
    vram_prefetch = vramAccessible() ? vram[vramMapped()] : 0;
}

void PPU::vramIncrement(bool high) {
    if (high != (bool)(vmain & 0x80)) return;
    static const uint16_t step[4] = {1, 32, 128, 128};
    vram_addr = (uint16_t)(vram_addr + step[vmain & 3]);
}

void PPU::writeOAM(uint8_t value) {
    if (oam_addr < 0x200) {
        if (!(oam_addr & 1)) {
            oam_latch = value;
        } else {
            oam[oam_addr - 1] = oam_latch;
            oam[oam_addr] = value;
        }
    } else {
        oam[0x200 + (oam_addr & 0x1F)] = value;
    }
    oam_addr = (uint16_t)((oam_addr + 1) & 0x3FF);
}

uint8_t PPU::readOAM() {
    const uint8_t v = oam_addr < 0x200 ? oam[oam_addr] : oam[0x200 + (oam_addr & 0x1F)];
    oam_addr = (uint16_t)((oam_addr + 1) & 0x3FF);
    return v;
}

void PPU::write(uint8_t reg, uint8_t v) {
    switch (reg) {
    case 0x00:
        if (line_active && (display & 0x80) && !(v & 0x80)) sprites_dirty = true;
        display = v;
        break;
    case 0x01:
        if (line_active && obsel != v) sprites_dirty = true;
        obsel = v;
        break;
    case 0x02:
        oam_base = (uint16_t)((oam_base & 0x100) | v);
        oam_addr = (uint16_t)(oam_base << 1);
        if (line_active && oam_rotate) sprites_dirty = true;
        break;
    case 0x03:
        oam_base = (uint16_t)((oam_base & 0x0FF) | ((v & 1) << 8));
        oam_rotate = v & 0x80;
        oam_addr = (uint16_t)(oam_base << 1);
        if (line_active && oam_rotate) sprites_dirty = true;
        break;
    case 0x04:
        writeOAM(v);
        if (line_active) sprites_dirty = true;
        break;
    case 0x05: bgmode = v; break;
    case 0x06: mosaic = v; break;
    case 0x07: case 0x08: case 0x09: case 0x0A:
        bg[reg - 0x07].map_base = (uint16_t)((v & 0xFC) << 8);
        bg[reg - 0x07].map_size = v & 3;
        break;
    case 0x0B:
        bg[0].char_base = (uint16_t)((v & 0x0F) << 12);
        bg[1].char_base = (uint16_t)((v >> 4) << 12);
        break;
    case 0x0C:
        bg[2].char_base = (uint16_t)((v & 0x0F) << 12);
        bg[3].char_base = (uint16_t)((v >> 4) << 12);
        break;
    case 0x0D: case 0x0F: case 0x11: case 0x13: {
        if (reg == 0x0D) { m7hofs = (int16_t)sext13((v << 8) | m7_latch); m7_latch = v; }
        Background& b = bg[(reg - 0x0D) >> 1];
        b.hofs = (uint16_t)(((v << 8) | (scroll_prev & ~7) | (hscroll_prev & 7)) & 0x3FF);
        scroll_prev = v;
        hscroll_prev = v;
        break;
    }
    case 0x0E: case 0x10: case 0x12: case 0x14: {
        if (reg == 0x0E) { m7vofs = (int16_t)sext13((v << 8) | m7_latch); m7_latch = v; }
        Background& b = bg[(reg - 0x0E) >> 1];
        b.vofs = (uint16_t)(((v << 8) | scroll_prev) & 0x3FF);
        scroll_prev = v;
        break;
    }
    case 0x15: vmain = v; break;
    case 0x16:
        vram_addr = (uint16_t)((vram_addr & 0xFF00) | v);
        prefetchVRAM();
        break;
    case 0x17:
        vram_addr = (uint16_t)((vram_addr & 0x00FF) | (v << 8));
        prefetchVRAM();
        break;
    case 0x18:
        if (vramAccessible()) { uint16_t& w = vram[vramMapped()]; w = (uint16_t)((w & 0xFF00) | v); }
        vramIncrement(false);
        break;
    case 0x19:
        if (vramAccessible()) { uint16_t& w = vram[vramMapped()]; w = (uint16_t)((w & 0x00FF) | (v << 8)); }
        vramIncrement(true);
        break;
    case 0x1A: m7sel = v; break;
    case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F: case 0x20: {
        const int n = reg - 0x1B;
        int value = (v << 8) | m7_latch;
        if (n >= 4) value = sext13(value);
        m7reg[n] = (int16_t)value;
        m7_latch = v;
        mpy = (int32_t)m7reg[0] * (int8_t)(m7reg[1] >> 8);
        break;
    }
    case 0x21: cgram_addr = v; cgram_high = false; break;
    case 0x22:
        if (!cgram_high) {
            cgram_latch = v;
        } else {
            if (line_active && cgram_addr >= 128) sprites_dirty = true;
            cgram[cgram_addr] = (uint16_t)(((v & 0x7F) << 8) | cgram_latch);
            ++cgram_addr;
        }
        cgram_high = !cgram_high;
        break;
    case 0x23: w12sel = v; break;
    case 0x24: w34sel = v; break;
    case 0x25: wobjsel = v; break;
    case 0x26: case 0x27: case 0x28: case 0x29: wh[reg - 0x26] = v; break;
    case 0x2A: wbglog = v; break;
    case 0x2B: wobjlog = v; break;
    case 0x2C: tm = v & 0x1F; break;
    case 0x2D: ts = v & 0x1F; break;
    case 0x2E: tmw = v & 0x1F; break;
    case 0x2F: tsw = v & 0x1F; break;
    case 0x30: cgwsel = v; break;
    case 0x31: cgadsub = v; break;
    case 0x32: {
        const uint16_t i = v & 31;
        if (v & 0x20) fixed = (uint16_t)((fixed & ~0x001F) | i);
        if (v & 0x40) fixed = (uint16_t)((fixed & ~0x03E0) | (i << 5));
        if (v & 0x80) fixed = (uint16_t)((fixed & ~0x7C00) | (i << 10));
        break;
    }
    case 0x33: setini = v; break;
    default: break;
    }
}

uint8_t PPU::read(uint8_t reg, uint8_t open_bus) {
    (void)open_bus;
    switch (reg) {
    case 0x34: return ppu1_bus = (uint8_t)mpy;
    case 0x35: return ppu1_bus = (uint8_t)(mpy >> 8);
    case 0x36: return ppu1_bus = (uint8_t)(mpy >> 16);
    case 0x38: return ppu1_bus = readOAM();
    case 0x39: {
        const uint8_t v = (uint8_t)vram_prefetch;
        if (!(vmain & 0x80)) { prefetchVRAM(); vramIncrement(false); }
        return ppu1_bus = v;
    }
    case 0x3A: {
        const uint8_t v = (uint8_t)(vram_prefetch >> 8);
        if (vmain & 0x80) { prefetchVRAM(); vramIncrement(true); }
        return ppu1_bus = v;
    }
    case 0x3B: {
        uint8_t v;
        if (!cgram_high) v = (uint8_t)cgram[cgram_addr];
        else { v = (uint8_t)((cgram[cgram_addr] >> 8) | (ppu2_bus & 0x80)); ++cgram_addr; }
        cgram_high = !cgram_high;
        return ppu2_bus = v;
    }
    case 0x3C: {
        const uint8_t v = hcount_high ? (uint8_t)(((latched_h >> 8) & 1) | (ppu2_bus & 0xFE)) : (uint8_t)latched_h;
        hcount_high = !hcount_high;
        return ppu2_bus = v;
    }
    case 0x3D: {
        const uint8_t v = vcount_high ? (uint8_t)(((latched_v >> 8) & 1) | (ppu2_bus & 0xFE)) : (uint8_t)latched_v;
        vcount_high = !vcount_high;
        return ppu2_bus = v;
    }
    case 0x3E:
        return ppu1_bus = (uint8_t)((stat_time_over ? 0x80 : 0) | (stat_range_over ? 0x40 : 0) | (ppu1_bus & 0x10) | 0x01);
    case 0x3F: {
        const uint8_t v = (uint8_t)((field ? 0x80 : 0) | (counter_latched ? 0x40 : 0) | (ppu2_bus & 0x20) |
                                    (pal_mode ? 0x10 : 0) | 0x03);
        counter_latched = false;
        hcount_high = vcount_high = false;
        return ppu2_bus = v;
    }
    default:
        return ppu1_bus;
    }
}

void PPU::latchCounters(uint16_t h, uint16_t v) {
    latched_h = h;
    latched_v = v;
    counter_latched = true;
}

void PPU::frameStart() {
    in_vblank = false;
    field = !field;
    stat_time_over = stat_range_over = false;
    hires_rows.fill(false);
    frame_hires = false;
    mosaic_origin = 1;
}

void PPU::vblankStart() {
    in_vblank = true;
    if (!(display & 0x80)) oam_addr = (uint16_t)(oam_base << 1);
}

void PPU::buildWindows(int x0, int x1) {
    const uint8_t used = (uint8_t)(((tmw | tsw) & 0x1F) | ((cgwsel & 0xF0) ? 0x20 : 0));
    if (!used) return;
    // which of the two windows covers each pixel, as a 2-bit index
    uint8_t cover[256];
    for (int x = x0; x < x1; ++x)
        cover[x] = (uint8_t)(((x >= wh[0] && x <= wh[1]) ? 2 : 0) | ((x >= wh[2] && x <= wh[3]) ? 1 : 0));
    for (int layer = 0; layer < 6; ++layer) {
        if (!(used & (1 << layer))) continue;
        uint8_t sel, logic;
        if (layer < 2) { sel = (uint8_t)((w12sel >> (layer * 4)) & 15); logic = (uint8_t)((wbglog >> (layer * 2)) & 3); }
        else if (layer < 4) { sel = (uint8_t)((w34sel >> ((layer - 2) * 4)) & 15); logic = (uint8_t)((wbglog >> (layer * 2)) & 3); }
        else if (layer == 4) { sel = wobjsel & 15; logic = wobjlog & 3; }
        else { sel = (uint8_t)(wobjsel >> 4); logic = (uint8_t)((wobjlog >> 2) & 3); }

        const bool e1 = sel & 2, i1 = sel & 1, e2 = sel & 8, i2 = sel & 4;
        auto& mask = window_mask[layer];
        if (!e1 && !e2) { std::fill(mask.begin() + x0, mask.begin() + x1, (uint8_t)0); continue; }
        uint8_t result[4];
        for (int c = 0; c < 4; ++c) {
            const bool in1 = ((c & 2) != 0) != i1;
            const bool in2 = ((c & 1) != 0) != i2;
            bool m;
            if (e1 && !e2) m = in1;
            else if (!e1) m = in2;
            else {
                switch (logic) {
                case 0: m = in1 || in2; break;
                case 1: m = in1 && in2; break;
                case 2: m = in1 != in2; break;
                default: m = in1 == in2; break;
                }
            }
            result[c] = m;
        }
        for (int x = x0; x < x1; ++x) mask[x] = result[cover[x]];
    }
}

uint16_t PPU::mapEntry(int n, int tx, int ty) const {
    const Background& b = bg[n];
    uint32_t addr = b.map_base + (uint32_t)((ty & 31) << 5) + (uint32_t)(tx & 31);
    if ((tx & 32) && (b.map_size & 1)) addr += 0x400;
    if ((ty & 32) && (b.map_size & 2)) addr += (b.map_size & 1) ? 0x800 : 0x400;
    return vram[addr & 0x7FFF];
}

void PPU::drawBackground(int n, int bpp, int v, bool hires, int x0, int x1) {
    Layer& out = line[n];
    const Background& b = bg[n];
    const int mode = bgmode & 7;
    const bool big = bgmode & (0x10 << n);
    const int tile_w = (hires || big) ? 16 : 8;
    const int tile_h = big ? 16 : 8;
    const int first = hires ? x0 * 2 : x0;
    const int last = hires ? x1 * 2 : x1;
    const bool opt = (mode == 2 || mode == 4 || mode == 6) && n < 2;
    const bool direct = bpp == 8 && (cgwsel & 1);
    const int pal_base = (mode == 0) ? n * 32 : 0;

    int y = v;
    if (mosaic & (1 << n)) {
        const int size = (mosaic >> 4) + 1;
        y = mosaic_origin + ((v - mosaic_origin) / size) * size;
    }
    // hi-res interlace walks the background two lines at a time, one field per frame
    if (hires && (setini & 0x01)) y = (y << 1) | (field ? 1 : 0);

    if (!opt) {
        const int shift_w = tile_w == 16 ? 4 : 3;
        const int shift_h = tile_h == 16 ? 4 : 3;
        const int px0 = hires ? b.hofs * 2 : b.hofs;
        const int py = b.vofs + y;
        const int ty = py >> shift_h;
        const int words_per_char = bpp * 4;
        uint8_t row[16];
        for (int x = first; x < last;) {
            const int px = px0 + x;
            const int in_tile = px & (tile_w - 1);
            const int span = std::min(tile_w - in_tile, last - x);
            const uint16_t entry = mapEntry(n, px >> shift_w, ty);
            int fy = py & (tile_h - 1);
            if (entry & 0x8000) fy = tile_h - 1 - fy;
            const int tile = entry & 0x3FF;
            const bool flip = entry & 0x4000;
            uint64_t any = 0;
            for (int half = 0; half < tile_w / 8; ++half) {
                const int hx = flip ? (tile_w / 8 - 1 - half) : half;
                const int ch = (tile + hx + ((fy >> 3) << 4)) & 0x3FF;
                const uint64_t bits = rowBits(vram.data(), b.char_base + (uint32_t)ch * words_per_char, fy & 7, bpp);
                any |= bits;
                for (int i = 0; i < 8; ++i) row[half * 8 + i] = (uint8_t)(bits >> ((flip ? 7 - i : i) * 8));
            }
            if (!any) {                     // a see-through row: nothing to draw
                x += span;
                continue;
            }
            const uint8_t pal = (entry >> 10) & 7;
            const uint8_t prio = (uint8_t)(((entry >> 13) & 1) + 1);
            const uint16_t* colors = cgram.data() + (bpp == 8 ? 0 : bpp == 4 ? pal * 16 : pal_base + pal * 4);
            for (int i = 0; i < span; ++i) {
                const uint8_t idx = row[in_tile + i];
                if (!idx) continue;
                out.color[x + i] = direct ? directColor(idx, pal) : colors[idx];
                out.prio[x + i] = prio;
            }
            x += span;
        }
    }

    int last_key = -1;
    uint8_t row[16];
    uint16_t entry = 0;

    for (int x = first; opt && x < last; ++x) {
        int hofs = b.hofs, vofs = b.vofs;
        if (opt) {
            const int lx = hires ? (x >> 1) : x;
            const int column = (lx + (b.hofs & 7)) >> 3;
            if (column > 0) {
                const int tx = (column - 1) + (bg[2].hofs >> 3);
                const int ty = bg[2].vofs >> 3;
                const uint16_t first = mapEntry(2, tx, ty);
                const uint16_t enable = (uint16_t)(0x2000 << n);
                if (mode == 4) {
                    if (first & enable) {
                        if (first & 0x8000) vofs = first & 0x3FF;
                        else hofs = (hofs & 7) | (first & 0x3F8);
                    }
                } else {
                    const uint16_t second = mapEntry(2, tx, ty + 1);
                    if (first & enable) hofs = (hofs & 7) | (first & 0x3F8);
                    if (second & enable) vofs = second & 0x3FF;
                }
            }
        }
        const int px = (hires ? hofs * 2 : hofs) + x;
        const int py = vofs + y;
        const int tx = px / tile_w, ty = py / tile_h;
        const int key = ((ty & 0x3FF) << 16) | ((tx & 0x3FF) << 6) | ((py & 15) << 1);
        if (key != last_key) {
            last_key = key;
            entry = mapEntry(n, tx, ty);
            int fy = py & (tile_h - 1);
            if (entry & 0x8000) fy = tile_h - 1 - fy;
            const int tile = entry & 0x3FF;
            const int words_per_char = bpp * 4;
            for (int half = 0; half < tile_w / 8; ++half) {
                const int hx = (entry & 0x4000) ? (tile_w / 8 - 1 - half) : half;
                const int ch = (tile + hx + ((fy >> 3) << 4)) & 0x3FF;
                uint8_t pixels[8];
                decodeRow(vram.data(), b.char_base + (uint32_t)ch * words_per_char, fy & 7, bpp, pixels);
                for (int i = 0; i < 8; ++i) row[half * 8 + i] = (entry & 0x4000) ? pixels[7 - i] : pixels[i];
            }
        }
        const uint8_t idx = row[px & (tile_w - 1)];
        if (!idx) continue;
        const uint8_t pal = (entry >> 10) & 7;
        uint16_t color;
        if (direct) color = directColor(idx, pal);
        else if (bpp == 8) color = cgram[idx];
        else if (bpp == 4) color = cgram[(pal * 16 + idx) & 0xFF];
        else color = cgram[(pal_base + pal * 4 + idx) & 0xFF];
        out.color[x] = color;
        out.prio[x] = (uint8_t)(((entry >> 13) & 1) + 1);
    }

    if (mosaic & (1 << n)) {
        const int size = ((mosaic >> 4) + 1) * (hires ? 2 : 1);
        for (int x = first; x < last; ++x) {
            const int src = x - x % size;
            out.color[x] = out.color[src];
            out.prio[x] = out.prio[src];
        }
    }
}

void PPU::drawMode7(int v, int x0, int x1) {
    const bool ext = setini & 0x40;
    int y = v;
    if (mosaic & 1) {
        const int size = (mosaic >> 4) + 1;
        y = mosaic_origin + ((v - mosaic_origin) / size) * size;
    }
    const int over = m7sel >> 6;
    const int sy = (m7sel & 2) ? 255 - y : y;
    const int a = m7reg[0], b = m7reg[1], c = m7reg[2], d = m7reg[3];
    const int cx = m7reg[4], cy = m7reg[5];
    const int dx = clip10(m7hofs - cx);
    const int dy = clip10(m7vofs - cy);
    // the hardware drops the low 6 bits of each product when it sets up a line
    const int origin_x = ((a * dx) & ~63) + ((b * dy) & ~63) + ((b * sy) & ~63) + cx * 256;
    const int origin_y = ((c * dx) & ~63) + ((d * dy) & ~63) + ((d * sy) & ~63) + cy * 256;
    const bool direct = cgwsel & 1;

    for (int x = x0; x < x1; ++x) {
        const int sx = (m7sel & 1) ? 255 - x : x;
        const int tx = (origin_x + a * sx) >> 8;
        const int ty = (origin_y + c * sx) >> 8;
        const bool outside = ((tx | ty) & ~1023) != 0;
        if (outside && over == 2) continue;
        int tile = 0;
        if (!(outside && over == 3)) tile = vram[(((ty & 1023) >> 3) << 7) | ((tx & 1023) >> 3)] & 0xFF;
        const uint8_t pix = (uint8_t)(vram[(tile << 6) | ((ty & 7) << 3) | (tx & 7)] >> 8);
        if (pix) {
            line[0].color[x] = direct ? directColor(pix, 0) : cgram[pix];
            line[0].prio[x] = 1;
        }
        if (ext && (pix & 0x7F)) {
            line[1].color[x] = cgram[pix & 0x7F];
            line[1].prio[x] = (uint8_t)((pix >> 7) + 1);
        }
    }

    if (mosaic & 0x03) {
        const int size = (mosaic >> 4) + 1;
        for (int layer = 0; layer < 2; ++layer) {
            if (!(mosaic & (1 << layer))) continue;
            for (int x = x0; x < x1; ++x) {
                const int src = x - x % size;
                line[layer].color[x] = line[layer].color[src];
                line[layer].prio[x] = line[layer].prio[src];
            }
        }
    }
}

void PPU::drawSprites(int v, bool draw, int x0) {
    Layer& out = line[4];
    const int row = v - 1;
    const int size_sel = obsel >> 5;
    const uint32_t name_base = (uint32_t)(obsel & 7) << 13;
    const uint32_t name_gap = (uint32_t)(((obsel >> 3) & 3) + 1) << 12;
    const int first = oam_rotate ? ((oam_base >> 1) & 0x7F) : 0;
    const int range_limit = sprite_limit ? 32 : 128;
    const int tile_limit = sprite_limit ? 34 : 1 << 20;
    const bool obj_interlace = setini & 0x02;

    int found[128];
    int count = 0;
    for (int i = 0; i < 128; ++i) {
        const int s = (first + i) & 127;
        const uint8_t high = (uint8_t)(oam[0x200 + (s >> 2)] >> ((s & 3) * 2));
        const int h = kObjSize[size_sel][(high >> 1) & 1][1];
        const int dy = (row - oam[s * 4 + 1]) & 0xFF;
        if (dy >= (obj_interlace ? h >> 1 : h)) continue;
        const int w = kObjSize[size_sel][(high >> 1) & 1][0];
        int x = oam[s * 4] | ((high & 1) << 8);
        if (x >= 256) x -= 512;
        if (!((x > -w && x < 256) || x == -256)) continue;
        if (count == range_limit) {
            stat_range_over = true;
            break;
        }
        found[count++] = s;
    }

    int tiles = 0;
    for (int k = count - 1; k >= 0; --k) {
        const int s = found[k];
        const uint8_t high = (uint8_t)(oam[0x200 + (s >> 2)] >> ((s & 3) * 2));
        const bool large = (high >> 1) & 1;
        const int w = kObjSize[size_sel][large][0];
        const int h = kObjSize[size_sel][large][1];
        int x = oam[s * 4] | ((high & 1) << 8);
        if (x >= 256) x -= 512;
        const uint8_t attr = oam[s * 4 + 3];
        int dy = (row - oam[s * 4 + 1]) & 0xFF;
        if (obj_interlace) dy = (dy << 1) | (field ? 1 : 0);   // half-height sprites, one field per frame
        if (attr & 0x80) dy = h - 1 - dy;
        const int tile = oam[s * 4 + 2] | ((attr & 1) << 8);
        const int pal = (attr >> 1) & 7;
        const uint8_t prio = (uint8_t)(((attr >> 4) & 3) + 1);

        for (int col = 0; col < w / 8; ++col) {
            const int sx0 = x + col * 8;
            const bool offscreen = sx0 <= -8 || sx0 >= 256;
            if (offscreen && x != -256) continue;
            if (++tiles > tile_limit) {
                stat_time_over = true;
                return;
            }
            if (!draw || offscreen) continue;
            const int src_col = (attr & 0x40) ? (w / 8 - 1 - col) : col;
            // columns wrap inside the low nibble, rows inside the 16-row table
            const int t = (tile & 0x100) | ((((tile >> 4) + (dy >> 3)) & 0x0F) << 4) | ((tile + src_col) & 0x0F);
            const uint32_t addr = name_base + ((t & 0x100) ? name_gap : 0) + (uint32_t)(t & 0xFF) * 16;
            uint8_t pixels[8];
            decodeRow(vram.data(), addr, dy & 7, 4, pixels);
            for (int i = 0; i < 8; ++i) {
                const int sx = sx0 + i;
                if (sx < x0 || sx >= 256) continue;
                const uint8_t p = (attr & 0x40) ? pixels[7 - i] : pixels[i];
                if (!p) continue;
                out.color[sx] = cgram[128 + pal * 16 + p];
                out.prio[sx] = prio;
                out.math_ok[sx] = pal >= 4;
            }
        }
    }
}

namespace {
const DepthTable& depthFor(uint8_t bgmode, uint8_t setini) {
    switch (bgmode & 7) {
    case 0: return kMode0;
    case 1: return (bgmode & 0x08) ? kMode1Hi : kMode1;
    case 6: return kMode6;
    case 7: return (setini & 0x40) ? kMode7Ext : kMode7;
    default: return kMode2;
    }
}
} // namespace

int PPU::zOrder(int layer, int prio) const {
    return depthFor(bgmode, setini).depth[layer][prio & 3];
}

uint16_t PPU::blend(uint16_t a, uint16_t b, bool subtract, bool half) const {
    int r = a & 31, g = (a >> 5) & 31, bl = (a >> 10) & 31;
    const int r2 = b & 31, g2 = (b >> 5) & 31, b2 = (b >> 10) & 31;
    if (subtract) {
        r = std::max(0, r - r2); g = std::max(0, g - g2); bl = std::max(0, bl - b2);
    } else {
        r += r2; g += g2; bl += b2;
    }
    if (half) { r >>= 1; g >>= 1; bl >>= 1; }
    return (uint16_t)(std::min(r, 31) | (std::min(g, 31) << 5) | (std::min(bl, 31) << 10));
}

void PPU::compose(int v, bool hires, bool pseudo, int x0, int x1) {
    const int row = v - 1;
    uint32_t* dst = &framebuffer[(std::size_t)row * kWidth];
    uint32_t* raw = &rawbuffer[(std::size_t)row * kWidth];
    const int bright = display & 15;
    const uint32_t level = (uint32_t)bright << 16;
    const uint8_t* lv = kLevels.v[bright];
    const auto shade = [lv](uint16_t c) -> uint32_t {
        return 0xFF000000u | ((uint32_t)lv[c & 31] << 16) | ((uint32_t)lv[(c >> 5) & 31] << 8) | lv[(c >> 10) & 31];
    };
    const DepthTable& depth_of = depthFor(bgmode, setini);

    // depth by layer and stored priority (0 = transparent)
    uint8_t ztab[5][5];
    for (int layer = 0; layer < 5; ++layer) {
        ztab[layer][0] = 0;
        for (int p = 1; p < 5; ++p) ztab[layer][p] = depth_of.depth[layer][(p - 1) & 3];
    }
    struct Screen { int count = 0; int layer[5]; bool windowed[5]; };
    const auto screen = [](uint8_t on, uint8_t win) {
        Screen sc;
        for (int layer = 0; layer < 5; ++layer)
            if (on & (1 << layer)) {
                sc.layer[sc.count] = layer;
                sc.windowed[sc.count++] = win & (1 << layer);
            }
        return sc;
    };
    const Screen main_screen_layers = screen(tm & user_main, tmw), sub_screen_layers = screen(ts & user_sub, tsw);

    // front-most pixel of each screen, one layer at a time across the segment
    struct Front { uint8_t z[256]; uint8_t src[256]; uint8_t math_ok[256]; uint16_t color[256]; };
    const auto front = [&](const Screen& sc, bool sub_side, Front& f) {
        for (int x = x0; x < x1; ++x) {
            f.z[x] = 0;
            f.src[x] = 5;
            f.math_ok[x] = 1;
            f.color[x] = cgram[0];
        }
        for (int i = 0; i < sc.count; ++i) {
            const int layer = sc.layer[i];
            const uint8_t* zt = ztab[layer];
            const Layer& l = line[layer];
            const uint8_t* mask = window_mask[layer].data();
            const bool windowed = sc.windowed[i];
            const int step = (hires && layer != 4) ? 2 : 1;
            const int offset = (hires && layer != 4 && !sub_side) ? 1 : 0;
            if (!windowed && step == 1) {
                const uint8_t* prio = l.prio.data();
                const uint16_t* col = l.color.data();
                const uint8_t* mok = l.math_ok.data();
                if (layer != 4) {
                    for (int x = x0; x < x1; ++x) {
                        const uint8_t z = zt[prio[x]];
                        if (z > f.z[x]) {
                            f.z[x] = z;
                            f.src[x] = (uint8_t)layer;
                            f.color[x] = col[x];
                            f.math_ok[x] = 1;
                        }
                    }
                } else {
                    for (int x = x0; x < x1; ++x) {
                        const uint8_t z = zt[prio[x]];
                        if (z > f.z[x]) {
                            f.z[x] = z;
                            f.src[x] = 4;
                            f.color[x] = col[x];
                            f.math_ok[x] = mok[x];
                        }
                    }
                }
            } else {
                for (int x = x0; x < x1; ++x) {
                    if (windowed && mask[x]) continue;
                    const int col = x * step + offset;
                    const uint8_t z = zt[l.prio[col]];
                    if (z > f.z[x]) {
                        f.z[x] = z;
                        f.src[x] = (uint8_t)layer;
                        f.color[x] = l.color[col];
                        f.math_ok[x] = layer != 4 || l.math_ok[col];
                    }
                }
            }
        }
    };

    const int black_region = (cgwsel >> 6) & 3;
    const int math_region = (cgwsel >> 4) & 3;
    const bool use_sub = cgwsel & 0x02;
    Front m, sub;
    front(main_screen_layers, false, m);
    const bool any_sub = hires || pseudo || (use_sub && (cgadsub & 0x3F));
    if (any_sub) front(sub_screen_layers, true, sub);

    if (!hires && !pseudo && black_region == 0 && (!color_math_on || !(cgadsub & 0x3F) || math_region == 3)) {
        for (int x = x0; x < x1; ++x) {
            const uint16_t color = m.color[x];
            const uint32_t c = shade(color);
            dst[x * 2] = c;
            dst[x * 2 + 1] = c;
            raw[x * 2] = raw[x * 2 + 1] = color | level;
        }
        return;
    }

    for (int x = x0; x < x1; ++x) {
        const bool win = window_mask[5][x];
        const bool force_black = black_region == 3 || (black_region == 1 && !win) || (black_region == 2 && win);
        const bool math_window = math_region == 0 || (math_region == 1 && win) || (math_region == 2 && !win);

        uint16_t color = force_black ? 0 : m.color[x];
        const uint8_t layer_bit = (uint8_t)(1 << m.src[x]);
        const bool need_sub = hires || pseudo || (use_sub && (cgadsub & layer_bit));
        const int sub_src = need_sub ? sub.src[x] : 5;

        if (color_math_on && math_window && (cgadsub & layer_bit) && m.math_ok[x]) {
            bool half = (cgadsub & 0x40) && !force_black;
            uint16_t addend = fixed;
            if (use_sub) {
                if (sub_src == 5) half = false;
                else addend = sub.color[x];
            }
            color = blend(color, addend, cgadsub & 0x80, half);
        }

        if (hires || pseudo) {
            const uint16_t left = sub_src == 5 ? cgram[0] : sub.color[x];
            dst[x * 2] = shade(left);
            dst[x * 2 + 1] = shade(color);
            raw[x * 2] = left | level;
            raw[x * 2 + 1] = color | level;
        } else {
            const uint32_t c = shade(color);
            dst[x * 2] = c;
            dst[x * 2 + 1] = c;
            raw[x * 2] = raw[x * 2 + 1] = color | level;
        }
    }
}

void PPU::lineStart(int v) {
    line_active = v >= 1 && v <= kHeight;
    if (!line_active) return;
    cur_line = v;
    cur_x = 0;
    sprites_dirty = false;
    if (render_on) {
        hires_rows[v - 1] = false;
        const int mode = bgmode & 7;
        line_hires_cleared = (mode == 5 || mode == 6);
        const std::size_t bg_len = line_hires_cleared ? 512 : 256;
        for (int i = 0; i < 4; ++i) std::memset(line[i].prio.data(), 0, bg_len);
        std::memset(line[4].prio.data(), 0, 256);
        std::memset(line[4].math_ok.data(), 0, 256);
    }
    if (!(display & 0x80)) drawSprites(v, render_on);
}

void PPU::catchUp(int hclock) {
    if (!line_active) return;
    const int x = std::clamp((hclock - 84) >> 2, 0, 256);
    if (x > cur_x) {
        renderSegment(cur_x, x);
        cur_x = x;
    }
}

void PPU::lineEnd() {
    if (!line_active) return;
    if (cur_x < 256) renderSegment(cur_x, 256);
    cur_x = 256;
    line_active = false;
}

void PPU::renderSegment(int x0, int x1) {
    if (!render_on) return;
    const int v = cur_line;
    const int row = v - 1;
    if (display & 0x80) {
        std::fill(&framebuffer[(std::size_t)row * kWidth + x0 * 2], &framebuffer[(std::size_t)row * kWidth + x1 * 2], 0xFF000000u);
        std::fill(&rawbuffer[(std::size_t)row * kWidth + x0 * 2], &rawbuffer[(std::size_t)row * kWidth + x1 * 2], 0u);
        return;
    }

    const int mode = bgmode & 7;
    const bool hires = mode == 5 || mode == 6;
    const bool pseudo = !hires && (setini & 0x08);
    if (hires && !line_hires_cleared) {
        for (int i = 0; i < 4; ++i) std::memset(line[i].prio.data() + 256, 0, 256);
        line_hires_cleared = true;
    }
    if (sprites_dirty) {
        std::fill(line[4].prio.begin() + x0, line[4].prio.begin() + 256, (uint8_t)0);
        std::fill(line[4].math_ok.begin() + x0, line[4].math_ok.begin() + 256, (uint8_t)0);
        drawSprites(v, true, x0);
        sprites_dirty = false;
    }
    buildWindows(x0, x1);

    const uint8_t want = (uint8_t)((tm & user_main) | (ts & user_sub));
    const auto layer = [&](int n, int bpp) { if (want & (1 << n)) drawBackground(n, bpp, v, hires, x0, x1); };
    switch (mode) {
    case 0: layer(0, 2); layer(1, 2); layer(2, 2); layer(3, 2); break;
    case 1: layer(0, 4); layer(1, 4); layer(2, 2); break;
    case 2: layer(0, 4); layer(1, 4); break;
    case 3: layer(0, 8); layer(1, 4); break;
    case 4: layer(0, 8); layer(1, 2); break;
    case 5: layer(0, 4); layer(1, 2); break;
    case 6: layer(0, 4); break;
    default: if (want & 0x03) drawMode7(v, x0, x1); break;
    }

    compose(v, hires, pseudo, x0, x1);
    if (hires || pseudo) {
        hires_rows[row] = true;
        frame_hires = true;
    }
}

void PPU::serialize(State& s) {
    s.tag("PPU ");
    s.all(vram, cgram, oam, display, obsel, oam_base, oam_addr, oam_rotate, oam_latch, bgmode, mosaic, bg,
          scroll_prev, hscroll_prev, vmain, vram_addr, vram_prefetch, m7sel, m7reg, m7hofs, m7vofs, m7_latch,
          cgram_addr, cgram_high, cgram_latch, w12sel, w34sel, wobjsel, wh, wbglog, wobjlog, tm, ts, tmw, tsw,
          cgwsel, cgadsub, fixed, setini, mpy, ppu1_bus, ppu2_bus);
    s.all(latched_h, latched_v, counter_latched, hcount_high, vcount_high, in_vblank, pal_mode, field,
          stat_time_over, stat_range_over, mosaic_origin, cur_line, cur_x, line_active, line);
    if (!s.saving) {
        sprites_dirty = false;
        line_hires_cleared = true;
        if (cur_line < 1 || cur_line > kHeight) { cur_line = 0; line_active = false; }
        cur_x = std::clamp(cur_x, 0, 256);
    }
}

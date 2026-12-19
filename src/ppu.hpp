// Picture processing: VRAM/OAM/CGRAM, the $2100-$213F registers and the
// renderer (modes 0-7, offset-per-tile, mosaic, windows, color math, hi-res).
//
// A line is drawn in pieces as the beam moves: every register write first
// draws the pixels up to the current dot, so mid-line changes show up.
// Output is a 512x240 ARGB frame; low-res pixels are doubled.

#pragma once

#include <array>
#include <cstdint>
#include <vector>

class State;

class PPU {
public:
    static constexpr int kWidth = 512;
    static constexpr int kHeight = 240;

    PPU();
    void reset();
    void serialize(State& s);

    uint8_t read(uint8_t reg, uint8_t open_bus);
    void write(uint8_t reg, uint8_t value);

    // called by the bus as the frame progresses
    void frameStart();
    void vblankStart();
    void lineStart(int v);                        // v = 1..239
    void catchUp(int hclock);                     // draw up to the given master clock of the line
    void lineEnd();
    void latchCounters(uint16_t h, uint16_t v);
    void setPAL(bool pal) { pal_mode = pal; }

    bool overscan() const { return setini & 0x04; }
    bool interlace() const { return setini & 0x01; }
    int visibleLines() const { return overscan() ? 239 : 224; }
    bool lineIsHiRes(int row) const { return row >= 0 && row < kHeight && hires_rows[row]; }
    bool frameUsedHiRes() const { return frame_hires; }
    const uint32_t* frame() const { return framebuffer.data(); }
    // 15-bit color before the brightness stage, brightness in bits 16-19
    const uint32_t* rawFrame() const { return rawbuffer.data(); }

    void setLayerMask(uint8_t main_mask, uint8_t sub_mask) { user_main = main_mask; user_sub = sub_mask; }
    uint8_t layerMaskMain() const { return user_main; }
    uint8_t layerMaskSub() const { return user_sub; }
    void setSpriteLimit(bool on) { sprite_limit = on; }
    void setColorMath(bool on) { color_math_on = on; }
    bool colorMath() const { return color_math_on; }

    const uint8_t* vramBytes() const { return reinterpret_cast<const uint8_t*>(vram.data()); }
    const uint16_t* vramWords() const { return vram.data(); }
    const uint16_t* cgramWords() const { return cgram.data(); }
    const uint8_t* oamBytes() const { return oam.data(); }
    uint16_t* vramWords() { return vram.data(); }
    uint16_t* cgramWords() { return cgram.data(); }
    uint8_t* oamBytes() { return oam.data(); }
    uint8_t bgMode() const { return bgmode & 7; }
    uint8_t inidisp() const { return display; }
    uint8_t mainLayers() const { return tm; }
    uint8_t subLayers() const { return ts; }
    uint8_t mathControl() const { return cgadsub; }
    uint8_t windowControl() const { return cgwsel; }
    uint16_t bgHScroll(int n) const { return bg[n & 3].hofs; }
    uint16_t bgVScroll(int n) const { return bg[n & 3].vofs; }
    uint16_t bgMapBase(int n) const { return bg[n & 3].map_base; }
    uint16_t bgCharBase(int n) const { return bg[n & 3].char_base; }
    uint16_t vramAddress() const { return vram_addr; }
    int16_t m7(int n) const { return m7reg[n % 6]; }
    uint8_t m7Select() const { return m7sel; }
    uint8_t objSelect() const { return obsel; }
    uint16_t fixedColor() const { return fixed; }
    bool timeOver() const { return stat_time_over; }
    bool rangeOver() const { return stat_range_over; }

    static uint32_t toARGB(uint16_t bgr);

    // with drawing off, lines are only scanned for the sprite flags
    void setRendering(bool on) { render_on = on; }
    bool rendering() const { return render_on; }

private:
    struct Background {
        uint16_t map_base = 0;      // word address
        uint8_t map_size = 0;       // SC bits
        uint16_t char_base = 0;     // word address
        uint16_t hofs = 0, vofs = 0;
    };

    // a single line of one layer: color, z-order key and source info
    struct Layer {
        std::array<uint16_t, 512> color{};
        std::array<uint8_t, 512> prio{};      // 0 = transparent, else priority + 1
        std::array<uint8_t, 512> math_ok{};   // OBJ: only palettes 4-7 take part in color math
    };

    std::array<uint16_t, 0x8000> vram{};
    std::array<uint16_t, 256> cgram{};
    std::array<uint8_t, 544> oam{};
    std::vector<uint32_t> framebuffer;
    std::vector<uint32_t> rawbuffer;
    std::array<bool, kHeight> hires_rows{};
    bool frame_hires = false;

    uint8_t display = 0x80;
    uint8_t obsel = 0;
    uint16_t oam_base = 0;          // word address from $2102/3
    uint16_t oam_addr = 0;          // byte address
    bool oam_rotate = false;
    uint8_t oam_latch = 0;
    uint8_t bgmode = 0, mosaic = 0;
    std::array<Background, 4> bg{};
    uint8_t scroll_prev = 0, hscroll_prev = 0;
    uint8_t vmain = 0;
    uint16_t vram_addr = 0;
    uint16_t vram_prefetch = 0;
    uint8_t m7sel = 0;
    std::array<int16_t, 6> m7reg{};       // A B C D X Y
    int16_t m7hofs = 0, m7vofs = 0;
    uint8_t m7_latch = 0;
    uint8_t cgram_addr = 0;
    bool cgram_high = false;
    uint8_t cgram_latch = 0;
    uint8_t w12sel = 0, w34sel = 0, wobjsel = 0;
    uint8_t wh[4] = {};
    uint8_t wbglog = 0, wobjlog = 0;
    uint8_t tm = 0, ts = 0, tmw = 0, tsw = 0;
    uint8_t cgwsel = 0, cgadsub = 0;
    uint16_t fixed = 0;
    uint8_t setini = 0;
    int32_t mpy = 0;
    uint8_t ppu1_bus = 0, ppu2_bus = 0;

    uint16_t latched_h = 0, latched_v = 0;
    bool counter_latched = false;
    bool hcount_high = false, vcount_high = false;
    bool in_vblank = false;
    bool pal_mode = false;
    bool field = false;
    bool stat_time_over = false, stat_range_over = false;
    int mosaic_origin = 1;

    uint8_t user_main = 0x1F, user_sub = 0x1F;
    bool sprite_limit = true;
    bool color_math_on = true;
    bool render_on = true;

    // line scratch
    int cur_line = 0;
    int cur_x = 0;
    bool line_active = false;
    bool sprites_dirty = false;
    bool line_hires_cleared = false;
    std::array<Layer, 5> line{};
    std::array<std::array<uint8_t, 256>, 6> window_mask{};

    bool vramAccessible() const { return (display & 0x80) || in_vblank; }
    uint16_t vramMapped() const;
    void prefetchVRAM();
    void vramIncrement(bool high);
    void writeOAM(uint8_t value);
    uint8_t readOAM();

    void buildWindows(int x0, int x1);
    void drawBackground(int n, int bpp, int v, bool hires, int x0, int x1);
    void drawMode7(int v, int x0, int x1);
    void drawSprites(int v, bool draw, int x0 = 0);
    uint16_t mapEntry(int n, int tx, int ty) const;
    int zOrder(int layer, int prio) const;
    void compose(int v, bool hires, bool pseudo, int x0, int x1);
    void renderSegment(int x0, int x1);
    uint16_t blend(uint16_t main, uint16_t sub, bool subtract, bool half) const;
};

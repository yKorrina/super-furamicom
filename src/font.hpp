#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace font {

struct Bitmap {
    int width = 0, height = 0;
    int left = 0, top = 0;          // offset from the pen position to the top-left pixel
    float advance = 0;
    std::vector<uint8_t> alpha;
};

class Face {
public:
    bool load(const std::string& path);
    bool loadMemory(std::vector<uint8_t> bytes);
    bool valid() const { return !data.empty(); }

    int glyphIndex(uint32_t codepoint) const;
    float ascent(float px) const { return ascender * px / units_per_em; }
    float descent(float px) const { return -descender * px / units_per_em; }
    float lineGap(float px) const { return line_gap * px / units_per_em; }
    float advance(int glyph, float px) const;
    float kerning(int left, int right, float px) const;
    float snappedSize(float px) const;
    void render(int glyph, float px, Bitmap& out) const;

private:
    struct Point { float x, y; bool on; };

    std::vector<uint8_t> data;
    uint32_t cmap = 0, cmap_format = 0, loca = 0, glyf = 0, hmtx = 0, kern = 0;
    int units_per_em = 2048;
    int ascender = 0, descender = 0, line_gap = 0;
    int long_loca = 0;
    int metric_count = 0;
    int glyph_count = 0;
    float x_height = 0;
    std::unordered_map<uint32_t, int16_t> kern_pairs;

    uint8_t u8(uint32_t at) const { return at < data.size() ? data[at] : 0; }
    uint16_t u16(uint32_t at) const { return (uint16_t)(u8(at) << 8 | u8(at + 1)); }
    int16_t s16(uint32_t at) const { return (int16_t)u16(at); }
    uint32_t u32(uint32_t at) const { return (uint32_t)u16(at) << 16 | u16(at + 2); }

    bool parse(uint32_t directory);
    bool glyphRange(int glyph, uint32_t& start, uint32_t& end) const;
    void outline(int glyph, std::vector<std::vector<Point>>& contours, int depth = 0) const;
};

enum Style { Regular, Bold, Mono, StyleCount };

class Library {
public:
    // Finds system fonts; returns false when none could be loaded.
    bool init();
    bool ready() const { return faces[Regular] != nullptr; }

    const Bitmap& glyph(Style s, float px, uint32_t codepoint);
    float advance(Style s, float px, uint32_t codepoint);
    float ascent(Style s, float px) const;
    float lineHeight(Style s, float px) const;

private:
    std::unique_ptr<Face> faces[StyleCount];
    std::vector<std::unique_ptr<Face>> fallbacks;
    std::unordered_map<uint64_t, Bitmap> cache;

    const Face* faceFor(Style s, uint32_t codepoint, int& glyph) const;
};

Library& library();
uint32_t nextCodepoint(const std::string& s, std::size_t& i);

} // namespace font

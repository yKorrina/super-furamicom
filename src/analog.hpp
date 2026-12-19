#pragma once

#include <cstdint>
#include <vector>

namespace analog {

enum class Output : int { RGB, Component, SVideo, Composite };

// One sample per master clock (21.477 MHz on NTSC), so the color subcarrier
// is exactly six samples long. A line is 1364 samples starting at the
// leading edge of horizontal sync; a frame starts with vertical sync.
constexpr int kLineSamples = 1364;
constexpr int kFrameLines = 262;
constexpr int kSyncEnd = 101;
constexpr int kBurstStart = 114;
constexpr int kBurstEnd = 168;
constexpr int kPictureStart = 287;
constexpr int kPictureSamples = 1024;
constexpr int kFirstPictureLine = 20;   // signal line carrying the PPU's line 1

struct Signal {
    Output format = Output::Composite;
    int channels = 0;
    const char* names[4] = {};
    double sample_rate = 21477272.0;
    std::vector<float> ch[4];          // volts, kFrameLines * kLineSamples each
};

struct Levels {
    float setup_ire = 7.5f;            // black level above blanking (0 for Japanese sets)
    float chroma_gain = 1.0f;
};

class Encoder {
public:
    // raw is the PPU's rawFrame(): 512 pixels a line, 15-bit color plus brightness.
    void encode(const uint32_t* raw, int visible_lines, bool interlace, Output out, Signal& s);
    Levels levels;

private:
    uint64_t frame_clock = 0;
    bool short_frame = false;
};

class Decoder {
public:
    // Turns the signal back into a 512 x lines picture the way a TV would.
    void decode(const Signal& s, int visible_lines, uint32_t* argb, int pitch);
    Levels levels;
    float sharpness = 0.5f;
    float hue_deg = 0.0f;        // -45..45 (NTSC)
    float saturation = 1.0f;     // 0..2
    bool comb_filter = true;
    float noise = 0.0f;          // 0..1
    bool rgb_bandwidth = false;
};

} // namespace analog

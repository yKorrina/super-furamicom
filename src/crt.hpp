#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace crt {

enum class Mask : int { None = 0, ApertureGrille = 1, SlotMask = 2, ShadowMask = 3 };
enum class Preset : int { Custom = 0, ConsumerTV = 1, PVM = 2, Arcade = 3, LivingRoom = 4 };

struct Params {
    bool enabled = false;
    Mask mask = Mask::ApertureGrille;
    float scanline_strength = 0.45f;
    float mask_strength = 0.25f;
    float bloom = 0.20f;
    float curvature = 0.12f;
    float vignette = 0.18f;
    float convergence = 0.0f;
    float gamma = 2.4f;            // 1.8..2.8
    float brightness = 0.0f;       // -0.5..0.5
    float contrast = 1.0f;         // 0.5..1.5
    float saturation = 1.0f;       // 0..2
    float noise = 0.0f;
};

Params presetParams(Preset p);

struct Point { float x, y; };

// Destination to source, both in normalized screen coordinates [-1, 1].
constexpr Point warp(float x, float y, float curvature) {
    const float bend = 0.24f * curvature;
    return {x * (1.0f + bend * y * y), y * (1.0f + bend * x * x)};
}

class Filter {
public:
    // Separate ARGB8888 buffers. Pitches are in pixels, not bytes.
    void apply(const uint32_t* src, int src_w, int src_h, int src_pitch,
               uint32_t* dst, int dst_w, int dst_h, int dst_pitch,
               const Params& params, bool interlace = false, uint32_t frame_index = 0);

private:
    struct alignas(16) Pixel { float r, g, b, unused = 0.0f; };
    struct Sample {
        uint32_t pixel;
        int8_t red, blue;
        uint16_t dy;
        std::array<uint16_t, 4> weights;
    };

    static Pixel mix(Pixel a, Pixel b, float t);
    static Pixel blur(Pixel a, Pixel b, Pixel c);
    static std::array<Pixel, 24> maskTile(Mask mask, float strength);
    void prepareGeometry(int w, int h, int sw, int sh, float curvature, float vignette,
                         float convergence, int phases, unsigned field_index);
    void prepareGamma(float gamma);
    void preparePicture(const uint32_t* src, int w, int h, int pitch,
                        float bloom, float brightness, float contrast, float saturation);
    void prepareTrace(int w, int h, int phases, float scan, float bloom, uint32_t frame_index, bool reset);

    int width_ = 0, height_ = 0, src_width_ = 0, src_height_ = 0;
    float curvature_ = -1.0f, vignette_ = -1.0f, convergence_ = -1.0f, gamma_ = -1.0f;
    float scan_ = -1.0f;
    int trace_phases_ = 0, lut_phases_ = 0;
    uint32_t last_frame_ = 0;
    std::array<std::vector<Sample>, 3> geometry_;
    std::array<std::array<uint32_t, 2>, 3> noise_offsets_{};
    std::array<float, 256> input_{};
    std::array<uint8_t, 4096> output_{};
    static constexpr int max_phases = 12, levels = 64;
    std::array<std::array<std::array<float, levels>, 3>, max_phases> beam_weights_{};
    std::vector<Pixel> picture_, horizontal_, glow_, spot_, trace_;
    std::vector<uint8_t> current_;
};

} // namespace crt

#include "crt.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace crt {
namespace {

float range(float value, float low, float high, float fallback = 0.0f) {
    return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
}

float luma(float r, float g, float b) {
    return 0.2126f * r + 0.7152f * g + 0.0722f * b;
}

void copyPicture(const uint32_t* src, int sw, int sh, int sp,
                 uint32_t* dst, int dw, int dh, int dp) {
    for (int y = 0; y < dh; ++y) {
        const auto* row = src + std::size_t((int64_t(y) * sh + sh / 2) / dh) * sp;
        auto* out = dst + std::size_t(y) * dp;
        if (sw == dw) {
            std::copy_n(row, dw, out);
        } else {
            for (int x = 0; x < dw; ++x) out[x] = row[(int64_t(x) * sw + sw / 2) / dw];
        }
    }
}

} // namespace

Params presetParams(Preset p) {
    switch (p) {
        case Preset::ConsumerTV:
            return {true, Mask::SlotMask, 0.45f, 0.30f, 0.23f, 0.22f, 0.19f,
                    0.16f, 2.35f, 0.0f, 1.0f, 1.03f, 0.02f};
        case Preset::PVM:
            return {true, Mask::ApertureGrille, 0.62f, 0.28f, 0.10f, 0.03f, 0.08f,
                    0.0f, 2.4f, 0.0f, 1.04f, 1.0f, 0.0f};
        case Preset::Arcade:
            return {true, Mask::ShadowMask, 0.53f, 0.42f, 0.32f, 0.28f, 0.22f,
                    0.11f, 2.45f, 0.0f, 1.14f, 1.08f, 0.0f};
        case Preset::LivingRoom:
            return {true, Mask::SlotMask, 0.34f, 0.22f, 0.34f, 0.32f, 0.30f,
                    0.24f, 2.25f, 0.0f, 0.96f, 0.92f, 0.07f};
        default:
            return {};
    }
}

Filter::Pixel Filter::mix(Pixel a, Pixel b, float t) {
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}

Filter::Pixel Filter::blur(Pixel a, Pixel b, Pixel c) {
    return mix(b, mix(a, c, 0.5f), 0.5f);
}

std::array<Filter::Pixel, 24> Filter::maskTile(Mask mask, float strength) {
    std::array<Pixel, 24> tile;
    const Pixel neutral{1.0f, 1.0f, 1.0f};
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 6; ++x) {
            int gun = x % 3;
            float dim = 0.62f, lit = 1.76f; // unit average per channel across the grille
            switch (mask) {
                case Mask::ApertureGrille:
                    break;
                case Mask::SlotMask:
                    if ((y + 2 * (x / 3)) % 4 == 3) dim = lit = 0.55f;
                    else { dim *= 1.15f; lit *= 1.15f; }
                    break;
                case Mask::ShadowMask:
                    gun = (x / 2 + (y & 1)) % 3;
                    if ((x + y) & 1) dim = lit = 0.70f;
                    else { dim *= 1.30f; lit *= 1.30f; }
                    break;
                default:
                    dim = lit = 1.0f;
                    break;
            }
            tile[y * 6 + x] = mix(neutral, {gun == 0 ? lit : dim, gun == 1 ? lit : dim,
                                           gun == 2 ? lit : dim}, strength);
        }
    }
    return tile;
}

void Filter::prepareGeometry(int w, int h, float curvature, float vignette) {
    if (width_ == w && height_ == h && curvature_ == curvature && vignette_ == vignette) return;
    geometry_.resize(std::size_t(w) * h);
    width_ = w;
    height_ = h;
    curvature_ = curvature;
    vignette_ = vignette;
    const float bend = 0.24f * curvature;
    for (int y = 0; y < h; ++y) {
        const float ny = (y + 0.5f) * (2.0f / h) - 1.0f;
        auto* row = geometry_.data() + std::size_t(y) * w;
        for (int x = 0; x < w; ++x) {
            const float nx = (x + 0.5f) * (2.0f / w) - 1.0f;
            const float u = nx * (1.0f + bend * ny * ny);
            const float v = ny * (1.0f + bend * nx * nx);
            const float edge = std::min((1.0f - std::abs(u)) * w, (1.0f - std::abs(v)) * h);
            const float falloff = 1.0f - vignette * (nx * nx + ny * ny) * 0.45f;
            row[x] = {(u + 1.0f) * 0.5f, (v + 1.0f) * 0.5f,
                      std::clamp(edge, 0.0f, 1.0f) * falloff};
        }
    }
}

void Filter::prepareGamma(float gamma) {
    if (gamma_ == gamma) return;
    if (gamma_ < 0.0f) {
        for (std::size_t i = 0; i < output_.size(); ++i) {
            const float linear = float(i) / float(output_.size() - 1);
            const float code = linear <= 0.0031308f ? 12.92f * linear :
                1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
            output_[i] = uint8_t(code * 255.0f + 0.5f);
        }
    }
    gamma_ = gamma;
    for (std::size_t i = 0; i < input_.size(); ++i) {
        const float code = float(i) / 255.0f;
        const float linear = code <= 0.04045f ? code / 12.92f :
            std::pow((code + 0.055f) / 1.055f, 2.4f);
        input_[i] = std::pow(linear, gamma / 2.4f);
    }
}

const Filter::Pixel* Filter::preparePicture(const uint32_t* src, int w, int h, int pitch,
                                            float bloom, float brightness, float contrast, float saturation) {
    picture_.resize(std::size_t(w) * h);
    const float bias = 0.18f * (1.0f - contrast) + brightness;
    const bool adjust = bias != 0.0f || contrast != 1.0f || saturation != 1.0f;
    for (int y = 0; y < h; ++y) {
        const auto* in = src + std::size_t(y) * pitch;
        auto* out = picture_.data() + std::size_t(y) * w;
        for (int x = 0; x < w; ++x) {
            const uint32_t c = in[x];
            Pixel p{input_[(c >> 16) & 255], input_[(c >> 8) & 255], input_[c & 255]};
            if (adjust) {
                const float gray = luma(p.r, p.g, p.b);
                p = mix({gray, gray, gray}, p, saturation);
                p = {std::clamp(p.r * contrast + bias, 0.0f, 1.0f),
                     std::clamp(p.g * contrast + bias, 0.0f, 1.0f),
                     std::clamp(p.b * contrast + bias, 0.0f, 1.0f)};
            }
            out[x] = p;
        }
    }
    if (bloom == 0.0f) return picture_.data();

    horizontal_.resize(picture_.size());
    glow_.resize(picture_.size());
    for (int y = 0; y < h; ++y) {
        const auto* row = picture_.data() + std::size_t(y) * w;
        auto* out = horizontal_.data() + std::size_t(y) * w;
        for (int x = 0; x < w; ++x) {
            out[x] = blur(row[std::max(0, x - 1)], row[x], row[std::min(w - 1, x + 1)]);
        }
    }
    const float gain = 0.65f * bloom;
    for (int y = 0; y < h; ++y) {
        const auto* top = horizontal_.data() + std::size_t(std::max(0, y - 1)) * w;
        const auto* mid = horizontal_.data() + std::size_t(y) * w;
        const auto* bot = horizontal_.data() + std::size_t(std::min(h - 1, y + 1)) * w;
        const auto* row = picture_.data() + std::size_t(y) * w;
        auto* out = glow_.data() + std::size_t(y) * w;
        for (int x = 0; x < w; ++x) {
            const Pixel halo = blur(top[x], mid[x], bot[x]);
            out[x] = {row[x].r + halo.r * gain, row[x].g + halo.g * gain, row[x].b + halo.b * gain};
        }
    }
    return glow_.data();
}

void Filter::apply(const uint32_t* src, int sw, int sh, int sp,
                   uint32_t* dst, int dw, int dh, int dp,
                   const Params& params, bool interlace, uint32_t frame_index) {
    if (!src || !dst || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0 || sp < sw || dp < dw) return;
    if (!params.enabled) {
        copyPicture(src, sw, sh, sp, dst, dw, dh, dp);
        return;
    }

    prepareGeometry(dw, dh, range(params.curvature, 0.0f, 1.0f), range(params.vignette, 0.0f, 1.0f));
    prepareGamma(range(params.gamma, 1.8f, 2.8f, 2.4f));
    const auto* picture = preparePicture(src, sw, sh, sp, range(params.bloom, 0.0f, 1.0f),
                                         range(params.brightness, -0.5f, 0.5f),
                                         range(params.contrast, 0.5f, 1.5f, 1.0f),
                                         range(params.saturation, 0.0f, 2.0f, 1.0f));
    const auto tile = maskTile(params.mask, range(params.mask_strength, 0.0f, 1.0f));
    const float scan = range(params.scanline_strength, 0.0f, 1.0f) *
        std::clamp(float(dh) / sh - 1.0f, 0.0f, 1.0f);
    const float convergence = 1.5f * range(params.convergence, 0.0f, 1.0f);
    const float noise = 0.025f * range(params.noise, 0.0f, 1.0f);
    const float field = !interlace ? 0.0f : (frame_index & 1) ? 0.18f : -0.18f;
    uint32_t random = frame_index ^ 0x9e3779b9u;
    const auto code = [this](float value) {
        return uint32_t(output_[std::size_t(std::clamp(value, 0.0f, 1.0f) * (output_.size() - 1) + 0.5f)]);
    };
    const auto channelAt = [sw](const Pixel* row, float sx, float Pixel::*channel) {
        const float pos = std::clamp(sx, 0.0f, float(sw - 1));
        const int i = int(pos);
        const float a = row[i].*channel, b = row[std::min(i + 1, sw - 1)].*channel;
        return a + (b - a) * (pos - i);
    };

    for (int y = 0; y < dh; ++y) {
        const auto* map = geometry_.data() + std::size_t(y) * dw;
        auto* out = dst + std::size_t(y) * dp;
        const auto* mask = tile.data() + (y % 4) * 6;
        for (int x = 0; x < dw; ++x) {
            const Point p = map[x];
            if (p.light == 0.0f) {
                out[x] = 0xFF000000u;
                continue;
            }
            const float sy = p.v * sh + field;
            const int line = std::clamp(int(sy), 0, sh - 1);
            const Pixel* row = picture + std::size_t(line) * sw;
            const float sx = std::clamp(p.u * sw - 0.5f, 0.0f, float(sw - 1));
            const int i = int(sx);
            Pixel c = mix(row[i], row[std::min(i + 1, sw - 1)], sx - i);
            if (convergence != 0.0f) {
                const float edge = 2.0f * p.u - 1.0f;
                const float shift = convergence * edge * std::abs(edge);
                c.r = channelAt(row, sx - shift, &Pixel::r);
                c.b = channelAt(row, sx + shift, &Pixel::b);
            }
            const float beam = std::min(1.0f, luma(c.r, c.g, c.b));
            const float gap = std::min(1.0f, 2.0f * std::abs(sy - line - 0.5f));
            const float beam_gap = gap * (1.0f - 0.45f * beam * (2.0f - beam));
            const float light = p.light * (1.0f - scan * beam_gap * beam_gap);
            float grain = 0.0f;
            if (noise != 0.0f) {
                random = 1664525u * random + 1013904223u;
                grain = noise * (float(random >> 24) / 127.5f - 1.0f);
            }
            const Pixel m = mask[x % 6];
            out[x] = 0xFF000000u | (code((c.r + grain) * light * m.r) << 16) |
                (code((c.g + grain) * light * m.g) << 8) | code((c.b + grain) * light * m.b);
        }
    }
}

} // namespace crt

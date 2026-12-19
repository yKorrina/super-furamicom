#include "crt.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define CRT_SSE2
#endif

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

void Filter::prepareGeometry(int w, int h, int sw, int sh, float curvature, float vignette,
                             float convergence, unsigned field_index) {
    if (width_ != w || height_ != h || src_width_ != sw || src_height_ != sh ||
        curvature_ != curvature || vignette_ != vignette || convergence_ != convergence) {
        for (auto& map : geometry_) map.clear();
        width_ = w;
        height_ = h;
        src_width_ = sw;
        src_height_ = sh;
        curvature_ = curvature;
        vignette_ = vignette;
        convergence_ = convergence;
    }
    auto& map = geometry_[field_index];
    if (!map.empty()) return;
    map.resize(std::size_t(w) * h);
    const float field = field_index == 0 ? 0.0f : field_index == 1 ? -0.18f : 0.18f;
    for (int y = 0; y < h; ++y) {
        const float ny = (y + 0.5f) * (2.0f / h) - 1.0f;
        auto* row = map.data() + std::size_t(y) * w;
        for (int x = 0; x < w; ++x) {
            const float nx = (x + 0.5f) * (2.0f / w) - 1.0f;
            const auto [u, v] = warp(nx, ny, curvature);
            const float edge = std::min((1.0f - std::abs(u)) * w, (1.0f - std::abs(v)) * h);
            const float falloff = 1.0f - vignette * (nx * nx + ny * ny) * 0.45f;
            const float light = std::clamp(edge, 0.0f, 1.0f) * falloff;
            if (light == 0.0f) continue;
            const float ux = (u + 1.0f) * 0.5f;
            const float sy = (v + 1.0f) * 0.5f * sh + field;
            const int line = std::clamp(int(sy), 0, sh - 1);
            const float gap = std::min(1.0f, 2.0f * std::abs(sy - line - 0.5f));
            const float sx = std::clamp(ux * sw - 0.5f, 0.0f, float(sw - 1));
            const float side = 2.0f * ux - 1.0f;
            const float shift = convergence * side * std::abs(side);
            const float r = std::clamp(sx - shift, 0.0f, float(sw - 1));
            const float b = std::clamp(sx + shift, 0.0f, float(sw - 1));
            const std::size_t base = std::size_t(line) * (std::size_t(sw) + 1);
            row[x] = {base + int(sx), static_cast<signed char>(int(r) - int(sx)),
                      static_cast<signed char>(int(b) - int(sx)),
                      r - int(r), sx - int(sx), b - int(b), light, gap};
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
    const auto stride = std::size_t(w) + 1;
    picture_.resize(stride * h);
    const float bias = 0.18f * (1.0f - contrast) + brightness;
    const bool adjust = bias != 0.0f || contrast != 1.0f || saturation != 1.0f;
    for (int y = 0; y < h; ++y) {
        const auto* in = src + std::size_t(y) * pitch;
        auto* out = picture_.data() + std::size_t(y) * stride;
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
        out[w] = out[w - 1];
    }
    if (bloom == 0.0f) return picture_.data();

    horizontal_.resize(picture_.size());
    glow_.resize(picture_.size());
    for (int y = 0; y < h; ++y) {
        const auto* row = picture_.data() + std::size_t(y) * stride;
        auto* out = horizontal_.data() + std::size_t(y) * stride;
        out[0] = blur(row[0], row[0], row[1]);
        for (int x = 1; x < w; ++x) out[x] = blur(row[x - 1], row[x], row[x + 1]);
    }
    const float gain = 0.65f * bloom;
    for (int y = 0; y < h; ++y) {
        const auto* top = horizontal_.data() + std::size_t(std::max(0, y - 1)) * stride;
        const auto* mid = horizontal_.data() + std::size_t(y) * stride;
        const auto* bot = horizontal_.data() + std::size_t(std::min(h - 1, y + 1)) * stride;
        const auto* row = picture_.data() + std::size_t(y) * stride;
        auto* out = glow_.data() + std::size_t(y) * stride;
        for (int x = 0; x < w; ++x) {
            const Pixel halo = blur(top[x], mid[x], bot[x]);
            out[x] = {row[x].r + halo.r * gain, row[x].g + halo.g * gain, row[x].b + halo.b * gain};
        }
        out[w] = out[w - 1];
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

    const float convergence = 1.5f * range(params.convergence, 0.0f, 1.0f);
    const auto field_index = !interlace ? 0u : (frame_index & 1) ? 2u : 1u;
    prepareGeometry(dw, dh, sw, sh, range(params.curvature, 0.0f, 1.0f),
                    range(params.vignette, 0.0f, 1.0f), convergence, field_index);
    prepareGamma(range(params.gamma, 1.8f, 2.8f, 2.4f));
    const auto* picture = preparePicture(src, sw, sh, sp, range(params.bloom, 0.0f, 1.0f),
                                         range(params.brightness, -0.5f, 0.5f),
                                         range(params.contrast, 0.5f, 1.5f, 1.0f),
                                         range(params.saturation, 0.0f, 2.0f, 1.0f));
    const auto tile = maskTile(params.mask, range(params.mask_strength, 0.0f, 1.0f));
    const float scan = range(params.scanline_strength, 0.0f, 1.0f) *
        std::clamp(float(dh) / sh - 1.0f, 0.0f, 1.0f);
    const float noise = 0.025f * range(params.noise, 0.0f, 1.0f);
    uint32_t random = frame_index ^ 0x9e3779b9u;
    std::array<float, 256> noise_values;
    if (noise != 0.0f) {
        for (int i = 0; i < 256; ++i) noise_values[i] = noise * (float(i) / 127.5f - 1.0f);
    }
    const float codes = float(output_.size() - 1);
    const auto code = [codes](float value) {
        return int(std::min(1.0f, std::max(0.0f, value)) * codes + 0.5f);
    };
    constexpr int block = 48;
    float red[block], green[block], blue[block], light[block], gap[block], grain[block];
    float mask_r[block], mask_g[block], mask_b[block];
    int rr[block], gg[block], bb[block];
    for (int y = 0; y < dh; ++y) {
        const auto* map = geometry_[field_index].data() + std::size_t(y) * dw;
        auto* out = dst + std::size_t(y) * dp;
        const auto* mask = tile.data() + (y % 4) * 6;
        for (int i = 0; i < block; ++i) {
            mask_r[i] = mask[i % 6].r;
            mask_g[i] = mask[i % 6].g;
            mask_b[i] = mask[i % 6].b;
        }
        for (int x = 0; x < dw; x += block) {
            const int count = std::min(block, dw - x);
            for (int i = 0; i < count; ++i) {
                const Sample& p = map[x + i];
                const Pixel* center = picture + p.pixel;
                const Pixel* red_sample = center + p.red;
                const Pixel* blue_sample = center + p.blue;
                red[i] = red_sample[0].r + (red_sample[1].r - red_sample[0].r) * p.r;
                green[i] = center[0].g + (center[1].g - center[0].g) * p.g;
                blue[i] = blue_sample[0].b + (blue_sample[1].b - blue_sample[0].b) * p.b;
                light[i] = p.light;
                gap[i] = p.gap;
            }
            if (noise == 0.0f) {
                std::fill_n(grain, count, 0.0f);
            } else {
                for (int i = 0; i < count; ++i) {
                    if (light[i] != 0.0f) random = 1664525u * random + 1013904223u;
                    grain[i] = noise_values[random >> 24];
                }
            }
            int i = 0;
#ifdef CRT_SSE2
            const auto code4 = [codes](__m128 value) {
                const auto clamped = _mm_min_ps(_mm_set1_ps(1.0f), _mm_max_ps(_mm_setzero_ps(), value));
                return _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(clamped, _mm_set1_ps(codes)), _mm_set1_ps(0.5f)));
            };
            for (; i + 4 <= count; i += 4) {
                const auto r = _mm_loadu_ps(red + i), g = _mm_loadu_ps(green + i), b = _mm_loadu_ps(blue + i);
                const auto level = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(0.2126f), r),
                                                         _mm_mul_ps(_mm_set1_ps(0.7152f), g)),
                                               _mm_mul_ps(_mm_set1_ps(0.0722f), b));
                const auto one = _mm_set1_ps(1.0f);
                const auto beam = _mm_min_ps(one, level);
                const auto beam_gap = _mm_mul_ps(_mm_loadu_ps(gap + i), _mm_sub_ps(one,
                    _mm_mul_ps(_mm_mul_ps(_mm_set1_ps(0.45f), beam), _mm_sub_ps(_mm_set1_ps(2.0f), beam))));
                const auto glow = _mm_mul_ps(_mm_loadu_ps(light + i), _mm_sub_ps(one,
                    _mm_mul_ps(_mm_mul_ps(_mm_set1_ps(scan), beam_gap), beam_gap)));
                const auto n = _mm_loadu_ps(grain + i);
                _mm_storeu_si128(reinterpret_cast<__m128i*>(rr + i),
                    code4(_mm_mul_ps(_mm_mul_ps(_mm_add_ps(r, n), glow), _mm_loadu_ps(mask_r + i))));
                _mm_storeu_si128(reinterpret_cast<__m128i*>(gg + i),
                    code4(_mm_mul_ps(_mm_mul_ps(_mm_add_ps(g, n), glow), _mm_loadu_ps(mask_g + i))));
                _mm_storeu_si128(reinterpret_cast<__m128i*>(bb + i),
                    code4(_mm_mul_ps(_mm_mul_ps(_mm_add_ps(b, n), glow), _mm_loadu_ps(mask_b + i))));
            }
#endif
            for (; i < count; ++i) {
                const float beam = std::min(1.0f, luma(red[i], green[i], blue[i]));
                const float beam_gap = gap[i] * (1.0f - 0.45f * beam * (2.0f - beam));
                const float glow = light[i] * (1.0f - scan * beam_gap * beam_gap);
                rr[i] = code((red[i] + grain[i]) * glow * mask_r[i]);
                gg[i] = code((green[i] + grain[i]) * glow * mask_g[i]);
                bb[i] = code((blue[i] + grain[i]) * glow * mask_b[i]);
            }
            for (int i = 0; i < count; ++i) {
                out[x + i] = 0xFF000000u | (uint32_t(output_[rr[i]]) << 16) |
                    (uint32_t(output_[gg[i]]) << 8) | uint32_t(output_[bb[i]]);
            }
        }
    }
}

} // namespace crt

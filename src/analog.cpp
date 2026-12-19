#include "analog.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define ANALOG_SSE2
#endif

namespace analog {

namespace {

constexpr float kVoltsPerIRE = 0.714286f / 100.0f;
constexpr float kSyncIRE = -40.0f;
constexpr float kBurstIRE = 20.0f;
constexpr int kVSyncLines = 9;
constexpr int kHalfLine = kLineSamples / 2;
constexpr int kEqualizing = 50;

const float kSin[6] = {0.0f, 0.866025f, 0.866025f, 0.0f, -0.866025f, -0.866025f};
const float kCos[6] = {1.0f, 0.5f, -0.5f, -1.0f, -0.5f, 0.5f};

struct RGB { float r, g, b; };

RGB toRGB(uint32_t raw) {
    const float bright = ((raw >> 16) & 15) / 15.0f;
    return {(raw & 31) / 31.0f * bright, ((raw >> 5) & 31) / 31.0f * bright, ((raw >> 10) & 31) / 31.0f * bright};
}

constexpr auto rgbCodes() {
    std::array<float, 16 * 32> values{};
    for (int i = 0; i < 16; ++i) {
        for (int j = 0; j < 32; ++j) values[i * 32 + j] = (j / 31.0f) * (i / 15.0f);
    }
    return values;
}

uint32_t pack(float r, float g, float b) {
    const auto c = [](float v) { return uint32_t(std::min(1.0f, std::max(0.0f, v)) * 255.0f + 0.5f); };
    return 0xFF000000u | c(r) << 16 | c(g) << 8 | c(b);
}

#ifdef ANALOG_SSE2
void packNTSCLine(const float* y, const float* u, const float* v, uint32_t* out,
                  float black, float to_norm) {
    const auto code = [](__m128 value) {
        const auto clamped = _mm_min_ps(_mm_set1_ps(1.0f), _mm_max_ps(value, _mm_setzero_ps()));
        return _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(clamped, _mm_set1_ps(255.0f)), _mm_set1_ps(0.5f)));
    };
    for (int x = 0; x < 512; x += 4) {
        const auto first = _mm_loadu_ps(y + 2 * x), second = _mm_loadu_ps(y + 2 * x + 4);
        const auto even = _mm_shuffle_ps(first, second, _MM_SHUFFLE(2, 0, 2, 0));
        const auto odd = _mm_shuffle_ps(first, second, _MM_SHUFFLE(3, 1, 3, 1));
        const auto yy = _mm_mul_ps(_mm_sub_ps(_mm_mul_ps(_mm_set1_ps(0.5f), _mm_add_ps(even, odd)),
                                             _mm_set1_ps(black)), _mm_set1_ps(to_norm));
        const auto r = _mm_add_ps(yy, _mm_mul_ps(_mm_set1_ps(1.140f), _mm_loadu_ps(v + x)));
        const auto b = _mm_add_ps(yy, _mm_mul_ps(_mm_set1_ps(2.032f), _mm_loadu_ps(u + x)));
        const auto g = _mm_div_ps(_mm_sub_ps(_mm_sub_ps(yy, _mm_mul_ps(_mm_set1_ps(0.299f), r)),
                                             _mm_mul_ps(_mm_set1_ps(0.114f), b)), _mm_set1_ps(0.587f));
        const auto rg = _mm_or_si128(_mm_slli_epi32(code(r), 16), _mm_slli_epi32(code(g), 8));
        const auto ba = _mm_or_si128(code(b), _mm_set1_epi32(-16777216));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out + x), _mm_or_si128(rg, ba));
    }
}
#endif

float bounded(float value, float lo, float hi, float fallback) {
    return std::isfinite(value) ? std::clamp(value, lo, hi) : fallback;
}

float pixel(const float* channel, int x) {
    const int n = kPictureStart + x * 2;
    return (channel[n] + channel[n + 1]) * (1.0f / 1.4f);
}

float rgbPixel(const float* channel, int x, bool rolloff) {
    const float center = pixel(channel, x);
    if (!rolloff) return center;
    return 0.8f * center + 0.1f * (pixel(channel, std::max(x - 1, 0)) +
                                   pixel(channel, std::min(x + 1, 511)));
}

} // namespace

void Encoder::encode(const uint32_t* raw, int visible_lines, bool interlace, Output out, Signal& s) {
    static const char* const names[4][4] = {
        {"R", "G", "B", "Sync"}, {"Y", "Pb", "Pr", nullptr}, {"Y", "C", nullptr, nullptr}, {"CVBS", nullptr, nullptr, nullptr}};
    s.format = out;
    s.channels = out == Output::RGB ? 4 : out == Output::Component ? 3 : out == Output::SVideo ? 2 : 1;
    for (int c = 0; c < 4; ++c) {
        s.names[c] = names[(int)out][c];
        if (c < s.channels) s.ch[c].resize((std::size_t)kFrameLines * kLineSamples);
        else s.ch[c].clear();
    }

    const float range = 100.0f - levels.setup_ire;
    const float sync_v = kSyncIRE * kVoltsPerIRE;
    for (int line = 0; line < kFrameLines; ++line) {
        float* c0 = &s.ch[0][(std::size_t)line * kLineSamples];
        float* c1 = s.channels > 1 ? &s.ch[1][(std::size_t)line * kLineSamples] : nullptr;
        float* c2 = s.channels > 2 ? &s.ch[2][(std::size_t)line * kLineSamples] : nullptr;
        float* c3 = s.channels > 3 ? &s.ch[3][(std::size_t)line * kLineSamples] : nullptr;
        const int phase = (int)((frame_clock + (uint64_t)line * kLineSamples) % 6);

        const int row = line - kFirstPictureLine;
        const bool picture = row >= 0 && row < visible_lines;
        for (int c = 0; c < s.channels; ++c) {
            float* dst = s.ch[c].data() + (std::size_t)line * kLineSamples;
            if (!picture || c == 3) {
                std::fill_n(dst, kLineSamples, 0.0f);
            } else {
                std::fill_n(dst, kPictureStart, 0.0f);
                std::fill(dst + kPictureStart + kPictureSamples, dst + kLineSamples, 0.0f);
            }
        }
        float* sync = out == Output::RGB ? c3 : c0;
        const float sync_level = out == Output::RGB || out == Output::Component ? -0.3f : sync_v;
        if (line < kVSyncLines) {
            const int pulse = line >= 3 && line < 6 ? kHalfLine - kSyncEnd : kEqualizing;
            std::fill_n(sync, pulse, sync_level);
            std::fill_n(sync + kHalfLine, pulse, sync_level);
            continue;
        }
        std::fill_n(sync, kSyncEnd, sync_level);

        if (out == Output::Composite || out == Output::SVideo) {
            float* burst = out == Output::Composite ? c0 : c1;
            for (int n = kBurstStart; n < kBurstEnd; ++n) burst[n] = -kBurstIRE * kSin[(phase + n) % 6] * kVoltsPerIRE;
        }

        if (!picture) continue;
        const uint32_t* src = raw + (std::size_t)row * 512;
        c0 += kPictureStart;
        if (c1) c1 += kPictureStart;
        if (c2) c2 += kPictureStart;
        if (out == Output::RGB) {
            for (int x = 0; x < 512; ++x) {
                const RGB p = toRGB(src[x]);
                c0[x * 2] = c0[x * 2 + 1] = p.r * 0.7f;
                c1[x * 2] = c1[x * 2 + 1] = p.g * 0.7f;
                c2[x * 2] = c2[x * 2 + 1] = p.b * 0.7f;
            }
        } else if (out == Output::Component) {
            for (int x = 0; x < 512; ++x) {
                const RGB p = toRGB(src[x]);
                const float y = 0.299f * p.r + 0.587f * p.g + 0.114f * p.b;
                c0[x * 2] = c0[x * 2 + 1] = y * 0.7f;
                c1[x * 2] = c1[x * 2 + 1] = (p.b - y) / 1.772f * 0.7f;
                c2[x * 2] = c2[x * 2 + 1] = (p.r - y) / 1.402f * 0.7f;
            }
        } else {
            float sin[6], cos[6];
            for (int j = 0; j < 6; ++j) {
                const int k = (phase + kPictureStart + j) % 6;
                sin[j] = kSin[k];
                cos[j] = kCos[k];
            }
            const bool composite = out == Output::Composite;
            const auto encodePixel = [&](int x, int j) {
                static constexpr auto codes = rgbCodes();
                const uint32_t raw_pixel = src[x];
                const float* intensity = codes.data() + ((raw_pixel >> 11) & (15 * 32));
                const RGB p{intensity[raw_pixel & 31], intensity[(raw_pixel >> 5) & 31],
                            intensity[(raw_pixel >> 10) & 31]};
                const float y = 0.299f * p.r + 0.587f * p.g + 0.114f * p.b;
                const float u = 0.492f * (p.b - y), v = 0.877f * (p.r - y);
                const float ca = (u * sin[j] + v * cos[j]) * range * levels.chroma_gain * kVoltsPerIRE;
                const float cb = (u * sin[j + 1] + v * cos[j + 1]) * range * levels.chroma_gain * kVoltsPerIRE;
                const float luma = (levels.setup_ire + y * range) * kVoltsPerIRE;
                if (composite) {
                    c0[x * 2] = luma + ca;
                    c0[x * 2 + 1] = luma + cb;
                } else {
                    c0[x * 2] = c0[x * 2 + 1] = luma;
                    c1[x * 2] = ca;
                    c1[x * 2 + 1] = cb;
                }
            };
            for (int x = 0; x < 510; x += 3) {
                encodePixel(x, 0);
                encodePixel(x + 1, 2);
                encodePixel(x + 2, 4);
            }
            encodePixel(510, 0);
            encodePixel(511, 2);
        }
    }

    frame_clock += (uint64_t)kFrameLines * kLineSamples - ((short_frame && !interlace) ? 4 : 0);
    short_frame = !short_frame;
}

void Decoder::decode(const Signal& s, int visible_lines, uint32_t* argb, int pitch) {
    if (!argb || pitch < 512 || visible_lines <= 0 || visible_lines > kFrameLines - kFirstPictureLine) return;
    const bool composite = s.format == Output::Composite;
    const int channels = composite ? 1 : s.format == Output::SVideo ? 2 : 3;
    if (s.channels < channels) return;
    const std::size_t required = std::size_t(kFirstPictureLine + visible_lines) * kLineSamples;
    for (int c = 0; c < channels; ++c) if (s.ch[c].size() < required) return;

    const float sat = bounded(saturation, 0.0f, 2.0f, 1.0f);
    const float grain = 0.025f * bounded(noise, 0.0f, 1.0f, 0.0f);
    uint32_t random = 0x430ad7e5u;
    const auto output = [&](float r, float g, float b) {
        if (grain == 0.0f) return pack(r, g, b);
        random = random * 1664525u + 1013904223u;
        const float offset = grain * (float(random >> 24) / 127.5f - 1.0f);
        return pack(r + offset, g + offset, b + offset);
    };

    const float setup = std::isfinite(levels.setup_ire) ? levels.setup_ire : 7.5f;
    const float range = std::max(100.0f - setup, 1.0f);
    const float to_norm = 1.0f / (range * kVoltsPerIRE);
    const float chroma_norm = std::isfinite(levels.chroma_gain) && levels.chroma_gain > 0.0f ?
        to_norm * sat / (24.0f * levels.chroma_gain) : 0.0f;
    const float hue = bounded(hue_deg, -45.0f, 45.0f, 0.0f) * (3.14159265f / 180.0f);
    const float detail = bounded(sharpness, 0.0f, 1.0f, 0.5f) * 0.35f;
    constexpr int a = kPictureStart - 6, b = kPictureStart + kPictureSamples + 6;
    float mu[kLineSamples], mv[kLineSamples], luma[kLineSamples];
    float composite_chroma[kLineSamples], comb_y[kLineSamples], color_edge[kLineSamples], luma_edge[kLineSamples];
    float u_pixels[512], v_pixels[512];

    for (int row = 0; row < visible_lines; ++row) {
        const int line = kFirstPictureLine + row;
        const std::size_t offset = std::size_t(line) * kLineSamples;
        const float* c0 = s.ch[0].data() + offset;
        const float* c1 = channels > 1 ? s.ch[1].data() + offset : nullptr;
        const float* c2 = channels > 2 ? s.ch[2].data() + offset : nullptr;
        uint32_t* out = argb + std::size_t(row) * pitch;

        if (s.format == Output::RGB) {
            if (!rgb_bandwidth && sat == 1.0f && grain == 0.0f) {
                for (int x = 0; x < 512; ++x) out[x] = pack(pixel(c0, x), pixel(c1, x), pixel(c2, x));
                continue;
            }
            for (int x = 0; x < 512; ++x) {
                float r = rgbPixel(c0, x, rgb_bandwidth);
                float g = rgbPixel(c1, x, rgb_bandwidth);
                float bl = rgbPixel(c2, x, rgb_bandwidth);
                if (sat != 1.0f) {
                    const float yy = 0.299f * r + 0.587f * g + 0.114f * bl;
                    r = yy + sat * (r - yy);
                    g = yy + sat * (g - yy);
                    bl = yy + sat * (bl - yy);
                }
                out[x] = output(r, g, bl);
            }
            continue;
        }
        if (s.format == Output::Component) {
            float pb_line[516], pr_line[516];
            for (int x = 0; x < 512; ++x) {
                pb_line[x + 2] = pixel(c1, x);
                pr_line[x + 2] = pixel(c2, x);
            }
            for (auto* line : {pb_line, pr_line}) {
                line[0] = line[1] = line[2];
                line[514] = line[515] = line[513];
            }
            const auto chromaAt = [sat](const float* p) {
                return (0.75f * p[2] + 0.10f * (p[1] + p[3]) + 0.025f * (p[0] + p[4])) * sat;
            };
            for (int x = 0; x < 512; ++x) {
                const float yy = pixel(c0, x);
                const float pb = chromaAt(pb_line + x), pr = chromaAt(pr_line + x);
                out[x] = output(yy + 1.402f * pr, yy - 0.344136f * pb - 0.714136f * pr, yy + 1.772f * pb);
            }
            continue;
        }

        const float* chroma = composite ? c0 : c1;
        float bs = 0, bc = 0;
        for (int n = kBurstStart + 6; n < kBurstEnd - 6; ++n) {
            bs += chroma[n] * kSin[n % 6];
            bc += chroma[n] * kCos[n % 6];
        }
        const float phi = std::atan2(-bc, -bs) + hue;
        float rs[6], rc[6];
        for (int k = 0; k < 6; ++k) {
            const float w = 2.0f * 3.14159265f * k / 6.0f + phi;
            rs[k] = 2.0f * std::sin(w);
            rc[k] = 2.0f * std::cos(w);
        }
        if (composite) {
            static_assert(kLineSamples % 6 == 2, "Composite comb uses the NTSC 120-degree line advance");
            const bool comb = comb_filter && row > 0 && row + 1 < visible_lines;
            const float* prev = comb ? c0 - kLineSamples : c0;
            const float* next = comb ? c0 + kLineSamples : c0;
            if (comb) {
                for (int n = a - 3; n < b + 3; ++n) {
                    comb_y[n] = (prev[n] + c0[n] + next[n]) * (1.0f / 3.0f);
                }
                for (int n = a - 1; n < b + 1; ++n) {
                    // Compare equal carrier phases after removing shared horizontal luma detail.
                    const float center = c0[n] - comb_y[n];
                    const float above = prev[n + 2] - comb_y[n + 2];
                    const float below = next[n - 2] - comb_y[n - 2];
                    color_edge[n] = std::max(std::abs(above - center), std::abs(below - center));
                }
                float prev_sum = 0.0f, center_sum = 0.0f, next_sum = 0.0f;
                for (int k = a - 3; k < a + 3; ++k) {
                    prev_sum += prev[k];
                    center_sum += c0[k];
                    next_sum += next[k];
                }
                for (int n = a; n < b; ++n) {
                    luma_edge[n] = std::max(std::abs(prev_sum - center_sum),
                                            std::abs(next_sum - center_sum)) * (1.0f / 6.0f);
                    luma[n] = center_sum * (1.0f / 6.0f);
                    prev_sum += prev[n + 3] - prev[n - 3];
                    center_sum += c0[n + 3] - c0[n - 3];
                    next_sum += next[n + 3] - next[n - 3];
                }
                for (int n = a; n < b; ++n) {
                    const float box6 = luma[n];
                    const float box2 = (c0[n] + c0[n + 1]) * 0.5f;
                    const float yy = box6 + detail * (box2 - box6);
                    const float chroma_edge = std::max({color_edge[n - 1], color_edge[n], color_edge[n + 1]});
                    const float difference = std::max(luma_edge[n], 1.75f * chroma_edge) * to_norm;
                    const float t = std::min(1.0f, std::max(0.0f, (0.14f - difference) / 0.115f));
                    const float weight = t * t * (3.0f - 2.0f * t);
                    luma[n] = yy + weight * (comb_y[n] - yy);
                    composite_chroma[n] = c0[n] - weight * comb_y[n];
                }
                chroma = composite_chroma;
            } else {
                float center_sum = 0.0f;
                for (int k = a - 3; k < a + 3; ++k) center_sum += c0[k];
                for (int n = a; n < b; ++n) {
                    const float box6 = center_sum * (1.0f / 6.0f);
                    const float box2 = (c0[n] + c0[n + 1]) * 0.5f;
                    luma[n] = box6 + detail * (box2 - box6);
                    center_sum += c0[n + 3] - c0[n - 3];
                }
            }
        }
        const auto mixCarrier = [&](int n, int i) {
            mu[n] = chroma[n] * rs[(a + i) % 6];
            mv[n] = chroma[n] * rc[(a + i) % 6];
        };
        int n = a;
        for (; n + 6 <= b; n += 6) {
            for (int i = 0; i < 6; ++i) mixCarrier(n + i, i);
        }
        for (int i = 0; n < b; ++n, ++i) mixCarrier(n, i);

        float su = 0, sv = 0;
        for (int n = a; n < a + 12; ++n) { su += mu[n]; sv += mv[n]; }
        for (int x = 0; x < 512; ++x) {
            const int n = kPictureStart + x * 2;
            const float u0 = su, v0 = sv;
            su += mu[n + 6] - mu[n - 6];
            sv += mv[n + 6] - mv[n - 6];
            u_pixels[x] = (u0 + su) * chroma_norm;
            v_pixels[x] = (v0 + sv) * chroma_norm;
            su += mu[n + 7] - mu[n - 5];
            sv += mv[n + 7] - mv[n - 5];
        }
        const float black = setup * kVoltsPerIRE;
        const float* y_samples = composite ? luma : c0;
        const auto ntscPixel = [&](int x, const auto& packPixel) {
            const int n = kPictureStart + x * 2;
            const float yy = (0.5f * (y_samples[n] + y_samples[n + 1]) - black) * to_norm;
            const float r = yy + 1.140f * v_pixels[x];
            const float bl = yy + 2.032f * u_pixels[x];
            const float g = (yy - 0.299f * r - 0.114f * bl) / 0.587f;
            return packPixel(r, g, bl);
        };
        if (grain == 0.0f) {
#ifdef ANALOG_SSE2
            packNTSCLine(y_samples + kPictureStart, u_pixels, v_pixels, out, black, to_norm);
#else
            for (int x = 0; x < 512; ++x) out[x] = ntscPixel(x, pack);
#endif
        } else {
            for (int x = 0; x < 512; ++x) out[x] = ntscPixel(x, output);
        }
    }
}

} // namespace analog

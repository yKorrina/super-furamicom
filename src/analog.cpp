#include "analog.hpp"

#include <algorithm>
#include <cmath>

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

// True while sample n of signal line `line` sits at sync level.
bool inSync(int line, int n) {
    if (line < 3 || (line >= 6 && line < kVSyncLines)) return (n % kHalfLine) < kEqualizing;
    if (line < 6) return (n % kHalfLine) < kHalfLine - kSyncEnd;
    return n < kSyncEnd;
}

uint32_t pack(float r, float g, float b) {
    const auto c = [](float v) { return (uint32_t)std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f); };
    return 0xFF000000u | c(r) << 16 | c(g) << 8 | c(b);
}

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

float componentChroma(const float* channel, int x) {
    return 0.75f * pixel(channel, x) +
        0.10f * (pixel(channel, std::max(x - 1, 0)) + pixel(channel, std::min(x + 1, 511))) +
        0.025f * (pixel(channel, std::max(x - 2, 0)) + pixel(channel, std::min(x + 2, 511)));
}

} // namespace

void Encoder::encode(const uint32_t* raw, int visible_lines, bool interlace, Output out, Signal& s) {
    static const char* const names[4][4] = {
        {"R", "G", "B", "Sync"}, {"Y", "Pb", "Pr", nullptr}, {"Y", "C", nullptr, nullptr}, {"CVBS", nullptr, nullptr, nullptr}};
    s.format = out;
    s.channels = out == Output::RGB ? 4 : out == Output::Component ? 3 : out == Output::SVideo ? 2 : 1;
    for (int c = 0; c < 4; ++c) {
        s.names[c] = names[(int)out][c];
        if (c < s.channels) s.ch[c].assign((std::size_t)kFrameLines * kLineSamples, 0.0f);
        else s.ch[c].clear();
    }

    const float range = 100.0f - levels.setup_ire;
    const float sync_v = kSyncIRE * kVoltsPerIRE;
    RGB px[512];

    for (int line = 0; line < kFrameLines; ++line) {
        float* c0 = &s.ch[0][(std::size_t)line * kLineSamples];
        float* c1 = s.channels > 1 ? &s.ch[1][(std::size_t)line * kLineSamples] : nullptr;
        float* c2 = s.channels > 2 ? &s.ch[2][(std::size_t)line * kLineSamples] : nullptr;
        float* c3 = s.channels > 3 ? &s.ch[3][(std::size_t)line * kLineSamples] : nullptr;
        const int phase = (int)((frame_clock + (uint64_t)line * kLineSamples) % 6);

        for (int n = 0; n < kLineSamples; ++n) {
            if (!inSync(line, n)) continue;
            switch (out) {
            case Output::RGB: c3[n] = -0.3f; break;
            case Output::Component: c0[n] = -0.3f; break;
            default: c0[n] = sync_v; break;
            }
        }
        if (line < kVSyncLines) continue;

        if (out == Output::Composite || out == Output::SVideo) {
            float* burst = out == Output::Composite ? c0 : c1;
            for (int n = kBurstStart; n < kBurstEnd; ++n) burst[n] = -kBurstIRE * kSin[(phase + n) % 6] * kVoltsPerIRE;
        }

        const int row = line - kFirstPictureLine;
        if (row < 0 || row >= visible_lines) continue;
        const uint32_t* src = raw + (std::size_t)row * 512;
        for (int x = 0; x < 512; ++x) px[x] = toRGB(src[x]);

        for (int i = 0; i < kPictureSamples; ++i) {
            const int n = kPictureStart + i;
            const RGB& p = px[i >> 1];
            const float y = 0.299f * p.r + 0.587f * p.g + 0.114f * p.b;
            switch (out) {
            case Output::RGB:
                c0[n] = p.r * 0.7f;
                c1[n] = p.g * 0.7f;
                c2[n] = p.b * 0.7f;
                break;
            case Output::Component:
                c0[n] = y * 0.7f;
                c1[n] = (p.b - y) / 1.772f * 0.7f;
                c2[n] = (p.r - y) / 1.402f * 0.7f;
                break;
            default: {
                const float u = 0.492f * (p.b - y), v = 0.877f * (p.r - y);
                const int k = (phase + n) % 6;
                const float chroma = (u * kSin[k] + v * kCos[k]) * range * levels.chroma_gain * kVoltsPerIRE;
                const float luma = (levels.setup_ire + y * range) * kVoltsPerIRE;
                if (out == Output::Composite) c0[n] = luma + chroma;
                else { c0[n] = luma; c1[n] = chroma; }
                break;
            }
            }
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
    float comb_y[kLineSamples], color_edge[kLineSamples];

    for (int row = 0; row < visible_lines; ++row) {
        const int line = kFirstPictureLine + row;
        const std::size_t offset = std::size_t(line) * kLineSamples;
        const float* c0 = s.ch[0].data() + offset;
        const float* c1 = channels > 1 ? s.ch[1].data() + offset : nullptr;
        const float* c2 = channels > 2 ? s.ch[2].data() + offset : nullptr;
        uint32_t* out = argb + std::size_t(row) * pitch;

        if (s.format == Output::RGB) {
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
            for (int x = 0; x < 512; ++x) {
                const float yy = pixel(c0, x);
                const float pb = componentChroma(c1, x) * sat, pr = componentChroma(c2, x) * sat;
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
            }
            float center_sum = 0.0f, prev_sum = 0.0f, next_sum = 0.0f;
            for (int k = a - 3; k < a + 3; ++k) {
                center_sum += c0[k];
                prev_sum += prev[k];
                next_sum += next[k];
            }
            for (int n = a; n < b; ++n) {
                const float box6 = center_sum * (1.0f / 6.0f);
                const float box2 = (c0[n] + c0[n + 1]) * 0.5f;
                float yy = box6 + detail * (box2 - box6);
                float cc = c0[n];
                if (comb) {
                    const float luma_edge = std::max(std::abs(prev_sum - center_sum),
                                                      std::abs(next_sum - center_sum)) * (1.0f / 6.0f);
                    const float chroma_edge = std::max({color_edge[n - 1], color_edge[n], color_edge[n + 1]});
                    const float difference = std::max(luma_edge, 1.75f * chroma_edge) * to_norm;
                    const float t = std::clamp((0.14f - difference) / 0.115f, 0.0f, 1.0f);
                    const float weight = t * t * (3.0f - 2.0f * t);
                    yy += weight * (comb_y[n] - yy);
                    cc -= weight * comb_y[n];
                    prev_sum += prev[n + 3] - prev[n - 3];
                    next_sum += next[n + 3] - next[n - 3];
                }
                center_sum += c0[n + 3] - c0[n - 3];
                mu[n] = cc * rs[n % 6];
                mv[n] = cc * rc[n % 6];
                luma[n] = yy;
            }
        } else {
            for (int n = a; n < b; ++n) {
                mu[n] = chroma[n] * rs[n % 6];
                mv[n] = chroma[n] * rc[n % 6];
            }
        }

        float su = 0, sv = 0;
        for (int n = a; n < a + 12; ++n) { su += mu[n]; sv += mv[n]; }
        const float black = setup * kVoltsPerIRE;
        for (int x = 0; x < 512; ++x) {
            const int n = kPictureStart + x * 2;
            const float u0 = su, v0 = sv;
            su += mu[n + 6] - mu[n - 6];
            sv += mv[n + 6] - mv[n - 6];
            const float uu = (u0 + su) * chroma_norm, vv = (v0 + sv) * chroma_norm;
            su += mu[n + 7] - mu[n - 5];
            sv += mv[n + 7] - mv[n - 5];
            const float yy = (0.5f * (composite ? luma[n] + luma[n + 1] : c0[n] + c0[n + 1]) - black) * to_norm;
            const float r = yy + 1.140f * vv;
            const float bl = yy + 2.032f * uu;
            const float g = (yy - 0.299f * r - 0.114f * bl) / 0.587f;
            out[x] = output(r, g, bl);
        }
    }
}

} // namespace analog

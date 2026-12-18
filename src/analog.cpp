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
    std::vector<RGB> px(512);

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
    const float range = 100.0f - levels.setup_ire;
    y.assign(kLineSamples, 0.0f);
    u.assign(kLineSamples, 0.0f);
    v.assign(kLineSamples, 0.0f);
    std::vector<float> mu(kLineSamples), mv(kLineSamples);

    for (int row = 0; row < visible_lines; ++row) {
        const int line = kFirstPictureLine + row;
        const float* c0 = &s.ch[0][(std::size_t)line * kLineSamples];
        const float* c1 = s.channels > 1 ? &s.ch[1][(std::size_t)line * kLineSamples] : nullptr;
        const float* c2 = s.channels > 2 ? &s.ch[2][(std::size_t)line * kLineSamples] : nullptr;
        uint32_t* out = argb + (std::size_t)row * pitch;
        const int a = kPictureStart - 12, b = kPictureStart + kPictureSamples + 12;

        if (s.format == Output::RGB) {
            for (int x = 0; x < 512; ++x) {
                const int n = kPictureStart + x * 2;
                out[x] = pack((c0[n] + c0[n + 1]) / 1.4f, (c1[n] + c1[n + 1]) / 1.4f, (c2[n] + c2[n + 1]) / 1.4f);
            }
            continue;
        }
        if (s.format == Output::Component) {
            for (int x = 0; x < 512; ++x) {
                const int n = kPictureStart + x * 2;
                const float yy = (c0[n] + c0[n + 1]) / 1.4f;
                const float pb = (c1[n] + c1[n + 1]) / 1.4f, pr = (c2[n] + c2[n + 1]) / 1.4f;
                out[x] = pack(yy + 1.402f * pr, yy - 0.344136f * pb - 0.714136f * pr, yy + 1.772f * pb);
            }
            continue;
        }

        const float* comp = c0;
        const float* chroma = s.format == Output::SVideo ? c1 : c0;
        float bs = 0, bc = 0;
        for (int n = kBurstStart + 6; n < kBurstEnd - 6; ++n) {
            bs += chroma[n] * kSin[n % 6];
            bc += chroma[n] * kCos[n % 6];
        }
        const float phi = std::atan2(-bc, -bs);
        float rs[6], rc[6];
        for (int k = 0; k < 6; ++k) {
            const float w = 2.0f * 3.14159265f * k / 6.0f + phi;
            rs[k] = 2.0f * std::sin(w);
            rc[k] = 2.0f * std::cos(w);
        }
        for (int n = a; n < b; ++n) {
            mu[n] = chroma[n] * rs[n % 6];
            mv[n] = chroma[n] * rc[n % 6];
        }
        const float to_norm = 1.0f / (range * kVoltsPerIRE);
        for (int n = kPictureStart; n < kPictureStart + kPictureSamples; ++n) {
            float su = 0, sv = 0;
            for (int k = -6; k < 6; ++k) { su += mu[n + k]; sv += mv[n + k]; }
            u[n] = su / 12.0f * to_norm / levels.chroma_gain;
            v[n] = sv / 12.0f * to_norm / levels.chroma_gain;
            float luma;
            if (s.format == Output::Composite) {
                float box6 = 0;
                for (int k = -3; k < 3; ++k) box6 += comp[n + k];
                box6 /= 6.0f;
                const float box2 = (comp[n] + comp[n + 1]) * 0.5f;
                luma = box6 + sharpness * 0.35f * (box2 - box6);
            } else {
                luma = (comp[n] + comp[n + 1]) * 0.5f;
            }
            y[n] = (luma / kVoltsPerIRE - levels.setup_ire) / range;
        }
        for (int x = 0; x < 512; ++x) {
            const int n = kPictureStart + x * 2;
            const float yy = (y[n] + y[n + 1]) * 0.5f;
            const float uu = (u[n] + u[n + 1]) * 0.5f, vv = (v[n] + v[n + 1]) * 0.5f;
            const float r = yy + 1.140f * vv;
            const float bl = yy + 2.032f * uu;
            const float g = (yy - 0.299f * r - 0.114f * bl) / 0.587f;
            out[x] = pack(r, g, bl);
        }
    }
}

} // namespace analog

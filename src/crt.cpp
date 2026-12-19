#include "crt.hpp"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <limits>
#include <mutex>
#include <system_error>
#include <thread>
#include <type_traits>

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
    return 0.21238f * r + 0.70106f * g + 0.08656f * b;
}

// SMPTE RP 145 primaries (D65) converted through XYZ to linear sRGB.
constexpr float phosphor_to_srgb[3][3] = {
    {0.93954206f, 0.05018136f, 0.01027658f},
    {0.01777222f, 0.96579286f, 0.01643491f},
    {-0.00162160f, -0.00436975f, 1.00599135f},
};
constexpr float sample_scale = 1.0f / 65535.0f;
constexpr uint32_t noise_step = 1664525u, noise_bias = 1013904223u;

uint32_t skipNoise(uint32_t state, uint32_t count) {
    uint32_t step = noise_step, bias = noise_bias;
    for (; count != 0; count >>= 1) {
        if (count & 1) state = step * state + bias;
        bias = step * bias + bias;
        step *= step;
    }
    return state;
}

class RowWorkers {
public:
    RowWorkers() {
        if (std::thread::hardware_concurrency() < 3) return;
        try {
            for (unsigned i = 0; i < workers_.size(); ++i)
                workers_[i] = std::thread(&RowWorkers::work, this, i + 1);
            ready_ = true;
        } catch (const std::system_error&) {
            stop();
        }
    }

    ~RowWorkers() { stop(); }

    template<class Render>
    bool run(Render& render) {
        std::unique_lock<std::mutex> dispatch(dispatch_, std::try_to_lock);
        if (!ready_ || !dispatch) return false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            render_ = &render;
            call_ = [](void* fn, unsigned band) { (*static_cast<Render*>(fn))(band); };
            pending_ = workers_.size();
            ++generation_;
        }
        changed_.notify_all();
        render(0);
        std::unique_lock<std::mutex> lock(mutex_);
        done_.wait(lock, [&] { return pending_ == 0; });
        return true;
    }

private:
    void work(unsigned band) {
        std::unique_lock<std::mutex> lock(mutex_);
        for (unsigned seen = 0;;) {
            changed_.wait(lock, [&] { return stopping_ || seen != generation_; });
            if (stopping_) return;
            seen = generation_;
            lock.unlock();
            call_(render_, band);
            lock.lock();
            if (--pending_ == 0) done_.notify_one();
        }
    }

    void stop() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
        }
        changed_.notify_all();
        for (auto& worker : workers_) if (worker.joinable()) worker.join();
    }

    std::mutex dispatch_, mutex_;
    std::condition_variable changed_, done_;
    std::array<std::thread, 2> workers_;
    void* render_ = nullptr;
    void (*call_)(void*, unsigned) = nullptr;
    unsigned pending_ = 0, generation_ = 0;
    bool ready_ = false, stopping_ = false;
};

RowWorkers& rowWorkers() {
    static RowWorkers workers;
    return workers;
}

uint16_t weight(float x) {
    return uint16_t(x * 65535.0f + 0.5f);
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
            return {true, Mask::SlotMask, 0.45f, 0.52f, 0.23f, 0.05f, 0.19f,
                    0.16f, 2.35f, 0.0f, 1.0f, 1.03f, 0.02f};
        case Preset::PVM:
            return {true, Mask::ApertureGrille, 0.62f, 0.58f, 0.10f, 0.02f, 0.08f,
                    0.0f, 2.4f, 0.0f, 1.04f, 1.0f, 0.0f};
        case Preset::Arcade:
            return {true, Mask::ShadowMask, 0.53f, 0.62f, 0.32f, 0.05f, 0.22f,
                    0.11f, 2.45f, 0.0f, 1.14f, 1.08f, 0.0f};
        case Preset::LivingRoom:
            return {true, Mask::SlotMask, 0.34f, 0.40f, 0.34f, 0.07f, 0.30f,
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
                             float convergence, int phases, unsigned field_index) {
    if (width_ != w || height_ != h || src_width_ != sw || src_height_ != sh ||
        curvature_ != curvature || vignette_ != vignette || convergence_ != convergence || trace_phases_ != phases) {
        for (auto& map : geometry_) map.clear();
        width_ = w;
        height_ = h;
        src_width_ = sw;
        src_height_ = sh;
        curvature_ = curvature;
        vignette_ = vignette;
        convergence_ = convergence;
        trace_phases_ = phases;
    }
    auto& map = geometry_[field_index];
    if (!map.empty()) return;
    map.resize(std::size_t(w) * h);
    const float field = field_index == 0 ? 0.0f : field_index == 1 ? -0.25f : 0.25f;
    uint32_t active = 0;
    for (int y = 0; y < h; ++y) {
        if (y == h / 3) noise_offsets_[field_index][0] = active;
        if (y == h - h / 3) noise_offsets_[field_index][1] = active;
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
            const float ty = std::clamp(sy * phases - 0.5f, 0.0f, float(sh * phases - 1));
            const int line = int(ty);
            const float sx = std::clamp(ux * sw - 0.5f, 0.0f, float(sw - 1));
            const float side = 2.0f * ux - 1.0f;
            const float shift = convergence * side * std::abs(side);
            const float r = std::clamp(sx - shift, 0.0f, float(sw - 1));
            const float b = std::clamp(sx + shift, 0.0f, float(sw - 1));
            const std::size_t base = std::size_t(line) * (std::size_t(sw) + 1);
            row[x] = {uint32_t(base + int(sx)), int8_t(int(r) - int(sx)),
                      int8_t(int(b) - int(sx)), weight(ty - line),
                      {weight(r - int(r)), weight(sx - int(sx)), weight(b - int(b)), weight(light)}};
            active += row[x].weights[3] != 0;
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
        const float voltage = float(i) / 255.0f;
        input_[i] = std::pow(voltage, gamma);
    }
}

void Filter::preparePicture(const uint32_t* src, int w, int h, int pitch,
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
    if (bloom == 0.0f) return;

    horizontal_.resize(picture_.size());
    glow_.resize(picture_.size());
    for (int y = 0; y < h; ++y) {
        const auto* row = picture_.data() + std::size_t(y) * stride;
        auto* out = horizontal_.data() + std::size_t(y) * stride;
        out[0] = blur(row[0], row[0], row[1]);
        for (int x = 1; x < w; ++x) out[x] = blur(row[x - 1], row[x], row[x + 1]);
    }
    const float gain = 0.05f * bloom;
    for (int y = 0; y < h; ++y) {
        const auto* top = horizontal_.data() + std::size_t(std::max(0, y - 1)) * stride;
        const auto* mid = horizontal_.data() + std::size_t(y) * stride;
        const auto* bot = horizontal_.data() + std::size_t(std::min(h - 1, y + 1)) * stride;
        auto* out = glow_.data() + std::size_t(y) * stride;
        for (int x = 0; x < w; ++x) {
            const Pixel halo = blur(top[x], mid[x], bot[x]);
            out[x] = {halo.r * gain, halo.g * gain, halo.b * gain};
        }
        out[w] = out[w - 1];
    }
}

void Filter::prepareTrace(int w, int h, int phases, float scan, float bloom, uint32_t frame_index, bool reset) {
    const auto stride = std::size_t(w) + 1;
    const bool beam = phases > 1;
    const std::size_t rows = std::size_t(h) * phases;
    const auto size = (rows + 1) * stride;
    // A frame-rate approximation to the residual P22 tail, not millisecond-resolved raster timing.
    const uint32_t age = reset || trace_.size() != size || frame_index <= last_frame_ ? 0 : frame_index - last_frame_;
    const Pixel decay = age ? Pixel{std::pow(0.007f, float(age)), std::pow(0.003f, float(age)),
                                    std::pow(0.002f, float(age))} : Pixel{};
    trace_.resize(size);
    last_frame_ = frame_index;
#ifdef CRT_SSE2
    const auto decay_rgb = _mm_set_ps(0.0f, decay.b, decay.g, decay.r);
#endif
    if (beam) {
        if (scan_ != scan || lut_phases_ != phases) {
            scan_ = scan;
            lut_phases_ = phases;
            const float focus = scan / (0.18f + 0.82f * scan);
            const float dim_sigma = 0.43f - 0.25f * focus;
            const float bright_sigma = 0.50f - 0.06f * focus;
            for (int i = 0; i < levels; ++i) {
                const float current = float(i) / (levels - 1);
                const float sigma = dim_sigma + (bright_sigma - dim_sigma) * current * current;
                const float falloff = -0.5f / (sigma * sigma);
                float total = 0.0f;
                for (int phase = 0; phase < phases; ++phase) {
                    for (int line = 0; line < 3; ++line) {
                        const float dy = (phase + 0.5f) / phases + 0.5f - line;
                        const float weight = std::exp(dy * dy * falloff);
                        beam_weights_[phase][line][i] = weight;
                        total += weight;
                    }
                }
                const float gain = phases / total;
                for (int phase = 0; phase < phases; ++phase)
                    for (auto& weights : beam_weights_[phase]) weights[i] *= gain;
            }
        }
        spot_.resize(picture_.size());
        current_.resize(picture_.size());
        const float horizontal_spread = 0.30f * scan;
        for (int y = 0; y < h; ++y) {
            const auto* row = picture_.data() + std::size_t(y) * stride;
            auto* spot = spot_.data() + std::size_t(y) * stride;
            auto* current = current_.data() + std::size_t(y) * stride;
            for (int x = 0; x < w; ++x) {
                const auto p = mix(row[x], mix(row[std::max(0, x - 1)], row[x + 1], 0.5f), horizontal_spread);
                spot[x] = p;
                current[x] = uint8_t(std::min(1.0f, luma(p.r, p.g, p.b)) * (levels - 1) + 0.5f);
            }
            spot[w] = spot[w - 1];
            current[w] = current[w - 1];
        }
    }

    const auto traceRows = [&](std::size_t first, std::size_t last) {
        for (std::size_t y = first; y < last; ++y) {
            const int line = beam ? int(y / phases) : int(y);
            const auto offset = std::size_t(line) * stride;
            Pixel* out = trace_.data() + y * stride;
            const Pixel* halo = bloom > 0.0f ? glow_.data() + offset : nullptr;
            if (!beam) {
                for (int x = 0; x < w; ++x) {
                    const auto p = picture_[offset + x];
                    out[x] = {p.r + decay.r * out[x].r, p.g + decay.g * out[x].g, p.b + decay.b * out[x].b};
                }
            } else {
                const auto above = line == 0 ? offset : offset - stride;
                const auto below = line == h - 1 ? offset : offset + stride;
                const auto& weights = beam_weights_[y % phases];
                const bool upper_edge = line == 0, lower_edge = line == h - 1;
                const auto accumulate = [&](auto with_halo) {
                    for (int x = 0; x < w; ++x) {
                        const float a = upper_edge ? 0.0f : weights[0][current_[above + x]];
                        const float b = weights[1][current_[offset + x]];
                        const float c = lower_edge ? 0.0f : weights[2][current_[below + x]];
#ifdef CRT_SSE2
                        const auto top = _mm_mul_ps(_mm_load_ps(&spot_[above + x].r), _mm_set1_ps(a));
                        const auto mid = _mm_mul_ps(_mm_load_ps(&spot_[offset + x].r), _mm_set1_ps(b));
                        const auto bot = _mm_mul_ps(_mm_load_ps(&spot_[below + x].r), _mm_set1_ps(c));
                        const auto tail = _mm_mul_ps(_mm_load_ps(&out[x].r), decay_rgb);
                        auto p = _mm_add_ps(_mm_add_ps(_mm_add_ps(top, mid), bot), tail);
                        if constexpr (decltype(with_halo)::value) p = _mm_add_ps(p, _mm_load_ps(&halo[x].r));
                        _mm_store_ps(&out[x].r, p);
#else
                        const Pixel top = spot_[above + x], mid = spot_[offset + x], bot = spot_[below + x];
                        out[x] = {a * top.r + b * mid.r + c * bot.r + decay.r * out[x].r,
                                  a * top.g + b * mid.g + c * bot.g + decay.g * out[x].g,
                                  a * top.b + b * mid.b + c * bot.b + decay.b * out[x].b};
                        if constexpr (decltype(with_halo)::value) {
                            out[x].r += halo[x].r;
                            out[x].g += halo[x].g;
                            out[x].b += halo[x].b;
                        }
#endif
                    }
                };
                if (halo) accumulate(std::true_type{});
                else accumulate(std::false_type{});
            }
            if (halo && !beam) {
                for (int x = 0; x < w; ++x) {
                    out[x].r += halo[x].r;
                    out[x].g += halo[x].g;
                    out[x].b += halo[x].b;
                }
            }
            out[w] = out[w - 1];
        }
    };
    bool parallel = false;
    if (rows * w >= 512 * 512) {
        auto traceBand = [&](unsigned band) {
            traceRows(rows * band / 3, rows * (band + 1) / 3);
        };
        parallel = rowWorkers().run(traceBand);
    }
    if (!parallel) traceRows(0, rows);
    std::copy_n(trace_.data() + (rows - 1) * stride, stride, trace_.data() + rows * stride);
}

void Filter::apply(const uint32_t* src, int sw, int sh, int sp,
                   uint32_t* dst, int dw, int dh, int dp,
                   const Params& params, bool interlace, uint32_t frame_index) {
    if (!src || !dst || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0 || sp < sw || dp < dw) return;
    if (!params.enabled) {
        trace_.clear();
        copyPicture(src, sw, sh, sp, dst, dw, dh, dp);
        return;
    }

    const float convergence = 1.5f * range(params.convergence, 0.0f, 1.0f);
    const auto field_index = !interlace ? 0u : (frame_index & 1) ? 2u : 1u;
    const float scan = range(params.scanline_strength, 0.0f, 1.0f) *
        std::clamp(float(dh) / sh - 1.0f, 0.0f, 1.0f);
    const int phases = scan > 0.0f ? std::clamp(int((int64_t(dh) + sh - 1) / sh), 3, max_phases) : 1;
    const auto rows = uint64_t(sh) * phases;
    if (rows * (uint64_t(sw) + 1) > std::numeric_limits<uint32_t>::max()) return;
    const bool reset = dw != width_ || dh != height_ || sw != src_width_ || sh != src_height_;
    prepareGeometry(dw, dh, sw, sh, range(params.curvature, 0.0f, 1.0f),
                    range(params.vignette, 0.0f, 1.0f), convergence, phases, field_index);
    prepareGamma(range(params.gamma, 1.8f, 2.8f, 2.4f));
    const float bloom = range(params.bloom, 0.0f, 1.0f);
    preparePicture(src, sw, sh, sp, bloom, range(params.brightness, -0.5f, 0.5f),
                   range(params.contrast, 0.5f, 1.5f, 1.0f), range(params.saturation, 0.0f, 2.0f, 1.0f));
    prepareTrace(sw, sh, phases, scan, bloom, frame_index, reset);
    const auto tile = maskTile(params.mask, range(params.mask_strength, 0.0f, 1.0f));
    const float noise = 0.025f * range(params.noise, 0.0f, 1.0f);
    const uint32_t seed = frame_index ^ 0x9e3779b9u;
    std::array<float, 256> noise_values;
    if (noise != 0.0f) {
        for (int i = 0; i < 256; ++i) noise_values[i] = noise * (float(i) / 127.5f - 1.0f);
    }
    const float codes = float(output_.size() - 1);
    const auto stride = std::size_t(sw) + 1;
#ifdef CRT_SSE2
    const auto inputColumn = [](int i) {
        return _mm_set_ps(0.0f, phosphor_to_srgb[2][i], phosphor_to_srgb[1][i], phosphor_to_srgb[0][i]);
    };
    const auto col_r = inputColumn(0), col_g = inputColumn(1), col_b = inputColumn(2);
    struct Matrix { __m128 r, g, b; };
    Matrix masked[24];
    for (int i = 0; i < 24; ++i) {
        masked[i] = {_mm_mul_ps(col_r, _mm_set1_ps(tile[i].r)),
                     _mm_mul_ps(col_g, _mm_set1_ps(tile[i].g)),
                     _mm_mul_ps(col_b, _mm_set1_ps(tile[i].b))};
    }
#else
    const auto code = [codes](float value) {
        return int(std::min(1.0f, std::max(0.0f, value)) * codes + 0.5f);
    };
    const auto at = [stride](const Pixel* pix, float Pixel::*channel, float x, float y) {
        const float a = pix[0].*channel, b = pix[stride].*channel;
        const float top = a + (pix[1].*channel - a) * x;
        const float bot = b + (pix[stride + 1].*channel - b) * x;
        return top + (bot - top) * y;
    };
#endif
    const auto renderRows = [&](int first, int last, uint32_t random) {
        for (int y = first; y < last; ++y) {
            const auto* map = geometry_[field_index].data() + std::size_t(y) * dw;
            auto* out = dst + std::size_t(y) * dp;
            const int mask_row = (y % 4) * 6;
            for (int x = 0; x < dw; ++x) {
                const Sample& p = map[x];
                if (p.weights[3] == 0) {
                    out[x] = 0xFF000000u;
                    continue;
                }
                const int mask_index = mask_row + x % 6;
                const Pixel* center = trace_.data() + p.pixel;
                float grain = 0.0f;
                if (noise != 0.0f) {
                    random = noise_step * random + noise_bias;
                    grain = noise_values[random >> 24];
                }
#ifdef CRT_SSE2
                const auto fetch = [&](const Pixel* c) {
                    if (p.red || p.blue) return _mm_set_ps(0.0f, c[p.blue].b, c->g, c[p.red].r);
                    return _mm_load_ps(&c->r);
                };
                const auto lerp = [](__m128 a, __m128 b, __m128 t) {
                    return _mm_add_ps(a, _mm_mul_ps(_mm_sub_ps(b, a), t));
                };
                const auto coefficients = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(p.weights.data()));
                const auto dx = _mm_mul_ps(_mm_cvtepi32_ps(_mm_unpacklo_epi16(coefficients, _mm_setzero_si128())),
                                           _mm_set1_ps(sample_scale));
                const auto top = lerp(fetch(center), fetch(center + 1), dx);
                const auto bot = lerp(fetch(center + stride), fetch(center + stride + 1), dx);
                const auto sample = lerp(top, bot, _mm_set1_ps(p.dy * sample_scale));
                const auto guns = _mm_add_ps(sample, _mm_set1_ps(grain));
                const auto& m = masked[mask_index];
                const auto linear = _mm_add_ps(_mm_add_ps(_mm_mul_ps(m.r, _mm_shuffle_ps(guns, guns, 0x00)),
                    _mm_mul_ps(m.g, _mm_shuffle_ps(guns, guns, 0x55))), _mm_mul_ps(m.b, _mm_shuffle_ps(guns, guns, 0xAA)));
                const auto scaled = _mm_mul_ps(linear, _mm_shuffle_ps(dx, dx, 0xFF));
                const auto clamped = _mm_min_ps(_mm_set1_ps(1.0f), _mm_max_ps(_mm_setzero_ps(), scaled));
                const auto rgb = _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(clamped, _mm_set1_ps(codes)), _mm_set1_ps(0.5f)));
                const int rr = _mm_cvtsi128_si32(rgb);
                const int gg = _mm_cvtsi128_si32(_mm_srli_si128(rgb, 4));
                const int bb = _mm_cvtsi128_si32(_mm_srli_si128(rgb, 8));
#else
                const Pixel m = tile[mask_index];
                const float dy = p.dy * sample_scale;
                const float r = (at(center + p.red, &Pixel::r, p.weights[0] * sample_scale, dy) + grain) * m.r;
                const float g = (at(center, &Pixel::g, p.weights[1] * sample_scale, dy) + grain) * m.g;
                const float b = (at(center + p.blue, &Pixel::b, p.weights[2] * sample_scale, dy) + grain) * m.b;
                const float light = p.weights[3] * sample_scale;
                const auto convert = [&](const float* m) { return code(light * (m[0] * r + m[1] * g + m[2] * b)); };
                const int rr = convert(phosphor_to_srgb[0]), gg = convert(phosphor_to_srgb[1]), bb = convert(phosphor_to_srgb[2]);
#endif
                out[x] = 0xFF000000u | (uint32_t(output_[rr]) << 16) | (uint32_t(output_[gg]) << 8) | uint32_t(output_[bb]);
            }
        }
    };
    if (int64_t(dw) * dh >= 512 * 512 && dh >= 3) {
        const int cuts[]{0, dh / 3, dh - dh / 3, dh};
        auto renderBand = [&](unsigned band) {
            const auto start = band == 0 || noise == 0.0f ? seed :
                skipNoise(seed, noise_offsets_[field_index][band - 1]);
            renderRows(cuts[band], cuts[band + 1], start);
        };
        if (rowWorkers().run(renderBand)) return;
    }
    renderRows(0, dh, seed);
}

} // namespace crt

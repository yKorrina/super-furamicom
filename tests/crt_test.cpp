#include "crt.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

namespace {

constexpr uint32_t black = 0xFF000000u, white = 0xFFFFFFFFu, gray = 0xFF808080u;
int failures = 0;

void expect(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

int red(uint32_t c) { return (c >> 16) & 255; }
int green(uint32_t c) { return (c >> 8) & 255; }
int blue(uint32_t c) { return c & 255; }

int srgb(float v) {
    return int((v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f) * 255 + 0.5f);
}

crt::Params flat() {
    crt::Params p;
    p.enabled = true;
    p.mask = crt::Mask::None;
    p.scanline_strength = p.bloom = p.curvature = p.vignette = 0.0f;
    return p;
}

std::vector<uint32_t> draw(crt::Filter& filter, const std::vector<uint32_t>& src, int sw, int sh,
                           int dw, int dh, const crt::Params& p, bool interlace = false, uint32_t frame = 0) {
    std::vector<uint32_t> result(dw * dh);
    filter.apply(src.data(), sw, sh, sw, result.data(), dw, dh, dw, p, interlace, frame);
    return result;
}

void passthrough() {
    crt::Filter filter;
    crt::Params p;
    const uint32_t color = 0xFF836A51u;
    const uint32_t src[]{color, color, black, color, color, black};
    std::array<uint32_t, 20> dst{};
    filter.apply(src, 2, 2, 3, dst.data(), 4, 4, 5, p);
    for (int y = 0; y < 4; ++y) {
        expect(std::all_of(dst.begin() + y * 5, dst.begin() + y * 5 + 4,
                           [color](uint32_t c) { return c == color; }), "disabled scaling preserves solid colors");
        expect(dst[y * 5 + 4] == 0, "disabled scaling respects destination stride");
    }
    p = flat();
    filter.apply(src, 2, 2, 3, dst.data(), 4, 4, 5, p);
    const uint32_t expected = draw(filter, {color}, 1, 1, 1, 1, p)[0];
    expect(dst[18] == expected && dst[19] == 0, "enabled filter respects both padded strides");
    const auto untouched = dst;
    filter.apply(nullptr, 2, 2, 3, dst.data(), 4, 4, 5, p);
    filter.apply(src, 2, 0, 3, dst.data(), 4, 4, 5, p);
    filter.apply(src, 2, 2, 1, dst.data(), 4, 4, 5, p);
    filter.apply(src, 2, 2, 3, dst.data(), 4, 4, 3, p);
    expect(dst == untouched, "empty inputs, null buffers and short pitches leave destination untouched");
    expect(expected >> 24 == 255 && expected != black, "enabled filter handles a single pixel");
}

void scanlines() {
    crt::Filter filter;
    auto p = flat();
    p.scanline_strength = 1.0f;
    const auto dim = draw(filter, {gray}, 1, 1, 1, 9, p);
    const auto bright = draw(filter, {white}, 1, 1, 1, 9, p);
    expect(red(dim.front()) < red(dim[4]), "scanline gaps darken between beam centers");
    expect(red(bright.front()) * red(dim[4]) > red(dim.front()) * red(bright[4]),
           "bright phosphors have a wider relative beam");
    const auto even = draw(filter, {gray}, 1, 1, 1, 9, p, true, 0);
    const auto odd = draw(filter, {gray}, 1, 1, 1, 9, p, true, 1);
    expect(red(even.front()) < red(odd.front()) && red(even.back()) > red(odd.back()),
           "opposite interlaced fields shift the beam in opposite directions");
    const auto first_field = draw(filter, {black, white, black}, 1, 3, 1, 48, p, true, 0);
    crt::Filter other_field;
    const auto second_field = draw(other_field, {black, white, black}, 1, 3, 1, 48, p, true, 1);
    expect(std::equal(first_field.begin() + 12, first_field.begin() + 36, second_field.begin() + 4),
           "consecutive field traces are spaced by half an input line");
    expect(draw(filter, {gray}, 1, 1, 1, 9, p, false, 1) == dim,
           "progressive scanlines do not alternate field phase");

    const auto upper = draw(filter, {white, black, black}, 1, 3, 1, 24, p);
    const auto lower = draw(filter, {black, black, white}, 1, 3, 1, 24, p);
    const auto both = draw(filter, {white, black, white}, 1, 3, 1, 24, p);
    expect(upper[11] != black && lower[11] != black && red(both[11]) > red(upper[11]) &&
           red(both[11]) > red(lower[11]), "both neighboring beams illuminate a dark center scanline");
    const auto edge = draw(filter, {black, white, black}, 3, 1, 3, 9, p);
    expect(red(edge[12]) > 0 && red(edge[13]) > red(edge[12]) && edge[12] == edge[14],
           "the horizontal spot spreads light symmetrically");
    p.scanline_strength = 0.0f;
    const auto sharp = draw(filter, {black, white, black}, 3, 1, 3, 9, p);
    p.scanline_strength = 0.01f;
    const auto faint = draw(filter, {black, white, black}, 3, 1, 3, 9, p);
    expect(sharp[12] == black && red(faint[12]) > 0 && red(faint[12]) < red(edge[12]) / 4 &&
           faint[12] == faint[14], "the first scanline step adds only a small horizontal spot with bloom off");
}

void masks() {
    crt::Filter filter;
    auto p = flat();
    p.mask_strength = 1.0f;
    std::array<std::vector<uint32_t>, 3> images;
    for (int i = 0; i < 3; ++i) {
        p.mask = static_cast<crt::Mask>(i + 1);
        auto& img = images[i];
        img = draw(filter, {white}, 1, 1, 12, 8, p);
        expect(red(img[0]) > green(img[0]) && green(img[1 + (i == 2)]) > red(img[1 + (i == 2)]),
               "mask lights distinct RGB subpixels");
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 6; ++x) {
                const uint32_t c = img[y * 12 + x];
                expect(c == img[y * 12 + x + 6] && c == img[(y + 4) * 12 + x],
                       "mask repeats horizontally and vertically");
                expect(red(c) + green(c) + blue(c) > 3 * 175,
                       "compensated mask keeps white bright even between phosphors");
            }
        }
    }
    expect(images[0] != images[1] && images[0] != images[2] && images[1] != images[2],
           "the three mask layouts are distinct");
}

void consumerBeamProfile() {
    crt::Filter filter;
    auto p = crt::presetParams(crt::Preset::ConsumerTV);
    p.curvature = p.convergence = p.vignette = p.noise = 0.0f;
    p.mask = crt::Mask::None;
    const uint32_t dim = 0xFF606060u, bright = 0xFFEEEEEEu;
    const auto profile = [&](int n, uint32_t level) {
        const auto image = draw(filter, std::vector<uint32_t>(5, level), 1, 5, 1, 5 * n, p);
        const auto extrema = std::minmax_element(image.begin() + 2 * n, image.begin() + 3 * n);
        return float(red(*extrema.first)) / red(*extrema.second);
    };
    const float dim_native = profile(3, dim);
    const float dim_detailed = profile(8, dim);
    const float bright_detailed = profile(8, bright);
    expect(dim_native < 0.70f && dim_detailed < 0.50f && dim_detailed < dim_native - 0.12f,
           "Consumer TV shows dim line gaps at native size and resolves deeper gaps with more samples");
    expect(bright_detailed > dim_detailed + 0.30f,
           "bright Consumer TV traces fill more of the gap than dim traces at the same scale");
}

void optics() {
    const auto flat_point = crt::warp(0.5f, -0.75f, 0.0f);
    const auto aim = crt::warp(0.5f, -0.75f, 1.0f);
    const auto corner = crt::warp(0.95f, 0.95f, 1.0f);
    expect(flat_point.x == 0.5f && flat_point.y == -0.75f, "flat pointer coordinates map unchanged");
    expect(std::abs(aim.x - 0.53375f) < 0.0001f && std::abs(aim.y + 0.7725f) < 0.0001f,
           "pointer maps to the same source coordinates as barrel distortion");
    expect(corner.x > 1.0f && corner.y > 1.0f, "curved borders map beyond the active picture");

    crt::Filter filter;
    auto p = flat();
    p.curvature = 1.0f;
    const auto curved = draw(filter, {white}, 1, 1, 21, 21, p);
    expect(curved.front() == black && curved.back() == black && curved[220] == white,
           "curvature leaves black corners and preserves center");
    p.curvature = 0.0f;
    const auto squared = draw(filter, {white}, 1, 1, 21, 21, p);
    expect(squared.front() == white && squared.back() == white, "changing curvature updates the remap");
    p.vignette = 1.0f;
    const auto shaded = draw(filter, {white}, 1, 1, 21, 21, p);
    expect(shaded.front() != black && red(shaded.front()) < 180 && shaded[220] == white,
           "changing vignette updates edge brightness independently of curvature");
    expect(draw(filter, {white}, 1, 1, 21, 21, p) == shaded, "cached geometry yields the same image");

    p = flat();
    std::vector<uint32_t> spot(25, black);
    spot[12] = white;
    p.bloom = 1.0f;
    const auto halo = draw(filter, spot, 5, 5, 5, 5, p);
    expect(red(halo[11]) > 0 && red(halo[7]) > 0 && halo[0] == black,
           "bloom spreads light horizontally and vertically with a bounded halo");
    p.bloom = 0.0f;
    expect(draw(filter, spot, 5, 5, 5, 5, p) == spot, "zero bloom does not retain a previous halo");

    std::vector<uint32_t> stripe(16, black);
    stripe[13] = white;
    p.convergence = 1.0f;
    const auto shifted = draw(filter, stripe, 16, 1, 64, 1, p);
    expect(blue(shifted[50]) > green(shifted[50]) && green(shifted[50]) > red(shifted[50]) &&
           red(shifted[57]) > green(shifted[57]) && green(shifted[57]) > blue(shifted[57]),
           "edge misconvergence moves red and blue oppositely around green");
}

void tuning() {
    crt::Filter filter;
    auto p = flat();
    p.noise = 0.7f;
    const auto grain = draw(filter, {gray}, 1, 1, 17, 13, p, false, 0);
    expect(grain == draw(filter, {gray}, 1, 1, 17, 13, p, false, 0) &&
           grain != draw(filter, {gray}, 1, 1, 17, 13, p, false, 1),
           "analog noise is deterministic for a frame and varies between frames");
    p = flat();
    p.gamma = 2.8f;
    expect(red(draw(filter, {gray}, 1, 1, 1, 1, p)[0]) < red(gray), "higher CRT gamma darkens midtones");
    p = flat();
    p.saturation = 0.0f;
    p.brightness = 0.05f;
    const auto desaturated = draw(filter, {0xFF800000u}, 1, 1, 1, 1, p)[0];
    expect(red(desaturated) > 0 && red(desaturated) == green(desaturated) && green(desaturated) == blue(desaturated),
           "saturation can produce a neutral picture with a positive brightness adjustment");
    p = flat();
    p.contrast = 1.5f;
    expect(red(draw(filter, {0xFFC0C0C0u}, 1, 1, 1, 1, p)[0]) > 192, "contrast boosts highlights");

    p = flat();
    p.gamma = std::numeric_limits<float>::quiet_NaN();
    p.bloom = std::numeric_limits<float>::infinity();
    p.scanline_strength = -5.0f;
    expect(draw(filter, {gray}, 1, 1, 1, 1, p)[0] == draw(filter, {gray}, 1, 1, 1, 1, flat())[0],
           "invalid settings are safely bounded");

    expect(!crt::presetParams(crt::Preset::Custom).enabled, "custom starts with the disabled defaults");
    const crt::Mask expected_masks[]{crt::Mask::SlotMask, crt::Mask::ApertureGrille,
                                    crt::Mask::ShadowMask, crt::Mask::SlotMask};
    const auto unit = [](float v) { return v >= 0.0f && v <= 1.0f; };
    for (int i = 1; i <= 4; ++i) {
        p = crt::presetParams(static_cast<crt::Preset>(i));
        expect(p.enabled && p.mask == expected_masks[i - 1], "preset selects its expected tube");
        expect(unit(p.scanline_strength) && unit(p.mask_strength) && unit(p.bloom) &&
               unit(p.curvature) && unit(p.vignette) && unit(p.convergence) && unit(p.noise) &&
               p.gamma >= 1.8f && p.gamma <= 2.8f && p.brightness >= -0.5f && p.brightness <= 0.5f &&
               p.contrast >= 0.5f && p.contrast <= 1.5f && p.saturation >= 0.0f && p.saturation <= 2.0f,
               "preset parameters stay within supported ranges");
        const auto img = draw(filter, {gray, white, black, gray}, 2, 2, 17, 15, p, true, 3);
        expect(img[127] != black && std::all_of(img.begin(), img.end(), [](uint32_t c) { return c >> 24 == 255; }),
               "preset renders an opaque, nonempty image");
    }
}

void cachedSampling() {
    crt::Filter filter;
    auto p = crt::presetParams(crt::Preset::ConsumerTV);
    const std::vector<uint32_t> src{black, white, gray, white, gray, black};
    const auto warm = draw(filter, src, 3, 2, 53, 13, p, true, 1);
    const auto even = draw(filter, src, 3, 2, 53, 13, p, true, 0);
    crt::Filter fresh;
    draw(fresh, src, 3, 2, 53, 13, p, true, 0);
    expect(warm != even && draw(fresh, src, 3, 2, 53, 13, p, true, 1) ==
                         draw(filter, src, 3, 2, 53, 13, p, true, 1),
           "alternating cached fields reproduce each field at a non-block-aligned width");
    p.convergence = 1.0f;
    const auto changed = draw(filter, src, 2, 3, 53, 13, p, true, 1);
    expect(changed != warm && changed == draw(fresh, src, 2, 3, 53, 13, p, true, 1),
           "changing source dimensions or convergence invalidates cached sampling");
}

void phosphors() {
    crt::Filter filter;
    const auto p = flat();
    const auto primary = draw(filter, {0xFFFF0000u}, 1, 1, 1, 1, p)[0];
    expect(std::abs(red(primary) - srgb(0.93954206f)) <= 1 &&
           std::abs(green(primary) - srgb(0.01777222f)) <= 1 && blue(primary) == 0,
           "SMPTE-C red maps through the linear gamut matrix and clamps negative blue");
    const auto mid_gray = draw(filter, {gray}, 1, 1, 1, 1, p)[0];
    expect(std::abs(red(mid_gray) - srgb(std::pow(128.0f / 255.0f, p.gamma))) <= 1 &&
           red(mid_gray) == green(mid_gray) && red(mid_gray) == blue(mid_gray),
           "voltage power-law is applied before sRGB encoding and preserves the neutral axis");

    draw(filter, {white}, 1, 1, 1, 1, p, false, 0);
    const auto tail = draw(filter, {black}, 1, 1, 1, 1, p, false, 1)[0];
    const auto later = draw(filter, {black}, 1, 1, 1, 1, p, false, 2)[0];
    expect(red(tail) > green(tail) && green(tail) >= blue(tail) && blue(tail) > 0 &&
           red(later) < red(tail), "phosphor persistence decays with a longer red tail");
    expect(draw(filter, {black}, 1, 1, 1, 1, p, false, 0)[0] == black, "frame zero clears persistence");
    draw(filter, {white}, 1, 1, 1, 1, p, false, 1);
    expect(draw(filter, {black}, 1, 1, 1, 2, p, false, 2)[0] == black, "size changes clear persistence");
}

void fullFrameNoise() {
    constexpr int w = 1024, h = 259;
    crt::Filter filter;
    auto p = flat();
    p.noise = 1.0f;
    const auto out = draw(filter, {gray}, 1, 1, w, h, p);
    uint32_t state = 0x9e3779b9u;
    const float base = std::pow(128.0f / 255.0f, p.gamma);
    bool exact = true;
    for (const uint32_t pixel : out) {
        state = 1664525u * state + 1013904223u;
        const float gun = base + 0.025f * (float(state >> 24) / 127.5f - 1.0f);
        const auto expected = srgb(std::round(gun * 4095) / 4095);
        exact &= std::abs(red(pixel) - expected) <= 1;
    }
    expect(exact && out.front() != out[1], "full-frame noise reproduces one seeded sequence across row bands");
}

void benchmark() {
    crt::Filter filter;
    std::vector<uint32_t> src(512 * 224);
    for (unsigned i = 0; i < src.size(); ++i) src[i] = 0xFF000000u | ((i * 2654435761u) >> 8);
    std::vector<uint32_t> dst(1024 * 672);
    const auto p = crt::presetParams(crt::Preset::ConsumerTV);
    const auto measure = [&](uint32_t frame) {
        const auto start = std::chrono::steady_clock::now();
        filter.apply(src.data(), 512, 224, 512, dst.data(), 1024, 672, 1024, p, false, frame);
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    };
    const double cold = measure(0);
    const double warm = measure(1);
    std::printf("CRT 512x224 -> 1024x672: %.2f ms first frame, %.2f ms cached\n", cold, warm);
}

} // namespace

int main() {
    passthrough();
    scanlines();
    masks();
    consumerBeamProfile();
    optics();
    tuning();
    cachedSampling();
    phosphors();
    fullFrameNoise();
    benchmark();
    if (failures == 0) std::puts("CRT tests passed");
    return failures != 0;
}

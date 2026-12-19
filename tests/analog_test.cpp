#include "analog.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

namespace {

constexpr int width = 512, lines = 7, pitch = width + 3;
constexpr uint32_t sentinel = 0x11223344u;
constexpr std::array<analog::Output, 4> formats = {
    analog::Output::RGB, analog::Output::Component, analog::Output::SVideo, analog::Output::Composite
};
int failures = 0;

void expect(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

uint32_t raw(int r, int g, int b) { return 0xF0000u | r | (g << 5) | (b << 10); }
int red(uint32_t c) { return (c >> 16) & 255; }
int green(uint32_t c) { return (c >> 8) & 255; }
int blue(uint32_t c) { return c & 255; }
int spread(uint32_t c) {
    return std::max({red(c), green(c), blue(c)}) - std::min({red(c), green(c), blue(c)});
}

std::vector<uint32_t> decode(analog::Decoder& decoder, const analog::Signal& signal, int height = lines) {
    std::vector<uint32_t> picture(pitch * lines, sentinel);
    decoder.decode(signal, height, picture.data(), pitch);
    return picture;
}

void colorBars() {
    const uint32_t bars[]{raw(31, 31, 31), raw(31, 31, 0), raw(0, 31, 31), raw(0, 31, 0),
                          raw(31, 0, 31), raw(31, 0, 0), raw(0, 0, 31), raw(0, 0, 0)};
    std::vector<uint32_t> source(width * lines);
    for (int y = 0; y < lines; ++y) {
        for (int x = 0; x < width; ++x) source[y * width + x] = bars[x / 64];
    }
    for (const auto format : formats) {
        analog::Encoder encoder;
        analog::Decoder decoder;
        analog::Signal signal;
        bool accurate = true;
        for (int frame = 0; frame < 3; ++frame) {
            encoder.encode(source.data(), lines, false, format, signal);
            const auto picture = decode(decoder, signal);
            for (int y = 0; y < lines; ++y) {
                const int tolerance = format == analog::Output::Composite && (y == 0 || y == lines - 1) ? 22 : 3;
                for (int bar = 0; bar < 8; ++bar) {
                    const uint32_t actual = picture[y * pitch + bar * 64 + 32];
                    const uint32_t expected = bars[bar];
                    accurate &= std::abs(red(actual) - int(expected & 31) * 255 / 31) <= tolerance &&
                        std::abs(green(actual) - int((expected >> 5) & 31) * 255 / 31) <= tolerance &&
                        std::abs(blue(actual) - int((expected >> 10) & 31) * 255 / 31) <= tolerance;
                }
            }
        }
        if (!accurate) std::printf("Round-trip format: %d\n", int(format));
        expect(accurate, "decoded color bar centers match their original RGB values");

        decoder.saturation = 0.0f;
        const auto gray = decode(decoder, signal);
        bool neutral = true, padding = true;
        for (int y = 0; y < lines; ++y) {
            for (int x = 0; x < width; ++x) neutral &= spread(gray[y * pitch + x]) <= 1;
            for (int x = width; x < pitch; ++x) padding &= gray[y * pitch + x] == sentinel;
        }
        expect(neutral, "zero saturation is neutral grayscale across the picture");
        expect(padding, "decoder preserves row padding");
    }
}

void hueAndNoise() {
    std::vector<uint32_t> source(width * lines, raw(25, 10, 9));
    for (const auto format : formats) {
        analog::Encoder encoder;
        analog::Decoder decoder;
        analog::Signal signal;
        encoder.encode(source.data(), lines, false, format, signal);
        const auto original = decode(decoder, signal);
        decoder.hue_deg = 30.0f;
        const auto warm = decode(decoder, signal);
        decoder.hue_deg = -30.0f;
        const auto cool = decode(decoder, signal);
        const int center = 3 * pitch + 240;
        if (format == analog::Output::SVideo || format == analog::Output::Composite) {
            expect(blue(warm[center]) > blue(original[center]) + 15 &&
                   blue(cool[center]) < blue(original[center]) - 15,
                   "signed picture tint rotates NTSC demodulation in opposite directions");
        } else {
            expect(warm == original && cool == original, "hue control does not affect RGB or component");
        }
        decoder.hue_deg = 0.0f;
        decoder.noise = 1.0f;
        const auto noisy = decode(decoder, signal);
        expect(noisy != original && noisy == decode(decoder, signal), "noise is nonzero and repeatable");
        bool bounded = true;
        for (int y = 0; y < lines; ++y) {
            for (int x = 0; x < width; ++x) {
                const uint32_t a = noisy[y * pitch + x], b = original[y * pitch + x];
                bounded &= a >> 24 == 255 && std::abs(red(a) - red(b)) <= 7 &&
                    std::abs(green(a) - green(b)) <= 7 && std::abs(blue(a) - blue(b)) <= 7;
            }
        }
        expect(bounded, "noise is bounded and yields opaque finite pixel values");
    }
}

void combSeparation() {
    analog::Encoder encoder;
    analog::Decoder decoder;
    analog::Signal signal;
    std::vector<uint32_t> stripes(width * lines);
    for (int y = 0; y < lines; ++y) {
        for (int x = 0; x < width; ++x) stripes[y * width + x] = x % 3 == 0 ? raw(28, 28, 28) : raw(4, 4, 4);
    }
    encoder.encode(stripes.data(), lines, false, analog::Output::Composite, signal);
    const auto comb = decode(decoder, signal);
    decoder.comb_filter = false;
    const auto notch = decode(decoder, signal);
    int comb_color = 0, notch_color = 0, comb_detail = 0, notch_detail = 0;
    for (int x = 30; x < 480; ++x) {
        const auto a = comb[3 * pitch + x], b = notch[3 * pitch + x];
        const int expected = x % 3 == 0 ? 230 : 33;
        comb_color += spread(a);
        notch_color += spread(b);
        comb_detail += std::abs(green(a) - expected);
        notch_detail += std::abs(green(b) - expected);
    }
    expect(notch_color > 1000 && comb_color * 10 < notch_color,
           "3-line comb removes false color from repeating fine luma stripes");
    expect(comb_detail * 10 < notch_detail, "3-line comb retains the fine luma detail lost by the notch");
    expect(std::equal(comb.begin(), comb.begin() + pitch, notch.begin()) &&
           std::equal(comb.end() - pitch, comb.end(), notch.end() - pitch),
           "first and last visible lines fall back to the 1D decoder");

    std::fill(stripes.begin(), stripes.begin() + 3 * width, raw(31, 31, 31));
    std::fill(stripes.begin() + 3 * width, stripes.end(), raw(0, 0, 0));
    encoder.encode(stripes.data(), lines, false, analog::Output::Composite, signal);
    decoder.comb_filter = true;
    const auto edge = decode(decoder, signal);
    expect(green(edge[2 * pitch + 256]) >= 254 && green(edge[3 * pitch + 256]) <= 1,
           "adaptive comb does not average luma across a sharp horizontal edge");

    // The two bands differ by only 0.019 of a 5-bit luma step.
    std::fill(stripes.begin(), stripes.begin() + 3 * width, raw(27, 4, 5));
    std::fill(stripes.begin() + 3 * width, stripes.end(), raw(4, 14, 14));
    encoder.encode(stripes.data(), lines, false, analog::Output::Composite, signal);
    const auto color_edge = decode(decoder, signal);
    decoder.comb_filter = false;
    const auto color_notch = decode(decoder, signal);
    for (int y : {2, 3}) {
        const int start = y * pitch + 32, end = start + 448;
        expect(std::equal(color_edge.begin() + start, color_edge.begin() + end, color_notch.begin() + start),
               "isoluminant horizontal color edges fall back to notch without additional color or luma ripples");
    }
}

void bandwidthAndInvalidInput() {
    analog::Encoder encoder;
    analog::Decoder decoder;
    analog::Signal signal;
    std::vector<uint32_t> source(width * lines, raw(0, 0, 0));
    for (int y = 0; y < lines; ++y) source[y * width + 256] = raw(31, 31, 31);
    encoder.encode(source.data(), lines, false, analog::Output::RGB, signal);
    const auto clean = decode(decoder, signal);
    decoder.rgb_bandwidth = true;
    const auto filtered = decode(decoder, signal);
    expect(red(clean[256]) == 255 && red(clean[255]) == 0 &&
           std::abs(red(filtered[256]) - 204) <= 1 && std::abs(red(filtered[255]) - 26) <= 1,
           "RGB cable option uses a gentle 3-tap low-pass");

    encoder.encode(source.data(), lines, false, analog::Output::Component, signal);
    const auto component_luma = decode(decoder, signal);
    expect(red(component_luma[256]) == 255 && red(component_luma[255]) == 0,
           "component keeps full luma bandwidth");
    for (int y = 0; y < lines; ++y) source[y * width + 256] = raw(0, 0, 31);
    encoder.encode(source.data(), lines, false, analog::Output::Component, signal);
    const auto component_blue = decode(decoder, signal);
    encoder.encode(source.data(), lines, false, analog::Output::SVideo, signal);
    const auto svideo_blue = decode(decoder, signal);
    expect(blue(component_blue[256]) > blue(svideo_blue[256]) + 50 && blue(component_blue[256]) < 230,
           "component chroma is limited but sharper than modulated S-Video chroma");

    const auto unchanged = std::vector<uint32_t>(pitch * lines, sentinel);
    expect(decode(decoder, signal, 0) == unchanged, "zero visible lines leave output untouched");
    auto invalid = unchanged;
    decoder.decode(signal, lines, invalid.data(), width - 1);
    expect(invalid == unchanged, "invalid pitch leaves output untouched");
    decoder.hue_deg = std::numeric_limits<float>::quiet_NaN();
    decoder.noise = std::numeric_limits<float>::infinity();
    expect(decode(decoder, signal) == svideo_blue, "nonfinite control values use defaults");
    signal.ch[1].clear();
    expect(decode(decoder, signal) == unchanged, "missing channel samples leave output untouched");
}

void reusedWaveforms() {
    analog::Encoder encoder;
    analog::Signal reused;
    const std::vector<uint32_t> source(width * lines, raw(24, 17, 9));
    for (const auto format : formats) {
        for (int height : {lines, 1, 0}) {
            analog::Signal fresh;
            analog::Encoder reference = encoder;
            reference.encode(source.data(), height, false, format, fresh);
            encoder.encode(source.data(), height, false, format, reused);
            expect(reused.channels == fresh.channels && std::equal(reused.ch, reused.ch + 4, fresh.ch),
                   "reused waveform matches a fresh buffer after changing mode or visible height");
            const int channel = format == analog::Output::RGB ? 3 : 0;
            const float pulse = reused.ch[channel][0];
            expect(pulse < 0.0f && reused.ch[channel][analog::kLineSamples / 2] == pulse &&
                   reused.ch[channel][analog::kLineSamples / 2 + 50] == 0.0f &&
                   reused.ch[channel][9 * analog::kLineSamples + analog::kSyncEnd] == 0.0f,
                   "vertical equalization and normal sync retain their sample boundaries");
        }
    }
}

} // namespace

int main() {
    colorBars();
    hueAndNoise();
    combSeparation();
    bandwidthAndInvalidInput();
    reusedWaveforms();
    if (!failures) std::puts("analog_test: ok");
    return failures != 0;
}

#define SDL_MAIN_HANDLED
#include "settings.hpp"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <tuple>

namespace {

auto videoFields(const Settings& s) {
    return std::tie(s.video_out, s.crt, s.crt_preset, s.crt_mask, s.crt_scanlines, s.crt_mask_strength,
                    s.crt_bloom, s.crt_curvature, s.crt_vignette, s.crt_convergence, s.crt_gamma,
                    s.crt_brightness, s.crt_contrast, s.crt_saturation, s.crt_noise, s.video_sharpness,
                    s.video_hue, s.video_comb, s.video_rgb_bw);
}

auto crtTuning(const crt::Params& p) {
    return std::tie(p.mask, p.scanline_strength, p.mask_strength, p.bloom, p.curvature,
                    p.vignette, p.convergence, p.gamma, p.brightness, p.contrast,
                    p.saturation, p.noise);
}

int failures = 0;

void expect(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const char* path = argv[1];
    const Settings defaults;
    expect(!defaults.show_frametime, "frametime graph is off by default");
    expect(defaults.audio_ms == 20, "fresh settings start with a 20 ms audio buffer");
    expect(videoFields(defaults) == std::make_tuple(0, false, 1, 2, 45, 30, 23, 22, 19, 16, 235,
                                                  0, 100, 103, 2, 50, 0, true, false),
           "fresh settings use the documented video defaults");
    const auto consumer = crt::presetParams(crt::Preset::ConsumerTV);
    expect(crtTuning(defaults.crtParams()) == crtTuning(consumer),
           "default tuning exactly matches Consumer TV without enabling CRT");
    {
        std::ofstream out(path);
        out << "# Existing INI without CRT settings\nvideo_out=0\n";
        out << "audio_buffer_ms=24\n";
    }
    Settings legacy;
    expect(legacy.load(path) && videoFields(legacy) == videoFields(defaults),
           "legacy settings retain CRT defaults");
    expect(!legacy.show_frametime, "legacy settings leave the frametime graph off");
    expect(legacy.audio_ms == 24, "existing audio buffer preferences are preserved");

    Settings original;
    original.applyCrtPreset(2);
    const auto params = original.crtParams();
    const auto pvm = crt::presetParams(crt::Preset::PVM);
    expect(!params.enabled && original.crt_preset == 2 && params.mask == pvm.mask &&
           std::abs(params.scanline_strength - pvm.scanline_strength) < 0.01f,
           "choosing a named preset updates tuning without enabling the filter");
    const Settings before = original;
    original.applyCrtPreset(0);
    original.applyCrtPreset(9);
    expect(videoFields(original) == videoFields(before), "custom and invalid presets leave tuning unchanged");

    Settings customized;
    customized.refreshCrtPreset();
    expect(customized.crt_preset == 1, "matching tuning keeps the named preset");
    customized.crt_mask_strength = 25;
    customized.refreshCrtPreset();
    expect(customized.crt_preset == 0 && customized.crt_mask_strength == 25,
           "mismatched stored tuning is labeled Custom without changing it");
    customized.applyCrtPreset(1);
    expect(customized.crt_preset == 1 && crtTuning(customized.crtParams()) == crtTuning(consumer),
           "Consumer TV can be reselected to restore all tuning");

    original.video_out = 3;
    original.crt = true;
    original.crt_preset = 0;
    original.crt_scanlines = 41;
    original.crt_mask_strength = 30;
    original.crt_bloom = 15;
    original.crt_curvature = 32;
    original.crt_vignette = 27;
    original.crt_convergence = 23;
    original.crt_gamma = 267;
    original.crt_brightness = -17;
    original.crt_contrast = 125;
    original.crt_saturation = 112;
    original.crt_noise = 15;
    original.video_sharpness = 25;
    original.video_hue = -31;
    original.video_comb = false;
    original.video_rgb_bw = true;
    original.show_frametime = true;
    Settings loaded;
    expect(original.save(path) && loaded.load(path) && videoFields(loaded) == videoFields(original),
           "all CRT and signal settings survive an INI round trip");
    expect(loaded.show_frametime, "frametime graph setting survives an INI round trip");
    const auto tuned = loaded.crtParams();
    expect(tuned.enabled && tuned.gamma == 2.67f && tuned.brightness == -0.17f &&
           tuned.contrast == 1.25f && tuned.noise == 0.15f && tuned.saturation == 1.12f,
           "CRT settings map stored hundredths to filter parameters");
    {
        std::ofstream out(path);
        out << "crt_preset=80\ncrt_mask=-10\ncrt_gamma=1\ncrt_brightness=-500\ncrt_contrast=0\n"
               "crt_noise=300\ncrt_saturation=400\nvideo_sharpness=-2\nvideo_hue=90\n";
    }
    expect(loaded.load(path) && loaded.crt_preset == 4 && loaded.crt_mask == 0 && loaded.crt_gamma == 180 &&
           loaded.crt_brightness == -50 && loaded.crt_contrast == 50 && loaded.crt_noise == 100 &&
           loaded.crt_saturation == 200 && loaded.video_sharpness == 0 && loaded.video_hue == 45,
           "out-of-range INI values are clamped");
    std::remove(path);
    if (!failures) std::puts("settings_test: ok");
    return failures != 0;
}

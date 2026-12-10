#include "manipulator.hpp"

#include "settings.hpp"
#include "system.hpp"

#include <cstdio>
#include <string>

using ui::Rect;

void Manipulator::draw(System& sys, Settings& settings) {
    if (!isOpen()) return;
    beginDraw();
    const ui::Theme& t = *ctx.theme;
    canvas.clear(t.face);
    const int w = canvas.width();
    const int col_w = (w - 30) / 2;

    // ---- sound voices
    const Rect voices{10, 8, col_w, 230};
    ctx.groupBox(voices, "Sound voices");
    uint8_t mask = sys.apu.getVoiceMask();
    for (int v = 0; v < 8; ++v) {
        bool on = mask & (1 << v);
        const int y = voices.y + 24 + v * 22;
        char label[32];
        std::snprintf(label, sizeof label, "Voice %d", v + 1);
        if (ctx.checkbox(ui::id("man.voice", v), {voices.x + 12, y, 90, 20}, label, on)) mask ^= (uint8_t)(1 << v);
        const DSP::VoiceInfo info = sys.apu.sound().voiceInfo(v);
        const Rect meter{voices.x + 110, y + 5, voices.w - 124, 10};
        canvas.fill(meter, 0xFF000000u);
        canvas.bevel({meter.x - 2, meter.y - 2, meter.w + 4, meter.h + 4}, t, true);
        const int level = std::min(meter.w, (int)info.envelope * meter.w / 0x800);
        canvas.fill({meter.x, meter.y, level, meter.h}, on ? 0xFF4FC36Bu : 0xFF606060u);
    }
    const int by = voices.y + voices.h - 30;
    if (ctx.button(ui::id("man.all"), {voices.x + 12, by, 70, 22}, "All on")) mask = 0xFF;
    if (ctx.button(ui::id("man.none"), {voices.x + 88, by, 70, 22}, "All off")) mask = 0x00;
    if (ctx.button(ui::id("man.invert"), {voices.x + 164, by, 70, 22}, "Invert")) mask = (uint8_t)~mask;
    sys.apu.setVoiceMask(mask);

    // ---- layers
    const Rect layers{20 + col_w, 8, col_w, 230};
    ctx.groupBox(layers, "Picture layers");
    static const char* names[5] = {"BG1", "BG2", "BG3", "BG4", "Sprites"};
    uint8_t main_mask = sys.ppu.layerMaskMain(), sub_mask = sys.ppu.layerMaskSub();
    ctx.label({layers.x + 90, layers.y + 20, 60, 18}, "Main", 0);
    ctx.label({layers.x + 150, layers.y + 20, 60, 18}, "Sub", 0);
    for (int l = 0; l < 5; ++l) {
        const int y = layers.y + 42 + l * 24;
        ctx.label({layers.x + 12, y, 70, 20}, names[l]);
        bool m = main_mask & (1 << l), s = sub_mask & (1 << l);
        if (ctx.checkbox(ui::id("man.main", l), {layers.x + 112, y, 20, 20}, "", m)) main_mask ^= (uint8_t)(1 << l);
        if (ctx.checkbox(ui::id("man.sub", l), {layers.x + 172, y, 20, 20}, "", s)) sub_mask ^= (uint8_t)(1 << l);
    }
    if (ctx.button(ui::id("man.layers.all"), {layers.x + 12, layers.y + layers.h - 30, 110, 22}, "Show everything")) {
        main_mask = sub_mask = 0x1F;
    }
    sys.ppu.setLayerMask(main_mask, sub_mask);

    // ---- effects
    const Rect fx{10, 248, w - 20, 120};
    ctx.groupBox(fx, "Effects");
    bool changed = false;
    changed |= ctx.checkbox(ui::id("man.echo"), {fx.x + 12, fx.y + 24, 200, 20}, "Echo", settings.echo);
    changed |= ctx.checkbox(ui::id("man.interp"), {fx.x + 12, fx.y + 48, 200, 20}, "Sample smoothing", settings.interpolation);
    changed |= ctx.checkbox(ui::id("man.limit"), {fx.x + 230, fx.y + 24, 200, 20}, "Sprite limit (34 per line)", settings.sprite_limit);
    static bool color_math = true;
    if (ctx.checkbox(ui::id("man.math"), {fx.x + 230, fx.y + 48, 200, 20}, "Color math (blending)", color_math)) changed = true;
    if (changed) {
        sys.apu.setEchoEnabled(settings.echo);
        sys.apu.setInterpolation(settings.interpolation);
        sys.ppu.setSpriteLimit(settings.sprite_limit);
        sys.ppu.setColorMath(color_math);
    }
    char status[160];
    std::snprintf(status, sizeof status, "Mode %d   main %02X sub %02X   sound peak %d", sys.ppu.bgMode(), sys.ppu.mainLayers(),
                  sys.ppu.subLayers(), sys.apu.peakLevel());
    ctx.label({fx.x + 12, fx.y + 80, fx.w - 24, 20}, sys.loaded() ? status : "No game is running.");

    present();
}

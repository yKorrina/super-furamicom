#include "manipulator.hpp"

#include "perf.hpp"
#include "runahead.hpp"
#include "settings.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

using ui::Rect;

namespace {
const std::vector<std::string> regions = {
    "Work RAM (128 KB)", "Sound RAM (64 KB)", "Video RAM (64 KB)", "Sprite RAM (544 B)", "Palette RAM (512 B)",
};
constexpr const char* region_short[] = {"WRAM", "ARAM", "VRAM", "OAM", "CGRAM"};
}

bool Manipulator::draw(System& sys, Settings& settings, const PerfStats& perf, RunAhead& ahead, bool game_running, bool netplay) {
    if (!isOpen()) return false;
    beginDraw();
    canvas.clear(ctx.theme->face);
    const Rect body{6, 6, canvas.width() - 12, canvas.height() - 12};
    static const std::vector<std::string> tabs = {"Video", "Audio", "Perf", "Memory"};
    ctx.tabs(ui::id("man.tabs"), body, tabs, tab);
    const Rect area{body.x + 10, body.y + 30, body.w - 20, body.h - 40};
    bool changed = false;
    switch (tab) {
    case VideoTab: changed = drawVideo(sys, settings, area, netplay); break;
    case AudioTab: changed = drawAudio(sys, settings, area, netplay); break;
    case PerfTab: changed = drawPerf(sys, settings, perf, area, game_running, netplay); break;
    case MemoryTab:
        if (game_running) drawMemory(sys, ahead, area, netplay);
        else ctx.label(area, "No game is running.", 0);
        break;
    }
    present();
    return changed;
}

bool Manipulator::drawVideo(System& sys, Settings& settings, Rect a, bool netplay) {
    const Rect layers{a.x, a.y, (a.w - 10) / 2, 234};
    ctx.groupBox(layers, "Picture layers");
    static constexpr const char* names[] = {"BG1", "BG2", "BG3", "BG4", "Sprites"};
    uint8_t main = sys.ppu.layerMaskMain(), sub = sys.ppu.layerMaskSub();
    const int mx = layers.x + layers.w / 2 - 6, sx = layers.x + layers.w * 3 / 4 - 6;
    ctx.label({mx - 16, layers.y + 21, 46, 18}, "Main", 0);
    ctx.label({sx - 16, layers.y + 21, 46, 18}, "Sub", 0);
    for (int l = 0; l < 5; ++l) {
        const int y = layers.y + 42 + l * 27, bit = 1 << l;
        ctx.label({layers.x + 12, y, 70, 20}, names[l]);
        bool m = main & bit, s = sub & bit;
        if (ctx.checkbox(ui::id("man.main", l), {mx, y, 20, 20}, "", m)) main ^= bit;
        if (ctx.checkbox(ui::id("man.sub", l), {sx, y, 20, 20}, "", s)) sub ^= bit;
    }
    const int bw = (layers.w - 32) / 3, by = layers.y + layers.h - 33;
    if (ctx.button(ui::id("man.layers.all"), {layers.x + 10, by, bw, 22}, "Show all")) main = sub = 0x1F;
    if (ctx.button(ui::id("man.layers.none"), {layers.x + 16 + bw, by, bw, 22}, "Hide all")) main = sub = 0;
    if (ctx.button(ui::id("man.layers.invert"), {layers.x + 22 + 2 * bw, by, bw, 22}, "Invert")) {
        main ^= 0x1F;
        sub ^= 0x1F;
    }
    if (main != sys.ppu.layerMaskMain() || sub != sys.ppu.layerMaskSub()) sys.ppu.setLayerMask(main, sub);

    const Rect fx{layers.x + layers.w + 10, a.y, a.w - layers.w - 10, layers.h};
    ctx.groupBox(fx, "Effects");
    const int x = fx.x + 12, w = fx.w - 24;
    bool changed = ctx.checkbox(ui::id("man.limit"), {x, fx.y + 24, w, 22}, "Sprite limit (34 per line)", settings.sprite_limit, !netplay);
    bool math = sys.ppu.colorMath();
    if (ctx.checkbox(ui::id("man.math"), {x, fx.y + 51, w, 22}, "Color math (blending)", math)) sys.ppu.setColorMath(math);
    changed |= ctx.checkbox(ui::id("man.crt"), {x, fx.y + 78, w, 22}, "CRT filter", settings.crt);
    char status[80];
    std::snprintf(status, sizeof status, "Mode %d  |  Brightness %d/15", sys.ppu.bgMode(), sys.ppu.inidisp() & 15);
    ctx.label({x, fx.y + 116, w, 20}, status, -1, ui::FontId::Mono);
    std::snprintf(status, sizeof status, "Game masks  Main %02X  Sub %02X", sys.ppu.mainLayers(), sys.ppu.subLayers());
    ctx.label({x, fx.y + 137, w, 20}, status, -1, ui::FontId::Mono);
    std::snprintf(status, sizeof status, "Range over %s  |  Time over %s", sys.ppu.rangeOver() ? "yes" : "no", sys.ppu.timeOver() ? "yes" : "no");
    ctx.label({x, fx.y + 158, w, 20}, status, -1, ui::FontId::Mono);
    return changed;
}

void Manipulator::meter(Rect r, int value, int full, bool enabled) {
    canvas.fill(r, 0xFF101318u);
    const int width = std::min(r.w, value * r.w / full);
    canvas.fill({r.x, r.y, width, r.h}, enabled ? 0xFF4FC36Bu : 0xFF606060u);
}

bool Manipulator::drawAudio(System& sys, Settings& settings, Rect a, bool netplay) {
    const Rect voices{a.x, a.y, a.w * 2 / 3, 256};
    ctx.groupBox(voices, "Sound voices");
    const int x = voices.x + 10, w = voices.w - 20;
    const int mw = (w - 144) / 2, env = x + 138, out = env + mw + 6;
    ctx.label({env, voices.y + 18, mw, 18}, "Envelope", 0);
    ctx.label({out, voices.y + 18, mw, 18}, "Output", 0);
    uint8_t mask = sys.apu.getVoiceMask();
    for (int v = 0; v < 8; ++v) {
        const int y = voices.y + 38 + v * 23, bit = 1 << v;
        bool on = mask & bit;
        if (ctx.checkbox(ui::id("man.voice", v), {x, y, 72, 21}, "Voice " + std::to_string(v + 1), on)) mask ^= bit;
        if (ctx.button(ui::id("man.solo", v), {x + 76, y, 50, 21}, "Solo")) mask = uint8_t(bit);
        const auto info = sys.apu.sound().voiceInfo(v);
        meter({env, y + 6, mw, 9}, info.envelope, 0x7FF, mask & bit);
        meter({out, y + 6, mw, 9}, std::abs(int(info.output)), 32768, mask & bit);
    }
    const int by = voices.y + voices.h - 29, bw = (w - 12) / 3;
    if (ctx.button(ui::id("man.all"), {x, by, bw, 22}, "All on")) mask = 0xFF;
    if (ctx.button(ui::id("man.none"), {x + bw + 6, by, bw, 22}, "All off")) mask = 0;
    if (ctx.button(ui::id("man.invert"), {x + (bw + 6) * 2, by, bw, 22}, "Invert")) mask = uint8_t(~mask);
    if (mask != sys.apu.getVoiceMask()) sys.apu.setVoiceMask(mask);

    const Rect fx{voices.x + voices.w + 10, a.y, a.w - voices.w - 10, voices.h};
    ctx.groupBox(fx, "Effects");
    const int fx_x = fx.x + 10, fx_w = fx.w - 20;
    bool changed = ctx.checkbox(ui::id("man.echo"), {fx_x, fx.y + 24, fx_w, 22}, "Echo", settings.echo, !netplay);
    changed |= ctx.checkbox(ui::id("man.interp"), {fx_x, fx.y + 51, fx_w, 22}, "Sample smoothing", settings.interpolation);
    changed |= ctx.checkbox(ui::id("man.audio"), {fx_x, fx.y + 78, fx_w, 22}, "Audio enabled", settings.audio);
    ctx.label({fx_x, fx.y + 116, fx_w, 20}, "Peak: " + std::to_string(sys.apu.peakLevel()), -1, ui::FontId::Mono);
    const bool echo_write = !(sys.apu.dspRegister(0x6C) & 0x20);
    ctx.label({fx_x, fx.y + 137, fx_w, 20}, echo_write ? "Echo writes on" : "Echo writes off", -1, ui::FontId::Mono);
    return changed;
}

bool Manipulator::drawPerf(System& sys, Settings& settings, const PerfStats& perf, Rect a, bool game_running, bool netplay) {
    const Rect overlays{a.x, a.y, (a.w - 10) / 2, 134};
    ctx.groupBox(overlays, "Overlays");
    const int x = overlays.x + 12, w = overlays.w - 24;
    bool changed = ctx.checkbox(ui::id("man.fps"), {x, overlays.y + 24, w, 22}, "Show FPS", settings.show_fps);
    changed |= ctx.checkbox(ui::id("man.frametime"), {x, overlays.y + 51, w, 22}, "Show Frametime Graph", settings.show_frametime);

    const Rect pacing{overlays.x + overlays.w + 10, a.y, a.w - overlays.w - 10, overlays.h};
    ctx.groupBox(pacing, "Pacing & Latency");
    const int px = pacing.x + 12, pw = pacing.w - 24, label = 96;
    changed |= ctx.checkbox(ui::id("man.vsync"), {px, pacing.y + 23, pw / 2, 22}, "VSync", settings.vsync);
    changed |= ctx.checkbox(ui::id("man.delay"), {px + pw / 2, pacing.y + 23, pw - pw / 2, 22}, "Frame delay", settings.frame_delay);
    const auto pick = [&](const char* id, const char* caption, int y, const std::vector<std::string>& items, int index, bool enabled) {
        ctx.label({px, y, label, 24}, caption);
        const Rect field{px + label, y, pw - label, 24};
        if (!enabled) {
            if (index >= 0) ctx.label(field, items[index], -1, ui::FontId::Regular, false);
            return -1;
        }
        return ctx.combo(ui::id(id), field, index, items) ? index : -1;
    };
    static const std::vector<std::string> ahead = {"Off", "1", "2", "3", "4"};
    const bool can_ahead = !netplay && !hasFreezes();
    const int run = pick("man.ahead", "Run-ahead:", pacing.y + 48, ahead, can_ahead ? std::clamp(settings.run_ahead, 0, 4) : 0, can_ahead);
    if (run >= 0) { settings.run_ahead = run; changed = true; }
    static constexpr int multipliers[] = {2, 3, 4, 5, 6, 8};
    static const std::vector<std::string> speeds = {"2x", "3x", "4x", "5x", "6x", "8x"};
    int speed = -1;
    for (int i = 0; i < (int)speeds.size(); ++i)
        if (multipliers[i] == settings.fast_forward) speed = i;
    const int fast = pick("man.fast", "Fast-forward:", pacing.y + 77, speeds, speed, !netplay);
    if (fast >= 0) { settings.fast_forward = multipliers[fast]; changed = true; }

    const Rect live{a.x, a.y + overlays.h + 12, a.w, 90};
    ctx.groupBox(live, "Live frame timings");
    if (game_running && perf.size()) {
        const auto s = perf.summary(1000.0 / sys.frameRate());
        char status[100];
        std::snprintf(status, sizeof status, "%.1f FPS  |  %.2f ms avg  |  %.1f FPS 1%% low", s.fps, s.avg_ms, s.low_fps);
        ctx.label({x, live.y + 22, live.w - 24, 20}, status, -1, ui::FontId::Mono);
        std::snprintf(status, sizeof status, "Jitter %.2f ms  |  Audio queue %.1f ms", s.jitter_ms, perf.at(perf.size() - 1).audio_ms);
        ctx.label({x, live.y + 44, live.w - 24, 20}, status, -1, ui::FontId::Mono);
    } else {
        ctx.label({x, live.y + 22, live.w - 24, 20}, game_running ? "Waiting for frame timings." : "No game is running.");
    }
    return changed;
}

void Manipulator::drawMemory(System& sys, RunAhead& ahead, Rect a, bool netplay) {
    using ui::FontId;
    ctx.label({a.x, a.y, 55, 24}, "Region:");
    if (ctx.combo(ui::id("man.region"), {a.x + 58, a.y, 185, 24}, region, regions)) page = byte = 0;
    const auto kind = MemoryEdits::Region(region);
    const int size = MemoryEdits::size(kind), pages = (size + 255) / 256;
    const int side = std::max(144, a.w / 3), row_h = std::clamp((a.h - 57) / 16, 12, 20);
    const Rect hex{a.x, a.y + 32, a.w - side - 10, a.h - 32};
    const Rect bar{hex.x + hex.w - 19, hex.y + 20, 15, 16 * row_h};
    const int hx = hex.x + 7, hy = bar.y;
    const int addr_w = ui::Canvas::textWidth("00000", FontId::Mono) + 5;
    const int cell_w = (bar.x - hx - addr_w - 2) / 16;
    const int old_page = page;
    if (ctx.hovered(hex) && ctx.in.wheel && !ctx.popupOpen()) page = std::clamp(page - ctx.in.wheel, 0, pages - 1);
    if (page != old_page) byte = std::min(byte, size - 1 - page * 256);
    const int base = page * 256;
    char label[32];
    std::snprintf(label, sizeof label, "Hex page %05X", base);
    ctx.groupBox(hex, label);
    ctx.scrollbar(ui::id("man.mem.page"), bar, page, 1, pages);
    if (page != base / 256) byte = std::min(byte, size - 1 - page * 256);
    const int first = page * 256;
    for (int r = 0; r < 16 && first + r * 16 < size; ++r) {
        const int y = hy + r * row_h, address = first + r * 16;
        std::snprintf(label, sizeof label, "%05X", address);
        canvas.textIn({hx, y, addr_w, row_h}, label, ctx.theme->text, FontId::Mono, -1);
        for (int c = 0; c < 16 && address + c < size; ++c) {
            const Rect cell{hx + addr_w + c * cell_w, y, cell_w, row_h};
            if (ctx.in.pressed && !ctx.popupOpen() && ctx.hovered(cell)) byte = r * 16 + c;
            const bool selected = byte == r * 16 + c;
            if (selected) canvas.fill(cell, ctx.theme->select_bg);
            std::snprintf(label, sizeof label, "%02X", MemoryEdits::read(sys, kind, address + c));
            canvas.textIn(cell, label, selected ? ctx.theme->select_text : ctx.theme->text, FontId::Mono);
        }
    }
    const int address = first + byte;
    const Rect poke{hex.x + hex.w + 10, hex.y, side, 104};
    const int x = poke.x + 7, w = side - 14, bx = (w - 8) / 3;
    ctx.groupBox(poke, "Live poke");
    std::snprintf(label, sizeof label, "$%05X = $%02X", address, MemoryEdits::read(sys, kind, address));
    ctx.label({x, poke.y + 19, w, 18}, label, -1, FontId::Mono);
    const bool editable = !netplay && memory.find(kind, address) < 0;
    const char* buttons[] = {"-16", "-1", "+1", "+16", "00", "FF"};
    const int deltas[] = {-16, -1, 1, 16};
    for (int i = 0; i < 6; ++i) {
        if (ctx.button(ui::id("man.poke", i), {x + (i % 3) * (bx + 4), poke.y + 41 + i / 3 * 26, bx, 22}, buttons[i], editable)) {
            ahead.settle(sys);
            const int value = MemoryEdits::read(sys, kind, address);
            const int next = i < 4 ? value + deltas[i] : i == 4 ? 0 : 255;
            MemoryEdits::poke(sys, kind, address, uint8_t(next));
        }
    }

    const Rect list{poke.x, poke.y + poke.h + 10, side, hex.h - poke.h - 10};
    ctx.groupBox(list, "Freeze list");
    if (ctx.button(ui::id("man.freeze"), {x, list.y + 18, w, 21}, "Freeze byte", editable && memory.count() < MemoryEdits::capacity)) {
        ahead.settle(sys);
        if (memory.freeze(sys, kind, address)) freeze_selection = memory.count() - 1;
    }
    const int ly = list.y + 44, lh = std::clamp((list.h - 94) / MemoryEdits::capacity, 10, 18);
    for (int i = 0; i < memory.count(); ++i) {
        const auto& e = memory.at(i);
        const Rect line{x, ly + i * lh, w, lh};
        if (ctx.in.pressed && !ctx.popupOpen() && ctx.hovered(line)) freeze_selection = i;
        if (i == freeze_selection) canvas.fill(line, ctx.theme->select_bg);
        std::snprintf(label, sizeof label, "%-5s %05X = %02X", region_short[e.region], e.address, e.value);
        canvas.textIn(line, label, i == freeze_selection ? ctx.theme->select_text : ctx.theme->text, FontId::Mono, -1);
    }
    const int actions = std::max(ly + MemoryEdits::capacity * lh + 2, list.y + list.h - 52);
    if (ctx.button(ui::id("man.unfreeze"), {x, actions, w / 2 - 2, 22}, "Unfreeze", freeze_selection >= 0)) {
        memory.unfreeze(freeze_selection);
        freeze_selection = -1;
    }
    if (ctx.button(ui::id("man.clear"), {x + w / 2 + 2, actions, w - w / 2 - 2, 22}, "Clear all", hasFreezes())) clearFreezes();
    if (netplay || hasFreezes())
        ctx.label({x, actions + 24, w, 18}, netplay ? "Inactive in netplay" : "Run-ahead off while frozen");
}

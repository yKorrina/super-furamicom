#include "visualizer.hpp"

#include "dsp1.hpp"
#include "heatmap_grid.hpp"
#include "necdsp.hpp"
#include "perf_graph.hpp"
#include "sa1.hpp"
#include "settings.hpp"
#include "superfx.hpp"
#include "system.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdarg>
#include <cstdio>

using ui::FontId;
using ui::Rect;

namespace {

std::string fmt(const char* f, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    return buf;
}

uint32_t heatColor(int v) {
    // black -> blue -> green -> yellow -> white
    v = std::clamp(v, 0, 255);
    if (v < 64) return 0xFF000000u | (uint32_t)(v * 3);
    if (v < 128) return 0xFF000000u | ((uint32_t)((v - 64) * 4) << 8) | (uint32_t)(192 - (v - 64) * 3);
    if (v < 192) return 0xFF000000u | ((uint32_t)((v - 128) * 4) << 16) | 0xFF00u;
    return 0xFFFFFF00u | (uint32_t)((v - 192) * 4);
}

uint32_t activityColor(uint8_t reads, uint8_t writes) {
    if (!reads && !writes) return 0xFF101418u;
    const uint32_t color = reads && writes ? 0xFFFFFF80u : reads ? 0xFF42DAFFu : 0xFFFF702Cu;
    const int intensity = 102 + 153 * std::max(reads, writes) / 255;
    return ui::mix(0xFF101418u, color, intensity);
}

std::string bbusName(int reg) {
    static constexpr const char* ppu[] = {
        "INIDISP", "OBSEL", "OAMADDL", "OAMADDH", "OAMDATA", "BGMODE", "MOSAIC", "BG1SC",
        "BG2SC", "BG3SC", "BG4SC", "BG12NBA", "BG34NBA", "BG1HOFS", "BG1VOFS", "BG2HOFS",
        "BG2VOFS", "BG3HOFS", "BG3VOFS", "BG4HOFS", "BG4VOFS", "VMAIN", "VMADDL", "VMADDH",
        "VMDATAL", "VMDATAH", "M7SEL", "M7A", "M7B", "M7C", "M7D", "M7X",
        "M7Y", "CGADD", "CGDATA", "W12SEL", "W34SEL", "WOBJSEL", "WH0", "WH1",
        "WH2", "WH3", "WBGLOG", "WOBJLOG", "TM", "TS", "TMW", "TSW",
        "CGWSEL", "CGADSUB", "COLDATA", "SETINI", "MPYL", "MPYM", "MPYH", "SLHV",
        "OAMDATAREAD", "VMDATALREAD", "VMDATAHREAD", "CGDATAREAD", "OPHCT", "OPVCT", "STAT77", "STAT78",
    };
    static constexpr const char* wram[] = {"WMDATA", "WMADDL", "WMADDM", "WMADDH"};
    if (reg < 0x40) return ppu[reg];
    if (reg < 0x80) return fmt("APUIO%d%s", reg & 3, reg >= 0x44 ? " (mirror)" : "");
    if (reg < 0x84) return wram[reg - 0x80];
    if (reg >= 0x88 && reg < 0xA0) return "Cartridge I/O";
    return "Unmapped";
}

enum class PinLevel { Unknown, Low, High, Asserted, Clock, Analog };

struct SignalPin {
    std::string name;
    PinLevel level;
    double fraction = 0;
    double full_scale = 0;

    uint32_t color() const {
        switch (level) {
        case PinLevel::Low: return 0xFF536B89u;
        case PinLevel::High: return 0xFF90D76Bu;
        case PinLevel::Asserted: return 0xFFF46F44u;
        case PinLevel::Clock: return 0xFF55DCEDu;
        case PinLevel::Analog: return 0xFFF2BD57u;
        default: return 0xFF383C44u;
        }
    }

    std::string readout() const {
        const char* state = "";
        const char* volts = "";
        switch (level) {
        case PinLevel::Unknown: state = "--"; volts = "--"; break;
        case PinLevel::Low: state = "LOW"; volts = "0.00 V"; break;
        case PinLevel::High: state = "HIGH"; volts = "5.00 V"; break;
        case PinLevel::Asserted: state = "ASSERT"; volts = "0.00 V"; break;
        case PinLevel::Clock: state = "CLOCK"; volts = "2.50 V avg"; break;
        case PinLevel::Analog:
            return fmt("%-8s  DAC     %.2f V%s", name.c_str(), fraction * full_scale,
                       full_scale < 1 ? "pp" : " pk");
        }
        return fmt("%-8s  %-6s  %s", name.c_str(), state, volts);
    }
};

void fft(std::vector<std::complex<float>>& a) {
    const std::size_t n = a.size();
    for (std::size_t i = 1, j = 0; i < n; ++i) {
        std::size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (std::size_t len = 2; len <= n; len <<= 1) {
        const float ang = -6.2831853f / (float)len;
        const std::complex<float> wl(std::cos(ang), std::sin(ang));
        for (std::size_t i = 0; i < n; i += len) {
            std::complex<float> w(1);
            for (std::size_t k = 0; k < len / 2; ++k) {
                const auto u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

} // namespace

void Visualizer::blackBox(Rect r) {
    canvas.fill(r, 0xFF000000u);
    canvas.bevel({r.x - 2, r.y - 2, r.w + 4, r.h + 4}, *ctx.theme, true);
}

void Visualizer::textLines(Rect r, const std::vector<std::string>& lines, FontId f) {
    const int lh = ui::Canvas::lineHeight(f);
    canvas.pushClip(r);
    for (std::size_t i = 0; i < lines.size(); ++i) canvas.text(r.x, r.y + (int)i * lh, lines[i], ctx.theme->text, f);
    canvas.popClip();
}

void Visualizer::heatmap(Rect r, const uint8_t* data, std::size_t size) {
    blackBox(r);
    if (!data || !size || r.w <= 0 || r.h <= 0) return;
    const std::size_t cells = (std::size_t)r.w * r.h;
    for (int y = 0; y < r.h; ++y)
        for (int x = 0; x < r.w; ++x) {
            const std::size_t i = ((std::size_t)y * r.w + x) * size / cells;
            const uint8_t v = data[std::min(i, size - 1)];
            canvas.pixel(r.x + x, r.y + y, v ? heatColor(64 + v * 3 / 4) : 0xFF000000u);
        }
}

void Visualizer::close(Bus& bus) {
    bus.setTraceEnabled(false);
    ToolWindow::close();
}

void Visualizer::draw(System& sys, PerfStats& perf, Settings& settings, const PerfDisplay& timing, bool game_running) {
    if (!isOpen()) return;
    beginDraw();
    const ui::Theme& t = *ctx.theme;
    canvas.clear(t.face);
    const Rect body{6, 6, canvas.width() - 12, canvas.height() - 12};
    static const std::vector<std::string> names = {"CPU", "Video", "Audio", "Memory", "Chips", "Silicon", "Perf"};
    ctx.tabs(ui::id("vis.tabs"), body, names, tab);
    const Rect area{body.x + 10, body.y + 30, body.w - 20, body.h - 40};
    if (tab == PerfTab) {
        if (drawPerf(perf, settings, timing, area)) perf.reset();
    } else if (!game_running) {
        ctx.label(area, "No game is running.", 0);
    } else {
        switch (tab) {
        case VideoTab: drawVideo(sys, area); break;
        case AudioTab: drawAudio(sys, area); break;
        case MemoryTab: drawMemory(sys, area); break;
        case ChipsTab: drawChips(sys, area); break;
        case SiliconTab: drawSilicon(sys, area); break;
        default: drawCPU(sys, area); break;
        }
    }
    const bool trace = game_running && (tab == SiliconTab || (tab == MemoryTab && mem_mode) ||
                                        (tab == ChipsTab && chip_view == 1));
    sys.bus.setTraceEnabled(trace);
    if (trace) sys.bus.decayTrace();
    present();
}

bool Visualizer::drawPerf(const PerfStats& perf, Settings& settings, const PerfDisplay& timing, Rect a) {
    const double target = timing.target_hz > 0 ? 1000.0 / timing.target_hz : 0.0;
    const auto s = perf.summary(target);
    const int column = a.w / 2;
    constexpr int summary_h = 111;
    ctx.groupBox({a.x, a.y, a.w, summary_h}, "Summary");
    const Rect left{a.x + 10, a.y + 18, column - 13, summary_h - 18};
    const Rect right{a.x + column, left.y, a.w - column - 8, left.h};
    if (perf.size()) {
        const auto& last = perf.at(perf.size() - 1);
        textLines(left, {
            fmt("FPS %.1f   1%% low %.1f", s.fps, s.low_fps),
            fmt("Avg %.2f ms   jitter %.2f ms", s.avg_ms, s.jitter_ms),
            fmt("Min %.2f ms   max %.2f ms", s.min_ms, s.max_ms),
            fmt("Work avg %.2f / max %.2f ms", s.avg_work_ms, s.max_work_ms),
            fmt("Missed budget: %zu", s.missed),
        });
        textLines(right, {
            fmt("Target %.2f Hz (%.2f ms)", timing.target_hz, target),
            fmt("VSync %s / %s", settings.vsync ? "On" : "Off", timing.video_sync ? "VideoSync" : "Timer"),
            fmt("Frame delay %.2f ms", timing.frame_delay_ms),
            fmt("Run-ahead %d   Audio %.0f ms", timing.run_ahead_frames, last.audio_ms),
            fmt("Pacing / present %.2f ms", last.wait_ms),
        });
    } else {
        textLines(left, {target > 0 ? "Waiting for frame timings" : "No game is running"});
        if (target > 0) textLines(right, {fmt("Target %.2f Hz (%.2f ms)", timing.target_hz, target)});
    }

    const int controls_y = a.y + a.h - 28;
    const int first_y = a.y + summary_h + 8;
    const int graph_h = (controls_y - first_y - 16) / 2;
    const std::string budget_label = fmt("%.2f ms", target);
    const std::string double_budget_label = fmt("%.2f ms", target * 2);
    const int axis_w = ui::Canvas::textWidth(double_budget_label, FontId::Mono) + 18;
    const auto graph = [&](int y, const char* title, float PerfSample::* metric) {
        ctx.groupBox({a.x, y, a.w, graph_h}, title);
        const Rect plot{a.x + axis_w, y + 17, a.w - axis_w - 9, graph_h - 26};
        blackBox(plot);
        drawPerfGraph(canvas, plot, perf, PerfStats::capacity, target, metric, true);
        if (target > 0 && plot.h >= 2) {
            const int bottom = plot.y + plot.h - 1;
            const int half_line = ui::Canvas::lineHeight(FontId::Mono) / 2;
            const auto axis = [&](double multiple, const std::string& label) {
                const int ty = bottom - int(std::lround(multiple * (plot.h - 1) / 2.5)) - half_line;
                canvas.text(a.x + 9, ty, label, ctx.theme->text, FontId::Mono);
            };
            if (plot.h >= 5 * half_line) axis(2, double_budget_label);
            axis(1, budget_label);
            if (plot.h >= 5 * half_line) axis(0, "0 ms");
        }
    };
    graph(first_y, "Frame Time Graph", &PerfSample::frame_ms);
    graph(first_y + graph_h + 8, "Emulation Work Time Graph (includes rendering)", &PerfSample::work_ms);
    ctx.checkbox(ui::id("perf.fps"), {a.x, controls_y, 90, 24}, "Show FPS", settings.show_fps);
    ctx.checkbox(ui::id("perf.graph"), {a.x + 100, controls_y, 190, 24}, "Show Frametime Graph", settings.show_frametime);
    return ctx.button(ui::id("perf.reset"), {a.x + a.w - 104, controls_y, 104, 24}, "Reset Stats", perf.size() != 0);
}

void Visualizer::drawCPU(System& sys, Rect a) {
    const CPU& cpu = sys.cpu;
    const int left_w = 250;
    ctx.groupBox({a.x, a.y, left_w, 200}, "Registers");
    const uint8_t p = cpu.getP();
    std::string flags;
    const char* names = "NVMXDIZC";
    for (int i = 0; i < 8; ++i) flags += (p & (0x80 >> i)) ? names[i] : '.';
    textLines({a.x + 10, a.y + 20, left_w - 20, 170}, {
        fmt("PC  %02X:%04X   op %02X %s", cpu.getPB(), cpu.getProgramCounter() & 0xFFFF, cpu.getLastOpcode(), CPU::mnemonic(cpu.getLastOpcode())),
        fmt("A   %04X   X  %04X", cpu.getA(), cpu.getX()),
        fmt("Y   %04X   S  %04X", cpu.getY(), cpu.getSP()),
        fmt("D   %04X   DB %02X", cpu.getD(), cpu.getDB()),
        fmt("P   %02X  %s %s", p, flags.c_str(), cpu.isEmulationMode() ? "emu" : "native"),
        fmt("state  %s", cpu.isHalted() ? "stopped" : (cpu.isWaiting() ? "waiting (WAI)" : "running")),
        fmt("instructions %llu", (unsigned long long)cpu.getInstructionCount()),
        fmt("line %3d  frame %llu", sys.bus.vLine(), (unsigned long long)sys.bus.frameCount()),
        fmt("NMITIMEN %02X  FastROM %s", sys.bus.nmitimen(), sys.bus.fastROM() ? "on" : "off"),
    });

    const auto& pcs = cpu.getPCHistory();
    const std::size_t count = cpu.hasHistoryWrapped() ? CPU::kDebugHistory : cpu.getHistoryPos();
    const Rect recent{a.x, a.y + 210, left_w, a.h - 210};
    ctx.groupBox(recent, "Recent instructions");
    std::vector<std::string> lines;
    const int rows = std::max(0, (recent.h - 26) / ui::Canvas::lineHeight(FontId::Mono));
    for (int i = 0; i < rows && i < (int)count; ++i) {
        const std::size_t idx = (cpu.getHistoryPos() + CPU::kDebugHistory - 1 - i) % CPU::kDebugHistory;
        const uint32_t pc = pcs[idx];
        const uint8_t op = sys.bus.peek(pc);
        lines.push_back(fmt("%02X:%04X  %02X  %s", pc >> 16, pc & 0xFFFF, op, CPU::mnemonic(op)));
    }
    textLines({recent.x + 10, recent.y + 20, recent.w - 20, recent.h - 26}, lines);

    // PC trace plot
    const Rect plot_box{a.x + left_w + 10, a.y, a.w - left_w - 10, a.h / 2 - 5};
    ctx.groupBox(plot_box, "Program counter, last 1024 instructions");
    const Rect plot{plot_box.x + 10, plot_box.y + 22, plot_box.w - 20, plot_box.h - 32};
    blackBox(plot);
    if (count > 1) {
        int px = -1, py = -1;
        for (std::size_t i = 0; i < count; ++i) {
            const std::size_t idx = cpu.hasHistoryWrapped() ? (cpu.getHistoryPos() + i) % CPU::kDebugHistory : i;
            const int x = plot.x + (int)(i * (plot.w - 1) / (count - 1));
            const int y = plot.y + plot.h - 1 - (int)((pcs[idx] & 0xFFFF) * (plot.h - 1) / 0xFFFF);
            if (px >= 0) canvas.line(px, py, x, y, 0xFF55DDFFu);
            px = x;
            py = y;
        }
    }

    // where code runs from: bank x page heat
    for (auto& v : page_heat) v = v * 15 / 16;
    for (std::size_t i = 0; i < count; ++i) page_heat[(pcs[i] >> 8) & 0xFFFF] = 255;
    const Rect heat_box{plot_box.x, plot_box.y + plot_box.h + 10, plot_box.w, a.h - plot_box.h - 10};
    ctx.groupBox(heat_box, "Code locations (bank down, page across)");
    const Rect heat{heat_box.x + 10, heat_box.y + 22, heat_box.w - 20, heat_box.h - 32};
    blackBox(heat);
    for (int y = 0; y < heat.h; ++y)
        for (int x = 0; x < heat.w; ++x) {
            const int bank = y * 256 / heat.h, page = x * 256 / heat.w;
            const uint32_t v = page_heat[(bank << 8) | page];
            if (v) canvas.pixel(heat.x + x, heat.y + y, heatColor((int)v));
        }
}

void Visualizer::drawVideo(System& sys, Rect a) {
    const PPU& ppu = sys.ppu;
    const ui::Theme& t = *ctx.theme;
    const int lines = ppu.visibleLines();
    const int pw = std::min(a.w / 2 - 10, 512);
    const int ph = pw * lines / 256 / 1;
    const Rect pic_box{a.x, a.y, pw + 20, std::min(ph, a.h / 2) + 32};
    ctx.groupBox(pic_box, fmt("Picture (mode %d%s)", ppu.bgMode(), ppu.frameUsedHiRes() ? ", hi-res" : ""));
    const Rect pic{pic_box.x + 10, pic_box.y + 22, pw, pic_box.h - 32};
    blackBox(pic);
    canvas.blit(ppu.frame(), PPU::kWidth, lines, PPU::kWidth, pic);

    const Rect pal_box{pic_box.x + pic_box.w + 10, a.y, a.w - pic_box.w - 10, pic_box.h};
    ctx.groupBox(pal_box, "Palette (click a row for the tile view)");
    const int sw = std::max(4, std::min((pal_box.w - 20) / 16, (pal_box.h - 32) / 16));
    const Rect pal{pal_box.x + 10, pal_box.y + 22, sw * 16, sw * 16};
    blackBox(pal);
    for (int i = 0; i < 256; ++i)
        canvas.fill({pal.x + (i % 16) * sw, pal.y + (i / 16) * sw, sw - 1, sw - 1}, PPU::toARGB(ppu.cgramWords()[i]));
    if (ctx.hovered(pal) && ctx.in.pressed) tile_palette = (ctx.in.my - pal.y) / sw;
    canvas.frame({pal.x - 1, pal.y + tile_palette * sw - 1, sw * 16 + 1, sw + 1}, 0xFFFFFFFFu);

    const Rect reg_box{a.x, pic_box.y + pic_box.h + 10, 300, a.h - pic_box.h - 10};
    ctx.groupBox(reg_box, "Registers");
    std::vector<std::string> regs = {
        fmt("INIDISP %02X   OBSEL %02X", ppu.inidisp(), ppu.objSelect()),
        fmt("main %02X  sub %02X", ppu.mainLayers(), ppu.subLayers()),
        fmt("CGWSEL %02X  CGADSUB %02X", ppu.windowControl(), ppu.mathControl()),
        fmt("fixed color %04X", ppu.fixedColor()),
    };
    for (int n = 0; n < 4; ++n)
        regs.push_back(fmt("BG%d map %04X chr %04X  %03X,%03X", n + 1, ppu.bgMapBase(n), ppu.bgCharBase(n), ppu.bgHScroll(n), ppu.bgVScroll(n)));
    regs.push_back(fmt("M7 A%04X B%04X C%04X D%04X", (uint16_t)ppu.m7(0), (uint16_t)ppu.m7(1), (uint16_t)ppu.m7(2), (uint16_t)ppu.m7(3)));
    regs.push_back(fmt("M7 X %d  Y %d  sel %02X", ppu.m7(4), ppu.m7(5), ppu.m7Select()));
    regs.push_back(fmt("sprites: range over %s, time over %s", ppu.rangeOver() ? "yes" : "no", ppu.timeOver() ? "yes" : "no"));
    textLines({reg_box.x + 10, reg_box.y + 20, reg_box.w - 20, reg_box.h - 26}, regs);

    // tiles (4bpp view of VRAM)
    const Rect tile_box{reg_box.x + reg_box.w + 10, reg_box.y, a.w - reg_box.w - 10, reg_box.h};
    ctx.groupBox(tile_box, fmt("Video RAM as 4bpp tiles, palette %d", tile_palette & 15));
    const Rect tiles{tile_box.x + 10, tile_box.y + 22, tile_box.w - 20, tile_box.h - 32};
    blackBox(tiles);
    const int per_row = 32;
    const int scale = std::max(1, std::min(tiles.w / (per_row * 8), 3));
    const uint16_t* vram = ppu.vramWords();
    const uint16_t* cg = ppu.cgramWords();
    for (int tile = 0; tile < 2048; ++tile) {
        const int tx = tiles.x + (tile % per_row) * 8 * scale;
        const int ty = tiles.y + (tile / per_row) * 8 * scale;
        if (ty >= tiles.y + tiles.h) break;
        for (int row = 0; row < 8; ++row) {
            const uint16_t p01 = vram[(tile * 16 + row) & 0x7FFF], p23 = vram[(tile * 16 + 8 + row) & 0x7FFF];
            for (int col = 0; col < 8; ++col) {
                const int bit = 7 - col;
                const int c = ((p01 >> bit) & 1) | (((p01 >> (8 + bit)) & 1) << 1) | (((p23 >> bit) & 1) << 2) | (((p23 >> (8 + bit)) & 1) << 3);
                if (!c) continue;
                const uint32_t argb = PPU::toARGB(cg[((tile_palette & 15) * 16 + c) & 0xFF]);
                if (scale == 1) canvas.pixel(tx + col, ty + row, argb);
                else canvas.fill({tx + col * scale, ty + row * scale, scale, scale}, argb);
            }
        }
    }
    (void)t;
}

void Visualizer::drawAudio(System& sys, Rect a) {
    const APU& apu = sys.apu;
    const int top_h = std::max(120, a.h / 3);
    const Rect wave_box{a.x, a.y, a.w / 2 - 5, top_h};
    ctx.groupBox(wave_box, "Output");
    const Rect wave{wave_box.x + 10, wave_box.y + 22, wave_box.w - 20, wave_box.h - 32};
    blackBox(wave);
    int16_t samples[1024];
    apu.copyScope(samples, 1024);
    canvas.hline(wave.x, wave.y + wave.h / 2, wave.w, 0xFF203040u);
    int px = -1, py = 0;
    for (int x = 0; x < wave.w; ++x) {
        const int s = samples[x * 1024 / wave.w];
        const int y = wave.y + wave.h / 2 - s * (wave.h / 2 - 1) / 32768;
        if (px >= 0) canvas.line(px, py, wave.x + x, y, 0xFF66FF99u);
        px = wave.x + x;
        py = y;
    }

    const Rect spec_box{a.x + a.w / 2 + 5, a.y, a.w - a.w / 2 - 5, top_h};
    ctx.groupBox(spec_box, "Spectrum over time");
    const Rect spec{spec_box.x + 10, spec_box.y + 22, spec_box.w - 20, spec_box.h - 32};
    blackBox(spec);
    if (spec.w != spec_cols || spec.h != spec_bins) {
        spec_cols = std::max(1, spec.w);
        spec_bins = std::max(1, spec.h);
        spectrogram.assign((std::size_t)spec_cols * spec_bins, 0xFF000000u);
        spec_head = 0;
    }
    if (apu.samplesMade() != last_sample_count) {
        last_sample_count = apu.samplesMade();
        std::vector<std::complex<float>> buf(512);
        for (int i = 0; i < 512; ++i) {
            const float w = 0.5f - 0.5f * std::cos(6.2831853f * i / 511.0f);
            buf[i] = std::complex<float>(samples[512 + i] / 32768.0f * w, 0);
        }
        fft(buf);
        for (int b = 0; b < spec_bins; ++b) {
            // log frequency axis from ~30 Hz to 16 kHz
            const float f = 30.0f * std::pow(16000.0f / 30.0f, (float)b / (float)std::max(1, spec_bins - 1));
            const int k = std::clamp((int)(f * 512 / APU::kSampleRate), 1, 255);
            const float mag = std::abs(buf[k]);
            const int level = (int)std::clamp(40.0f * std::log10(1.0f + mag * 40.0f), 0.0f, 255.0f);
            spectrogram[(std::size_t)(spec_bins - 1 - b) * spec_cols + spec_head] = heatColor(level * 2);
        }
        spec_head = (spec_head + 1) % spec_cols;
    }
    for (int y = 0; y < spec.h; ++y)
        for (int x = 0; x < spec.w; ++x) {
            const int col = (spec_head + x) % spec_cols;
            canvas.pixel(spec.x + x, spec.y + y, spectrogram[(std::size_t)y * spec_cols + col]);
        }

    const Rect voice_box{a.x, a.y + top_h + 10, a.w - 280, a.h - top_h - 10};
    ctx.groupBox(voice_box, "Voices");
    const int row_h = std::max(18, std::min(30, (voice_box.h - 30) / 8));
    for (int v = 0; v < 8; ++v) {
        const DSP::VoiceInfo info = apu.sound().voiceInfo(v);
        const int y = voice_box.y + 22 + v * row_h;
        const bool muted = !(apu.getVoiceMask() & (1 << v));
        canvas.text(voice_box.x + 10, y + 2, fmt("%d", v + 1), ctx.theme->text, FontId::Bold);
        canvas.text(voice_box.x + 26, y + 2, fmt("src %02X  pitch %04X  %s", info.source, info.pitch,
                                                    muted ? "muted" : (!info.playing ? "idle" : (info.releasing ? "release" : "on"))),
                    ctx.theme->text, FontId::Mono);
        const int bx = voice_box.x + 26 + ui::Canvas::textWidth("src 00  pitch 0000  release ", FontId::Mono) + 6;
        const int bw = std::max(20, voice_box.x + voice_box.w - 10 - bx);
        const Rect env{bx, y + 2, bw, row_h / 2 - 2};
        const Rect out{bx, y + row_h / 2 + 1, bw, row_h / 2 - 3};
        blackBox(env);
        blackBox(out);
        canvas.fill({env.x, env.y, info.envelope * env.w / 0x800, env.h}, 0xFF4FA3FFu);
        const int level = std::min(out.w, std::abs((int)info.output) * out.w / 32768 * 2);
        canvas.fill({out.x, out.y, level, out.h}, 0xFF66FF99u);
    }

    const Rect smp_box{voice_box.x + voice_box.w + 10, voice_box.y, 270, voice_box.h};
    ctx.groupBox(smp_box, "Sound CPU");
    const auto& r = apu.smp().getRegisters();
    const auto& in = apu.portsToSMP();
    const auto& outp = apu.portsToCPU();
    textLines({smp_box.x + 10, smp_box.y + 20, smp_box.w - 20, smp_box.h - 26}, {
        fmt("PC %04X  op %02X %s", r.pc, apu.smp().getLastOpcode(), SPC700::mnemonic(apu.smp().getLastOpcode())),
        fmt("A %02X X %02X Y %02X SP %02X", r.a, r.x, r.y, r.sp),
        fmt("PSW %02X", r.psw),
        fmt("in  %02X %02X %02X %02X", in[0], in[1], in[2], in[3]),
        fmt("out %02X %02X %02X %02X", outp[0], outp[1], outp[2], outp[3]),
        fmt("T0 %s/%3d  T1 %s/%3d", apu.timer(0).enabled ? "on " : "off", apu.timer(0).target,
            apu.timer(1).enabled ? "on " : "off", apu.timer(1).target),
        fmt("T2 %s/%3d", apu.timer(2).enabled ? "on " : "off", apu.timer(2).target),
        fmt("KON %02X KOFF %02X ENDX %02X", apu.dspRegister(0x4C), apu.dspRegister(0x5C), apu.dspRegister(0x7C)),
        fmt("FLG %02X EON %02X NON %02X", apu.dspRegister(0x6C), apu.dspRegister(0x4D), apu.dspRegister(0x3D)),
        fmt("MVOL %3d %3d EVOL %3d %3d", (int8_t)apu.dspRegister(0x0C), (int8_t)apu.dspRegister(0x1C),
            (int8_t)apu.dspRegister(0x2C), (int8_t)apu.dspRegister(0x3C)),
        fmt("echo at %04X, %d ms", apu.dspRegister(0x6D) << 8, (apu.dspRegister(0x7D) & 15) * 16),
        fmt("peak %d", apu.peakLevel()),
    });
}

void Visualizer::drawMemory(System& sys, Rect a) {
    static const std::vector<std::string> regions = {"Work RAM (128 KB)", "Sound RAM (64 KB)", "Video RAM (64 KB)", "Sprite RAM (544 B)",
                                                     "Palette RAM (512 B)", "Cartridge RAM"};
    static const std::vector<std::string> trace_regions = {"Work RAM (128 KB)", "Full 24-bit Bus"};
    static const std::vector<std::string> modes = {"Byte values", "Live R/W heat", "B-Bus ($21xx) heat"};
    ctx.label({a.x, a.y, 60, 22}, "Region:");
    const int width = std::min(200, (a.w - 120) / 2);
    const Rect region{a.x + 60, a.y, width, 22};
    const bool mode_change = ctx.combo(ui::id("vis.mem.mode"), {region.x + width + 8, a.y, 180, 22}, mem_mode, modes);
    if (mode_change) mem_trace_cell = -1;
    if (!mem_mode) {
        ctx.combo(ui::id("vis.mem.region"), region, mem_view, regions);
        drawByteMemory(sys, a);
    } else {
        if (mem_mode == 1) {
            if (ctx.combo(ui::id("vis.mem.trace.region"), region, mem_trace_region, trace_regions)) mem_trace_cell = -1;
        } else {
            ctx.label(region, "$2100-$21FF");
        }
        drawMemoryHeat(sys.bus, a);
    }
}

void Visualizer::drawByteMemory(System& sys, Rect a) {
    const uint8_t* data = nullptr;
    std::size_t size = 0;
    switch (mem_view) {
    case 0: data = sys.bus.wramData(); size = 0x20000; break;
    case 1: data = sys.apu.ram(); size = 0x10000; break;
    case 2: data = sys.ppu.vramBytes(); size = 0x10000; break;
    case 3: data = sys.ppu.oamBytes(); size = 544; break;
    case 4: data = reinterpret_cast<const uint8_t*>(sys.ppu.cgramWords()); size = 512; break;
    default:
        if (sys.cart && !sys.cart->saveRAM().empty()) { data = sys.cart->saveRAM().data(); size = sys.cart->saveRAM().size(); }
        break;
    }
    const int pages = (int)((size + 255) / 256);
    mem_page = std::clamp(mem_page, 0, std::max(0, pages - 1));

    const Rect map_box{a.x, a.y + 30, a.w / 2 - 5, a.h - 30};
    ctx.groupBox(map_box, "Overview (click to jump)");
    const Rect map{map_box.x + 10, map_box.y + 22, map_box.w - 20, map_box.h - 32};
    heatmap(map, data, size);
    if (size && ctx.hovered(map) && ctx.in.down) {
        const std::size_t at = ((std::size_t)(ctx.in.my - map.y) * map.w + (ctx.in.mx - map.x)) * size / ((std::size_t)map.w * map.h);
        mem_page = (int)std::min<std::size_t>(at / 256, (std::size_t)std::max(0, pages - 1));
    }

    const Rect hex_box{a.x + a.w / 2 + 5, a.y + 30, a.w - a.w / 2 - 5, a.h - 30};
    ctx.groupBox(hex_box, fmt("Page %04X", mem_page * 256));
    std::vector<std::string> lines;
    if (!data) lines.push_back("Nothing to show.");
    for (int row = 0; data && row < 16; ++row) {
        const std::size_t base = (std::size_t)mem_page * 256 + row * 16;
        if (base >= size) break;
        std::string line = fmt("%05X ", (unsigned)base);
        std::string text;
        for (int i = 0; i < 16; ++i) {
            if (base + i < size) {
                const uint8_t b = data[base + i];
                line += fmt("%02X ", b);
                text += (b >= 32 && b < 127) ? (char)b : '.';
            }
        }
        lines.push_back(line + " " + text);
    }
    textLines({hex_box.x + 10, hex_box.y + 22, hex_box.w - 36, hex_box.h - 30}, lines);
    ctx.scrollbar(ui::id("vis.mem.sb"), {hex_box.x + hex_box.w - 24, hex_box.y + 20, 16, hex_box.h - 28}, mem_page, 1, pages);
    if (ctx.hovered(hex_box) && ctx.in.wheel) mem_page = std::clamp(mem_page - ctx.in.wheel, 0, std::max(0, pages - 1));
}

void Visualizer::drawMemoryHeat(const Bus& bus, Rect a) {
    const auto& t = bus.trace();
    const bool bbus = mem_mode == 2;
    const bool wram = !bbus && mem_trace_region == 0;
    const auto* reads = bbus ? t.bbus_r.data() : wram ? t.wram_r.data() : t.bus_r.data();
    const auto* writes = bbus ? t.bbus_w.data() : wram ? t.wram_w.data() : t.bus_w.data();
    const int dim = bbus ? 16 : wram ? 64 : 256;
    const int side = std::min({512, a.h - 62, a.w - 230});
    if (side <= 0) return;
    const Rect map{a.x + 10, a.y + 54, side, side};
    ctx.groupBox({a.x, a.y + 32, side + 20, side + 30},
                 bbus ? "B-Bus registers" : wram ? "WRAM activity (32-byte blocks)" :
                 side < 256 ? "24-bit bus (bank / page)" : "24-bit bus (rows: banks, columns: pages)");
    blackBox(map);
    const int cells = std::min(dim, side);
    const HeatmapGrid grid{dim, cells};
    const bool hot = !ctx.popupOpen() && ctx.hovered(map);
    int hovered = -1;
    for (int y = 0; y < cells; ++y) {
        const auto rows = grid.span(y);
        const int top = map.y + y * side / cells;
        const int bottom = map.y + (y + 1) * side / cells;
        for (int x = 0; x < cells; ++x) {
            const auto cols = grid.span(x);
            const int left = map.x + x * side / cells;
            const int right = map.x + (x + 1) * side / cells;
            const Rect cell{left, top, right - left, bottom - top};
            uint8_t r = 0, w = 0;
            for (int cy = rows.begin; cy < rows.end; ++cy) {
                for (int cx = cols.begin; cx < cols.end; ++cx) {
                    const int i = cy * dim + cx;
                    r = std::max(r, reads[i]);
                    w = std::max(w, writes[i]);
                }
            }
            canvas.fill(cell, activityColor(r, w));
            if (bbus) canvas.frame(cell, 0xFF2B343Du);
            if (hot && cell.contains(ctx.in.mx, ctx.in.my)) hovered = rows.begin * dim + cols.begin;
        }
    }
    if (hovered >= 0 && ctx.in.pressed) mem_trace_cell = hovered;
    const int selected = hovered >= 0 ? hovered : mem_trace_cell;
    if (selected >= 0) {
        const int x = grid.cell(selected % dim), y = grid.cell(selected / dim);
        canvas.frame({map.x + x * side / cells, map.y + y * side / cells,
                      (x + 1) * side / cells - x * side / cells, (y + 1) * side / cells - y * side / cells}, 0xFFFFFFFFu);
    }

    const int left = map.x + side + 20, info_w = a.x + a.w - left;
    const int top = a.y + 32;
    ctx.groupBox({left, top, info_w, 90}, "Activity legend");
    const auto legend = [&](int row, const char* label, uint8_t r, uint8_t w) {
        canvas.fill({left + 10, top + 20 + row * 20, 15, 12}, activityColor(r, w));
        canvas.text(left + 32, top + 18 + row * 20, label, ctx.theme->text);
    };
    legend(0, "Read", 255, 0);
    legend(1, "Write", 0, 255);
    legend(2, "Read + write", 255, 255);
    ctx.groupBox({left, top + 100, info_w, 86}, "Address");
    std::vector<std::string> lines;
    if (selected < 0) {
        lines = {"Hover to inspect.", "Click to pin an address."};
    } else {
        const auto rows = grid.span(grid.cell(selected / dim));
        const auto cols = grid.span(grid.cell(selected % dim));
        if (bbus) lines = {fmt("$21%02X  %s", selected, bbusName(selected).c_str())};
        else if (!wram && (rows.end - rows.begin > 1 || cols.end - cols.begin > 1)) {
            lines = {fmt("Bank %02X-%02X Page %02X-%02X", rows.begin, rows.end - 1, cols.begin, cols.end - 1)};
        } else {
            const int bank = wram ? 0x7E + (selected >> 11) : selected >> 8;
            const int start = wram ? ((selected & 0x7FF) << 5) : ((selected & 0xFF) << 8);
            lines = {fmt("$%02X:%04X-%04X", bank, start, start + (wram ? 31 : 255))};
        }
        const auto counts = grid.totals(rows, cols, reads, writes);
        lines.push_back(fmt("Read %u   Write %u", counts.reads, counts.writes));
        if (hovered < 0) lines.emplace_back("Pinned");
    }
    textLines({left + 10, top + 122, info_w - 20, 58}, lines);
}

void Visualizer::drawChips(System& sys, Rect a) {
    static const std::vector<std::string> views = {"Coprocessor", "DMA & HDMA"};
    ctx.combo(ui::id("vis.chips.view"), {a.x, a.y, 180, 22}, chip_view, views);
    a.y += 30;
    a.h -= 30;
    if (chip_view == 1) {
        drawDMA(sys.bus, a);
        return;
    }
    Cartridge& cart = *sys.cart;
    const auto& info = cart.info();
    ctx.groupBox({a.x, a.y, 300, 120}, "Cartridge");
    textLines({a.x + 10, a.y + 20, 280, 96}, {
        fmt("%s", info.title.c_str()),
        fmt("board  %s", cart.mapperName().c_str()),
        fmt("ROM %u KB  RAM %u KB%s", (unsigned)(info.rom_size / 1024), (unsigned)(info.ram_size / 1024), info.battery ? " (battery)" : ""),
        fmt("region %s  checksum %s", info.region == Cartridge::Region::PAL ? "PAL" : "NTSC", info.checksum_ok ? "ok" : "mismatch"),
        fmt("chipset byte %02X  map mode %02X", info.chipset, info.map_mode),
    });

    const Rect detail{a.x, a.y + 130, 300, a.h - 130};
    if (const SuperFX* g = cart.superfx()) {
        ctx.groupBox(detail, g->chipName());
        const uint16_t sfr = g->getSFR();
        std::vector<std::string> lines;
        for (int i = 0; i < 16; i += 2) lines.push_back(fmt("R%-2d %04X   R%-2d %04X", i, g->reg(i), i + 1, g->reg(i + 1)));
        lines.push_back(fmt("SFR %04X %s%s%s%s%s", sfr, (sfr & 0x20) ? "GO " : "", (sfr & 0x8000) ? "IRQ " : "", (sfr & 0x2) ? "Z" : "-",
                            (sfr & 0x4) ? "C" : "-", (sfr & 0x8) ? "S" : "-"));
        lines.push_back(fmt("PBR %02X ROMBR %02X RAMBR %02X", g->getPBR(), g->getROMBR(), g->getRAMBR()));
        lines.push_back(fmt("CBR %04X SCBR %02X SCMR %02X", g->getCBR(), g->getSCBR(), g->getSCMR()));
        lines.push_back(fmt("COLR %02X POR %02X CLSR %d CFGR %02X", g->getCOLR(), g->getPOR(), g->getCLSR(), g->getCFGR()));
        lines.push_back(fmt("runs %llu  instr %llu", (unsigned long long)g->stats().starts, (unsigned long long)g->stats().instructions));
        lines.push_back(fmt("pixels %llu  cache fills %llu", (unsigned long long)g->stats().plots, (unsigned long long)g->stats().cache_misses));
        lines.push_back(fmt("last start %02X:%04X", g->stats().last_start_bank, g->stats().last_start_pc));
        textLines({detail.x + 10, detail.y + 20, detail.w - 20, detail.h - 26}, lines);

        // the GSU's own frame buffer, drawn the way PLOT lays it out
        const Rect fb_box{a.x + 310, a.y, a.w - 310, a.h};
        ctx.groupBox(fb_box, "GSU screen buffer");
        const Rect fb{fb_box.x + 10, fb_box.y + 22, fb_box.w - 20, fb_box.h - 32};
        blackBox(fb);
        const auto& ram = cart.saveRAM();
        const uint8_t scmr = g->getSCMR();
        const int bpp = (scmr & 3) == 0 ? 2 : ((scmr & 3) == 3 ? 8 : 4);
        int mode = ((scmr >> 4) & 2) | ((scmr >> 2) & 1);
        if (g->getPOR() & 0x10) mode = 3;
        const int height = mode == 0 ? 128 : (mode == 1 ? 160 : (mode == 2 ? 192 : 256));
        const int scale = std::max(1, std::min(fb.w / 256, fb.h / height));
        for (int y = 0; y < height && !ram.empty(); ++y)
            for (int x = 0; x < 256; ++x) {
                int tile;
                switch (mode) {
                case 0: tile = (x >> 3) * 16 + (y >> 3); break;
                case 1: tile = (x >> 3) * 20 + (y >> 3); break;
                case 2: tile = (x >> 3) * 24 + (y >> 3); break;
                default: tile = ((y & 0x80) ? 0x200 : 0) + ((x & 0x80) ? 0x100 : 0) + ((y >> 3) & 15) * 16 + ((x >> 3) & 15); break;
                }
                const std::size_t row = (std::size_t)g->getSCBR() * 1024 + (std::size_t)tile * bpp * 8 + (y & 7) * 2;
                int c = 0;
                for (int p = 0; p < bpp; ++p) {
                    const uint8_t plane = ram[(row + ((p >> 1) << 4) + (p & 1)) % ram.size()];
                    c |= ((plane >> (7 - (x & 7))) & 1) << p;
                }
                if (!c) continue;
                const uint32_t argb = bpp == 8 ? PPU::toARGB(sys.ppu.cgramWords()[c]) : PPU::toARGB(sys.ppu.cgramWords()[c & 0xFF]);
                canvas.fill({fb.x + x * scale, fb.y + y * scale, scale, scale}, argb);
            }
    } else if (const SA1* s = cart.sa1()) {
        ctx.groupBox(detail, "SA-1");
        const CPU& c = s->core();
        textLines({detail.x + 10, detail.y + 20, detail.w - 20, detail.h - 26}, {
            fmt("state %s", s->running() ? "running" : "held"),
            fmt("control %02X", s->controlRegister()),
            fmt("PC %06X  op %02X %s", c.getProgramCounter(), c.getLastOpcode(), CPU::mnemonic(c.getLastOpcode())),
            fmt("A %04X X %04X Y %04X", c.getA(), c.getX(), c.getY()),
            fmt("S %04X D %04X DB %02X P %02X", c.getSP(), c.getD(), c.getDB(), c.getP()),
            fmt("instructions %llu", (unsigned long long)c.getInstructionCount()),
        });
    } else if (const NecDSP* n = cart.necDSP()) {
        ctx.groupBox(detail, Cartridge::chipName(info.chip));
        textLines({detail.x + 10, detail.y + 20, detail.w - 20, detail.h - 26}, {
            fmt("%s, chip program", n->model() == NecDSP::Model::uPD7725 ? "uPD77C25" : "uPD96050"),
            fmt("PC %04X  RP %04X  DP %04X", n->programCounter(), n->romPointer(), n->dataPointer()),
            fmt("A %04X  B %04X", n->accA(), n->accB()),
            fmt("K %04X  L %04X", n->multiplyK(), n->multiplyL()),
            fmt("SR %04X  DR %04X", n->statusRegister(), n->dataRegister()),
        });
    } else if (const DSP1* d = cart.dsp1()) {
        ctx.groupBox(detail, "DSP-1");
        textLines({detail.x + 10, detail.y + 20, detail.w - 20, detail.h - 26}, {
            fmt("last command %02X", d->lastCommand()),
            fmt("commands run %u", d->commandsRun()),
            fmt("status %02X", d->readStatus()),
        });
    } else if (info.chip != Cartridge::Chip::None) {
        ctx.groupBox(detail, Cartridge::chipName(info.chip));
        const std::string note = cart.notice();
        ctx.label({detail.x + 10, detail.y + 22, detail.w - 20, 20}, note.empty() ? "No live view for this chip." : note);
    } else {
        ctx.groupBox(detail, "Coprocessor");
        ctx.label({detail.x + 10, detail.y + 22, detail.w - 20, 20}, "This game has no extra chip.");
    }
}

void Visualizer::drawDMA(const Bus& bus, Rect a) {
    const auto mask = bus.trace().dma_mask_frame;
    const auto hdma = bus.hdmaEnabled();
    ctx.groupBox(a, "DMA & HDMA (Ch 0-7)");
    std::vector<std::string> lines = {
        "CH CTL B-BUS A-BUS   COUNT  EN LINE TABLE STATE",
    };
    for (int i = 0; i < 8; ++i) {
        const auto& c = bus.dma(i);
        const bool enabled = (hdma & (1u << i)) != 0;
        const bool dma = (mask & (1u << i)) != 0;
        const char* state = dma ? "DMA seen" : !enabled ? "Idle" : c.finished ? "Done" : c.do_transfer ? "HDMA xfer" : "HDMA hold";
        lines.push_back(fmt(" %d  %02X  $21%02X %02X:%04X  %04X  %c   %02X %04X  %s",
                            i, c.control, c.bbus, c.a_bank, c.a_addr, c.count, enabled ? 'Y' : '-', c.line, c.table, state));
    }
    lines.emplace_back("");
    lines.push_back(fmt("DMA seen $%02X   HDMA enable $%02X", mask, hdma));
    textLines({a.x + 10, a.y + 20, a.w - 20, a.h - 28}, lines);
}

void Visualizer::drawSilicon(const System& sys, Rect a) {
    static const std::vector<std::string> chips = {
        "5A22 (S-CPU 100-pin QFP)", "5C77 / 5C78 (S-PPU1 & S-PPU2)",
        "S-SMP & S-DSP (Audio)", "Cartridge Edge (62-pin)",
    };
    silicon_chip = std::clamp(silicon_chip, 0, 3);
    ctx.label({a.x, a.y, 44, 22}, "Chip:");
    if (ctx.combo(ui::id("vis.silicon.chip"), {a.x + 44, a.y, 258, 22}, silicon_chip, chips)) {
        silicon_scroll = 0;
        silicon_pin = -1;
    }
    const bool ppu = silicon_chip == 1, audio = silicon_chip == 2, edge = silicon_chip == 3;
    const auto& bus = sys.bus;
    const auto& trace = bus.trace();
    std::vector<SignalPin> pins;
    const auto bit = [&](const char* name, bool level, bool known = true, bool active_low = false) {
        pins.push_back({name, !known ? PinLevel::Unknown : level ? PinLevel::High :
                        active_low ? PinLevel::Asserted : PinLevel::Low});
    };
    const auto bits = [&](const char* prefix, int width, uint32_t value, bool known) {
        for (int i = 0; i < width; ++i) bit(fmt("%s%d", prefix, i).c_str(), (value >> i) & 1, known);
    };
    const auto clock = [&](const char* name) { pins.push_back({name, PinLevel::Clock}); };
    const auto analog = [&](const char* name, double value, double full_scale, bool known = true) {
        pins.push_back({name, known ? PinLevel::Analog : PinLevel::Unknown, value, full_scale});
    };

    std::string sample;
    if (ppu) {
        clock("MCLK");
        bit("HBLANK", bus.hBlank());
        bit("VBLANK", bus.vBlank());
        bit("/RD", trace.ppu.write, trace.ppu.seen, true);
        bit("/WR", !trace.ppu.write, trace.ppu.seen, true);
        bit("/RESET", !trace.reset_seen, true, true);
        const int y = sys.ppu.visibleLines() / 2;
        const int x = PPU::kWidth / 2;
        const auto index = y * PPU::kWidth + x;
        const uint32_t pixel = sys.ppu.frame()[index];
        const uint32_t raw = sys.ppu.rawFrame()[index];
        analog("RGB_R", ((pixel >> 16) & 255) / 255.0, 0.70);
        analog("RGB_G", ((pixel >> 8) & 255) / 255.0, 0.70);
        analog("RGB_B", (pixel & 255) / 255.0, 0.70);
        bits("PA", 8, trace.ppu.addr, trace.ppu.seen);
        bits("D", 8, trace.ppu.data, trace.ppu.seen);
        sample = fmt("Center pixel %d,%d  |  Brightness %u/15", x, y, (raw >> 16) & 15);
    } else if (audio) {
        clock("SMP CLK");
        bit("/RESET", !trace.reset_seen, true, true);
        int left = 0, right = 0;
        const bool has_sample = sys.apu.recentStereoPeak(left, right);
        analog("DAC_L", left / 32768.0, 1.0, has_sample);
        analog("DAC_R", right / 32768.0, 1.0, has_sample);
        bit("/RD", trace.apu.write, trace.apu.seen, true);
        bit("/WR", !trace.apu.write, trace.apu.seen, true);
        bits("D", 8, trace.apu.data, trace.apu.seen);
        sample = has_sample ? "Stereo queue peaks, nominal 1.00 V full scale" : "No stereo queue sample available";
    } else {
        clock("MCLK");
        bit("/RD", trace.last_write, trace.has_access, true);
        bit("/WR", !trace.last_write, trace.has_access, true);
        bit("/IRQ", !(bus.irqLine() || trace.irq_seen), true, true);
        if (!edge) bit("/NMI", !trace.nmi_seen, true, true);
        bit("/RESET", !trace.reset_seen, true, true);
        if (!edge) {
            bit("HBLANK", bus.hBlank());
            bit("VBLANK", bus.vBlank());
            bit("DMA_ACT", trace.dma_mask_frame != 0);
            bit("FASTROM", bus.fastROM());
        }
        bits("A", 24, trace.last_addr, trace.has_access);
        bits("D", 8, trace.last_data, trace.has_access);
        if (!edge) bits("PA", 8, trace.last_b_addr, trace.has_b_access);
        sample = trace.has_access ? fmt("A-Bus %s $%06X = $%02X  |  DMA $%02X",
                                        trace.last_write ? "W" : "R", trace.last_addr, trace.last_data, trace.dma_mask_frame)
                                  : "Waiting for bus activity";
    }
    bit("VCC", true);
    bit("GND", false);

    const int panel_y = a.y + 32;
    const int panel_h = a.h - 58;
    const int schematic_w = std::min(410, a.w / 2 - 3);
    const Rect schematic{a.x, panel_y, schematic_w, panel_h};
    ctx.groupBox(schematic, edge ? "Connector schematic" : "Package schematic");
    const int size = std::min(schematic.w - 58, schematic.h - 88);
    const Rect body{schematic.x + (schematic.w - size) / 2,
                    schematic.y + (schematic.h - size - 34) / 2, size, size};
    canvas.fill(body, 0xFF24272Du);
    canvas.frame(body, 0xFF555E6Bu);
    canvas.fill({body.x + 9, body.y + 9, 5, 5}, 0xFFAFB8C2u);
    static constexpr const char* marks[] = {"5A22", "5C77 / 5C78", "S-SMP / S-DSP", "CARTRIDGE"};
    canvas.textIn({body.x + 6, body.y + size / 2 - 20, size - 12, 22}, marks[silicon_chip], 0xFFD3D9DFu, FontId::Bold);
    canvas.textIn({body.x + 6, body.y + size / 2 + 2, size - 12, 20}, "SUPER FAMICOM", 0xFF9CA7B2u, FontId::Mono);

    const int per_side = edge ? 31 : silicon_chip == 0 ? 25 : 16;
    const int sides = edge ? 2 : 4;
    const int pitch = std::max(1, (size - 12) / per_side);
    const int thickness = std::max(1, pitch - 2);
    constexpr int length = 14;
    int hovered = -1;
    for (int side = 0; side < sides; ++side) {
        for (int i = 0; i < per_side; ++i) {
            const int n = side * per_side + i;
            const int pos = (size - pitch * per_side) / 2 + i * pitch;
            Rect lead;
            switch (side) {
            case 0: lead = {body.x + pos, body.y - length, thickness, length}; break;
            case 1: lead = edge ? Rect{body.x + pos, body.y + size, thickness, length}
                                : Rect{body.x + size, body.y + pos, length, thickness}; break;
            case 2: lead = {body.x + size - pos - thickness, body.y + size, thickness, length}; break;
            default: lead = {body.x - length, body.y + size - pos - thickness, length, thickness}; break;
            }
            const SignalPin* pin = n < (int)pins.size() ? &pins[n] : nullptr;
            canvas.fill(lead, pin && pin->level != PinLevel::Analog ? pin->color() : 0xFF383C44u);
            if (!pin) continue;
            if (pin->level == PinLevel::Analog) {
                Rect bar = lead;
                if (lead.w == length) bar.w = (int)std::lround(pin->fraction * length);
                else bar.h = (int)std::lround(pin->fraction * length);
                canvas.fill(bar, pin->color());
            }
            if (!ctx.popupOpen() && ctx.hovered(lead)) {
                hovered = n;
                if (ctx.in.pressed) silicon_pin = n;
            }
            if (hovered == n || silicon_pin == n) canvas.frame(lead, 0xFFECEFF2u);
        }
    }
    const int selected = hovered >= 0 ? hovered : silicon_pin;
    const Rect selection{schematic.x + 10, schematic.y + schematic.h - 29, schematic.w - 20, 20};
    canvas.textIn(selection, selected >= 0 ? pins[selected].readout() : "Hover or click a signal contact.",
                  ctx.theme->text, selected >= 0 ? FontId::Mono : FontId::Regular, -1);

    const Rect table{schematic.x + schematic.w + 8, panel_y, a.w - schematic.w - 8, panel_h};
    ctx.groupBox(table, "Modeled signal levels");
    canvas.textIn({table.x + 10, table.y + 16, table.w - 20, 18}, sample, ctx.theme->text, FontId::Regular, -1);
    const auto chip_port = ppu ? trace.ppu : audio ? trace.apu :
                           Bus::Trace::Port{trace.last_b_addr, trace.last_b_data, trace.last_b_write, trace.has_b_access};
    const std::string bus_line = chip_port.seen ?
        fmt("B-Bus %s $21%02X = $%02X  |  H %d  V %d", chip_port.write ? "W" : "R",
            chip_port.addr, chip_port.data, bus.hClock(), bus.vLine()) :
        fmt("H %d  V %d", bus.hClock(), bus.vLine());
    canvas.textIn({table.x + 10, table.y + 34, table.w - 20, 18}, bus_line, ctx.theme->text, FontId::Regular, -1);

    const int row_h = ui::Canvas::lineHeight(FontId::Mono);
    const int rows = std::max(1, (table.h - 66) / row_h);
    const int columns = table.w >= 475 ? 2 : 1;
    const int col_w = (table.w - 40) / columns;
    const int scroll_max = std::max(0, (int)pins.size() - rows * columns);
    if (ctx.hovered(table) && !ctx.popupOpen()) silicon_scroll -= ctx.in.wheel * 3;
    silicon_scroll = std::clamp(silicon_scroll, 0, scroll_max);
    if (scroll_max) ctx.scrollbar(ui::id("vis.silicon.scroll"), {table.x + table.w - 21, table.y + 55, 14, rows * row_h},
                                 silicon_scroll, rows * columns, (int)pins.size());
    for (int col = 0; col < columns; ++col) {
        std::vector<std::string> lines;
        const int left = table.x + 10 + col * col_w;
        for (int row = 0; row < rows; ++row) {
            const int i = silicon_scroll + col * rows + row;
            if (i >= (int)pins.size()) break;
            canvas.fill({left, table.y + 56 + row * row_h, 7, 8}, pins[i].color());
            lines.push_back(pins[i].readout());
        }
        textLines({left + 12, table.y + 53, col_w - 12, rows * row_h}, lines);
    }
    ctx.label({a.x, a.y + a.h - 22, a.w, 20},
              "Schematic positions only. Voltages are modeled, not measured; bus and pulse states are sampled.");
}

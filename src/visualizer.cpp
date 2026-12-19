#include "visualizer.hpp"

#include "dsp1.hpp"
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

void Visualizer::draw(System& sys, PerfStats& perf, Settings& settings, const PerfDisplay& timing) {
    if (!isOpen()) return;
    beginDraw();
    const ui::Theme& t = *ctx.theme;
    canvas.clear(t.face);
    const Rect body{6, 6, canvas.width() - 12, canvas.height() - 12};
    static const std::vector<std::string> names = {"CPU", "Video", "Audio", "Memory", "Chips", "Perf"};
    ctx.tabs(ui::id("vis.tabs"), body, names, tab);
    const Rect area{body.x + 10, body.y + 30, body.w - 20, body.h - 40};
    if (tab == kPerfTab) {
        if (drawPerf(perf, settings, timing, area)) perf.reset();
    } else if (!sys.loaded()) {
        ctx.label(area, "No game is running.", 0);
    } else {
        switch (tab) {
        case 0: drawCPU(sys, area); break;
        case 1: drawVideo(sys, area); break;
        case 2: drawAudio(sys, area); break;
        case 3: drawMemory(sys, area); break;
        default: drawChips(sys, area); break;
        }
    }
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
    ctx.label({a.x, a.y, 60, 22}, "Region:");
    ctx.combo(ui::id("vis.mem.region"), {a.x + 60, a.y, 200, 22}, mem_view, regions);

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

void Visualizer::drawChips(System& sys, Rect a) {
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

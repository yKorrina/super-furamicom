// Live views of what the console is doing: CPU, video, audio, memory and
// cartridge chips. Opens as its own window (F9).

#pragma once

#include "toolwindow.hpp"

#include <array>
#include <vector>

class System;
class Bus;
class PerfStats;
struct Settings;

struct PerfDisplay {
    double target_hz, frame_delay_ms;
    bool video_sync;
    int run_ahead_frames;
};

class Visualizer : public ToolWindow {
public:
    void draw(System& sys, PerfStats& perf, Settings& settings, const PerfDisplay& timing, bool game_running);
    bool showingPerf() const { return isOpen() && tab == PerfTab; }
    void close(Bus& bus);
#ifdef SF_DEV_HOOKS
    void selectTab(int t, int view) {
        tab = t;
        if (tab == MemoryTab) mem_mode = view;
        if (tab == ChipsTab) chip_view = view;
        if (tab == SiliconTab) silicon_chip = view;
    }
#endif

private:
    enum Tab { CpuTab, VideoTab, AudioTab, MemoryTab, ChipsTab, SiliconTab, PerfTab };
    int tab = CpuTab;
    int mem_view = 0;
    int mem_page = 0;
    int mem_mode = 0;
    int mem_trace_region = 0;
    int mem_trace_cell = -1;
    int chip_view = 0;
    int silicon_chip = 0;
    int silicon_scroll = 0;
    int silicon_pin = -1;
    int tile_palette = 0;
    std::vector<uint32_t> spectrogram;   // columns x bins
    int spec_cols = 0, spec_bins = 0, spec_head = 0;
    uint64_t last_sample_count = 0;
    std::array<uint32_t, 256 * 256> page_heat{};

    void drawCPU(System& sys, ui::Rect area);
    void drawVideo(System& sys, ui::Rect area);
    void drawAudio(System& sys, ui::Rect area);
    void drawMemory(System& sys, ui::Rect area);
    void drawByteMemory(System& sys, ui::Rect area);
    void drawMemoryHeat(const Bus& bus, ui::Rect area);
    void drawChips(System& sys, ui::Rect area);
    void drawDMA(const Bus& bus, ui::Rect area);
    void drawSilicon(const System& sys, ui::Rect area);
    bool drawPerf(const PerfStats& perf, Settings& settings, const PerfDisplay& timing, ui::Rect area);

    void blackBox(ui::Rect r);
    void textLines(ui::Rect r, const std::vector<std::string>& lines, ui::FontId f = ui::FontId::Mono);
    void heatmap(ui::Rect r, const uint8_t* data, std::size_t size);
};

// Live views of what the console is doing: CPU, video, audio, memory and
// cartridge chips. Opens as its own window (F5).

#pragma once

#include "toolwindow.hpp"

#include <array>
#include <vector>

class System;

class Visualizer : public ToolWindow {
public:
    void draw(System& sys);
    void selectTab(int t) { tab = t; }

private:
    int tab = 0;
    int mem_view = 0;
    int mem_page = 0;
    int tile_palette = 0;
    std::vector<uint32_t> spectrogram;   // columns x bins
    int spec_cols = 0, spec_bins = 0, spec_head = 0;
    uint64_t last_sample_count = 0;
    std::array<uint32_t, 256 * 256> page_heat{};

    void drawCPU(System& sys, ui::Rect area);
    void drawVideo(System& sys, ui::Rect area);
    void drawAudio(System& sys, ui::Rect area);
    void drawMemory(System& sys, ui::Rect area);
    void drawChips(System& sys, ui::Rect area);

    void blackBox(ui::Rect r);
    void textLines(ui::Rect r, const std::vector<std::string>& lines, ui::FontId f = ui::FontId::Mono);
    void heatmap(ui::Rect r, const uint8_t* data, std::size_t size);
};

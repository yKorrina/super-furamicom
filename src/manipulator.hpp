// Live video, audio, pacing, and memory controls.

#pragma once

#include "memory_edits.hpp"
#include "toolwindow.hpp"

class PerfStats;
class RunAhead;
struct Settings;

class Manipulator : public ToolWindow {
public:
    bool draw(System& sys, Settings& settings, const PerfStats& perf, RunAhead& ahead, bool game_running, bool netplay);
    void close() { clearFreezes(); ToolWindow::close(); }
    bool showingPerf() const { return isOpen() && tab == PerfTab; }
    bool hasFreezes() const { return memory.count() != 0; }
    void applyFreezes(System& sys) const { memory.apply(sys); }
    void clearFreezes() { memory.clear(); freeze_selection = -1; }
#ifdef SF_DEV_HOOKS
    void selectTab(int t) { if (t >= VideoTab && t <= MemoryTab) tab = t; }
#endif

private:
    enum Tab { VideoTab, AudioTab, PerfTab, MemoryTab };
    int tab = VideoTab;
    int region = 0, page = 0, byte = 0, freeze_selection = -1;
    MemoryEdits memory;

    bool drawVideo(System& sys, Settings& settings, ui::Rect area, bool netplay);
    bool drawAudio(System& sys, Settings& settings, ui::Rect area, bool netplay);
    bool drawPerf(System& sys, Settings& settings, const PerfStats& perf, ui::Rect area, bool game_running, bool netplay);
    void drawMemory(System& sys, RunAhead& ahead, ui::Rect area, bool netplay);
    void meter(ui::Rect r, int value, int full, bool enabled);
};

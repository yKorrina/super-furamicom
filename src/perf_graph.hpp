#pragma once

#include "perf.hpp"
#include "ui.hpp"

inline void drawPerfGraph(ui::Canvas& canvas, ui::Rect area, const PerfStats& perf,
                          std::size_t span, double target_ms, float PerfSample::* metric, bool show_double) {
    if (area.w < 2 || area.h < 2 || target_ms <= 0) return;
    const auto yAt = [&](double ms) {
        const double fraction = std::clamp(ms / (target_ms * 2.5), 0.0, 1.0);
        return area.y + area.h - 1 - int(std::lround(fraction * (area.h - 1)));
    };
    if (show_double) canvas.hline(area.x, yAt(target_ms * 2), area.w, 0xFF474747u);
    canvas.hline(area.x, yAt(target_ms), area.w, 0xFF7E7E7Eu);
    const std::size_t count = std::min(perf.size(), span);
    int last_x = 0, last_y = 0;
    double last_ms = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const double ms = perf.at(perf.size() - count + i).*metric;
        const int x = area.x + int((span - count + i) * (area.w - 1) / (span - 1));
        const int y = yAt(ms);
        const double peak = std::max(ms, last_ms);
        const uint32_t color = peak <= target_ms * 1.15 ? 0xFF75D878u :
                               peak <= target_ms * 1.5 ? 0xFFFFD459u : 0xFFF26A63u;
        if (i) canvas.line(last_x, last_y, x, y, color);
        else canvas.pixel(x, y, color);
        last_x = x;
        last_y = y;
        last_ms = ms;
    }
}

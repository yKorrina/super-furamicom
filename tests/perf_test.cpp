#include "perf.hpp"

#include <cmath>
#include <cstdio>

int main() {
    int failures = 0;
    const auto expect = [&](bool ok, const char* what) {
        if (!ok) {
            std::printf("FAIL: %s\n", what);
            ++failures;
        }
    };
    const auto near = [](double a, double b) { return std::abs(a - b) < 0.001; };

    PerfStats perf;
    expect(perf.size() == 0 && perf.summary(20).fps == 0, "empty history has no FPS");
    perf.record(1, 0, 0, 0);
    perf.record(1, 0, 0, 0);
    expect(perf.size() == 0, "baseline and repeated timestamp provide no interval");
    perf.record(1.010, .002, .005, 20);
    perf.record(1.030, .010, .006, 25);
    perf.record(1.060, .006, .007, 30);
    perf.record(1.100, .006, .008, 35);
    const auto s = perf.summary(20);
    expect(near(s.fps, 40) && near(s.low_fps, 25), "FPS and slowest 1 percent");
    expect(near(s.avg_ms, 25) && near(s.min_ms, 10) && near(s.max_ms, 40), "frame time range");
    expect(near(s.jitter_ms, std::sqrt(125.0)), "population standard deviation");
    expect(near(s.avg_work_ms, 6) && near(s.max_work_ms, 10), "work time summary");
    expect(s.missed == 1, "missed frames are strictly over 1.5 times the budget");
    expect(near(perf.at(3).wait_ms, 8) && near(perf.at(3).audio_ms, 35), "wait and audio retained");

    perf.interrupt();
    perf.record(4, 0, 0, 0);
    expect(perf.size() == 4, "resume does not measure the interruption");
    double seconds = 4;
    for (std::size_t i = 0; i < PerfStats::capacity + 4; ++i) {
        seconds += i < 4 ? .100 : (i < 7 ? .040 : .020);
        perf.record(seconds, 0, 0, float(i));
    }
    expect(perf.size() == PerfStats::capacity, "ring retains at most 240 samples");
    expect(near(perf.at(0).audio_ms, 4) && near(perf.at(perf.size() - 1).audio_ms, 243), "chronological indexing across wrap");
    const auto wrapped = perf.summary(20);
    expect(near(wrapped.fps, 50) && near(wrapped.low_fps, 25) && wrapped.missed == 3, "wrap discards old spikes");
    perf.reset();
    perf.record(15, 0, 0, 0);
    expect(perf.size() == 0 && perf.summary(20).missed == 0, "reset clears history and baseline");
    if (!failures) std::puts("perf_test: ok");
    return failures != 0;
}

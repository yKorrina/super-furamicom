#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

struct PerfSample {
    float frame_ms, work_ms, wait_ms, audio_ms;
};

class PerfStats {
public:
    static constexpr std::size_t capacity = 240;

    struct Summary {
        double fps = 0, low_fps = 0;
        double avg_ms = 0, min_ms = 0, max_ms = 0, jitter_ms = 0;
        double avg_work_ms = 0, max_work_ms = 0;
        std::size_t missed = 0;
    };

    void record(double presented, double work, double wait, float audio_ms) {
        if (last_present > 0.0 && presented > last_present) {
            samples[next] = {float((presented - last_present) * 1000.0),
                             float(work * 1000.0), float(wait * 1000.0), audio_ms};
            if (++next == capacity) next = 0;
            if (count < capacity) ++count;
        }
        last_present = presented;
    }

    void interrupt() { last_present = 0.0; }
    void reset() { interrupt(); next = count = 0; }
    std::size_t size() const { return count; }

    const PerfSample& at(std::size_t i) const {
        return samples[(next + capacity - count + i) % capacity];
    }

    Summary summary(double target_ms) const {
        Summary s;
        if (!count) return s;
        s.min_ms = at(0).frame_ms;
        std::array<double, (capacity + 99) / 100> slowest{};
        const auto low_count = (count + 99) / 100;
        const auto recent = std::min<std::size_t>(count, 30);
        double sum_squared = 0, recent_ms = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const auto& frame = at(i);
            double ms = frame.frame_ms;
            s.avg_ms += ms;
            sum_squared += ms * ms;
            if (i >= count - recent) recent_ms += ms;
            if (ms > target_ms * 1.5) ++s.missed;
            s.min_ms = std::min(s.min_ms, ms);
            s.max_ms = std::max(s.max_ms, ms);
            s.avg_work_ms += frame.work_ms;
            s.max_work_ms = std::max(s.max_work_ms, double(frame.work_ms));
            for (std::size_t j = 0; j < low_count; ++j)
                if (ms > slowest[j]) std::swap(ms, slowest[j]);
        }
        double low_ms = 0;
        for (std::size_t i = 0; i < low_count; ++i) low_ms += slowest[i];
        s.fps = 1000.0 * recent / recent_ms;
        s.low_fps = 1000.0 * low_count / low_ms;
        s.avg_ms /= count;
        s.avg_work_ms /= count;
        s.jitter_ms = std::sqrt(std::max(0.0, sum_squared / count - s.avg_ms * s.avg_ms));
        return s;
    }

private:
    std::array<PerfSample, capacity> samples;
    std::size_t next = 0, count = 0;
    double last_present = 0.0;
};

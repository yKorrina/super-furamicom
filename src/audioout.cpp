#include "audioout.hpp"
#include "apu.hpp"

#include <algorithm>
#include <cstring>

namespace {
int framesToMs(int frames) {
    return (frames * 1000 + APU::kSampleRate / 2) / APU::kSampleRate;
}
}

void AudioOut::configure(int rate, int target_frames) {
    out_rate = std::max(8000, rate);
    step = (double)APU::kSampleRate / (double)out_rate;
    target = base_target = std::max(256, target_frames);
    depth_ms = framesToMs(target);
    restart_flag = true;
}

void AudioOut::render(APU& apu, int16_t* out, std::size_t frames, int volume) {
    if (restart_flag.exchange(false)) {
        starving = true;
        calm_frames = 0;
        recovery_room = kTargetStep;
        pos = 0.0;
        err_avg = integral = 0.0;
        std::memset(hist, 0, sizeof hist);
    }

    const std::size_t queued = apu.bufferedFrames();
    if (starving) {
        const auto headroom = (std::size_t)(frames * step / 2);
        if (queued < (std::size_t)target + headroom) {
            std::memset(out, 0, frames * 4);
            return;
        }
        starving = false;
    }

    // a proportional term for quick corrections and a slow integral term that
    // settles on the real ratio between the two clocks
    const double err = std::clamp(((double)queued - target) / target, -1.0, 1.0);
    err_avg += (err - err_avg) * 0.05;
    integral = std::clamp(integral + err_avg * 0.000025, -0.01, 0.01);
    const double adjust = std::clamp(1.0 + 0.012 * err_avg + integral, 0.98, 1.02);
    last_adjust = adjust;
    const double s = step * adjust;

    std::size_t need = 0;
    double p = pos;
    for (std::size_t i = 0; i < frames; ++i) {
        p += s;
        while (p >= 1.0) {
            p -= 1.0;
            ++need;
        }
    }
    input.resize(need * 2);
    const std::size_t got = need ? apu.takeSamples(input.data(), need) : 0;
    if (got < need) {
        starving = true;
        ++underrun_count;
        target = std::min(target + kTargetStep, std::max(base_target * 4, 4096));
        calm_frames = 0;
        recovery_room = kTargetStep;
    } else if (target > base_target) {
        // Only lower the target if the thinnest queue could spare the step with some margin.
        const std::size_t reserve = need + need / 2;
        recovery_room = std::min(recovery_room, queued > reserve ? queued - reserve : 0);
        if ((calm_frames += frames) >= (std::size_t)out_rate * 60) {
            const int reduction = std::min(kTargetStep, target - base_target);
            if (recovery_room >= (std::size_t)reduction) target -= reduction;
            calm_frames = 0;
            recovery_room = kTargetStep;
        }
    }
    depth_ms = framesToMs(target);

    std::size_t next = 0;
    for (std::size_t i = 0; i < frames; ++i) {
        const double t = pos;
        for (int c = 0; c < 2; ++c) {
            const double p0 = hist[0][c], p1 = hist[1][c], p2 = hist[2][c], p3 = hist[3][c];
            const double v = p1 + 0.5 * t * (p2 - p0 + t * (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3 + t * (3.0 * (p1 - p2) + p3 - p0)));
            const int scaled = (int)(v * volume / 100.0);
            out[i * 2 + c] = (int16_t)std::clamp(scaled, -32768, 32767);
        }
        pos += s;
        while (pos >= 1.0) {
            pos -= 1.0;
            std::memmove(hist[0], hist[1], sizeof(hist[0]) * 3);
            if (next < got) {
                hist[3][0] = input[next * 2];
                hist[3][1] = input[next * 2 + 1];
                ++next;
            } else {
                // fade toward silence on underrun instead of replaying stale samples
                hist[3][0] = (int16_t)(hist[3][0] * 3 / 4);
                hist[3][1] = (int16_t)(hist[3][1] * 3 / 4);
            }
        }
    }
}

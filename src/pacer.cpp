#include "pacer.hpp"

#include <algorithm>
#include <cmath>

namespace {
constexpr double kDelayStep = 0.0001;
}

void Pacer::setDisplay(double refresh_hz, bool vsync_on) {
    vsync = vsync_on;
    refresh_period = refresh_hz > 1.0 ? 1.0 / refresh_hz : 0.0;
    vsync_failed = false;
    chooseMode();
}

void Pacer::setGameRate(double fps) {
    if (fps <= 1.0) return;
    const double period = 1.0 / fps;
    if (std::abs(period - frame_period) < 1e-9) return;
    frame_period = period;
    chooseMode();
}

void Pacer::chooseMode() {
    multiple = 1;
    refresh_count = 0;
    probe_samples = 0;
    probe_sum = 0.0;
    delay = 0.0;
    delay_limit = 0.0;
    delay_ceiling = refresh_period;
    delay_resume_at = 0.0;
    missed_delay = 0.0;
    clean_presents = probe_presents = 0;
    probe_backoff = 1;
    probing_delay = false;
    mode = Mode::Timer;
    if (!vsync || vsync_failed || refresh_period <= 0.0) return;
    const int k = (int)std::lround(frame_period / refresh_period);
    if (k >= 1 && k <= 4 && std::abs(k * refresh_period / frame_period - 1.0) < 0.015) {
        multiple = k;
        mode = Mode::Probe;
    }
}

void Pacer::restart(double now) {
    next_due = now;
    last_run = 0.0;
    last_present = 0.0;
    vblank = 0.0;
    refresh_count = 0;
}

double Pacer::waitTime(double now) const {
    if (mode == Mode::Video) {
        if (refresh_count % multiple != 0 || delay <= 0.0 || vblank <= 0.0) return 0.0;
        return std::max(0.0, vblank + delay - now);
    }
    if (mode == Mode::Timer) return std::max(0.0, next_due - now);
    if (mode == Mode::Probe && refresh_count % multiple == 0) return std::max(0.0, last_run + frame_period * 0.75 - now);
    return 0.0;
}

int Pacer::framesDue(double now) {
    if (mode != Mode::Timer) {
        bool run = refresh_count % multiple == 0;
        // while vsync is unproven, never run faster than the game would
        if (mode == Mode::Probe && now < last_run + frame_period * 0.75) run = false;
        ++refresh_count;
        if (run) last_run = now;
        return run ? 1 : 0;
    }
    if (now - next_due > 0.25) next_due = now;   // after a stall, don't try to catch up
    int n = 0;
    while (now + 0.0005 >= next_due && n < 3) {
        ++n;
        next_due += frame_period;
    }
    return n;
}

void Pacer::workDone(double seconds) {
    if (seconds > work_peak) work_peak = seconds;
    else work_peak += (seconds - work_peak) * 0.01;
}

void Pacer::observeDelay(double now, bool missed) {
    if (missed) {
        constexpr double margin = 0.0005;
        if (probing_delay && delay > delay_ceiling) {
            probe_backoff = std::min(probe_backoff * 2, 32);
        } else if (delay > 0.0 && missed_delay > 0.0 && now >= delay_resume_at &&
                   delay >= missed_delay - margin) {
            delay_ceiling = std::min(delay_ceiling, std::max(0.0, delay - margin));
        }
        probing_delay = false;
        clean_presents = probe_presents = 0;
        missed_delay = delay;
        delay_limit = std::max(0.0, delay - 0.002);
        delay_resume_at = now + 1.0;
    } else if (probing_delay) {
        // Only confirm a step that has actually been used for ten seconds of refreshes.
        if (delay + 1e-9 < delay_ceiling + kDelayStep) {
            probe_presents = 0;
        } else if (++probe_presents >= (int)std::ceil(10.0 / probed_period)) {
            delay_ceiling += kDelayStep;
            probing_delay = false;
            clean_presents = probe_presents = 0;
            probe_backoff = 1;
        }
    } else if (delay_ceiling < probed_period - 0.004 &&
               ++clean_presents >= probe_backoff * (int)std::ceil(30.0 / probed_period)) {
        probing_delay = true;
    }
}

void Pacer::presented(double now, double submitted, double waited) {
    if (last_present > 0.0) {
        const double dt = now - last_present;
        if (dt < 0.25) {
            interval_avg = interval_avg <= 0.0 ? dt : interval_avg + (dt - interval_avg) * 0.05;
            if (mode == Mode::Probe) {
                probe_sum += dt;
                if (++probe_samples >= 20) {
                    const double avg = probe_sum / probe_samples;
                    if (avg > refresh_period * 0.9 && avg < refresh_period * 1.25) {
                        mode = Mode::Video;
                        refresh_period = probed_period = avg;
                        interval_avg = avg;
                        vblank = now;
                    } else {
                        // presenting doesn't wait for the display
                        vsync_failed = true;
                        chooseMode();
                        next_due = now;
                    }
                }
            } else if (mode == Mode::Video) {
                if (interval_avg < refresh_period * 0.9) {
                    vsync_failed = true;
                    chooseMode();
                    next_due = now;
                } else if (dt <= refresh_period * 1.5) {
                    observeDelay(now, false);
                } else if (waited > 0.0) {
                    // A blocking present can return a full refresh after it was ready.
                    const double deadline = vblank + refresh_period;
                    const double late = std::max(submitted, now - refresh_period) - deadline;
                    if (late <= waited) observeDelay(now, true);
                }
            }
        }
    }
    last_present = now;

    if (mode == Mode::Video) {
        // follow the refresh like a flywheel: small corrections to phase and rate
        const double predicted = vblank + refresh_period;
        const double err = now - predicted;
        if (vblank > 0.0 && std::abs(err) < refresh_period * 0.25) {
            vblank = predicted + err * 0.1;
            refresh_period = std::clamp(refresh_period + err * 0.0005, probed_period * 0.98, probed_period * 1.02);
        } else {
            vblank = now;
        }
        if (now >= delay_resume_at)
            delay_limit = std::min(delay_ceiling + (probing_delay ? kDelayStep : 0.0), delay_limit + kDelayStep);
        const double room = refresh_period - work_peak * 1.2 - 0.0025;
        delay = delay_on ? std::clamp(std::min(room, delay_limit), 0.0, std::max(0.0, refresh_period - 0.004)) : 0.0;
    }
}

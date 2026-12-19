// Decides when to run emulated frames.
//
// When vsync works and the display refreshes at (a multiple of) the game's
// rate, one frame runs per refresh and the picture never stutters; the
// sound follows by stretching itself slightly (see AudioOut). Otherwise
// frames run off the clock.
//
// With frame delay on, each frame starts as late as it safely can before
// the next refresh, so the input it reads is as fresh as possible. The
// refresh times are smoothed so the start doesn't wobble with the OS's
// wake-up jitter, and the delay adapts to how long frames take and backs
// off after a missed refresh.

#pragma once

class Pacer {
public:
    void setDisplay(double refresh_hz, bool vsync);
    void setGameRate(double fps);
    void setFrameDelay(bool on) { delay_on = on; }
    void restart(double now);

    // seconds to wait before reading input for the next pass
    double waitTime(double now) const;
    // frames to run in this pass
    int framesDue(double now);
    void workDone(double seconds);
    void presented(double now, double submitted, double waited);

    bool videoSync() const { return mode == Mode::Video; }
    int refreshMultiple() const { return multiple; }
    double frameDelay() const { return delay; }
    double refreshPeriod() const { return refresh_period; }
    double workPeak() const { return work_peak; }

private:
    enum class Mode { Probe, Video, Timer };

    Mode mode = Mode::Timer;
    bool vsync = true;
    bool delay_on = true;
    double refresh_period = 0.0;     // 0 = unknown
    double frame_period = 1.0 / 60.0988;
    int multiple = 1;                // refreshes per emulated frame
    int refresh_count = 0;

    double last_present = 0.0;
    double vblank = 0.0;             // smoothed time of the last refresh
    double probed_period = 0.0;
    double interval_avg = 0.0;
    int probe_samples = 0;
    double probe_sum = 0.0;
    bool vsync_failed = false;

    double next_due = 0.0;           // timer mode
    double last_run = 0.0;

    double delay = 0.0;
    double delay_limit = 0.0;
    double delay_ceiling = 0.0;
    double delay_resume_at = 0.0;
    double missed_delay = 0.0;
    double work_peak = 0.0;
    int clean_presents = 0;
    int probe_presents = 0;
    int probe_backoff = 1;
    bool probing_delay = false;

    void chooseMode();
    void observeDelay(double now, bool missed);
};

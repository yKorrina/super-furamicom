// Frame pacing and audio rate control against simulated clocks.

#include "apu.hpp"
#include "audioout.hpp"
#include "pacer.hpp"

#include <cmath>
#include <cstdio>
#include <random>
#include <utility>
#include <vector>

namespace {

int failures = 0;

void expect(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

struct Result {
    bool video = false;
    double fps = 0.0;
    int missed = 0;
    double delay = 0.0;
};

// display at `hz`; present waits for the next refresh when `blocking` and
// returns up to `jitter` seconds late, like a busy OS waking the thread
Result simulate(double hz, bool blocking, double work, double seconds, double jitter = 0.0, double present_work = 0.0,
                int present_work_every = 1) {
    std::mt19937 rng(1);
    std::uniform_real_distribution<double> late(0.0, jitter);
    Pacer p;
    p.setGameRate(60.0988);
    p.setDisplay(hz, true);
    double now = 0.0;
    p.restart(now);
    const double period = 1.0 / hz;
    int frames = 0, missed = 0, presents = 0;
    double last_refresh = 0.0;
    while (now < seconds) {
        const double wait = p.waitTime(now);
        now += wait;
        const int n = p.framesDue(now);
        const double start = now;
        now += work * n + 0.0002;
        p.workDone(now - start);
        if (now > 2.0) frames += n;
        if (++presents % present_work_every == 0) now += present_work;
        const double submitted = now;
        if (blocking) {
            const double next = std::ceil(now / period + 1e-9) * period;
            if (next - last_refresh > period * 1.5 && last_refresh > 0 && now > 2.0) ++missed;
            last_refresh = next;
            now = next + late(rng);
        }
        p.presented(now, submitted, wait);
        if (!blocking && p.waitTime(now) <= 0 && n == 0) now += 0.0005;
    }
    return {p.videoSync(), frames / (seconds - 2.0), missed, p.frameDelay()};
}

void pacing() {
    const Result a = simulate(60.0, true, 0.003, 20.0);
    expect(a.video, "60 Hz with vsync runs in step with the display");
    expect(std::abs(a.fps - 60.0) < 0.2, "60 Hz: one frame per refresh");
    expect(a.missed == 0, "60 Hz: no missed refreshes");
    expect(a.delay > 0.008, "60 Hz: frame delay opens up");

    const Result b = simulate(120.0, true, 0.003, 10.0);
    expect(b.video, "120 Hz runs every other refresh");
    expect(std::abs(b.fps - 60.0) < 0.2, "120 Hz: 60 frames a second");

    const Result c = simulate(144.0, true, 0.003, 10.0);
    expect(!c.video, "144 Hz falls back to the clock");
    expect(std::abs(c.fps - 60.0988) < 0.3, "144 Hz: game speed kept");

    const Result d = simulate(60.0, false, 0.003, 10.0);
    expect(!d.video, "vsync that doesn't block is noticed");
    expect(std::abs(d.fps - 60.0988) < 0.3, "no vsync: game speed kept");

    const Result e = simulate(60.0, true, 0.015, 10.0);
    expect(e.delay < 0.002, "slow frames leave no room for delay");

    const Result f = simulate(60.0, true, 0.003, 20.0, 0.0015);
    expect(f.video && f.missed == 0, "wake-up jitter doesn't cost refreshes");
    expect(f.delay > 0.007, "frame delay holds up under jitter");
}

void frameDelayRecovery() {
    constexpr double period = 1.0 / 60.0;
    Pacer p;
    p.setDisplay(60.0, true);
    double now = 1.0;
    p.restart(now);
    const auto present = [&](int count, double interval) {
        for (int i = 0; i < count; ++i) {
            p.workDone(0.003);
            const double submitted = now + period * 0.5;
            p.presented(now += interval, submitted, p.frameDelay());
        }
    };
    present(300, period);
    const double steady = p.frameDelay();
    expect(p.videoSync() && steady > 0.008, "frame delay is active before the missed refresh");

    present(1, 2 * period);
    const double backed_off = p.frameDelay();
    expect(steady - backed_off > 0.0019, "a missed refresh backs off frame delay");
    present(45, period);
    expect(p.frameDelay() <= backed_off, "frame delay waits for steady refreshes before recovering");

    present(1, 2 * period);
    const double second_backoff = p.frameDelay();
    present(45, period);
    expect(p.frameDelay() <= second_backoff, "another miss restarts the recovery wait");
    present(120, period);
    const double recovered = p.frameDelay();
    expect(p.videoSync() && std::abs(recovered - steady) < 0.0001, "frame delay recovers after stable refreshes");
    std::printf("frame delay: steady %.2f ms, after two misses %.2f ms, recovered %.2f ms\n",
                steady * 1000, second_backoff * 1000, recovered * 1000);

    const auto costly_present = simulate(60.0, true, 0.003, 20.0, 0.0, 0.0043);
    expect(costly_present.video && costly_present.missed <= 2, "frame delay stops re-testing a missed deadline");
    expect(costly_present.delay > 0.006, "the safe frame delay is still used");
    std::printf("frame delay with present work: %d missed refreshes after warmup, %.2f ms final delay\n",
                costly_present.missed, costly_present.delay * 1000);
}

void frameDelayHandlesRecurringPresentWork() {
    const auto early = simulate(60.0, true, 0.003, 600.0, 0.0, 0.0043);
    const auto late = simulate(60.0, true, 0.003, 1200.0, 0.0, 0.0043);
    expect(early.video && late.video && early.missed <= 5 && late.missed - early.missed < early.missed,
           "failed probes space misses farther apart under steady present work");
    const auto periodic = simulate(60.0, true, 0.003, 20.0, 0.0, 0.00335, 240);
    expect(periodic.video && periodic.missed <= 2, "misses four seconds apart still teach a ceiling");
    std::printf("present load: %d misses in first 600 s, %d in next 600 s; %d with four-second spikes\n",
                early.missed, late.missed - early.missed, periodic.missed);
}

void frameDelayForgetsStaleCeiling() {
    constexpr double period = 1.0 / 60.0;
    Pacer p;
    p.setDisplay(60.0, true);
    double now = 1.0;
    p.restart(now);
    const auto present = [&](int count) {
        for (int i = 0; i < count; ++i) {
            p.workDone(0.003);
            const double submitted = now + period * 0.5;
            p.presented(now += period, submitted, p.frameDelay());
        }
    };
    present(300);
    const double steady = p.frameDelay();
    double submitted = now + period * 1.25;
    p.presented(now += 2 * period, submitted, p.frameDelay());
    present(150);
    expect(std::abs(p.frameDelay() - steady) < 0.0001, "one missed refresh does not lower the ceiling");
    submitted = now + period * 1.25;
    p.presented(now += 2 * period, submitted, p.frameDelay());
    present(600);
    const double capped = p.frameDelay();
    expect(steady - capped > 0.0004, "a second miss at the same delay lowers the ceiling");
    p.restart(now += 120.0);
    present(60);
    const double resumed = p.frameDelay();
    expect(std::abs(resumed - capped) < 0.00005, "a pause does not advance the ceiling probe");
    present(1260);
    expect(p.frameDelay() - capped > 0.00005 && p.frameDelay() - capped < 0.00015,
           "the first ceiling probe tries only one delay step");
    for (int i = 0; i < 24; ++i) {
        present(600);
        submitted = now + period + 0.012;
        p.presented(now += 2 * period, submitted, p.frameDelay());
    }
    expect(std::abs(p.frameDelay() - steady) < 0.0001, "a stale ceiling is lifted after sustained stable refreshes");
    std::printf("frame delay ceiling: steady %.2f ms, capped %.2f ms, resumed %.2f ms, recovered %.2f ms\n",
                steady * 1000, capped * 1000, resumed * 1000, p.frameDelay() * 1000);
}

void frameDelayIgnoresSparseStalls() {
    const auto stalled = simulate(60.0, true, 0.003, 300.0, 0.0, 0.020, 600);
    expect(stalled.video && stalled.missed >= 25 && stalled.delay > 0.009,
           "stalls that would miss with zero delay do not ratchet down the ceiling");
    std::printf("sparse stalls: %d misses, %.2f ms final delay\n", stalled.missed, stalled.delay * 1000);
}

void frameDelayRecoversAfterHeavyWork() {
    constexpr double period = 1.0 / 60.0;
    Pacer p;
    p.setDisplay(60.0, true);
    double now = 1.0;
    p.restart(now);
    const auto present = [&](int count, double work) {
        for (int i = 0; i < count; ++i) {
            p.workDone(work);
            const double submitted = now + period * 0.5;
            p.presented(now += period, submitted, p.frameDelay());
        }
    };
    present(120, 0.013);
    expect(p.videoSync() && p.frameDelay() == 0.0, "heavy work leaves no room for frame delay");
    now += 2 * period;
    p.presented(now, now, 0.0);
    present(90, 0.013);
    now += 2 * period;
    p.presented(now, now, 0.0);
    present(300, 0.003);
    expect(p.videoSync() && p.frameDelay() > 0.008, "misses without frame delay do not prevent recovery");
    std::printf("frame delay after heavy work clears: %.2f ms\n", p.frameDelay() * 1000);
}

void audio() {
    APU apu;
    AudioOut out;
    out.configure(48000, 1024);
    std::vector<int16_t> buf(256 * 2);
    // the emulator runs 0.25% slower than real time, like a 59.94 Hz display
    const double produce_per_block = 256.0 * APU::kSampleRate / 48000.0 * 0.9975;
    double owed = 0.0;
    std::size_t low = 1u << 30, high = 0;
    for (int block = 0; block < 6000; ++block) {
        owed += produce_per_block;
        const int64_t clocks = (int64_t)(owed * 21477272.0 / APU::kSampleRate);
        owed -= clocks * (double)APU::kSampleRate / 21477272.0;
        apu.addMasterClocks(clocks);
        apu.sync();
        out.render(apu, buf.data(), 256, 100);
        if (block > 3000) {
            const std::size_t q = apu.bufferedFrames();
            low = std::min(low, q);
            high = std::max(high, q);
        }
    }
    expect(out.underruns() == 0, "audio: no underruns once filled");
    expect(out.depthMs() == 32, "audio: depth stays put without underruns");
    expect(low > 700 && high < 1400, "audio: queue settles near its target");
    expect(std::abs(out.rate() - 0.9975) < 0.001, "audio: rate settles on the clock ratio");
}

void audioStall() {
    APU apu;
    AudioOut out;
    out.configure(48000, 1024);
    std::vector<int16_t> buf(256 * 2);
    double owed = 0.0;
    for (int block = 0; block < 3000; ++block) {
        // the emulator stops for a moment now and then
        const bool stalled = block >= 1000 && block < 1040;
        if (!stalled) owed += 256.0 * APU::kSampleRate / 48000.0;
        const int64_t clocks = (int64_t)(owed * 21477272.0 / APU::kSampleRate);
        owed -= clocks * (double)APU::kSampleRate / 21477272.0;
        apu.addMasterClocks(clocks);
        apu.sync();
        out.render(apu, buf.data(), 256, 100);
    }
    expect(out.underruns() >= 1, "audio: a stall runs the queue dry");
    expect(out.depthMs() > 32, "audio: the queue gets deeper after running dry");
}

void audio24ms() {
    APU apu;
    AudioOut out;
    out.configure(48000, 24 * APU::kSampleRate / 1000);
    std::vector<int16_t> buf(256 * 2);
    const double produce_per_block = 256.0 * APU::kSampleRate / 48000.0 * (60.0 / 60.0988);
    double owed = 0.0;
    for (int block = 0; block < 4000; ++block) {
        owed += produce_per_block;
        const int64_t clocks = (int64_t)(owed * 21477272.0 / APU::kSampleRate);
        owed -= clocks * (double)APU::kSampleRate / 21477272.0;
        apu.addMasterClocks(clocks);
        apu.sync();
        out.render(apu, buf.data(), 256, 100);
    }
    expect(out.underruns() == 0, "audio 24 ms: no underruns");
    expect(out.depthMs() == 24, "audio 24 ms: depth stays at 24 ms");
}

void audioFrameBatches() {
    constexpr int rate = 48000, block = 256;
    for (const auto& [game_hz, display_hz] : {std::pair{60.0988, 60.0}, std::pair{50.007, 50.0}}) {
        const auto measure = [&](int ms) {
            APU apu;
            AudioOut out;
            out.configure(rate, ms * APU::kSampleRate / 1000);
            std::vector<int16_t> buf(block * 2), burst;
            double owed = 0.0, sum = 0.0;
            int video_frame = 0, observations = 0;
            for (int i = 0; i < rate * 60 / block; ++i) {
                const double now = i * (double)block / rate;
                while (video_frame / display_hz + (video_frame % 7) * 0.002 / 6 <= now) {
                    owed += APU::kSampleRate / game_hz;
                    const int frames = (int)owed;
                    owed -= frames;
                    burst.resize(frames * 2);
                    apu.queueSamples(burst);
                    ++video_frame;
                }
                if (now >= 20.0) {
                    sum += apu.bufferedFrames();
                    ++observations;
                }
                out.render(apu, buf.data(), block, 100);
            }
            expect(out.underruns() == 0, "frame-batched audio: no underruns");
            expect(out.depthMs() == ms, "frame-batched audio: no adaptive buffer growth");
            return sum * 1000 / (observations * APU::kSampleRate);
        };
        const double before = measure(24);
        const double after = measure(20);
        expect(after < before - 2.0, "frame-batched audio: smaller default reduces queued audio");
        std::printf("audio %.0f Hz: %.2f -> %.2f ms mean queue, callback %.2f ms\n",
                    display_hz, before, after, block * 1000.0 / rate);
    }
}

int audioWithPalTimerPacing(bool blocking, bool transient_stall = false) {
    constexpr double game_hz = 21281370.0 / (1364.0 * 312.0);
    constexpr double refresh_hz = 60.0, work = 0.011;
    constexpr int rate = 48000, block = 256;
    Pacer p;
    p.setGameRate(game_hz);
    p.setDisplay(refresh_hz, blocking);
    p.restart(1.0);
    APU apu;
    AudioOut out;
    out.configure(rate, 20 * APU::kSampleRate / 1000);
    std::vector<int16_t> buf(block * 2), burst;
    double now = 1.0, owed = 0.0, largest_gap = 0.0, last_batch = now;
    int callback = 0;
    bool stalled = false;
    const auto playUntil = [&](double time) {
        while (1.0 + callback * (double)block / rate < time) {
            out.render(apu, buf.data(), block, 100);
            ++callback;
        }
    };
    while (now < 191.0) {
        if (transient_stall && !stalled && now >= 5.0) {
            now += 0.1;
            p.restart(now);
            stalled = true;
        }
        const double waited = p.waitTime(now);
        now += waited;
        playUntil(now);
        const int frames = p.framesDue(now);
        for (int i = 0; i < frames; ++i) {
            playUntil(now);
            largest_gap = std::max(largest_gap, now - last_batch);
            last_batch = now;
            owed += APU::kSampleRate / game_hz;
            const int samples = (int)owed;
            owed -= samples;
            burst.resize(samples * 2);
            apu.queueSamples(burst);
            now += work;
        }
        const double submitted = now;
        now = blocking ? (std::floor(submitted * refresh_hz + 1e-6) + 1.0) / refresh_hz : submitted;
        p.presented(now, submitted, waited);
    }
    std::printf("PAL / 60 Hz %s: %.2f ms largest audio batch gap, %d underruns, %d ms final target\n",
                blocking ? "blocking" : transient_stall ? "single stall" : "nonblocking",
                largest_gap * 1000, out.underruns(), out.depthMs());
    if (blocking) expect(out.depthMs() > 20 && out.depthMs() < 28, "audio recovers part of the added buffer");
    if (transient_stall) expect(out.depthMs() == 20, "audio recovers its low target after a single stall");
    return out.underruns();
}

} // namespace

int main() {
    pacing();
    frameDelayRecovery();
    frameDelayHandlesRecurringPresentWork();
    frameDelayForgetsStaleCeiling();
    frameDelayIgnoresSparseStalls();
    frameDelayRecoversAfterHeavyWork();
    audio();
    audioStall();
    audio24ms();
    audioFrameBatches();
    expect(audioWithPalTimerPacing(false) == 0, "PAL timer pacing without blocking has no underruns");
    expect(audioWithPalTimerPacing(true) <= 1, "PAL timer pacing does not relearn audio starvation after recovery");
    expect(audioWithPalTimerPacing(false, true) == 1, "a single injected stall causes only one underrun");
    if (failures) return 1;
    std::printf("pacer_test: ok\n");
    return 0;
}

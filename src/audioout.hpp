// Takes the 32 kHz sound from the APU to the sound card's own rate. The
// queue between the two is held at a steady depth by speeding up or slowing
// down playback by a fraction of a percent, so the emulator can follow the
// display's refresh instead of the sound card's clock. If the queue ever runs
// dry it gets a little deeper, and creeps back down after a quiet minute.

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

class APU;

class AudioOut {
public:
    // target_frames is the queue depth to aim for, counted in 32 kHz frames
    void configure(int out_rate, int target_frames);
    void restart() { restart_flag = true; }

    // audio thread
    void render(APU& apu, int16_t* out, std::size_t frames, int volume);

    double rate() const { return last_adjust.load(); }
    int underruns() const { return underrun_count.load(); }
    int depthMs() const { return depth_ms.load(); }

private:
    static constexpr int kTargetStep = 256;
    double step = 32000.0 / 48000.0;
    int target = 1024;
    int base_target = 1024;
    int out_rate = 48000;
    std::size_t calm_frames = 0;
    std::size_t recovery_room = kTargetStep;
    std::atomic<int> depth_ms{32};
    double pos = 0.0;
    int16_t hist[4][2] = {};
    bool starving = true;
    double err_avg = 0.0;
    double integral = 0.0;
    std::vector<int16_t> input;
    std::atomic<bool> restart_flag{true};
    std::atomic<double> last_adjust{1.0};
    std::atomic<int> underrun_count{0};
};

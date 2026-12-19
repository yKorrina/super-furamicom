// Audio unit: SPC700 + S-DSP + 64 KB of sound RAM, timers and the four
// mailbox ports shared with the main CPU.
//
// The main CPU side calls addMasterClocks() as it runs and sync() before it
// touches a mailbox port, so both processors see each other's writes at the
// right time. Output samples land in a small FIFO that the audio callback
// drains.

#pragma once

#include "dsp.hpp"
#include "spc700.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

class State;

// Something that adds its own sound to the output (the MSU-1).
class AudioSource {
public:
    virtual ~AudioSource() = default;
    virtual void mixSample(int& left, int& right) = 0;   // called at 32 kHz
};

class APU : private SPC700Bus {
public:
    static constexpr int kSampleRate = 32040;
    static constexpr std::size_t kScopeSize = 1024;

    struct TimerState {
        bool enabled = false;
        uint16_t target = 256;
        uint16_t stage = 0;
        uint8_t counter = 0;
    };

    APU();
    void reset();
    void serialize(State& s);

    // main CPU side ($2140-$2143)
    uint8_t readPort(int port) { return to_cpu[port & 3]; }
    void writePort(int port, uint8_t value) { to_smp[port & 3] = value; }

    void addMasterClocks(int64_t clocks) { debt += clocks * kSmpHz; }
    void setPAL(bool pal) { master_hz = pal ? 21281370 : 21477272; }
    void sync();

    void setExtraSource(AudioSource* source) { extra = source; }

    // audio output
    std::size_t takeSamples(int16_t* stereo, std::size_t frames);
    // while capturing, new samples go to `sink` instead of the sound queue
    // (frames run ahead of time); nullptr sends them to the queue again
    void setCapture(std::vector<int16_t>* sink);
    void queueSamples(const std::vector<int16_t>& stereo);
    std::size_t bufferedFrames() const;
    void clearAudio();
    void copyScope(int16_t* out, std::size_t count) const;
    bool recentStereoPeak(int& left, int& right) const;

    void setVoiceMask(uint8_t mask) { dsp.setVoiceMask(mask); }
    uint8_t getVoiceMask() const { return dsp.getVoiceMask(); }
    void setEchoEnabled(bool on) { dsp.setEchoEnabled(on); }
    void setInterpolation(bool on) { dsp.setInterpolation(on); }

    const SPC700& smp() const { return core; }
    const DSP& sound() const { return dsp; }
    uint8_t dspRegister(uint8_t r) const { return dsp.read(r); }
    const uint8_t* ram() const { return aram.data(); }
    uint8_t* ram() { return aram.data(); }
    const std::array<uint8_t, 4>& portsToSMP() const { return to_smp; }
    const std::array<uint8_t, 4>& portsToCPU() const { return to_cpu; }
    const TimerState& timer(int n) const { return timers[n % 3]; }
    uint64_t samplesMade() const { return samples_made; }
    uint64_t droppedFrames() const { return dropped_frames; }
    int peakLevel() const { return peak; }

private:
    // master clock vs SMP clock (32 cycles per DSP sample)
    static constexpr int64_t kMasterHz = 21477272;
    static constexpr int64_t kSmpHz = kSampleRate * 32;
    static constexpr std::size_t kFifoFrames = 8192;
    static constexpr std::size_t kStageFrames = 64;

    SPC700 core;
    DSP dsp;
    std::array<uint8_t, 0x10000> aram{};
    std::array<uint8_t, 4> to_smp{}, to_cpu{};
    std::array<TimerState, 3> timers{};
    uint8_t dsp_addr = 0;
    uint8_t aux[2] = {};
    bool ipl_visible = true;
    unsigned cycle = 0;
    int64_t debt = 0;
    int64_t master_hz = kMasterHz;
    AudioSource* extra = nullptr;

    // FIFO shared with the audio thread
    mutable std::mutex fifo_lock;
    std::array<int16_t, kFifoFrames * 2> fifo{};
    std::size_t fifo_read = 0, fifo_count = 0;
    std::array<int16_t, kStageFrames * 2> stage{};
    std::size_t stage_count = 0;
    std::vector<int16_t>* capture = nullptr;
    void pushFrames(const int16_t* stereo, std::size_t frames);
    std::array<int16_t, kScopeSize> scope{};
    std::size_t scope_pos = 0;
    uint64_t samples_made = 0;
    uint64_t dropped_frames = 0;
    int peak = 0;

    uint8_t read(uint16_t address) override;
    void write(uint16_t address, uint8_t value) override;
    void idle() override { tick(); }
    void tick();
    void flushStage();
    uint8_t readIO(uint16_t address);
    void writeIO(uint16_t address, uint8_t value);
};

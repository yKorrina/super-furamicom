// S-DSP: the eight-voice sample player that sits next to the SPC700.
//
// The model runs once per output sample (32 kHz). It covers BRR decoding,
// the interpolation ROM, ADSR/GAIN envelopes, noise, pitch modulation, the
// echo unit with its FIR filter, and the KON/KOFF/ENDX/ENVX/OUTX registers.

#pragma once

#include <array>
#include <cstdint>

class State;

class DSP {
public:
    struct VoiceInfo {
        bool playing = false;
        bool releasing = false;
        uint8_t source = 0;
        uint16_t pitch = 0;
        uint16_t envelope = 0;      // 0..0x7FF
        int16_t output = 0;         // last post-envelope sample
        uint16_t block_address = 0;
    };

    void reset();
    void serialize(State& s);
    void attachRAM(uint8_t* aram) { ram = aram; }

    uint8_t read(uint8_t address) const { return regs[address & 0x7F]; }
    void write(uint8_t address, uint8_t value);

    // Produces one stereo sample.
    void sample(int16_t& left, int16_t& right);

    VoiceInfo voiceInfo(int v) const;
    void setVoiceMask(uint8_t mask) { voice_mask = mask; }
    uint8_t getVoiceMask() const { return voice_mask; }
    void setEchoEnabled(bool on) { echo_allowed = on; }
    void setInterpolation(bool on) { interpolate = on; }

private:
    enum class Phase : uint8_t { Attack, Decay, Sustain, Release };

    struct Voice {
        int16_t ring[12] = {};        // decoded samples, 15-bit units
        int write_pos = 0;            // first sample of the newest group of four
        uint16_t position = 0;        // 4.12 fixed point within the newest group
        uint16_t block = 0;           // address of the current BRR block
        int nibble_byte = 1;          // next data byte within the block (1..8)
        int16_t prev1 = 0, prev2 = 0; // filter history, 15-bit units
        int start_delay = 0;          // samples left before a keyed-on voice sounds
        uint16_t env = 0;
        Phase phase = Phase::Release;
        int16_t out = 0;              // post-envelope output, used by pitch mod
        bool active = false;
    };

    uint8_t* ram = nullptr;
    std::array<uint8_t, 128> regs{};
    std::array<Voice, 8> voice{};

    uint16_t rate_counter = 0;
    uint16_t noise = 0x4000;
    bool poll_phase = false;          // KON/KOFF are looked at every second sample
    uint8_t kon_latch = 0;

    std::array<int16_t, 8> fir_left{}, fir_right{};
    int fir_pos = 0;
    uint16_t echo_offset = 0;
    uint16_t echo_length = 0;

    uint8_t voice_mask = 0xFF;
    bool echo_allowed = true;
    bool interpolate = true;

    uint8_t vreg(int v, int r) const { return regs[(v << 4) | r]; }
    bool rateTick(int rate) const;
    void keyOn(int v);
    void decodeGroup(int v);
    int16_t interpolated(const Voice& s) const;
    void runEnvelope(int v);
    int16_t echoRead(uint16_t address) const;
    void echoWrite(uint16_t address, int16_t value);
};

#pragma once

#include <array>
#include <cstdint>
#include <vector>

class State;

// Epson RTC-4513, wired to the SPC7110 in Far East of Eden Zero. Four bits
// at a time: a command (3 write, C read), a register index, then data.
class RTC4513 {
public:
    RTC4513();
    void reset();
    void run(int64_t master_clocks);
    void serialize(State& s);
    void serializeClock(State& s);
    void select(bool on);
    uint8_t read();
    void write(uint8_t value);

    int64_t offset() const { return offset_seconds; }
    void setOffset(int64_t seconds);
    // the battery keeps the control registers too: D, E, F and the weekday
    std::array<uint8_t, 4> settings() const { return {{regs[13], regs[14], regs[15], (uint8_t)week_shift}}; }
    void restoreSettings(const uint8_t* bytes);

private:
    enum class Step : uint8_t { Off, Command, Index, Read, Write };
    Step step = Step::Off;
    uint8_t index = 0;
    std::array<uint8_t, 16> regs{};
    int64_t offset_seconds = 0;
    int64_t sim_seconds = 0;
    int64_t sim_clocks = 0;
    int8_t week_shift = 0;          // the game's weekday numbering against ours
    bool writing = false;
    bool wrote_time = false;

    void latch();
    void commit();
};

// SPC7110: banked data ROM, a decompressor for graphics and text, a pointer
// port into the data ROM, a multiply/divide unit, and an optional RTC.
class SPC7110 {
public:
    SPC7110(const std::vector<uint8_t>& rom, std::vector<uint8_t>& sram, bool with_rtc);
    void reset();
    void serialize(State& s);

    // the whole cartridge bus; false means nothing answered
    bool read(uint32_t address, uint8_t& value);
    bool write(uint32_t address, uint8_t value);

    RTC4513* rtc() { return has_rtc ? &clock : nullptr; }

    // decompression on its own, for tests: mode 0-2, source in data ROM
    void startDecompression(int mode, uint32_t source);
    uint8_t nextDecompressed();

private:
    const std::vector<uint8_t>& rom;
    std::vector<uint8_t>& sram;
    const bool has_rtc;
    RTC4513 clock;
    std::size_t data_size = 0;
    std::size_t data_mask = 0;

    // $4800-$480C
    uint32_t dir_base = 0;
    uint8_t dir_index = 0;
    uint16_t dec_offset = 0;
    uint8_t r4807 = 0, r4808 = 0;
    uint16_t dec_length = 0;
    uint8_t dec_mode_reg = 0;
    uint8_t dec_status = 0;

    // $4810-$481A
    uint32_t ptr = 0;
    uint16_t adjust = 0;
    uint16_t step = 0;
    uint8_t port_mode = 0;
    uint8_t adjust_written = 0;     // bit 0: $4814, bit 1: $4815
    bool port_on = false;           // the port reads zeros until it's set up
    bool dec_on = false;

    // $4820-$482F
    std::array<uint8_t, 4> dividend{};
    std::array<uint8_t, 2> multiplier{};
    std::array<uint8_t, 2> divisor{};
    std::array<uint8_t, 4> result{};
    std::array<uint8_t, 2> remainder{};
    uint8_t math_mode = 0;          // bit 0: signed
    uint8_t math_status = 0;

    // $4830-$4834, $4840
    uint8_t sram_enable = 0;
    std::array<uint8_t, 3> data_bank{{0, 1, 2}};
    uint8_t r4834 = 0;
    uint8_t rtc_select = 0;

    // decompressor
    struct Decoder {
        int mode = 0;
        uint32_t src = 0;
        uint16_t val = 0;
        uint8_t top = 255;
        int in_count = 0;
        uint32_t out = 0;
        uint32_t buf_index = 0;
        uint8_t c = 0;
        uint8_t plane1 = 0;
        std::array<uint8_t, 16> planes{};
        std::array<uint8_t, 16> order{};
        std::array<uint8_t, 32> ctx_index{};
        std::array<uint8_t, 32> ctx_invert{};
    } dec;

    uint8_t dataRom(uint32_t offset) const;
    uint8_t mappedRom(uint8_t bank, uint16_t addr) const;
    int core(int con, int decoded);
    uint8_t pixelOrder(uint8_t a, uint8_t b, int bits, int decoded);
    uint8_t decodeByte();
    void beginFromDirectory();

    uint32_t signedStep() const;
    uint32_t signedAdjust() const;
    uint8_t portRead();
    uint8_t adjustedRead();
    void adjustWritten(int which);
    void multiply();
    void divide();
};

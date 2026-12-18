#pragma once

#include <array>
#include <cstdint>
#include <vector>

class State;

// S-DD1: ROM banking for $C0-$FF and a decompressor that answers DMA reads.
class SDD1 {
public:
    explicit SDD1(const std::vector<uint8_t>& rom) : rom(rom) { reset(); }
    void reset();
    void serialize(State& s);

    bool readIO(uint16_t address, uint8_t& value) const;
    bool writeIO(uint16_t address, uint8_t value);
    uint8_t romRead(uint32_t address);

    void dmaBegin(int channel, uint32_t source);
    void dmaEnd(int channel);

private:
    const std::vector<uint8_t>& rom;
    uint8_t enable1 = 0, enable2 = 0;
    std::array<uint8_t, 4> bank{{0, 1, 2, 3}};
    std::array<uint8_t, 2> spare{};

    bool active = false;
    uint32_t src = 0;
    uint16_t input = 0;
    int valid_bits = 0;
    int planes = 0;
    uint16_t high_bits = 0, low_bits = 0;
    std::array<uint8_t, 8> bit_ctr{};
    std::array<uint16_t, 8> prev_bits{};
    std::array<uint8_t, 32> states{};
    std::array<uint8_t, 32> mps{};
    int plane = 0, yloc = 0;
    uint8_t raw = 0;

    uint8_t mapped(uint32_t address) const;
    void start(uint32_t address);
    uint8_t nextByte();
    void getBit(int p);
    int probBit(int context);
    uint8_t codeword(int size);
};

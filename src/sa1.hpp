// SA-1: a second 65C816 at 10.7 MHz plus memory mapper, DMA engine,
// character converter, arithmetic unit and variable-length bit reader.
//
// The SA-1 runs the same CPU core as the main processor through its own
// bus adapter. The cartridge hands every SNES access to this class.

#pragma once

#include "cpu.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

class State;

class SA1 {
public:
    SA1(const uint8_t* rom, std::size_t rom_size, std::vector<uint8_t>& bwram);

    void reset();
    void serialize(State& s);
    void run(int64_t master_clocks);

    bool snesRead(uint32_t address, uint8_t& value);
    bool snesWrite(uint32_t address, uint8_t value);
    bool snesVector(uint32_t address, uint8_t& value);
    bool snesIRQ() const;

    const CPU& core() const { return cpu; }
    bool running() const { return !(ccnt & 0x60); }
    uint8_t controlRegister() const { return ccnt; }

private:
    class Bus : public CPUBus {
    public:
        explicit Bus(SA1& owner) : sa1(owner) {}
        uint8_t read(uint32_t address) override;
        void write(uint32_t address, uint8_t value) override;
        uint8_t readVector(uint32_t address) override;
        int accessClocks(uint32_t address) const override;
    private:
        SA1& sa1;
    };

    const uint8_t* rom;
    std::size_t rom_size;
    std::vector<uint8_t>& bwram;
    std::array<uint8_t, 2048> iram{};
    Bus bus{*this};
    CPU cpu;
    int64_t budget = 0;

    // control
    uint8_t ccnt = 0x20;          // $2200 (SA-1 held in reset at power-on)
    uint8_t sie = 0, scnt = 0, cie = 0;
    uint8_t sfr_flags = 0;        // $2300 bits 7 (IRQ to SNES) and 5 (char DMA)
    uint8_t cfr_flags = 0;        // $2301 bits 7/6/5/4
    uint16_t crv = 0, cnv = 0, civ = 0, snv = 0, siv = 0;
    bool prev_nmi = false;

    // timer
    uint8_t tmc = 0;
    uint16_t hcnt = 0, vcnt = 0;
    int timer_h = 0, timer_v = 0, timer_clock = 0;
    uint16_t latched_h = 0, latched_v = 0;

    // memory mapping
    std::array<uint8_t, 4> mmc{{0, 1, 2, 3}};
    uint8_t bmaps = 0, bmap = 0;
    uint8_t sbwe = 0, cbwe = 0, bwpa = 0;
    uint8_t siwp = 0, ciwp = 0;

    // DMA / character conversion
    uint8_t dcnt = 0, cdma = 0;
    uint32_t sda = 0, dda = 0;
    uint16_t dtc = 0;
    uint8_t bbf = 0;
    std::array<uint8_t, 16> brf{};
    int brf_row = 0;
    int brf_tile = 0;

    // arithmetic
    uint8_t mcnt = 0;
    uint16_t ma = 0, mb = 0;
    int64_t mr = 0;
    bool overflow = false;

    // variable-length bit reader
    uint8_t vbd = 0;
    uint32_t vda = 0;
    unsigned vbit = 0;

    std::size_t romOffset(uint8_t bank, uint16_t addr) const;
    uint8_t romByte(std::size_t offset) const;
    uint8_t bwByte(std::size_t offset) const;
    void bwWrite(std::size_t offset, uint8_t v, bool from_snes);
    uint8_t bitmapRead(std::size_t pixel) const;
    void bitmapWrite(std::size_t pixel, uint8_t v);
    void iramWrite(uint16_t offset, uint8_t v, bool from_snes);

    uint8_t readRegister(uint16_t addr, bool from_snes);
    void writeRegister(uint16_t addr, uint8_t v, bool from_snes);
    uint8_t sa1Read(uint32_t address);
    void sa1Write(uint32_t address, uint8_t value);

    void startCPU();
    void updateCPUInterrupts();
    void runDMA();
    void runMath();
    uint8_t charConvertByte(std::size_t index) const;
    void charConvertRow();
    uint16_t vlPeek() const;
    void tickTimer(int clocks);
};

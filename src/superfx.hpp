// SuperFX (GSU) coprocessor: Mario Chip (MC1), GSU-1 and GSU-2.
//
// The GSU runs in its own time budget measured in master clocks. The SNES
// side talks to it through $3000-$34FF; the cartridge decides who may touch
// the game pak ROM and RAM based on RON/RAN and the GO flag.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

class State;

class SuperFX {
public:
    enum class Chip : uint8_t { MarioChip, GSU1, GSU2 };

    struct Stats {
        uint64_t instructions = 0;
        uint64_t starts = 0;
        uint64_t stops = 0;
        uint64_t plots = 0;
        uint64_t cache_misses = 0;
        uint64_t bus_waits = 0;
        uint16_t last_start_pc = 0;
        uint8_t last_start_bank = 0;
    };

    SuperFX(Chip chip, const uint8_t* rom, std::size_t rom_size, uint8_t* ram, std::size_t ram_size);

    void reset();
    void serialize(State& s);
    void run(int64_t master_clocks);
    // 100 = real speed; higher values let 3D games reach better frame rates
    void setSpeedPercent(int percent) { speed_percent = percent < 100 ? 100 : percent; }

    uint8_t readIO(uint16_t address);
    void writeIO(uint16_t address, uint8_t value);

    bool irqLine() const { return irq_line; }
    bool running() const { return sfr & GO; }
    bool romBusy() const { return running() && (scmr & 0x10); }
    bool ramBusy() const { return running() && (scmr & 0x08); }

    // SNES reads of ROM while the GSU owns it see this vector pattern instead.
    static uint8_t busyVectorByte(uint32_t address);

    Chip chip() const { return model; }
    const char* chipName() const;
    uint16_t reg(int n) const { return r[n & 15]; }
    uint16_t getSFR() const { return sfr; }
    uint8_t getPBR() const { return pbr; }
    uint8_t getROMBR() const { return rombr; }
    uint8_t getRAMBR() const { return rambr; }
    uint16_t getCBR() const { return cbr; }
    uint8_t getSCBR() const { return scbr; }
    uint8_t getSCMR() const { return scmr; }
    uint8_t getCOLR() const { return colr; }
    uint8_t getPOR() const { return por; }
    uint8_t getCLSR() const { return clsr; }
    uint8_t getCFGR() const { return cfgr; }
    const Stats& stats() const { return counters; }

private:
    enum : uint16_t {
        Zf = 1 << 1, CY = 1 << 2, Sf = 1 << 3, OV = 1 << 4, GO = 1 << 5, RR = 1 << 6,
        ALT1 = 1 << 8, ALT2 = 1 << 9, IL = 1 << 10, IH = 1 << 11, Bf = 1 << 12, IRQ = 1 << 15,
    };
    static constexpr uint8_t RAN = 0x08, RON = 0x10;      // SCMR: bus belongs to the GSU

    Chip model;
    const uint8_t* rom;
    std::size_t rom_mask;
    uint8_t* ram;
    std::size_t ram_mask;
    std::size_t rom_bytes;

    std::array<uint16_t, 16> r{};
    uint16_t sfr = 0;
    uint8_t pbr = 0, rombr = 0, rambr = 0, bramr = 0;
    uint16_t cbr = 0;
    uint8_t scbr = 0, scmr = 0, colr = 0, por = 0;
    uint8_t cfgr = 0, clsr = 0;

    // execution state
    uint8_t pipe = 0x01;
    bool r15_written = false;
    int src = 0, dst = 0;
    uint8_t rom_buffer = 0;
    int64_t rom_ready = 0;            // GSU cycle at which the ROM buffer is valid
    int64_t ram_ready = 0;            // GSU cycle at which the RAM write buffer is free
    uint16_t last_ram_addr = 0;
    int64_t now = 0;                  // GSU cycle counter
    int64_t budget = 0;               // master clocks left to spend
    int speed_percent = 100;
    bool irq_line = false;

    std::array<uint8_t, 512> cache{};
    uint32_t cache_valid = 0;         // one bit per 16-byte line

    // pixel cache model (timing only; pixels go straight to RAM)
    uint32_t pixel_row = 0xFFFFFFFF;

    Stats counters;

    // memory
    int memCycles() const { return (clsr & 1) ? 5 : 3; }
    uint8_t romAt(std::size_t offset) const;
    uint8_t busRead(uint8_t bank, uint16_t address) const;
    uint8_t readRAM(uint16_t address);
    void writeRAM(uint16_t address, uint8_t value);
    uint16_t readRAMWord(uint16_t address);
    void writeRAMWord(uint16_t address, uint16_t value);
    void waitROM();
    void reloadROMBuffer();
    bool busReady() const;
    static constexpr int64_t kRomPending = INT64_MIN;
    uint8_t fetchCode();
    uint8_t operand();
    void flushCache() { cache_valid = 0; }

    // registers
    void setReg(int n, uint16_t v);
    void flag(uint16_t f, bool on) { sfr = on ? (sfr | f) : (sfr & ~f); }
    void setSZ(uint16_t v) { flag(Sf, v & 0x8000); flag(Zf, v == 0); }
    bool alt1() const { return sfr & ALT1; }
    bool alt2() const { return sfr & ALT2; }
    void endInstruction();

    // plotting
    int bitsPerPixel() const;
    uint32_t tileRowAddress(uint8_t x, uint8_t y) const;
    void plot();
    uint8_t readPixel();
    uint8_t colorFilter(uint8_t source) const;

    void start();
    void stop();
    void step();
    void execute(uint8_t op);
};

#pragma once

#include <array>
#include <cstdint>
#include <vector>

class State;

// Capcom Cx4: a Hitachi HG51B169, a 24-bit processor that runs code
// straight out of the cartridge ROM. Mega Man X2 and X3 use it for sprite
// building, rotation and the wireframe effects.
class Cx4 {
public:
    explicit Cx4(const std::vector<uint8_t>& rom);
    void reset();
    void serialize(State& s);

    // the chip's 1024-word constant table: a dumped cx4.rom, or built from
    // the formulas it follows
    bool loadDataRom(const std::vector<uint8_t>& image);
    static std::array<uint32_t, 1024> builtInDataRom();

    // $6000-$7FFF in banks $00-$3F / $80-$BF
    uint8_t read(uint16_t address);
    void write(uint16_t address, uint8_t value);
    bool busy() const { return running; }

    // the processor's state, for tests and the debugger
    uint32_t reg(int n) const { return r[n & 15]; }
    uint32_t accumulator() const { return a; }
    uint64_t instructions() const { return executed; }

private:
    const std::vector<uint8_t>& rom;
    std::array<uint32_t, 1024> data_rom{};
    std::array<uint8_t, 0xC00> ram{};
    std::array<uint8_t, 0x100> io{};      // $7F00-$7FFF as written

    // processor
    uint32_t a = 0, mh = 0, ml = 0;
    uint32_t ext_dta = 0, rom_dta = 0, ram_dta = 0;
    uint32_t ext_ptr = 0, ram_ptr = 0;
    std::array<uint32_t, 16> r{};
    uint16_t page_reg = 0;                // P: page for far jumps and calls
    uint16_t page = 0;                    // page being executed
    uint8_t pc = 0;
    struct Return { uint16_t page; uint8_t pc; };
    std::array<Return, 8> stack{};
    uint8_t sp = 0;
    bool n = false, z = false, c = false, v = false;
    bool running = false;
    uint64_t executed = 0;

    uint32_t programBase() const;
    uint16_t fetch();
    uint8_t busRead(uint32_t address) const;
    uint32_t source(uint8_t sel) const;
    void store(uint8_t sel, uint32_t value);
    void run();
    void step(uint16_t op);
    void branch(uint16_t op, bool taken, bool call);
    uint32_t shifted(uint16_t op) const;
    uint32_t add(uint32_t x, uint32_t y);
    uint32_t sub(uint32_t x, uint32_t y);
    void flags(uint32_t value);
    uint8_t ramRead(uint32_t at) const;
    void ramWrite(uint32_t at, uint8_t value);
    void dma();
};

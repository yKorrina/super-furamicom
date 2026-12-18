#pragma once

#include <array>
#include <cstdint>
#include <vector>

class State;

// NEC uPD77C25 (DSP-1 to DSP-4) and uPD96050 (Seta ST010/ST011), running the
// chip's own program. The program and data ROMs come from a firmware file.
class NecDSP {
public:
    enum class Model { uPD7725, uPD96050 };

    // ram, when given, holds the chip's data RAM as little-endian words (ST010/ST011 keep it battery backed)
    NecDSP(Model m, uint8_t* external_ram = nullptr);
    bool loadFirmware(const std::vector<uint8_t>& image);
    static std::size_t firmwareSize(Model m) { return m == Model::uPD7725 ? 8192 : 53248; }
    void reset();
    void serialize(State& s);
    void setClock(int64_t hz) { clock_hz = hz; }
    void run(int64_t master_clocks);

    uint8_t readData();
    void writeData(uint8_t value);
    uint8_t readStatus() const { return (uint8_t)(sr >> 8); }
    uint8_t readRAM(uint16_t address) const;
    void writeRAM(uint16_t address, uint8_t value);

    Model model() const { return kind; }
    uint16_t programCounter() const { return pc; }
    uint16_t accA() const { return a; }
    uint16_t accB() const { return b; }
    uint16_t dataPointer() const { return dp; }
    uint16_t romPointer() const { return rp; }
    uint16_t statusRegister() const { return sr; }
    uint16_t dataRegister() const { return dr; }
    uint16_t multiplyK() const { return k; }
    uint16_t multiplyL() const { return l; }

private:
    struct Flags { bool s0 = false, s1 = false, z = false, c = false, ov0 = false, ov1 = false; };
    enum : uint16_t { RQM = 0x8000, DRS = 0x1000, DRC = 0x0400 };

    Model kind;
    std::vector<uint32_t> program;
    std::vector<uint16_t> data_rom;
    std::vector<uint8_t> own_ram;
    uint8_t* ram = nullptr;
    uint16_t ram_mask = 0;
    uint16_t pc_mask, dp_mask, rp_mask;
    int stack_size;

    uint16_t pc = 0, rp = 0, dp = 0;
    std::array<uint16_t, 8> stack{};
    uint16_t a = 0, b = 0, tr = 0, trb = 0, k = 0, l = 0, m = 0, n = 0;
    Flags fa, fb;
    uint16_t sr = 0, dr = 0, si = 0, so = 0;
    int64_t budget = 0;
    int64_t clock_hz = 7600000;

    void step();
    void alu(uint32_t op);
    void jump(uint32_t op);
    void writeDst(int dst, uint16_t value);
    uint16_t readSrc(int src);
    void push(uint16_t v);
    uint16_t pop();
    uint16_t ramWord(uint16_t i) const { i &= ram_mask; return (uint16_t)(ram[i * 2] | ram[i * 2 + 1] << 8); }
    void setRamWord(uint16_t i, uint16_t v) { i &= ram_mask; ram[i * 2] = (uint8_t)v; ram[i * 2 + 1] = (uint8_t)(v >> 8); }
};

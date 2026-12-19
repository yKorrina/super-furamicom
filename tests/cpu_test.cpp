#include "../src/cpu.hpp"

#include <array>
#include <cstdio>

namespace {

class TestBus : public CPUBus {
public:
    std::array<uint8_t, 0x10000> mem{};
    uint8_t read(uint32_t address) override { return mem.at(address); }
    void write(uint32_t address, uint8_t value) override { mem.at(address) = value; }
};

bool directIndirect(uint8_t opcode, bool emulation, uint16_t direct, uint16_t index,
                    uint8_t offset, uint8_t expected, const char* name) {
    TestBus bus;
    CPU cpu;
    cpu.connectBus(&bus);
    CPU::Registers r;
    r.pc = 0x8000;
    r.d = direct;
    r.x = index;
    r.e = emulation;
    cpu.setRegisters(r);

    bus.mem[0x8000] = opcode;
    bus.mem[0x8001] = offset;
    bus.mem[0x02FF] = 0x34;
    bus.mem[0x0200] = 0x12;
    bus.mem[0x0300] = 0x56;
    bus.mem[0x1234] = 0xA5;
    bus.mem[0x5634] = 0x5A;
    cpu.step();
    if (cpu.getA() == expected) return true;
    std::printf("FAIL: %s: A = %04X, expected %02X\n", name, cpu.getA(), expected);
    return false;
}

} // namespace

int main() {
    bool ok = true;
    ok &= directIndirect(0xA1, true, 0x011A, 0xEE, 0xF7, 0xA5, "(dp,X) emulation, unaligned D");
    ok &= directIndirect(0xA1, true, 0x0200, 0x10, 0xEF, 0xA5, "(dp,X) emulation, aligned D");
    ok &= directIndirect(0xA1, false, 0x011A, 0xEE, 0xF7, 0x5A, "(dp,X) native, unaligned D");
    ok &= directIndirect(0xB2, true, 0x02F0, 0, 0x0F, 0x5A, "(dp) emulation, unaligned D");
    return ok ? 0 : 1;
}

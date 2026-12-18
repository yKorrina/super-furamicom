// Sony SPC700 core (the sound CPU inside the S-SMP).
//
// Every bus access and every internal cycle goes through SPC700Bus, so the
// owner can keep timers and the DSP in step with the CPU one cycle at a time.

#pragma once

#include <cstdint>

class State;

class SPC700Bus {
public:
    virtual ~SPC700Bus() = default;
    virtual uint8_t read(uint16_t address) = 0;
    virtual void write(uint16_t address, uint8_t value) = 0;
    virtual void idle() = 0;
};

class SPC700 {
public:
    struct Registers {
        uint16_t pc = 0xFFC0;
        uint8_t a = 0, x = 0, y = 0;
        uint8_t sp = 0xEF;
        uint8_t psw = 0x02;
    };

    void connectBus(SPC700Bus* b) { bus = b; }
    void reset();
    void serialize(State& s);

    // Runs one instruction and returns the number of SMP cycles it took.
    int step();

    const Registers& getRegisters() const { return r; }
    void setRegisters(const Registers& value) { r = value; }
    bool isStopped() const { return stopped; }
    uint8_t getLastOpcode() const { return last_opcode; }
    uint16_t getLastPC() const { return last_pc; }

    static const char* mnemonic(uint8_t opcode);

private:
    enum : uint8_t { C = 0x01, Z = 0x02, I = 0x04, H = 0x08, B = 0x10, P = 0x20, V = 0x40, N = 0x80 };

    SPC700Bus* bus = nullptr;
    Registers r;
    bool stopped = false;
    int cycles = 0;
    uint8_t last_opcode = 0;
    uint16_t last_pc = 0;

    uint8_t rd(uint16_t a) { ++cycles; return bus->read(a); }
    void wr(uint16_t a, uint8_t v) { ++cycles; bus->write(a, v); }
    void idle() { ++cycles; bus->idle(); }
    uint8_t fetch() { return rd(r.pc++); }
    uint16_t fetchWord() { uint8_t lo = fetch(); return (uint16_t)(lo | (fetch() << 8)); }

    uint16_t page(uint8_t offset) const { return (uint16_t)(((r.psw & P) ? 0x100 : 0) | offset); }
    uint8_t rdDP(uint8_t o) { return rd(page(o)); }
    void wrDP(uint8_t o, uint8_t v) { wr(page(o), v); }
    uint16_t rdDPWord(uint8_t o) { uint8_t lo = rdDP(o); return (uint16_t)(lo | (rdDP((uint8_t)(o + 1)) << 8)); }

    void push(uint8_t v) { wr((uint16_t)(0x100 | r.sp), v); --r.sp; }
    uint8_t pull() { ++r.sp; return rd((uint16_t)(0x100 | r.sp)); }

    void flag(uint8_t mask, bool on) { r.psw = on ? (r.psw | mask) : (r.psw & ~mask); }
    uint8_t nz(uint8_t v) { flag(N, v & 0x80); flag(Z, v == 0); return v; }
    void nz16(uint16_t v) { flag(N, v & 0x8000); flag(Z, v == 0); }

    // ALU group shared by the eight "row" operations (OR AND EOR CMP ADC SBC).
    uint8_t alu(int op, uint8_t lhs, uint8_t rhs);
    uint8_t add(uint8_t lhs, uint8_t rhs);
    uint8_t shift(int kind, uint8_t v);

    // Operand fetch helpers for the A-register ALU rows.
    uint16_t addrDirectX() { uint8_t o = fetch(); idle(); return page((uint8_t)(o + r.x)); }
    uint16_t addrAbsIndexed(uint8_t index) { uint16_t a = fetchWord(); idle(); return (uint16_t)(a + index); }
    uint16_t addrIndirectX() { uint8_t o = fetch(); idle(); uint8_t p = (uint8_t)(o + r.x); return rdDPWord(p); }
    uint16_t addrIndirectY() { uint8_t o = fetch(); uint16_t base = rdDPWord(o); idle(); return (uint16_t)(base + r.y); }

    void branch(bool take);
    void call(uint16_t target);
    void execute(uint8_t op);
};

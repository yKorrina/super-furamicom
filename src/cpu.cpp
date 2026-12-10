// 65C816 core.
//
// Every bus access is charged through CPUBus::accessClocks() and every
// internal cycle through io_clocks, so step() returns real master-clock time
// instead of a per-opcode guess.

#include "cpu.hpp"

#include <cstdio>

namespace {
enum : uint8_t {
    kFlagC = 0x01,
    kFlagZ = 0x02,
    kFlagI = 0x04,
    kFlagD = 0x08,
    kFlagX = 0x10,
    kFlagM = 0x20,
    kFlagV = 0x40,
    kFlagN = 0x80,
};

const char* const kMnemonics[256] = {
    "BRK","ORA","COP","ORA","TSB","ORA","ASL","ORA","PHP","ORA","ASL","PHD","TSB","ORA","ASL","ORA",
    "BPL","ORA","ORA","ORA","TRB","ORA","ASL","ORA","CLC","ORA","INC","TCS","TRB","ORA","ASL","ORA",
    "JSR","AND","JSL","AND","BIT","AND","ROL","AND","PLP","AND","ROL","PLD","BIT","AND","ROL","AND",
    "BMI","AND","AND","AND","BIT","AND","ROL","AND","SEC","AND","DEC","TSC","BIT","AND","ROL","AND",
    "RTI","EOR","WDM","EOR","MVP","EOR","LSR","EOR","PHA","EOR","LSR","PHK","JMP","EOR","LSR","EOR",
    "BVC","EOR","EOR","EOR","MVN","EOR","LSR","EOR","CLI","EOR","PHY","TCD","JML","EOR","LSR","EOR",
    "RTS","ADC","PER","ADC","STZ","ADC","ROR","ADC","PLA","ADC","ROR","RTL","JMP","ADC","ROR","ADC",
    "BVS","ADC","ADC","ADC","STZ","ADC","ROR","ADC","SEI","ADC","PLY","TDC","JMP","ADC","ROR","ADC",
    "BRA","STA","BRL","STA","STY","STA","STX","STA","DEY","BIT","TXA","PHB","STY","STA","STX","STA",
    "BCC","STA","STA","STA","STY","STA","STX","STA","TYA","STA","TXS","TXY","STZ","STA","STZ","STA",
    "LDY","LDA","LDX","LDA","LDY","LDA","LDX","LDA","TAY","LDA","TAX","PLB","LDY","LDA","LDX","LDA",
    "BCS","LDA","LDA","LDA","LDY","LDA","LDX","LDA","CLV","LDA","TSX","TYX","LDY","LDA","LDX","LDA",
    "CPY","CMP","REP","CMP","CPY","CMP","DEC","CMP","INY","CMP","DEX","WAI","CPY","CMP","DEC","CMP",
    "BNE","CMP","CMP","CMP","PEI","CMP","DEC","CMP","CLD","CMP","PHX","STP","JML","CMP","DEC","CMP",
    "CPX","SBC","SEP","SBC","CPX","SBC","INC","SBC","INX","SBC","NOP","XBA","CPX","SBC","INC","SBC",
    "BEQ","SBC","SBC","SBC","PEA","SBC","INC","SBC","SED","SBC","PLX","XCE","JSR","SBC","INC","SBC",
};
}

const char* CPU::mnemonic(uint8_t opcode) { return kMnemonics[opcode]; }

CPU::CPU() = default;

CPU::~CPU() {
    if (log_file.is_open()) log_file.close();
}

void CPU::enableTrace(const std::string& path, uint64_t max_lines) {
    log_file.open(path);
    max_trace_lines = max_lines;
    trace_enabled = log_file.is_open();
    if (trace_enabled) {
        log_file << "# Super Furamicom CPU trace\n";
        log_file << "# count | PB:PC | op | mnemonic | registers\n";
    }
}

CPU::Registers CPU::getRegisters() const {
    Registers r;
    r.a = A; r.x = X; r.y = Y; r.s = S; r.d = D; r.pc = PC;
    r.pb = PB; r.db = DB; r.p = P; r.e = E;
    return r;
}

void CPU::setRegisters(const Registers& r) {
    A = r.a; X = r.x; Y = r.y; S = r.s; D = r.d; PC = r.pc;
    PB = r.pb; DB = r.db; P = r.p; E = r.e;
    if (E) {
        S = 0x0100 | (S & 0xFF);
        P |= kFlagM | kFlagX;
    }
    if (x8()) {
        X &= 0xFF;
        Y &= 0xFF;
    }
}

void CPU::reset() {
    E = true;
    P = 0x34;
    D = 0;
    DB = 0;
    PB = 0;
    S = 0x0100 | (S & 0xFF);
    X &= 0xFF;
    Y &= 0xFF;
    nmi_pending = false;
    waiting = false;
    stopped = false;
    last_opcode = 0;
    history_pos = 0;
    history_filled = false;
    pc_history.fill(0);
    a_history.fill(0);
    x_history.fill(0);
    y_history.fill(0);
    clocks = 0;
    const uint8_t lo = bus ? bus->readVector(0x00FFFC) : 0;
    const uint8_t hi = bus ? bus->readVector(0x00FFFD) : 0;
    PC = (uint16_t)(lo | (hi << 8));
    if (trace_enabled) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "# RESET -> $%04X\n", PC);
        log_file << buf;
    }
}

// --------------------------------------------------------------------------
// Bus and stack helpers
// --------------------------------------------------------------------------

uint8_t CPU::rd(uint32_t address) {
    address &= 0xFFFFFF;
    clocks += bus->accessClocks(address);
    return bus->read(address);
}

void CPU::wr(uint32_t address, uint8_t value) {
    address &= 0xFFFFFF;
    clocks += bus->accessClocks(address);
    bus->write(address, value);
}

uint8_t CPU::fetch() {
    const uint8_t v = rd(((uint32_t)PB << 16) | PC);
    PC++;
    return v;
}

uint16_t CPU::fetch16() {
    const uint8_t lo = fetch();
    return (uint16_t)(lo | (fetch() << 8));
}

void CPU::push(uint8_t v) {
    wr(S, v);
    S = E ? (uint16_t)(0x0100 | (uint8_t)(S - 1)) : (uint16_t)(S - 1);
}

uint8_t CPU::pull() {
    S = E ? (uint16_t)(0x0100 | (uint8_t)(S + 1)) : (uint16_t)(S + 1);
    return rd(S);
}

void CPU::pushN(uint8_t v) {
    wr(S, v);
    S--;
}

uint8_t CPU::pullN() {
    S++;
    return rd(S);
}

void CPU::clampStack() {
    if (E) S = 0x0100 | (S & 0xFF);
}

// In emulation mode with the low byte of D clear, direct page accesses keep
// the old 6502 behaviour and wrap inside the page.
uint16_t CPU::dpIndexed(uint8_t offset, uint16_t index) const {
    if (E && (D & 0xFF) == 0) return (uint16_t)((D & 0xFF00) | (uint8_t)(offset + index));
    return (uint16_t)(D + offset + index);
}

uint16_t CPU::dpNext(uint16_t address) const {
    if (E && (D & 0xFF) == 0) return (uint16_t)((address & 0xFF00) | (uint8_t)(address + 1));
    return (uint16_t)(address + 1);
}

// --------------------------------------------------------------------------
// Addressing modes
// --------------------------------------------------------------------------

void CPU::amImmediate(bool wide) {
    ea = ((uint32_t)PB << 16) | PC;
    wrap_bank = true;
    PC += wide ? 2 : 1;
}

void CPU::amDirect() {
    const uint8_t off = fetch();
    dpPenalty();
    ea = (uint16_t)(D + off);
    wrap_bank = true;
}

void CPU::amDirectX() {
    const uint8_t off = fetch();
    dpPenalty();
    idle();
    ea = dpIndexed(off, X);
    wrap_bank = true;
}

void CPU::amDirectY() {
    const uint8_t off = fetch();
    dpPenalty();
    idle();
    ea = dpIndexed(off, Y);
    wrap_bank = true;
}

void CPU::amDirectIndirect() {
    const uint8_t off = fetch();
    dpPenalty();
    const uint16_t ptr = dpIndexed(off, 0);
    const uint8_t lo = rd(ptr);
    const uint8_t hi = rd(dpNext(ptr));
    ea = ((uint32_t)DB << 16) | (uint16_t)(lo | (hi << 8));
    wrap_bank = false;
}

void CPU::amDirectIndirectX() {
    const uint8_t off = fetch();
    dpPenalty();
    idle();
    const uint16_t ptr = dpIndexed(off, X);
    const uint8_t lo = rd(ptr);
    const uint8_t hi = rd(dpNext(ptr));
    ea = ((uint32_t)DB << 16) | (uint16_t)(lo | (hi << 8));
    wrap_bank = false;
}

void CPU::amDirectIndirectY(bool always_penalty) {
    const uint8_t off = fetch();
    dpPenalty();
    const uint16_t ptr = dpIndexed(off, 0);
    const uint8_t lo = rd(ptr);
    const uint8_t hi = rd(dpNext(ptr));
    const uint16_t base = (uint16_t)(lo | (hi << 8));
    if (always_penalty || !x8() || ((base + Y) & 0xFF00) != (base & 0xFF00)) idle();
    ea = ((((uint32_t)DB << 16) | base) + Y) & 0xFFFFFF;
    wrap_bank = false;
}

void CPU::amDirectIndirectLong() {
    const uint8_t off = fetch();
    dpPenalty();
    const uint16_t ptr = (uint16_t)(D + off);
    const uint8_t lo = rd(ptr);
    const uint8_t hi = rd((uint16_t)(ptr + 1));
    const uint8_t bank = rd((uint16_t)(ptr + 2));
    ea = ((uint32_t)bank << 16) | (uint16_t)(lo | (hi << 8));
    wrap_bank = false;
}

void CPU::amDirectIndirectLongY() {
    amDirectIndirectLong();
    ea = (ea + Y) & 0xFFFFFF;
}

void CPU::amAbsolute() {
    ea = ((uint32_t)DB << 16) | fetch16();
    wrap_bank = false;
}

void CPU::amAbsoluteX(bool always_penalty) {
    const uint16_t base = fetch16();
    if (always_penalty || !x8() || ((base + X) & 0xFF00) != (base & 0xFF00)) idle();
    ea = ((((uint32_t)DB << 16) | base) + X) & 0xFFFFFF;
    wrap_bank = false;
}

void CPU::amAbsoluteY(bool always_penalty) {
    const uint16_t base = fetch16();
    if (always_penalty || !x8() || ((base + Y) & 0xFF00) != (base & 0xFF00)) idle();
    ea = ((((uint32_t)DB << 16) | base) + Y) & 0xFFFFFF;
    wrap_bank = false;
}

void CPU::amLong() {
    const uint16_t lo = fetch16();
    ea = ((uint32_t)fetch() << 16) | lo;
    wrap_bank = false;
}

void CPU::amLongX() {
    amLong();
    ea = (ea + X) & 0xFFFFFF;
}

void CPU::amStack() {
    const uint8_t off = fetch();
    idle();
    ea = (uint16_t)(S + off);
    wrap_bank = true;
}

void CPU::amStackIndirectY() {
    const uint8_t off = fetch();
    idle();
    const uint16_t ptr = (uint16_t)(S + off);
    const uint8_t lo = rd(ptr);
    const uint8_t hi = rd((uint16_t)(ptr + 1));
    idle();
    ea = ((((uint32_t)DB << 16) | (uint16_t)(lo | (hi << 8))) + Y) & 0xFFFFFF;
    wrap_bank = false;
}

static uint32_t nextOperandByte(uint32_t address, bool wrap_bank) {
    if (wrap_bank) return (address & 0xFF0000) | ((address + 1) & 0xFFFF);
    return (address + 1) & 0xFFFFFF;
}

uint16_t CPU::load(bool wide) {
    const uint8_t lo = rd(ea);
    if (!wide) return lo;
    return (uint16_t)(lo | (rd(nextOperandByte(ea, wrap_bank)) << 8));
}

void CPU::store(uint16_t value, bool wide) {
    wr(ea, (uint8_t)value);
    if (wide) wr(nextOperandByte(ea, wrap_bank), (uint8_t)(value >> 8));
}

// Read-modify-write instructions put the high byte on the bus first.
void CPU::storeRMW(uint16_t value, bool wide) {
    if (wide) wr(nextOperandByte(ea, wrap_bank), (uint8_t)(value >> 8));
    wr(ea, (uint8_t)value);
}

// --------------------------------------------------------------------------
// ALU
// --------------------------------------------------------------------------

void CPU::setNZ(uint16_t value, bool wide) {
    P &= (uint8_t)~(kFlagN | kFlagZ);
    if (wide) {
        if (value == 0) P |= kFlagZ;
        if (value & 0x8000) P |= kFlagN;
    } else {
        if ((value & 0xFF) == 0) P |= kFlagZ;
        if (value & 0x80) P |= kFlagN;
    }
}

void CPU::setA(uint16_t value) {
    if (m8()) A = (uint16_t)((A & 0xFF00) | (value & 0xFF));
    else A = value;
}

// Binary and BCD addition share one loop: the BCD path walks the operand a
// nibble at a time, fixing up each digit before carrying into the next. The
// overflow flag is sampled before the top digit gets its decimal fix-up,
// which is what the real chip reports.
uint16_t CPU::addWithCarry(uint16_t lhs, uint16_t rhs, bool wide) {
    const int digits = wide ? 4 : 2;
    const uint32_t mask = wide ? 0xFFFF : 0xFF;
    const uint32_t sign = wide ? 0x8000 : 0x80;
    lhs &= mask;
    rhs &= mask;
    int carry = (P & kFlagC) ? 1 : 0;
    int32_t sum;
    bool overflow;

    if (!(P & kFlagD)) {
        sum = (int32_t)(lhs + rhs + carry);
        overflow = ((~(lhs ^ rhs)) & (lhs ^ (uint32_t)sum) & sign) != 0;
        carry = sum > (int32_t)mask;
    } else {
        sum = 0;
        overflow = false;
        for (int digit = 0; digit < digits; digit++) {
            const int32_t unit = 1 << (digit * 4);
            const int32_t nibble = 0xF * unit;
            sum = (int32_t)(lhs & nibble) + (int32_t)(rhs & nibble) + (carry ? unit : 0) + (sum & (unit - 1));
            if (digit == digits - 1) {
                overflow = ((~(lhs ^ rhs)) & (lhs ^ (uint32_t)sum) & sign) != 0;
            }
            if (sum >= 0xA * unit) sum += 6 * unit;
            carry = sum >= 0x10 * unit;
        }
    }

    P &= (uint8_t)~(kFlagC | kFlagV);
    if (carry) P |= kFlagC;
    if (overflow) P |= kFlagV;
    const uint16_t result = (uint16_t)(sum & mask);
    setNZ(result, wide);
    return result;
}

uint16_t CPU::subtractWithBorrow(uint16_t lhs, uint16_t rhs, bool wide) {
    const uint32_t mask = wide ? 0xFFFF : 0xFF;
    if (!(P & kFlagD)) {
        return addWithCarry(lhs, (uint16_t)(~rhs & mask), wide);
    }

    const int digits = wide ? 4 : 2;
    const uint32_t sign = wide ? 0x8000 : 0x80;
    lhs &= mask;
    const uint32_t inv = ~rhs & mask;
    int carry = (P & kFlagC) ? 1 : 0;
    int32_t sum = 0;
    bool overflow = false;
    for (int digit = 0; digit < digits; digit++) {
        const int32_t unit = 1 << (digit * 4);
        const int32_t nibble = 0xF * unit;
        sum = (int32_t)(lhs & nibble) + (int32_t)(inv & nibble) + (carry ? unit : 0) + (sum & (unit - 1));
        if (digit == digits - 1) {
            overflow = ((~(lhs ^ inv)) & (lhs ^ (uint32_t)sum) & sign) != 0;
        }
        if (sum < 0x10 * unit) sum -= 6 * unit;
        carry = sum >= 0x10 * unit;
    }

    P &= (uint8_t)~(kFlagC | kFlagV);
    if (carry) P |= kFlagC;
    if (overflow) P |= kFlagV;
    const uint16_t result = (uint16_t)(sum & mask);
    setNZ(result, wide);
    return result;
}

void CPU::compare(uint16_t reg, uint16_t value, bool wide) {
    const uint32_t mask = wide ? 0xFFFF : 0xFF;
    reg &= mask;
    value &= mask;
    P &= (uint8_t)~kFlagC;
    if (reg >= value) P |= kFlagC;
    setNZ((uint16_t)((reg - value) & mask), wide);
}

void CPU::setIndexWidthFromFlags() {
    if (E) P |= kFlagM | kFlagX;
    if (x8()) {
        X &= 0xFF;
        Y &= 0xFF;
    }
}

// --------------------------------------------------------------------------
// Control flow
// --------------------------------------------------------------------------

void CPU::branch(bool take) {
    const int8_t rel = (int8_t)fetch();
    if (!take) return;
    idle();
    const uint16_t target = (uint16_t)(PC + rel);
    if (E && (target & 0xFF00) != (PC & 0xFF00)) idle();
    PC = target;
}

void CPU::interrupt(uint16_t native_vector, uint16_t emulation_vector, bool software) {
    if (!software) {
        rd(((uint32_t)PB << 16) | PC);
        idle();
    }
    if (!E) push(PB);
    push((uint8_t)(PC >> 8));
    push((uint8_t)PC);
    uint8_t flags = P;
    if (E) flags = software ? (uint8_t)(P | 0x10) : (uint8_t)(P & ~0x10);
    push(flags);
    P |= kFlagI;
    P &= (uint8_t)~kFlagD;
    PB = 0;
    const uint16_t vector = E ? emulation_vector : native_vector;
    clocks += bus->accessClocks(vector);
    const uint8_t lo = bus->readVector(vector);
    clocks += bus->accessClocks((uint16_t)(vector + 1));
    const uint8_t hi = bus->readVector((uint16_t)(vector + 1));
    PC = (uint16_t)(lo | (hi << 8));
}

void CPU::recordHistory(uint32_t pc_full, uint8_t opcode) {
    last_opcode = opcode;
    pc_history[history_pos] = pc_full;
    a_history[history_pos] = A;
    x_history[history_pos] = X;
    y_history[history_pos] = Y;
    history_pos = (history_pos + 1) % kDebugHistory;
    if (history_pos == 0) history_filled = true;

    if (trace_enabled && instruction_count < max_trace_lines) {
        char buf[160];
        std::snprintf(buf, sizeof(buf),
            "%llu | %02X:%04X | %02X | %-4s | A:%04X X:%04X Y:%04X SP:%04X P:%02X D:%04X DB:%02X E:%d",
            (unsigned long long)instruction_count, PB, PC, opcode, kMnemonics[opcode],
            A, X, Y, S, P, D, DB, E ? 1 : 0);
        log_file << buf << "\n";
        if (instruction_count + 1 == max_trace_lines) {
            log_file << "# trace limit reached\n";
            log_file.flush();
        }
    }
    instruction_count++;
}

int CPU::step() {
    clocks = 0;
    if (!bus) return 6;
    if (stopped) return io_clocks;

    if (waiting) {
        if (!nmi_pending && !irq_line) return io_clocks;
        waiting = false;
        idle();
    }

    if (nmi_pending) {
        nmi_pending = false;
        interrupt(0xFFEA, 0xFFFA, false);
        return clocks;
    }
    if (irq_line && !(P & kFlagI)) {
        interrupt(0xFFEE, 0xFFFE, false);
        return clocks;
    }

    const uint32_t pc_full = ((uint32_t)PB << 16) | PC;
    const uint8_t opcode = fetch();
    recordHistory(pc_full, opcode);
    execute(opcode);
    return clocks;
}

// --------------------------------------------------------------------------
// Instruction decoder
// --------------------------------------------------------------------------

void CPU::execute(uint8_t op) {
    // The eight accumulator ALU instructions share one operand layout:
    // the low five bits of the opcode pick the addressing mode and the top
    // three bits pick the operation. Opcodes ending in B are unrelated.
    const bool alu_group = ((op & 0x01) && (op & 0x0F) != 0x0B) || (op & 0x1F) == 0x12;
    if (alu_group && op != 0x89) {
        const int kind = op >> 5;           // 0 ORA 1 AND 2 EOR 3 ADC 4 STA 5 LDA 6 CMP 7 SBC
        const bool is_store = kind == 4;
        const bool wide = !m8();
        switch (op & 0x1F) {
        case 0x01: amDirectIndirectX(); break;
        case 0x03: amStack(); break;
        case 0x05: amDirect(); break;
        case 0x07: amDirectIndirectLong(); break;
        case 0x09: amImmediate(wide); break;
        case 0x0D: amAbsolute(); break;
        case 0x0F: amLong(); break;
        case 0x11: amDirectIndirectY(is_store); break;
        case 0x12: amDirectIndirect(); break;
        case 0x13: amStackIndirectY(); break;
        case 0x15: amDirectX(); break;
        case 0x17: amDirectIndirectLongY(); break;
        case 0x19: amAbsoluteY(is_store); break;
        case 0x1D: amAbsoluteX(is_store); break;
        case 0x1F: amLongX(); break;
        default: break;
        }
        if (is_store) {
            store(A, wide);
            return;
        }
        const uint16_t value = load(wide);
        switch (kind) {
        case 0: setA(A | value); setNZ(getAccumulator(), wide); break;
        case 1: setA(A & value); setNZ(getAccumulator(), wide); break;
        case 2: setA(A ^ value); setNZ(getAccumulator(), wide); break;
        case 3: setA(addWithCarry(A, value, wide)); break;
        case 5: setA(value); setNZ(value, wide); break;
        case 6: compare(A, value, wide); break;
        case 7: setA(subtractWithBorrow(A, value, wide)); break;
        default: break;
        }
        return;
    }

    // Read-modify-write on memory. `fn` returns the new value.
    auto rmw = [this](auto fn) {
        const bool wide = !m8();
        const uint16_t value = load(wide);
        idle();
        storeRMW(fn(value, wide), wide);
    };
    auto shiftLeft = [this](uint16_t v, bool wide, bool rotate) -> uint16_t {
        const uint16_t msb = wide ? 0x8000 : 0x80;
        const bool carry_in = (P & kFlagC) != 0;
        P = (uint8_t)((P & ~kFlagC) | ((v & msb) ? kFlagC : 0));
        uint16_t r = (uint16_t)((v << 1) | (rotate && carry_in ? 1 : 0));
        if (!wide) r &= 0xFF;
        setNZ(r, wide);
        return r;
    };
    auto shiftRight = [this](uint16_t v, bool wide, bool rotate) -> uint16_t {
        const uint16_t msb = wide ? 0x8000 : 0x80;
        const bool carry_in = (P & kFlagC) != 0;
        P = (uint8_t)((P & ~kFlagC) | ((v & 1) ? kFlagC : 0));
        uint16_t r = (uint16_t)(v >> 1);
        if (rotate && carry_in) r |= msb;
        setNZ(r, wide);
        return r;
    };
    auto accumulatorOp = [this](auto fn) {
        idle();
        const bool wide = !m8();
        setA(fn(getAccumulator(), wide));
    };
    auto loadIndex = [this](uint16_t& reg) {
        const bool wide = !x8();
        reg = load(wide);
        setNZ(reg, wide);
    };
    auto bitTest = [this](bool immediate) {
        const bool wide = !m8();
        const uint16_t v = load(wide);
        P &= (uint8_t)~kFlagZ;
        if ((v & getAccumulator()) == 0) P |= kFlagZ;
        if (!immediate) {
            P &= (uint8_t)~(kFlagN | kFlagV);
            const uint16_t n = wide ? 0x8000 : 0x80;
            const uint16_t vbit = wide ? 0x4000 : 0x40;
            if (v & n) P |= kFlagN;
            if (v & vbit) P |= kFlagV;
        }
    };
    auto testAndSet = [this](bool set) {
        const bool wide = !m8();
        const uint16_t v = load(wide);
        idle();
        P &= (uint8_t)~kFlagZ;
        if ((v & getAccumulator()) == 0) P |= kFlagZ;
        storeRMW(set ? (uint16_t)(v | A) : (uint16_t)(v & ~A), wide);
    };
    auto incReg = [this](uint16_t& reg, int delta) {
        idle();
        const bool wide = !x8();
        reg = (uint16_t)(reg + delta);
        if (!wide) reg &= 0xFF;
        setNZ(reg, wide);
    };
    auto transferToIndex = [this](uint16_t& dst, uint16_t src) {
        idle();
        const bool wide = !x8();
        dst = wide ? src : (uint16_t)(src & 0xFF);
        setNZ(dst, wide);
    };
    auto pushReg = [this](uint16_t value, bool wide) {
        idle();
        if (wide) push((uint8_t)(value >> 8));
        push((uint8_t)value);
    };
    auto pullReg = [this](bool wide) -> uint16_t {
        idle();
        idle();
        uint16_t v = pull();
        if (wide) v |= (uint16_t)(pull() << 8);
        setNZ(v, wide);
        return v;
    };
    auto setFlag = [this](uint8_t flag, bool on) {
        idle();
        if (on) P |= flag; else P &= (uint8_t)~flag;
    };
    auto blockMove = [this](int dir) {
        const uint8_t dst = fetch();
        const uint8_t src = fetch();
        DB = dst;
        const uint8_t v = rd(((uint32_t)src << 16) | X);
        wr(((uint32_t)dst << 16) | Y, v);
        idle();
        idle();
        X = (uint16_t)(X + dir);
        Y = (uint16_t)(Y + dir);
        if (x8()) {
            X &= 0xFF;
            Y &= 0xFF;
        }
        A--;
        if (A != 0xFFFF) PC -= 3;
    };

    switch (op) {
    // ---- interrupts / misc ------------------------------------------------
    case 0x00: fetch(); interrupt(0xFFE6, 0xFFFE, true); break;   // BRK
    case 0x02: fetch(); interrupt(0xFFE4, 0xFFF4, true); break;   // COP
    case 0x42: fetch(); break;                                    // WDM
    case 0xEA: idle(); break;                                     // NOP
    case 0xCB: idle(); idle(); waiting = true; break;             // WAI
    case 0xDB:                                                    // STP
        idle(); idle();
        stopped = true;
        if (trace_enabled) log_file << "# CPU STOPPED (STP)\n";
        break;

    // ---- shifts / rotates --------------------------------------------------
    case 0x0A: accumulatorOp([&](uint16_t v, bool w) { return shiftLeft(v, w, false); }); break;
    case 0x2A: accumulatorOp([&](uint16_t v, bool w) { return shiftLeft(v, w, true); }); break;
    case 0x4A: accumulatorOp([&](uint16_t v, bool w) { return shiftRight(v, w, false); }); break;
    case 0x6A: accumulatorOp([&](uint16_t v, bool w) { return shiftRight(v, w, true); }); break;
    case 0x06: amDirect();        rmw([&](uint16_t v, bool w) { return shiftLeft(v, w, false); }); break;
    case 0x0E: amAbsolute();      rmw([&](uint16_t v, bool w) { return shiftLeft(v, w, false); }); break;
    case 0x16: amDirectX();       rmw([&](uint16_t v, bool w) { return shiftLeft(v, w, false); }); break;
    case 0x1E: amAbsoluteX(true); rmw([&](uint16_t v, bool w) { return shiftLeft(v, w, false); }); break;
    case 0x26: amDirect();        rmw([&](uint16_t v, bool w) { return shiftLeft(v, w, true); }); break;
    case 0x2E: amAbsolute();      rmw([&](uint16_t v, bool w) { return shiftLeft(v, w, true); }); break;
    case 0x36: amDirectX();       rmw([&](uint16_t v, bool w) { return shiftLeft(v, w, true); }); break;
    case 0x3E: amAbsoluteX(true); rmw([&](uint16_t v, bool w) { return shiftLeft(v, w, true); }); break;
    case 0x46: amDirect();        rmw([&](uint16_t v, bool w) { return shiftRight(v, w, false); }); break;
    case 0x4E: amAbsolute();      rmw([&](uint16_t v, bool w) { return shiftRight(v, w, false); }); break;
    case 0x56: amDirectX();       rmw([&](uint16_t v, bool w) { return shiftRight(v, w, false); }); break;
    case 0x5E: amAbsoluteX(true); rmw([&](uint16_t v, bool w) { return shiftRight(v, w, false); }); break;
    case 0x66: amDirect();        rmw([&](uint16_t v, bool w) { return shiftRight(v, w, true); }); break;
    case 0x6E: amAbsolute();      rmw([&](uint16_t v, bool w) { return shiftRight(v, w, true); }); break;
    case 0x76: amDirectX();       rmw([&](uint16_t v, bool w) { return shiftRight(v, w, true); }); break;
    case 0x7E: amAbsoluteX(true); rmw([&](uint16_t v, bool w) { return shiftRight(v, w, true); }); break;

    // ---- increment / decrement --------------------------------------------
    case 0x1A: accumulatorOp([&](uint16_t v, bool w) { uint16_t r = (uint16_t)(v + 1); if (!w) r &= 0xFF; setNZ(r, w); return r; }); break;
    case 0x3A: accumulatorOp([&](uint16_t v, bool w) { uint16_t r = (uint16_t)(v - 1); if (!w) r &= 0xFF; setNZ(r, w); return r; }); break;
    case 0xE6: amDirect();        rmw([&](uint16_t v, bool w) { uint16_t r = (uint16_t)(v + 1); if (!w) r &= 0xFF; setNZ(r, w); return r; }); break;
    case 0xEE: amAbsolute();      rmw([&](uint16_t v, bool w) { uint16_t r = (uint16_t)(v + 1); if (!w) r &= 0xFF; setNZ(r, w); return r; }); break;
    case 0xF6: amDirectX();       rmw([&](uint16_t v, bool w) { uint16_t r = (uint16_t)(v + 1); if (!w) r &= 0xFF; setNZ(r, w); return r; }); break;
    case 0xFE: amAbsoluteX(true); rmw([&](uint16_t v, bool w) { uint16_t r = (uint16_t)(v + 1); if (!w) r &= 0xFF; setNZ(r, w); return r; }); break;
    case 0xC6: amDirect();        rmw([&](uint16_t v, bool w) { uint16_t r = (uint16_t)(v - 1); if (!w) r &= 0xFF; setNZ(r, w); return r; }); break;
    case 0xCE: amAbsolute();      rmw([&](uint16_t v, bool w) { uint16_t r = (uint16_t)(v - 1); if (!w) r &= 0xFF; setNZ(r, w); return r; }); break;
    case 0xD6: amDirectX();       rmw([&](uint16_t v, bool w) { uint16_t r = (uint16_t)(v - 1); if (!w) r &= 0xFF; setNZ(r, w); return r; }); break;
    case 0xDE: amAbsoluteX(true); rmw([&](uint16_t v, bool w) { uint16_t r = (uint16_t)(v - 1); if (!w) r &= 0xFF; setNZ(r, w); return r; }); break;
    case 0xE8: incReg(X, 1); break;    // INX
    case 0xC8: incReg(Y, 1); break;    // INY
    case 0xCA: incReg(X, -1); break;   // DEX
    case 0x88: incReg(Y, -1); break;   // DEY

    // ---- bit tests ---------------------------------------------------------
    case 0x89: amImmediate(!m8()); bitTest(true); break;
    case 0x24: amDirect();          bitTest(false); break;
    case 0x2C: amAbsolute();        bitTest(false); break;
    case 0x34: amDirectX();         bitTest(false); break;
    case 0x3C: amAbsoluteX(false);  bitTest(false); break;
    case 0x04: amDirect();   testAndSet(true); break;    // TSB
    case 0x0C: amAbsolute(); testAndSet(true); break;
    case 0x14: amDirect();   testAndSet(false); break;   // TRB
    case 0x1C: amAbsolute(); testAndSet(false); break;

    // ---- index register loads / stores / compares -------------------------
    case 0xA2: amImmediate(!x8()); loadIndex(X); break;
    case 0xA6: amDirect();         loadIndex(X); break;
    case 0xAE: amAbsolute();       loadIndex(X); break;
    case 0xB6: amDirectY();        loadIndex(X); break;
    case 0xBE: amAbsoluteY(false); loadIndex(X); break;
    case 0xA0: amImmediate(!x8()); loadIndex(Y); break;
    case 0xA4: amDirect();         loadIndex(Y); break;
    case 0xAC: amAbsolute();       loadIndex(Y); break;
    case 0xB4: amDirectX();        loadIndex(Y); break;
    case 0xBC: amAbsoluteX(false); loadIndex(Y); break;
    case 0x86: amDirect();   store(X, !x8()); break;
    case 0x8E: amAbsolute(); store(X, !x8()); break;
    case 0x96: amDirectY();  store(X, !x8()); break;
    case 0x84: amDirect();   store(Y, !x8()); break;
    case 0x8C: amAbsolute(); store(Y, !x8()); break;
    case 0x94: amDirectX();  store(Y, !x8()); break;
    case 0x64: amDirect();        store(0, !m8()); break;   // STZ
    case 0x74: amDirectX();       store(0, !m8()); break;
    case 0x9C: amAbsolute();      store(0, !m8()); break;
    case 0x9E: amAbsoluteX(true); store(0, !m8()); break;
    case 0xE0: amImmediate(!x8()); compare(X, load(!x8()), !x8()); break;
    case 0xE4: amDirect();         compare(X, load(!x8()), !x8()); break;
    case 0xEC: amAbsolute();       compare(X, load(!x8()), !x8()); break;
    case 0xC0: amImmediate(!x8()); compare(Y, load(!x8()), !x8()); break;
    case 0xC4: amDirect();         compare(Y, load(!x8()), !x8()); break;
    case 0xCC: amAbsolute();       compare(Y, load(!x8()), !x8()); break;

    // ---- branches ----------------------------------------------------------
    case 0x10: branch(!(P & kFlagN)); break;
    case 0x30: branch((P & kFlagN) != 0); break;
    case 0x50: branch(!(P & kFlagV)); break;
    case 0x70: branch((P & kFlagV) != 0); break;
    case 0x90: branch(!(P & kFlagC)); break;
    case 0xB0: branch((P & kFlagC) != 0); break;
    case 0xD0: branch(!(P & kFlagZ)); break;
    case 0xF0: branch((P & kFlagZ) != 0); break;
    case 0x80: branch(true); break;
    case 0x82: {                                       // BRL
        const uint16_t rel = fetch16();
        idle();
        PC = (uint16_t)(PC + rel);
        break;
    }

    // ---- jumps and calls ---------------------------------------------------
    case 0x4C: PC = fetch16(); break;                  // JMP abs
    case 0x5C: {                                       // JML long
        const uint16_t target = fetch16();
        PB = fetch();
        PC = target;
        break;
    }
    case 0x6C: {                                       // JMP (abs)
        const uint16_t ptr = fetch16();
        const uint8_t lo = rd(ptr);
        const uint8_t hi = rd((uint16_t)(ptr + 1));
        PC = (uint16_t)(lo | (hi << 8));
        break;
    }
    case 0x7C: {                                       // JMP (abs,X)
        const uint16_t ptr = (uint16_t)(fetch16() + X);
        idle();
        const uint8_t lo = rd(((uint32_t)PB << 16) | ptr);
        const uint8_t hi = rd(((uint32_t)PB << 16) | (uint16_t)(ptr + 1));
        PC = (uint16_t)(lo | (hi << 8));
        break;
    }
    case 0xDC: {                                       // JML [abs]
        const uint16_t ptr = fetch16();
        const uint8_t lo = rd(ptr);
        const uint8_t hi = rd((uint16_t)(ptr + 1));
        PB = rd((uint16_t)(ptr + 2));
        PC = (uint16_t)(lo | (hi << 8));
        break;
    }
    case 0x20: {                                       // JSR abs
        const uint16_t target = fetch16();
        idle();
        const uint16_t ret = (uint16_t)(PC - 1);
        push((uint8_t)(ret >> 8));
        push((uint8_t)ret);
        PC = target;
        break;
    }
    case 0x22: {                                       // JSL long
        const uint16_t target = fetch16();
        pushN(PB);
        idle();
        const uint8_t bank = fetch();
        const uint16_t ret = (uint16_t)(PC - 1);
        pushN((uint8_t)(ret >> 8));
        pushN((uint8_t)ret);
        clampStack();
        PB = bank;
        PC = target;
        break;
    }
    case 0xFC: {                                       // JSR (abs,X)
        const uint8_t lo = fetch();
        pushN((uint8_t)(PC >> 8));
        pushN((uint8_t)PC);
        const uint8_t hi = fetch();
        idle();
        const uint16_t ptr = (uint16_t)((lo | (hi << 8)) + X);
        const uint8_t tlo = rd(((uint32_t)PB << 16) | ptr);
        const uint8_t thi = rd(((uint32_t)PB << 16) | (uint16_t)(ptr + 1));
        clampStack();
        PC = (uint16_t)(tlo | (thi << 8));
        break;
    }
    case 0x60: {                                       // RTS
        idle();
        idle();
        const uint8_t lo = pull();
        const uint8_t hi = pull();
        idle();
        PC = (uint16_t)((lo | (hi << 8)) + 1);
        break;
    }
    case 0x6B: {                                       // RTL
        idle();
        idle();
        const uint8_t lo = pullN();
        const uint8_t hi = pullN();
        PB = pullN();
        clampStack();
        PC = (uint16_t)((lo | (hi << 8)) + 1);
        break;
    }
    case 0x40: {                                       // RTI
        idle();
        idle();
        P = pull();
        setIndexWidthFromFlags();
        const uint8_t lo = pull();
        const uint8_t hi = pull();
        PC = (uint16_t)(lo | (hi << 8));
        if (!E) PB = pull();
        break;
    }

    // ---- stack -------------------------------------------------------------
    case 0x48: pushReg(A, !m8()); break;               // PHA
    case 0xDA: pushReg(X, !x8()); break;               // PHX
    case 0x5A: pushReg(Y, !x8()); break;               // PHY
    case 0x08: idle(); push(P); break;                 // PHP
    case 0x8B: idle(); push(DB); break;                // PHB
    case 0x4B: idle(); push(PB); break;                // PHK
    case 0x0B:                                         // PHD
        idle();
        pushN((uint8_t)(D >> 8));
        pushN((uint8_t)D);
        clampStack();
        break;
    case 0x68: setA(pullReg(!m8())); break;            // PLA
    case 0xFA: X = pullReg(!x8()); break;              // PLX
    case 0x7A: Y = pullReg(!x8()); break;              // PLY
    case 0x28:                                         // PLP
        idle();
        idle();
        P = pull();
        setIndexWidthFromFlags();
        break;
    case 0xAB:                                         // PLB
        idle();
        idle();
        DB = pullN();
        clampStack();
        setNZ(DB, false);
        break;
    case 0x2B: {                                       // PLD
        idle();
        idle();
        const uint8_t lo = pullN();
        const uint8_t hi = pullN();
        clampStack();
        D = (uint16_t)(lo | (hi << 8));
        setNZ(D, true);
        break;
    }
    case 0xF4: {                                       // PEA
        const uint16_t v = fetch16();
        pushN((uint8_t)(v >> 8));
        pushN((uint8_t)v);
        clampStack();
        break;
    }
    case 0xD4: {                                       // PEI
        const uint8_t off = fetch();
        dpPenalty();
        const uint16_t ptr = dpIndexed(off, 0);
        const uint8_t lo = rd(ptr);
        const uint8_t hi = rd((uint16_t)(ptr + 1));     // no page wrap, even in E mode
        pushN(hi);
        pushN(lo);
        clampStack();
        break;
    }
    case 0x62: {                                       // PER
        const uint16_t rel = fetch16();
        idle();
        const uint16_t v = (uint16_t)(PC + rel);
        pushN((uint8_t)(v >> 8));
        pushN((uint8_t)v);
        clampStack();
        break;
    }

    // ---- flags -------------------------------------------------------------
    case 0x18: setFlag(kFlagC, false); break;
    case 0x38: setFlag(kFlagC, true); break;
    case 0x58: setFlag(kFlagI, false); break;
    case 0x78: setFlag(kFlagI, true); break;
    case 0xB8: setFlag(kFlagV, false); break;
    case 0xD8: setFlag(kFlagD, false); break;
    case 0xF8: setFlag(kFlagD, true); break;
    case 0xC2: {                                       // REP
        const uint8_t mask = fetch();
        idle();
        P &= (uint8_t)~mask;
        setIndexWidthFromFlags();
        break;
    }
    case 0xE2: {                                       // SEP
        const uint8_t mask = fetch();
        idle();
        P |= mask;
        setIndexWidthFromFlags();
        break;
    }
    case 0xFB: {                                       // XCE
        idle();
        const bool carry = (P & kFlagC) != 0;
        P = (uint8_t)((P & ~kFlagC) | (E ? kFlagC : 0));
        E = carry;
        if (E) {
            P |= kFlagM | kFlagX;
            S = 0x0100 | (S & 0xFF);
        }
        setIndexWidthFromFlags();
        break;
    }

    // ---- register transfers ------------------------------------------------
    case 0xAA: transferToIndex(X, A); break;           // TAX
    case 0xA8: transferToIndex(Y, A); break;           // TAY
    case 0xBA: transferToIndex(X, S); break;           // TSX
    case 0x9B: transferToIndex(Y, X); break;           // TXY
    case 0xBB: transferToIndex(X, Y); break;           // TYX
    case 0x8A: idle(); setA(X); setNZ(getAccumulator(), !m8()); break;   // TXA
    case 0x98: idle(); setA(Y); setNZ(getAccumulator(), !m8()); break;   // TYA
    case 0x9A:                                         // TXS
        idle();
        S = E ? (uint16_t)(0x0100 | (X & 0xFF)) : X;
        break;
    case 0x1B:                                         // TCS
        idle();
        S = E ? (uint16_t)(0x0100 | (A & 0xFF)) : A;
        break;
    case 0x3B: idle(); A = S; setNZ(A, true); break;   // TSC
    case 0x5B: idle(); D = A; setNZ(D, true); break;   // TCD
    case 0x7B: idle(); A = D; setNZ(A, true); break;   // TDC
    case 0xEB:                                         // XBA
        idle();
        idle();
        A = (uint16_t)((A >> 8) | (A << 8));
        setNZ(A & 0xFF, false);
        break;

    // ---- block moves -------------------------------------------------------
    case 0x44: blockMove(-1); break;                   // MVP
    case 0x54: blockMove(1); break;                    // MVN

    default:
        idle();
        break;
    }
}

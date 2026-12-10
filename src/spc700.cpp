#include "spc700.hpp"

static const char* const kMnemonics[256] = {
    "NOP","TCALL0","SET1","BBS","OR","OR","OR","OR","OR","OR","OR1","ASL","ASL","PUSH","TSET1","BRK",
    "BPL","TCALL1","CLR1","BBC","OR","OR","OR","OR","OR","OR","DECW","ASL","ASL","DEC","CMP","JMP",
    "CLRP","TCALL2","SET1","BBS","AND","AND","AND","AND","AND","AND","OR1","ROL","ROL","PUSH","CBNE","BRA",
    "BMI","TCALL3","CLR1","BBC","AND","AND","AND","AND","AND","AND","INCW","ROL","ROL","INC","CMP","CALL",
    "SETP","TCALL4","SET1","BBS","EOR","EOR","EOR","EOR","EOR","EOR","AND1","LSR","LSR","PUSH","TCLR1","PCALL",
    "BVC","TCALL5","CLR1","BBC","EOR","EOR","EOR","EOR","EOR","EOR","CMPW","LSR","LSR","MOV","CMP","JMP",
    "CLRC","TCALL6","SET1","BBS","CMP","CMP","CMP","CMP","CMP","CMP","AND1","ROR","ROR","PUSH","DBNZ","RET",
    "BVS","TCALL7","CLR1","BBC","CMP","CMP","CMP","CMP","CMP","CMP","ADDW","ROR","ROR","MOV","CMP","RETI",
    "SETC","TCALL8","SET1","BBS","ADC","ADC","ADC","ADC","ADC","ADC","EOR1","DEC","DEC","MOV","POP","MOV",
    "BCC","TCALL9","CLR1","BBC","ADC","ADC","ADC","ADC","ADC","ADC","SUBW","DEC","DEC","MOV","DIV","XCN",
    "EI","TCALL10","SET1","BBS","SBC","SBC","SBC","SBC","SBC","SBC","MOV1","INC","INC","CMP","POP","MOV",
    "BCS","TCALL11","CLR1","BBC","SBC","SBC","SBC","SBC","SBC","SBC","MOVW","INC","INC","MOV","DAS","MOV",
    "DI","TCALL12","SET1","BBS","MOV","MOV","MOV","MOV","CMP","MOV","MOV1","MOV","MOV","MOV","POP","MUL",
    "BNE","TCALL13","CLR1","BBC","MOV","MOV","MOV","MOV","MOV","MOV","MOVW","MOV","DEC","MOV","CBNE","DAA",
    "CLRV","TCALL14","SET1","BBS","MOV","MOV","MOV","MOV","MOV","MOV","NOT1","MOV","MOV","NOTC","POP","SLEEP",
    "BEQ","TCALL15","CLR1","BBC","MOV","MOV","MOV","MOV","MOV","MOV","MOV","MOV","INC","MOV","DBNZ","STOP",
};

const char* SPC700::mnemonic(uint8_t opcode) { return kMnemonics[opcode]; }

void SPC700::reset() {
    r = Registers{};
    stopped = false;
    if (bus) {
        uint8_t lo = bus->read(0xFFFE);
        r.pc = (uint16_t)(lo | (bus->read(0xFFFF) << 8));
    }
}

int SPC700::step() {
    cycles = 0;
    if (stopped) {
        idle();
        idle();
        return cycles;
    }
    last_pc = r.pc;
    last_opcode = fetch();
    execute(last_opcode);
    return cycles;
}

uint8_t SPC700::add(uint8_t lhs, uint8_t rhs) {
    const int sum = lhs + rhs + (r.psw & C);
    const uint8_t out = (uint8_t)sum;
    flag(C, sum > 0xFF);
    flag(H, ((lhs ^ rhs ^ out) & 0x10) != 0);
    flag(V, (~(lhs ^ rhs) & (lhs ^ out) & 0x80) != 0);
    return nz(out);
}

uint8_t SPC700::alu(int op, uint8_t lhs, uint8_t rhs) {
    switch (op) {
    case 0: return nz((uint8_t)(lhs | rhs));
    case 1: return nz((uint8_t)(lhs & rhs));
    case 2: return nz((uint8_t)(lhs ^ rhs));
    case 3:
        flag(C, lhs >= rhs);
        nz((uint8_t)(lhs - rhs));
        return lhs;
    case 4: return add(lhs, rhs);
    default: return add(lhs, (uint8_t)~rhs);
    }
}

// kind: 0 ASL, 1 ROL, 2 LSR, 3 ROR, 4 DEC, 5 INC
uint8_t SPC700::shift(int kind, uint8_t v) {
    const bool carry_in = r.psw & C;
    switch (kind) {
    case 0: flag(C, v & 0x80); v = (uint8_t)(v << 1); break;
    case 1: flag(C, v & 0x80); v = (uint8_t)((v << 1) | carry_in); break;
    case 2: flag(C, v & 0x01); v = (uint8_t)(v >> 1); break;
    case 3: flag(C, v & 0x01); v = (uint8_t)((v >> 1) | (carry_in ? 0x80 : 0)); break;
    case 4: --v; break;
    default: ++v; break;
    }
    return nz(v);
}

void SPC700::branch(bool take) {
    const int8_t offset = (int8_t)fetch();
    if (!take) return;
    idle();
    idle();
    r.pc = (uint16_t)(r.pc + offset);
}

void SPC700::call(uint16_t target) {
    push((uint8_t)(r.pc >> 8));
    push((uint8_t)r.pc);
    r.pc = target;
}

void SPC700::execute(uint8_t op) {
    const uint8_t lo = op & 0x0F;
    const uint8_t hi = op >> 4;

    // ---- the OR/AND/EOR/CMP/ADC/SBC block (rows 0-B, columns 4-9) ----
    if (op < 0xC0 && lo >= 4 && lo <= 9) {
        const int k = op >> 5;
        const bool odd = hi & 1;
        if (lo == 8 && odd) {                                  // op dp,#imm
            const uint8_t imm = fetch();
            const uint8_t d = fetch();
            const uint8_t res = alu(k, rdDP(d), imm);
            if (k == 3) idle(); else wrDP(d, res);
            return;
        }
        if (lo == 9) {
            if (!odd) {                                        // op dp,dp
                const uint8_t s = fetch();
                const uint8_t sv = rdDP(s);
                const uint8_t d = fetch();
                const uint8_t res = alu(k, rdDP(d), sv);
                if (k == 3) idle(); else wrDP(d, res);
            } else {                                           // op (X),(Y)
                idle();
                const uint8_t yv = rdDP(r.y);
                const uint8_t res = alu(k, rdDP(r.x), yv);
                if (k == 3) idle(); else wrDP(r.x, res);
            }
            return;
        }
        uint8_t value = 0;
        switch (lo) {
        case 4: value = odd ? rd(addrDirectX()) : rdDP(fetch()); break;
        case 5: value = odd ? rd(addrAbsIndexed(r.x)) : rd(fetchWord()); break;
        case 6: if (odd) value = rd(addrAbsIndexed(r.y)); else { idle(); value = rdDP(r.x); } break;
        case 7: value = rd(odd ? addrIndirectY() : addrIndirectX()); break;
        default: value = fetch(); break;                       // #imm
        }
        r.a = alu(k, r.a, value);
        return;
    }

    // ---- MOV A <-> memory (rows C-F, columns 4-7) ----
    if (op >= 0xC0 && lo >= 4 && lo <= 7) {
        const bool odd = hi & 1;
        uint16_t address = 0;
        switch (lo) {
        case 4: address = odd ? addrDirectX() : page(fetch()); break;
        case 5: address = odd ? addrAbsIndexed(r.x) : fetchWord(); break;
        case 6: if (odd) address = addrAbsIndexed(r.y); else { idle(); address = page(r.x); } break;
        default: address = odd ? addrIndirectY() : addrIndirectX(); break;
        }
        if (hi < 0xE) {                                        // store
            rd(address);
            wr(address, r.a);
        } else {
            r.a = nz(rd(address));
        }
        return;
    }

    // ---- columns 1-3: TCALL, SET1/CLR1, BBS/BBC ----
    if (lo == 1) {                                             // TCALL n
        idle();
        idle();
        push((uint8_t)(r.pc >> 8));
        push((uint8_t)r.pc);
        idle();
        const uint16_t vec = (uint16_t)(0xFFDE - hi * 2);
        const uint8_t l = rd(vec);
        r.pc = (uint16_t)(l | (rd((uint16_t)(vec + 1)) << 8));
        return;
    }
    if (lo == 2) {                                             // SET1 / CLR1 dp.bit
        const uint8_t d = fetch();
        const uint8_t bit = (uint8_t)(1 << (op >> 5));
        uint8_t v = rdDP(d);
        v = (hi & 1) ? (uint8_t)(v & ~bit) : (uint8_t)(v | bit);
        wrDP(d, v);
        return;
    }
    if (lo == 3) {                                             // BBS / BBC dp.bit,rel
        const uint8_t d = fetch();
        const uint8_t v = rdDP(d);
        idle();
        const bool set = v & (1 << (op >> 5));
        branch((hi & 1) ? !set : set);
        return;
    }

    // ---- branches (column 0, odd rows) ----
    if (lo == 0 && (hi & 1)) {
        bool take = false;
        switch (hi >> 1) {
        case 0: take = !(r.psw & N); break;
        case 1: take = r.psw & N; break;
        case 2: take = !(r.psw & V); break;
        case 3: take = r.psw & V; break;
        case 4: take = !(r.psw & C); break;
        case 5: take = r.psw & C; break;
        case 6: take = !(r.psw & Z); break;
        default: take = r.psw & Z; break;
        }
        branch(take);
        return;
    }

    switch (op) {
    // ---- flag and misc single-byte ops ----
    case 0x00: idle(); break;                                  // NOP
    case 0x20: idle(); flag(P, false); break;                  // CLRP
    case 0x40: idle(); flag(P, true); break;                   // SETP
    case 0x60: idle(); flag(C, false); break;                  // CLRC
    case 0x80: idle(); flag(C, true); break;                   // SETC
    case 0xA0: idle(); idle(); flag(I, true); break;           // EI
    case 0xC0: idle(); idle(); flag(I, false); break;          // DI
    case 0xE0: idle(); flag(V, false); flag(H, false); break;  // CLRV
    case 0xED: idle(); idle(); r.psw ^= C; break;              // NOTC
    case 0xEF: case 0xFF:                                      // SLEEP / STOP
        idle(); idle();
        stopped = true;
        break;

    // ---- read-modify-write on memory ----
    case 0x0B: case 0x2B: case 0x4B: case 0x6B: case 0x8B: case 0xAB: {   // dp
        const uint8_t d = fetch();
        const int kind = (op == 0x8B) ? 4 : (op == 0xAB) ? 5 : (op >> 5);
        wrDP(d, shift(kind, rdDP(d)));
        break;
    }
    case 0x1B: case 0x3B: case 0x5B: case 0x7B: case 0x9B: case 0xBB: {   // dp+X
        const uint16_t a = addrDirectX();
        const int kind = (op == 0x9B) ? 4 : (op == 0xBB) ? 5 : (op >> 5);
        wr(a, shift(kind, rd(a)));
        break;
    }
    case 0x0C: case 0x2C: case 0x4C: case 0x6C: case 0x8C: case 0xAC: {   // abs
        const uint16_t a = fetchWord();
        const int kind = (op == 0x8C) ? 4 : (op == 0xAC) ? 5 : (op >> 5);
        wr(a, shift(kind, rd(a)));
        break;
    }
    case 0x1C: idle(); r.a = shift(0, r.a); break;
    case 0x3C: idle(); r.a = shift(1, r.a); break;
    case 0x5C: idle(); r.a = shift(2, r.a); break;
    case 0x7C: idle(); r.a = shift(3, r.a); break;
    case 0x9C: idle(); r.a = shift(4, r.a); break;
    case 0xBC: idle(); r.a = shift(5, r.a); break;
    case 0x1D: idle(); r.x = shift(4, r.x); break;
    case 0x3D: idle(); r.x = shift(5, r.x); break;
    case 0xDC: idle(); r.y = shift(4, r.y); break;
    case 0xFC: idle(); r.y = shift(5, r.y); break;

    // ---- index register compares ----
    case 0xC8: alu(3, r.x, fetch()); break;
    case 0x3E: alu(3, r.x, rdDP(fetch())); break;
    case 0x1E: alu(3, r.x, rd(fetchWord())); break;
    case 0xAD: alu(3, r.y, fetch()); break;
    case 0x7E: alu(3, r.y, rdDP(fetch())); break;
    case 0x5E: alu(3, r.y, rd(fetchWord())); break;

    // ---- moves ----
    case 0xE8: r.a = nz(fetch()); break;
    case 0xCD: r.x = nz(fetch()); break;
    case 0x8D: r.y = nz(fetch()); break;
    case 0x5D: idle(); r.x = nz(r.a); break;
    case 0x7D: idle(); r.a = nz(r.x); break;
    case 0xDD: idle(); r.a = nz(r.y); break;
    case 0xFD: idle(); r.y = nz(r.a); break;
    case 0x9D: idle(); r.x = nz(r.sp); break;
    case 0xBD: idle(); r.sp = r.x; break;
    case 0xF8: r.x = nz(rdDP(fetch())); break;
    case 0xF9: { const uint8_t o = fetch(); idle(); r.x = nz(rdDP((uint8_t)(o + r.y))); break; }
    case 0xE9: r.x = nz(rd(fetchWord())); break;
    case 0xEB: r.y = nz(rdDP(fetch())); break;
    case 0xFB: r.y = nz(rd(addrDirectX())); break;
    case 0xEC: r.y = nz(rd(fetchWord())); break;
    case 0xD8: { const uint8_t d = fetch(); rdDP(d); wrDP(d, r.x); break; }
    case 0xD9: { const uint8_t o = fetch(); idle(); const uint16_t a = page((uint8_t)(o + r.y)); rd(a); wr(a, r.x); break; }
    case 0xC9: { const uint16_t a = fetchWord(); rd(a); wr(a, r.x); break; }
    case 0xCB: { const uint8_t d = fetch(); rdDP(d); wrDP(d, r.y); break; }
    case 0xDB: { const uint16_t a = addrDirectX(); rd(a); wr(a, r.y); break; }
    case 0xCC: { const uint16_t a = fetchWord(); rd(a); wr(a, r.y); break; }
    case 0xAF: idle(); idle(); wrDP(r.x++, r.a); break;        // MOV (X)+,A
    case 0xBF: idle(); r.a = nz(rdDP(r.x++)); idle(); break;   // MOV A,(X)+
    case 0xFA: {                                               // MOV dp,dp
        const uint8_t s = fetch();
        const uint8_t v = rdDP(s);
        wrDP(fetch(), v);
        break;
    }
    case 0x8F: {                                               // MOV dp,#imm
        const uint8_t imm = fetch();
        const uint8_t d = fetch();
        rdDP(d);
        wrDP(d, imm);
        break;
    }

    // ---- 16-bit ops ----
    case 0xBA: {                                               // MOVW YA,dp
        const uint8_t d = fetch();
        r.a = rdDP(d);
        idle();
        r.y = rdDP((uint8_t)(d + 1));
        nz16((uint16_t)((r.y << 8) | r.a));
        break;
    }
    case 0xDA: {                                               // MOVW dp,YA
        const uint8_t d = fetch();
        rdDP(d);
        wrDP(d, r.a);
        wrDP((uint8_t)(d + 1), r.y);
        break;
    }
    case 0x1A: case 0x3A: {                                    // DECW / INCW
        const uint8_t d = fetch();
        uint16_t v = rdDP(d);
        v = (uint16_t)(v + (op == 0x3A ? 1 : -1));
        wrDP(d, (uint8_t)v);
        v = (uint16_t)(v + (rdDP((uint8_t)(d + 1)) << 8));
        wrDP((uint8_t)(d + 1), (uint8_t)(v >> 8));
        nz16(v);
        break;
    }
    case 0x7A: case 0x9A: {                                    // ADDW / SUBW
        const uint8_t d = fetch();
        const uint8_t l = rdDP(d);
        idle();
        uint16_t m = (uint16_t)(l | (rdDP((uint8_t)(d + 1)) << 8));
        const uint16_t ya = (uint16_t)((r.y << 8) | r.a);
        if (op == 0x9A) m = (uint16_t)~m;
        const int carry_in = (op == 0x9A) ? 1 : 0;
        const int sum = ya + m + carry_in;
        const uint16_t out = (uint16_t)sum;
        flag(C, sum > 0xFFFF);
        flag(H, ((ya ^ m ^ out) & 0x1000) != 0);
        flag(V, (~(ya ^ m) & (ya ^ out) & 0x8000) != 0);
        nz16(out);
        r.a = (uint8_t)out;
        r.y = (uint8_t)(out >> 8);
        break;
    }
    case 0x5A: {                                               // CMPW YA,dp
        const uint8_t d = fetch();
        const uint8_t l = rdDP(d);
        const uint16_t m = (uint16_t)(l | (rdDP((uint8_t)(d + 1)) << 8));
        const uint16_t ya = (uint16_t)((r.y << 8) | r.a);
        flag(C, ya >= m);
        nz16((uint16_t)(ya - m));
        break;
    }

    // ---- multiply / divide / decimal ----
    case 0xCF: {                                               // MUL YA
        for (int i = 0; i < 8; ++i) idle();
        const uint16_t prod = (uint16_t)(r.y * r.a);
        r.a = (uint8_t)prod;
        r.y = nz((uint8_t)(prod >> 8));
        break;
    }
    case 0x9E: {                                               // DIV YA,X
        for (int i = 0; i < 11; ++i) idle();
        const unsigned ya = (unsigned)((r.y << 8) | r.a);
        const unsigned x = r.x;
        flag(H, (r.y & 0x0F) >= (x & 0x0F));
        flag(V, r.y >= x);
        unsigned quot, rem;
        if (r.y < (x << 1)) {
            quot = ya / x;
            rem = ya % x;
        } else {
            // the hardware divider only produces 9 quotient bits; past that
            // it settles into this pattern
            quot = 255 - (ya - (x << 9)) / (256 - x);
            rem = x + (ya - (x << 9)) % (256 - x);
        }
        r.a = nz((uint8_t)quot);
        r.y = (uint8_t)rem;
        break;
    }
    case 0xDF: {                                               // DAA
        idle(); idle();
        if ((r.psw & C) || r.a > 0x99) { r.a = (uint8_t)(r.a + 0x60); flag(C, true); }
        if ((r.psw & H) || (r.a & 0x0F) > 9) r.a = (uint8_t)(r.a + 6);
        nz(r.a);
        break;
    }
    case 0xBE: {                                               // DAS
        idle(); idle();
        if (!(r.psw & C) || r.a > 0x99) { r.a = (uint8_t)(r.a - 0x60); flag(C, false); }
        if (!(r.psw & H) || (r.a & 0x0F) > 9) r.a = (uint8_t)(r.a - 6);
        nz(r.a);
        break;
    }
    case 0x9F: {                                               // XCN
        idle(); idle(); idle(); idle();
        r.a = nz((uint8_t)((r.a >> 4) | (r.a << 4)));
        break;
    }

    // ---- bit ops on mem.bit ----
    case 0x0A: case 0x2A: case 0x4A: case 0x6A: case 0x8A: case 0xAA: {
        const uint16_t w = fetchWord();
        const bool bit = (rd(w & 0x1FFF) >> (w >> 13)) & 1;
        const bool carry = r.psw & C;
        switch (op) {
        case 0x0A: idle(); flag(C, carry || bit); break;       // OR1 C,m
        case 0x2A: idle(); flag(C, carry || !bit); break;      // OR1 C,/m
        case 0x4A: flag(C, carry && bit); break;               // AND1 C,m
        case 0x6A: flag(C, carry && !bit); break;              // AND1 C,/m
        case 0x8A: idle(); flag(C, carry != bit); break;       // EOR1 C,m
        default: flag(C, bit); break;                          // MOV1 C,m
        }
        break;
    }
    case 0xCA: {                                               // MOV1 m,C
        const uint16_t w = fetchWord();
        const uint16_t a = w & 0x1FFF;
        const uint8_t mask = (uint8_t)(1 << (w >> 13));
        uint8_t v = rd(a);
        v = (r.psw & C) ? (uint8_t)(v | mask) : (uint8_t)(v & ~mask);
        idle();
        wr(a, v);
        break;
    }
    case 0xEA: {                                               // NOT1 m
        const uint16_t w = fetchWord();
        const uint16_t a = w & 0x1FFF;
        const uint8_t v = rd(a);
        wr(a, (uint8_t)(v ^ (1 << (w >> 13))));
        break;
    }
    case 0x0E: case 0x4E: {                                    // TSET1 / TCLR1 abs
        const uint16_t a = fetchWord();
        const uint8_t v = rd(a);
        nz((uint8_t)(r.a - v));
        rd(a);
        wr(a, op == 0x0E ? (uint8_t)(v | r.a) : (uint8_t)(v & ~r.a));
        break;
    }

    // ---- compare-and-branch / decrement-and-branch ----
    case 0x2E: {                                               // CBNE dp,rel
        const uint8_t d = fetch();
        const uint8_t v = rdDP(d);
        idle();
        branch(v != r.a);
        break;
    }
    case 0xDE: {                                               // CBNE dp+X,rel
        const uint8_t d = fetch();
        idle();
        const uint8_t v = rdDP((uint8_t)(d + r.x));
        idle();
        branch(v != r.a);
        break;
    }
    case 0x6E: {                                               // DBNZ dp,rel
        const uint8_t d = fetch();
        const uint8_t v = (uint8_t)(rdDP(d) - 1);
        wrDP(d, v);
        branch(v != 0);
        break;
    }
    case 0xFE: {                                               // DBNZ Y,rel
        idle(); idle();
        --r.y;
        branch(r.y != 0);
        break;
    }
    case 0x2F: branch(true); break;                            // BRA

    // ---- jumps, calls, returns ----
    case 0x5F: r.pc = fetchWord(); break;                      // JMP abs
    case 0x1F: {                                               // JMP [abs+X]
        const uint16_t a = (uint16_t)(fetchWord() + r.x);
        idle();
        const uint8_t l = rd(a);
        r.pc = (uint16_t)(l | (rd((uint16_t)(a + 1)) << 8));
        break;
    }
    case 0x3F: {                                               // CALL abs
        const uint16_t target = fetchWord();
        idle();
        call(target);
        idle(); idle();
        break;
    }
    case 0x4F: {                                               // PCALL up
        const uint8_t u = fetch();
        idle();
        call((uint16_t)(0xFF00 | u));
        idle();
        break;
    }
    case 0x0F: {                                               // BRK
        idle();
        push((uint8_t)(r.pc >> 8));
        push((uint8_t)r.pc);
        push(r.psw);
        idle();
        const uint8_t l = rd(0xFFDE);
        r.pc = (uint16_t)(l | (rd(0xFFDF) << 8));
        flag(B, true);
        flag(I, false);
        break;
    }
    case 0x6F: {                                               // RET
        idle(); idle();
        const uint8_t l = pull();
        r.pc = (uint16_t)(l | (pull() << 8));
        break;
    }
    case 0x7F: {                                               // RETI
        idle(); idle();
        r.psw = pull();
        const uint8_t l = pull();
        r.pc = (uint16_t)(l | (pull() << 8));
        break;
    }

    // ---- stack ----
    case 0x0D: idle(); push(r.psw); idle(); break;
    case 0x2D: idle(); push(r.a); idle(); break;
    case 0x4D: idle(); push(r.x); idle(); break;
    case 0x6D: idle(); push(r.y); idle(); break;
    case 0x8E: idle(); idle(); r.psw = pull(); break;
    case 0xAE: idle(); idle(); r.a = pull(); break;
    case 0xCE: idle(); idle(); r.x = pull(); break;
    case 0xEE: idle(); idle(); r.y = pull(); break;

    default:
        idle();                                                // every opcode is covered above
        break;
    }
}

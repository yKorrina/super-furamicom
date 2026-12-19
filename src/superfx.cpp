#include "superfx.hpp"
#include "state.hpp"

#include "mirror.hpp"

namespace {

std::size_t maskFor(std::size_t size) {
    std::size_t m = 1;
    while (m < size) m <<= 1;
    return m - 1;
}

} // namespace

SuperFX::SuperFX(Chip chip, const uint8_t* rom_data, std::size_t rom_size, uint8_t* ram_data, std::size_t ram_size)
    : model(chip), rom(rom_data), rom_mask(maskFor(rom_size)), ram(ram_data), ram_mask(maskFor(ram_size)),
      rom_bytes(rom_size) {
    reset();
}

void SuperFX::reset() {
    r.fill(0);
    sfr = 0;
    pbr = rombr = rambr = bramr = 0;
    cbr = 0;
    scbr = scmr = colr = por = 0;
    cfgr = clsr = 0;
    pipe = 0x01;
    r15_written = false;
    src = dst = 0;
    rom_buffer = 0;
    rom_ready = ram_ready = 0;
    last_ram_addr = 0;
    now = 0;
    budget = 0;
    irq_line = false;
    cache.fill(0);
    cache_valid = 0;
    pixel_row = 0xFFFFFFFF;
    counters = Stats{};
}

const char* SuperFX::chipName() const {
    switch (model) {
    case Chip::MarioChip: return "Mario Chip";
    case Chip::GSU1: return "GSU-1";
    default: return "GSU-2";
    }
}

uint8_t SuperFX::busyVectorByte(uint32_t address) {
    // makes every vector point at $0100-$010C in bank 0 (NMI -> $0108, IRQ -> $010C)
    static const uint8_t pattern[16] = {0x00, 0x01, 0x00, 0x01, 0x04, 0x01, 0x00, 0x01,
                                        0x00, 0x01, 0x08, 0x01, 0x00, 0x01, 0x0C, 0x01};
    return pattern[address & 15];
}

uint8_t SuperFX::romAt(std::size_t offset) const {
    return rom_bytes ? rom[mirrorOffset(offset & rom_mask, rom_bytes)] : 0;
}

uint8_t SuperFX::busRead(uint8_t bank, uint16_t address) const {
    bank &= 0x7F;
    if (bank < 0x40) return romAt(((std::size_t)(bank & 0x3F) << 15) | (address & 0x7FFF));
    if (bank < 0x60) return romAt(((std::size_t)(bank & 0x1F) << 16) | address);
    if (bank == 0x70 || bank == 0x71) return ram[(((std::size_t)(bank & 1) << 16) | address) & ram_mask];
    return 0;
}

uint8_t SuperFX::readRAM(uint16_t address) {
    if (now < ram_ready) now = ram_ready;
    now += memCycles();
    return ram[(((std::size_t)(rambr & 1) << 16) | address) & ram_mask];
}

void SuperFX::writeRAM(uint16_t address, uint8_t value) {
    if (now < ram_ready) now = ram_ready;
    ram[(((std::size_t)(rambr & 1) << 16) | address) & ram_mask] = value;
    ram_ready = now + memCycles();            // the write drains in the background
}

uint16_t SuperFX::readRAMWord(uint16_t address) {
    last_ram_addr = address;
    const uint8_t lo = readRAM(address);
    return (uint16_t)(lo | (readRAM(address ^ 1) << 8));
}

void SuperFX::writeRAMWord(uint16_t address, uint16_t value) {
    last_ram_addr = address;
    writeRAM(address, (uint8_t)value);
    writeRAM(address ^ 1, (uint8_t)(value >> 8));
}

void SuperFX::reloadROMBuffer() {
    // without the ROM bus the fetch waits until the S-CPU hands it back
    if (running() && !(scmr & RON)) {
        rom_ready = kRomPending;
        return;
    }
    if (now < rom_ready) now = rom_ready;
    rom_buffer = busRead(rombr, r[14]);
    rom_ready = now + memCycles();
}

void SuperFX::waitROM() {
    if (rom_ready == kRomPending) {
        rom_ready = now;
        reloadROMBuffer();
    }
    if (now < rom_ready) now = rom_ready;
}

// RON/RAN cleared while running: the GSU waits as soon as it needs that bus
bool SuperFX::busReady() const {
    const bool rom_ok = scmr & RON, ram_ok = scmr & RAN;
    const uint16_t a = r[15];
    const bool cached = (uint16_t)(a - cbr) < 512 && (cache_valid & (1u << ((a >> 4) & 31)));
    if (!cached && !((pbr & 0x7F) >= 0x70 ? ram_ok : rom_ok)) return false;
    const uint8_t op = pipe;
    const int n = op & 0x0F;
    const bool a1 = sfr & ALT1, a2 = sfr & ALT2;
    switch (op >> 4) {
    case 0x3: return n > 0x0B || ram_ok;                    // ST / STB
    case 0x4: return n > 0x0C || ram_ok;                    // LD / LDB, PLOT / RPIX
    case 0x9: return n != 0 || ram_ok;                      // SBK
    case 0xA: case 0xF: return (a1 == a2) || ram_ok;        // LMS / SMS, LM / SM
    case 0xD: return n != 0x0F || a2 || rom_ok;             // GETC
    case 0xE: return n != 0x0F || rom_ok;                   // GETB...
    default: return true;
    }
}

uint8_t SuperFX::fetchCode() {
    const uint16_t a = r[15];
    if ((uint16_t)(a - cbr) < 512) {
        const uint32_t line = 1u << ((a >> 4) & 31);
        if (!(cache_valid & line)) {
            const uint16_t base = a & 0xFFF0;
            for (int i = 0; i < 16; ++i) cache[(base + i) & 511] = busRead(pbr, (uint16_t)(base + i));
            cache_valid |= line;
            now += 16 * memCycles();
            ++counters.cache_misses;
        }
        now += 1;
        return cache[a & 511];
    }
    now += memCycles();
    return busRead(pbr, a);
}

uint8_t SuperFX::operand() {
    const uint8_t v = pipe;
    ++r[15];
    pipe = fetchCode();
    return v;
}

void SuperFX::setReg(int n, uint16_t v) {
    r[n] = v;
    if (n == 14) reloadROMBuffer();
    if (n == 15) r15_written = true;
}

void SuperFX::endInstruction() {
    sfr &= (uint16_t)~(ALT1 | ALT2 | Bf);
    src = dst = 0;
}

void SuperFX::start() {
    sfr |= GO;
    pipe = 0x01;                              // first step runs a NOP, then fetches at R15
    ++counters.starts;
    counters.last_start_pc = r[15];
    counters.last_start_bank = pbr;
}

void SuperFX::stop() {
    sfr &= (uint16_t)~GO;
    if (!(cfgr & 0x80)) {
        sfr |= IRQ;
        irq_line = true;
    }
    pipe = 0x01;
    pixel_row = 0xFFFFFFFF;
    ++counters.stops;
}

int SuperFX::bitsPerPixel() const {
    switch (scmr & 3) {
    case 0: return 2;
    case 3: return 8;
    default: return 4;
    }
}

uint32_t SuperFX::tileRowAddress(uint8_t x, uint8_t y) const {
    int height = ((scmr >> 4) & 2) | ((scmr >> 2) & 1);
    if (por & 0x10) height = 3;               // OBJ layout forced by POR
    uint32_t tile;
    switch (height) {
    case 0: tile = (uint32_t)(x >> 3) * 16 + (y >> 3); break;
    case 1: tile = (uint32_t)(x >> 3) * 20 + (y >> 3); break;
    case 2: tile = (uint32_t)(x >> 3) * 24 + (y >> 3); break;
    default:
        // four 16x16-tile quadrants, each laid out like OBJ character data
        tile = ((y & 0x80) ? 0x200 : 0) + ((x & 0x80) ? 0x100 : 0) + ((y >> 3) & 15) * 16 + ((x >> 3) & 15);
        break;
    }
    return (uint32_t)scbr * 1024 + tile * (uint32_t)bitsPerPixel() * 8 + (y & 7) * 2;
}

uint8_t SuperFX::colorFilter(uint8_t source) const {
    if (por & 0x04) source = (uint8_t)((source & 0xF0) | (source >> 4));
    if (por & 0x08) return (uint8_t)((colr & 0xF0) | (source & 0x0F));
    return source;
}

void SuperFX::plot() {
    const uint8_t x = (uint8_t)r[1];
    const uint8_t y = (uint8_t)r[2];
    const int bpp = bitsPerPixel();
    uint8_t c = colr;
    if (bpp != 8 && (por & 0x02) && ((x ^ y) & 1)) c >>= 4;     // dither

    bool draw = true;
    if (!(por & 0x01)) {
        uint8_t key;
        if (bpp == 2) key = c & 0x03;
        else if (bpp == 4) key = c & 0x0F;
        else key = (por & 0x08) ? (c & 0x0F) : c;
        draw = key != 0;
    }

    if (draw) {
        const uint32_t row = tileRowAddress(x, y);
        if (row != pixel_row) {
            if (pixel_row != 0xFFFFFFFF) now += (int64_t)bpp * memCycles();   // flush of the old row
            pixel_row = row;
        }
        const uint8_t bit = (uint8_t)(0x80 >> (x & 7));
        for (int p = 0; p < bpp; ++p) {
            const std::size_t a = (row + ((p >> 1) << 4) + (p & 1)) & ram_mask;
            ram[a] = (c >> p) & 1 ? (uint8_t)(ram[a] | bit) : (uint8_t)(ram[a] & ~bit);
        }
        ++counters.plots;
    }
    now += 1;
    r[1] = (uint16_t)(r[1] + 1);
}

uint8_t SuperFX::readPixel() {
    const uint8_t x = (uint8_t)r[1];
    const uint8_t y = (uint8_t)r[2];
    const int bpp = bitsPerPixel();
    const uint32_t row = tileRowAddress(x, y);
    uint8_t c = 0;
    for (int p = 0; p < bpp; ++p) {
        const uint8_t plane = ram[(row + ((p >> 1) << 4) + (p & 1)) & ram_mask];
        c |= (uint8_t)(((plane >> (7 - (x & 7))) & 1) << p);
    }
    pixel_row = 0xFFFFFFFF;
    now += (int64_t)bpp * memCycles();
    return c;
}

void SuperFX::run(int64_t master_clocks) {
    if (!running()) {
        budget = 0;
        return;
    }
    budget += master_clocks * speed_percent / 100;
    const int64_t clocks_per_cycle = (clsr & 1) ? 1 : 2;
    while (running() && budget > 0) {
        if (!busReady()) {
            ++counters.bus_waits;
            now += budget / clocks_per_cycle;
            budget = 0;
            break;
        }
        const int64_t before = now;
        step();
        budget -= (now - before) * clocks_per_cycle;
    }
    if (!running()) budget = 0;
}

void SuperFX::step() {
    const uint8_t op = pipe;
    r15_written = false;
    pipe = fetchCode();
    execute(op);
    if (!r15_written) ++r[15];
    ++counters.instructions;
}

void SuperFX::execute(uint8_t op) {
    const int n = op & 0x0F;
    const uint16_t s = r[src];
    const bool a1 = alt1(), a2 = alt2();
    const uint16_t rhs = a2 ? (uint16_t)n : r[n];   // "#n" forms use ALT2

    switch (op >> 4) {
    case 0x0:
        switch (n) {
        case 0x0: stop(); break;
        case 0x1: break;                                            // NOP
        case 0x2:                                                   // CACHE
            if (cbr != (r[15] & 0xFFF0)) {
                cbr = r[15] & 0xFFF0;
                flushCache();
            }
            break;
        case 0x3: {                                                 // LSR
            const uint16_t v = s >> 1;
            flag(CY, s & 1);
            setReg(dst, v);
            setSZ(v);
            break;
        }
        case 0x4: {                                                 // ROL
            const uint16_t v = (uint16_t)((s << 1) | ((sfr & CY) ? 1 : 0));
            flag(CY, s & 0x8000);
            setReg(dst, v);
            setSZ(v);
            break;
        }
        default: {                                                  // branches
            const int8_t e = (int8_t)operand();
            const bool sign = sfr & Sf, over = sfr & OV;
            bool take = false;
            switch (n) {
            case 0x5: take = true; break;                           // BRA
            case 0x6: take = sign == over; break;                   // BGE
            case 0x7: take = sign != over; break;                   // BLT
            case 0x8: take = !(sfr & Zf); break;                    // BNE
            case 0x9: take = sfr & Zf; break;                       // BEQ
            case 0xA: take = !sign; break;                          // BPL
            case 0xB: take = sign; break;                           // BMI
            case 0xC: take = !(sfr & CY); break;                    // BCC
            case 0xD: take = sfr & CY; break;                       // BCS
            case 0xE: take = !over; break;                          // BVC
            default: take = over; break;                            // BVS
            }
            if (take) setReg(15, (uint16_t)(r[15] + e));
            // branches leave ALT/B and FROM/TO alone, so a prefix placed
            // before a branch applies at the branch target
            return;
        }
        }
        break;

    case 0x1:                                                       // TO / MOVE
        if (sfr & Bf) { setReg(n, s); break; }
        dst = n;
        return;

    case 0x2:                                                       // WITH
        src = dst = n;
        sfr |= Bf;
        return;

    case 0x3:
        if (n <= 11) {                                              // STW / STB (Rn)
            if (a1) { last_ram_addr = r[n]; writeRAM(r[n], (uint8_t)s); }
            else writeRAMWord(r[n], s);
            break;
        }
        if (n == 12) {                                              // LOOP
            r[12] = (uint16_t)(r[12] - 1);
            setSZ(r[12]);
            if (r[12] != 0) setReg(15, r[13]);
            break;
        }
        // ALT1 / ALT2 / ALT3: add to the mode, drop B, keep FROM/TO
        sfr &= (uint16_t)~Bf;
        if (n == 13 || n == 15) sfr |= ALT1;
        if (n == 14 || n == 15) sfr |= ALT2;
        return;

    case 0x4:
        if (n <= 11) {                                              // LDW / LDB (Rn)
            if (a1) { last_ram_addr = r[n]; setReg(dst, readRAM(r[n])); }
            else setReg(dst, readRAMWord(r[n]));
            break;
        }
        switch (n) {
        case 12:
            if (a1) { const uint8_t c = readPixel(); setReg(dst, c); setSZ(c); }   // RPIX
            else plot();                                                          // PLOT
            break;
        case 13: {                                                  // SWAP
            const uint16_t v = (uint16_t)((s >> 8) | (s << 8));
            setReg(dst, v);
            setSZ(v);
            break;
        }
        case 14:
            if (a1) por = s & 0x1F;                                 // CMODE
            else colr = colorFilter((uint8_t)s);                    // COLOR
            break;
        default: {                                                  // NOT
            const uint16_t v = (uint16_t)~s;
            setReg(dst, v);
            setSZ(v);
            break;
        }
        }
        break;

    case 0x5: {                                                     // ADD / ADC
        const uint32_t sum = (uint32_t)s + rhs + ((a1 && (sfr & CY)) ? 1 : 0);
        const uint16_t v = (uint16_t)sum;
        flag(CY, sum > 0xFFFF);
        flag(OV, (~(s ^ rhs) & (s ^ v) & 0x8000) != 0);
        setReg(dst, v);
        setSZ(v);
        break;
    }

    case 0x6: {                                                     // SUB / SBC / CMP
        const bool compare = a1 && a2;
        const uint16_t right = compare ? r[n] : rhs;
        const int borrow = (a1 && !a2 && !(sfr & CY)) ? 1 : 0;
        const int diff = (int)s - (int)right - borrow;
        const uint16_t v = (uint16_t)diff;
        flag(CY, diff >= 0);
        flag(OV, ((s ^ right) & (s ^ v) & 0x8000) != 0);
        setSZ(v);
        if (!compare) setReg(dst, v);
        break;
    }

    case 0x7:
        if (n == 0) {                                               // MERGE
            const uint16_t v = (uint16_t)((r[7] & 0xFF00) | (r[8] >> 8));
            flag(OV, v & 0xC0C0);
            flag(Sf, v & 0x8080);
            flag(CY, v & 0xE0E0);
            flag(Zf, v & 0xF0F0);                          // set when the high nibbles are non-zero
            setReg(dst, v);
        } else {                                                    // AND / BIC
            const uint16_t v = a1 ? (uint16_t)(s & ~rhs) : (uint16_t)(s & rhs);
            setReg(dst, v);
            setSZ(v);
        }
        break;

    case 0x8: {                                                     // MULT / UMULT
        const uint16_t v = a1 ? (uint16_t)((uint8_t)s * (uint8_t)rhs)
                              : (uint16_t)((int8_t)s * (int8_t)rhs);
        now += (cfgr & 0x20) ? 0 : 1;
        setReg(dst, v);
        setSZ(v);
        break;
    }

    case 0x9:
        switch (n) {
        case 0: writeRAMWord(last_ram_addr, s); break;               // SBK
        case 1: case 2: case 3: case 4:                             // LINK #n
            r[11] = (uint16_t)(r[15] + n);
            break;
        case 5: {                                                   // SEX
            const uint16_t v = (uint16_t)(int16_t)(int8_t)s;
            setReg(dst, v);
            setSZ(v);
            break;
        }
        case 6: {                                                   // ASR / DIV2
            uint16_t v = (uint16_t)((int16_t)s >> 1);
            if (a1 && s == 0xFFFF) v = 0;
            flag(CY, s & 1);
            setReg(dst, v);
            setSZ(v);
            break;
        }
        case 7: {                                                   // ROR
            const uint16_t v = (uint16_t)((s >> 1) | ((sfr & CY) ? 0x8000 : 0));
            flag(CY, s & 1);
            setReg(dst, v);
            setSZ(v);
            break;
        }
        case 14: {                                                  // LOB
            const uint16_t v = s & 0xFF;
            setReg(dst, v);
            flag(Sf, v & 0x80);
            flag(Zf, v == 0);
            break;
        }
        case 15: {                                                  // FMULT / LMULT
            const int32_t prod = (int32_t)(int16_t)s * (int32_t)(int16_t)r[6];
            now += (cfgr & 0x20) ? 3 : 7;
            if (a1) r[4] = (uint16_t)prod;
            const uint16_t v = (uint16_t)(prod >> 16);
            flag(CY, (prod >> 15) & 1);
            setReg(dst, v);
            setSZ(v);
            break;
        }
        default:                                                    // JMP / LJMP Rn (R8-R13)
            if (a1) {
                pbr = r[n] & 0x7F;
                setReg(15, s);
                cbr = r[15] & 0xFFF0;
                flushCache();
            } else {
                setReg(15, r[n]);
            }
            break;
        }
        break;

    case 0xA:
        if (a2 && !a1) {                                            // SMS (yy),Rn
            const uint16_t a = (uint16_t)(operand() << 1);
            writeRAMWord(a, r[n]);
        } else if (a1 && !a2) {                                     // LMS Rn,(yy)
            const uint16_t a = (uint16_t)(operand() << 1);
            setReg(n, readRAMWord(a));
        } else {                                                    // IBT Rn,#pp
            setReg(n, (uint16_t)(int16_t)(int8_t)operand());
        }
        break;

    case 0xB:                                                       // FROM / MOVES
        if (sfr & Bf) {
            const uint16_t v = r[n];
            setReg(dst, v);
            flag(OV, v & 0x80);
            setSZ(v);
            break;
        }
        src = n;
        return;

    case 0xC:
        if (n == 0) {                                               // HIB
            const uint16_t v = s >> 8;
            setReg(dst, v);
            flag(Sf, v & 0x80);
            flag(Zf, v == 0);
        } else {                                                    // OR / XOR
            const uint16_t v = a1 ? (uint16_t)(s ^ rhs) : (uint16_t)(s | rhs);
            setReg(dst, v);
            setSZ(v);
        }
        break;

    case 0xD:
        if (n < 15) {                                               // INC Rn
            setReg(n, (uint16_t)(r[n] + 1));
            setSZ(r[n]);
        } else if (a2 && !a1) {                                     // RAMB
            if (now < ram_ready) now = ram_ready;
            rambr = s & 0x01;
        } else if (a2 && a1) {                                      // ROMB
            waitROM();
            rombr = s & 0x7F;
        } else {                                                    // GETC
            waitROM();
            colr = colorFilter(rom_buffer);
        }
        break;

    case 0xE:
        if (n < 15) {                                               // DEC Rn
            setReg(n, (uint16_t)(r[n] - 1));
            setSZ(r[n]);
        } else {                                                    // GETB / GETBH / GETBL / GETBS
            waitROM();
            uint16_t v;
            if (a1 && a2) v = (uint16_t)(int16_t)(int8_t)rom_buffer;
            else if (a1) v = (uint16_t)((s & 0x00FF) | (rom_buffer << 8));
            else if (a2) v = (uint16_t)((s & 0xFF00) | rom_buffer);
            else v = rom_buffer;
            setReg(dst, v);
        }
        break;

    default: {                                                      // 0xF: IWT / LM / SM
        const uint8_t lo = operand();
        const uint16_t word = (uint16_t)(lo | (operand() << 8));
        if (a2 && !a1) writeRAMWord(word, r[n]);                    // SM (xx),Rn
        else if (a1 && !a2) setReg(n, readRAMWord(word));           // LM Rn,(xx)
        else setReg(n, word);                                       // IWT Rn,#xx
        break;
    }
    }
    endInstruction();
}

uint8_t SuperFX::readIO(uint16_t address) {
    if (address >= 0x3100 && address < 0x3300)
        return cache[(cbr + (address - 0x3100)) & 511];
    const uint16_t a = address - 0x3000;
    if (a < 0x20) return (a & 1) ? (uint8_t)(r[a >> 1] >> 8) : (uint8_t)r[a >> 1];
    switch (a) {
    case 0x30: return (uint8_t)sfr;
    case 0x31: {
        const uint8_t v = (uint8_t)(sfr >> 8);
        sfr &= (uint16_t)~IRQ;
        irq_line = false;
        return v;
    }
    case 0x34: return pbr;
    case 0x36: return rombr;
    case 0x3B: return model == Chip::GSU2 ? 0x04 : 0x01;
    case 0x3C: return rambr;
    case 0x3E: return (uint8_t)cbr;
    case 0x3F: return (uint8_t)(cbr >> 8);
    default: return 0;
    }
}

void SuperFX::writeIO(uint16_t address, uint8_t value) {
    if (address >= 0x3100 && address < 0x3300) {
        const uint16_t off = address - 0x3100;
        const uint16_t at = (uint16_t)(cbr + off);
        cache[at & 511] = value;
        if ((off & 15) == 15) cache_valid |= 1u << ((at >> 4) & 31);
        return;
    }
    const uint16_t a = address - 0x3000;
    if (a < 0x20) {
        const int n = a >> 1;
        r[n] = (a & 1) ? (uint16_t)((r[n] & 0x00FF) | (value << 8)) : (uint16_t)((r[n] & 0xFF00) | value);
        if (n == 14 && (a & 1)) reloadROMBuffer();
        if (a == 0x1F) start();                                     // writing R15 high starts the GSU
        return;
    }
    switch (a) {
    case 0x30: case 0x31: {
        const bool was_running = running();
        sfr = (a == 0x30) ? (uint16_t)((sfr & 0xFF00) | value) : (uint16_t)((sfr & 0x00FF) | (value << 8));
        if (was_running && !running()) {                            // forced stop from the SNES
            cbr = 0;
            flushCache();
        } else if (!was_running && running()) {
            sfr &= (uint16_t)~GO;
            start();
        }
        break;
    }
    case 0x33: bramr = value & 1; break;
    case 0x34:
        pbr = value & 0x7F;
        flushCache();
        break;
    case 0x37:
        cfgr = value;
        if (cfgr & 0x80) irq_line = false;
        break;
    case 0x38: scbr = value; break;
    case 0x39: clsr = value & 1; break;
    case 0x3A: scmr = value; break;
    default: break;
    }
}

void SuperFX::serialize(State& s) {
    s.tag("GSU ");
    s.all(r, sfr, pbr, rombr, rambr, bramr, cbr, scbr, scmr, colr, por, cfgr, clsr);
    s.all(pipe, r15_written, src, dst, rom_buffer, rom_ready, ram_ready, last_ram_addr, now, budget, irq_line);
    s.all(cache, cache_valid, pixel_row);
}

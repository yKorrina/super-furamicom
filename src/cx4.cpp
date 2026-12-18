#include "cx4.hpp"

#include "state.hpp"

#include <cmath>

namespace {

constexpr uint32_t kMask = 0xFFFFFF;

// values the processor can read as operands $50-$5F
constexpr uint32_t kConstants[16] = {
    0x000000, 0xFFFFFF, 0x00FF00, 0xFF0000, 0x00FFFF, 0xFFFF00, 0x800000, 0x7FFFFF,
    0x008000, 0x007FFF, 0xFF7FFF, 0xFFFF7F, 0x010000, 0xFEFFFF, 0x000100, 0x00FEFF,
};

uint32_t lorom(uint32_t address) {
    return ((address >> 16) & 0x7F) << 15 | (address & 0x7FFF);
}

int32_t signed24(uint32_t x) {
    return (int32_t)(x << 8) >> 8;
}

} // namespace

// The table holds 256 reciprocals, 256 square roots and quarter waves of
// sine, arcsine, tangent and cosine, each rounded down to 24 bits.
std::array<uint32_t, 1024> Cx4::builtInDataRom() {
    std::array<uint32_t, 1024> t{};
    const double quarter = std::acos(-1.0) / 2.0;
    // the nudge keeps exact values such as tan(45) = 1 from rounding down
    const auto clamp = [](double v) { return v >= 16777215.0 ? 0xFFFFFFu : (uint32_t)std::floor(v + 1e-7); };
    for (int i = 0; i < 256; ++i) {
        t[i] = i == 0 ? 0xFFFFFF : clamp(8388608.0 / i);
        t[0x100 + i] = clamp(1048576.0 * std::sqrt((double)i));
    }
    for (int i = 0; i < 128; ++i) {
        const double angle = quarter * i / 128.0;
        t[0x200 + i] = clamp(16777216.0 * std::sin(angle));
        t[0x280 + i] = clamp(8388608.0 * std::asin(i / 128.0) / quarter);
        t[0x300 + i] = clamp(65536.0 * std::tan(angle));
        t[0x380 + i] = i == 0 ? 0xFFFFFF : clamp(16777216.0 * std::cos(angle));
    }
    return t;
}

Cx4::Cx4(const std::vector<uint8_t>& rom) : rom(rom), data_rom(builtInDataRom()) {
    reset();
}

bool Cx4::loadDataRom(const std::vector<uint8_t>& image) {
    if (image.size() != 3072) return false;
    for (int i = 0; i < 1024; ++i) data_rom[i] = image[i * 3] | image[i * 3 + 1] << 8 | image[i * 3 + 2] << 16;
    return true;
}

void Cx4::reset() {
    ram.fill(0);
    io.fill(0);
    a = mh = ml = 0;
    ext_dta = rom_dta = ram_dta = 0;
    ext_ptr = ram_ptr = 0;
    r.fill(0);
    page_reg = page = 0;
    pc = 0;
    sp = 0;
    n = z = c = v = false;
    running = false;
}

uint8_t Cx4::busRead(uint32_t address) const {
    if (rom.empty()) return 0;
    return rom[lorom(address) % rom.size()];
}

uint8_t Cx4::ramRead(uint32_t at) const {
    at &= 0xFFF;
    return at < ram.size() ? ram[at] : 0;
}

void Cx4::ramWrite(uint32_t at, uint8_t value) {
    at &= 0xFFF;
    if (at < ram.size()) ram[at] = value;
}

uint32_t Cx4::programBase() const {
    return lorom((uint32_t)io[0x49] | (uint32_t)io[0x4A] << 8 | (uint32_t)io[0x4B] << 16);
}

uint16_t Cx4::fetch() {
    const std::size_t at = programBase() + (std::size_t)page * 0x200 + (std::size_t)pc * 2;
    pc = (uint8_t)(pc + 1);
    if (rom.empty()) return 0xFC00;
    return (uint16_t)(rom[at % rom.size()] | rom[(at + 1) % rom.size()] << 8);
}

uint32_t Cx4::source(uint8_t sel) const {
    if (sel >= 0x60 && sel < 0x70) return r[sel & 15];
    if (sel >= 0x50 && sel < 0x60) return kConstants[sel & 15];
    switch (sel) {
    case 0x00: return a;
    case 0x01: return mh;
    case 0x02: return ml;
    case 0x03: return ext_dta;
    case 0x08: return rom_dta;
    case 0x0C: return ram_dta;
    case 0x13: return ext_ptr;
    case 0x1C: return ram_ptr;
    case 0x2E: return busRead(ext_ptr);
    default: return 0;
    }
}

void Cx4::store(uint8_t sel, uint32_t value) {
    value &= kMask;
    if (sel >= 0x60 && sel < 0x70) {
        r[sel & 15] = value;
        return;
    }
    switch (sel) {
    case 0x00: a = value; break;
    case 0x01: mh = value; break;
    case 0x02: ml = value; break;
    case 0x03: ext_dta = value; break;
    case 0x08: rom_dta = value; break;
    case 0x0C: ram_dta = value; break;
    case 0x13: ext_ptr = value; break;
    case 0x1C: ram_ptr = value; break;
    default: break;
    }
}

// A, A*2, A*256 or A*65536 picked by bits 8-9
uint32_t Cx4::shifted(uint16_t op) const {
    static constexpr int kShift[4] = {0, 1, 8, 16};
    return (a << kShift[(op >> 8) & 3]) & kMask;
}

void Cx4::flags(uint32_t value) {
    n = value & 0x800000;
    z = (value & kMask) == 0;
}

uint32_t Cx4::add(uint32_t x, uint32_t y) {
    const uint32_t sum = x + y;
    c = sum > kMask;
    v = ((x ^ sum) & (y ^ sum) & 0x800000) != 0;
    flags(sum);
    return sum & kMask;
}

// carry set means no borrow
uint32_t Cx4::sub(uint32_t x, uint32_t y) {
    const uint32_t diff = (x - y) & kMask;
    c = x >= y;
    v = ((x ^ y) & (x ^ diff) & 0x800000) != 0;
    flags(diff);
    return diff;
}

void Cx4::branch(uint16_t op, bool taken, bool call) {
    if (!taken) return;
    if (call) {
        stack[sp & 7] = {page, pc};
        sp = (uint8_t)((sp + 1) & 7);
    }
    if (op & 0x200) page = page_reg;
    pc = (uint8_t)op;
}

void Cx4::step(uint16_t op) {
    const uint8_t low = (uint8_t)op;
    const int sel = (op >> 8) & 3;
    const uint32_t value = source(low);
    switch (op >> 10) {
    case 0x00: break;                                           // nop
    case 0x02: branch(op, true, false); break;                  // jmp
    case 0x03: branch(op, z, false); break;                     // jz
    case 0x04: branch(op, c, false); break;                     // jc
    case 0x05: branch(op, n, false); break;                     // js
    case 0x06: branch(op, v, false); break;                     // jv
    case 0x07: break;                                           // wait for a bus read
    case 0x09: {                                                // skip next on a flag
        const bool flag = sel == 0 ? v : sel == 1 ? c : sel == 2 ? z : n;
        if (flag == (bool)(op & 1)) pc = (uint8_t)(pc + 1);
        break;
    }
    case 0x0A: branch(op, true, true); break;                   // call
    case 0x0B: branch(op, z, true); break;
    case 0x0C: branch(op, c, true); break;
    case 0x0D: branch(op, n, true); break;
    case 0x0E: branch(op, v, true); break;
    case 0x0F:                                                  // ret
        sp = (uint8_t)((sp - 1) & 7);
        page = stack[sp].page;
        pc = stack[sp].pc;
        break;
    case 0x10: ext_ptr = (ext_ptr + 1) & kMask; break;          // inc ext_ptr
    case 0x12: sub(value, shifted(op)); break;                  // cmp op, A
    case 0x13: sub(low, shifted(op)); break;
    case 0x14: sub(shifted(op), value); break;                  // cmp A, op
    case 0x15: sub(shifted(op), low); break;
    case 0x16:                                                  // sign-extend A
        if (sel == 1) a = (uint32_t)(int32_t)(int8_t)a & kMask;
        else if (sel == 2) a = (uint32_t)(int32_t)(int16_t)a & kMask;
        flags(a);
        break;
    case 0x18: case 0x19: {                                     // mov
        const uint32_t x = (op >> 10) == 0x18 ? value : low;
        switch (sel) {
        case 0: a = x & kMask; break;
        case 1: ext_dta = x & kMask; break;
        case 2: ram_ptr = x & kMask; break;
        default: page_reg = (uint16_t)x; break;
        }
        break;
    }
    case 0x1A: case 0x1B: {                                     // movb ram_dta.byte, ram
        const uint32_t at = (op >> 10) == 0x1A ? value : ram_ptr + low;
        const int shift = sel == 3 ? 0 : sel * 8;
        ram_dta = (ram_dta & ~(0xFFu << shift)) | (uint32_t)ramRead(at) << shift;
        break;
    }
    case 0x1C: rom_dta = data_rom[value & 0x3FF]; break;        // mov rom_dta, table
    case 0x1E: case 0x1F: {                                     // mov P.byte
        const uint32_t x = (op >> 10) == 0x1E ? value : low;
        if (sel & 1) page_reg = (uint16_t)((page_reg & 0x00FF) | (x & 0xFF) << 8);
        else page_reg = (uint16_t)((page_reg & 0xFF00) | (x & 0xFF));
        break;
    }
    case 0x20: a = add(shifted(op), value); break;
    case 0x21: a = add(shifted(op), low); break;
    case 0x22: a = sub(value, shifted(op)); break;
    case 0x23: a = sub(low, shifted(op)); break;
    case 0x24: a = sub(shifted(op), value); break;
    case 0x25: a = sub(shifted(op), low); break;
    case 0x26: case 0x27: {                                     // signed multiply
        const int64_t x = signed24(a);
        const int64_t y = (op >> 10) == 0x26 ? signed24(value) : (int64_t)low;
        const uint64_t product = (uint64_t)(x * y);
        ml = (uint32_t)product & kMask;
        mh = (uint32_t)(product >> 24) & kMask;
        break;
    }
    case 0x28: a = ~(shifted(op) ^ value) & kMask; flags(a); break;
    case 0x29: a = ~(shifted(op) ^ low) & kMask; flags(a); break;
    case 0x2A: a = (shifted(op) ^ value) & kMask; flags(a); break;
    case 0x2B: a = (shifted(op) ^ low) & kMask; flags(a); break;
    case 0x2C: a = shifted(op) & value; flags(a); break;
    case 0x2D: a = shifted(op) & low; flags(a); break;
    case 0x2E: a = (shifted(op) | value) & kMask; flags(a); break;
    case 0x2F: a = (shifted(op) | low) & kMask; flags(a); break;
    case 0x30: case 0x31: {                                     // shr
        const uint32_t count = ((op >> 10) == 0x30 ? value : low) & 31;
        a = count >= 24 ? 0 : a >> count;
        flags(a);
        break;
    }
    case 0x32: case 0x33: {                                     // sar
        const uint32_t count = ((op >> 10) == 0x32 ? value : low) & 31;
        a = (uint32_t)(signed24(a) >> (count > 23 ? 23 : count)) & kMask;
        flags(a);
        break;
    }
    case 0x34: case 0x35: {                                     // ror
        const uint32_t count = ((op >> 10) == 0x34 ? value : low) % 24;
        if (count) a = ((a >> count) | (a << (24 - count))) & kMask;
        flags(a);
        break;
    }
    case 0x36: case 0x37: {                                     // shl
        const uint32_t count = ((op >> 10) == 0x36 ? value : low) & 31;
        a = count >= 24 ? 0 : (a << count) & kMask;
        flags(a);
        break;
    }
    case 0x38: store(low, a); break;                            // mov reg, A
    case 0x3A: case 0x3B: {                                     // movb ram, ram_dta.byte
        const uint32_t at = (op >> 10) == 0x3A ? value : ram_ptr + low;
        const int shift = sel == 3 ? 0 : sel * 8;
        ramWrite(at, (uint8_t)(ram_dta >> shift));
        break;
    }
    case 0x3C: {                                                // xchg
        const uint32_t old = a;
        a = value & kMask;
        store(low, old);
        break;
    }
    case 0x3F: running = false; break;                          // stop
    default: break;
    }
}

void Cx4::run() {
    // Timing isn't known, so a whole command runs at once. The cap only
    // matters for a program that never stops.
    running = true;
    for (int budget = 0; running && budget < 4000000; ++budget) {
        step(fetch());
        ++executed;
    }
    running = false;
}

void Cx4::dma() {
    const uint32_t from = (uint32_t)io[0x40] | (uint32_t)io[0x41] << 8 | (uint32_t)io[0x42] << 16;
    const uint32_t length = (uint32_t)io[0x43] | (uint32_t)io[0x44] << 8;
    const uint32_t to = (uint32_t)io[0x45] | (uint32_t)io[0x46] << 8;
    for (uint32_t i = 0; i < length; ++i) ramWrite(to - 0x6000 + i, busRead(from + i));
}

uint8_t Cx4::read(uint16_t address) {
    if (address < 0x6C00) return ram[address - 0x6000];
    if (address < 0x7F00) return 0;
    const uint8_t at = (uint8_t)address;
    if (at >= 0x80 && at < 0xB0) return (uint8_t)(r[(at - 0x80) / 3] >> (((at - 0x80) % 3) * 8));
    if (at == 0x5E) return running ? 0x40 : 0x00;
    return io[at];
}

void Cx4::write(uint16_t address, uint8_t value) {
    if (address < 0x6C00) {
        ram[address - 0x6000] = value;
        return;
    }
    if (address < 0x7F00) return;
    const uint8_t at = (uint8_t)address;
    if (at >= 0x80 && at < 0xB0) {
        const int index = (at - 0x80) / 3, shift = ((at - 0x80) % 3) * 8;
        r[index] = (r[index] & ~(0xFFu << shift)) | (uint32_t)value << shift;
        return;
    }
    io[at] = value;
    switch (at) {
    case 0x47: dma(); break;
    case 0x4F:
        page = (uint16_t)(io[0x4D] | io[0x4E] << 8);
        pc = value;
        run();
        break;
    case 0x52:                       // stop and clear the call stack
        running = false;
        sp = 0;
        break;
    default: break;
    }
}

void Cx4::serialize(State& s) {
    s.tag("CX4 ");
    s.all(ram, io, a, mh, ml, ext_dta, rom_dta, ram_dta, ext_ptr, ram_ptr, r, page_reg, page, pc, stack, sp);
    s.all(n, z, c, v, running);
}

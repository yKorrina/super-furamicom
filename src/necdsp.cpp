#include "necdsp.hpp"

#include "state.hpp"

namespace {
constexpr int64_t kMasterHz = 21477272;
}

NecDSP::NecDSP(Model m, uint8_t* external_ram) : kind(m) {
    const bool big = m == Model::uPD96050;
    program.assign(big ? 16384 : 2048, 0);
    data_rom.assign(big ? 2048 : 1024, 0);
    ram_mask = big ? 0x7FF : 0xFF;
    if (external_ram) {
        ram = external_ram;
    } else {
        own_ram.assign((std::size_t)(ram_mask + 1) * 2, 0);
        ram = own_ram.data();
    }
    pc_mask = big ? 0x3FFF : 0x7FF;
    dp_mask = big ? 0x7FF : 0xFF;
    rp_mask = big ? 0x7FF : 0x3FF;
    stack_size = big ? 8 : 4;
    clock_hz = big ? 11000000 : 7600000;
    reset();
}

bool NecDSP::loadFirmware(const std::vector<uint8_t>& image) {
    const std::size_t words = program.size(), dwords = data_rom.size();
    bool padded = false;
    if (image.size() == words * 4 + dwords * 2) padded = true;
    else if (image.size() != words * 3 + dwords * 2) return false;

    const std::size_t step = padded ? 4 : 3;
    const auto le = [&](std::size_t i) { return (uint32_t)image[i * step] | image[i * step + 1] << 8 | image[i * step + 2] << 16; };
    const auto be = [&](std::size_t i) { return (uint32_t)image[i * step] << 16 | image[i * step + 1] << 8 | image[i * step + 2]; };
    bool big_endian = padded;
    if (!padded) {
        for (std::size_t i = 0; i < 4; ++i) {
            if ((le(i) & 0xFFFFF3) == 0x97C000) { big_endian = false; break; }
            if ((be(i) & 0xFFFFF3) == 0x97C000) { big_endian = true; break; }
        }
    }
    for (std::size_t i = 0; i < words; ++i) program[i] = big_endian ? be(i) : le(i);
    const std::size_t base = words * step;
    for (std::size_t i = 0; i < dwords; ++i) {
        const uint8_t x = image[base + i * 2], y = image[base + i * 2 + 1];
        data_rom[i] = big_endian ? (uint16_t)(x << 8 | y) : (uint16_t)(y << 8 | x);
    }
    reset();
    return true;
}

void NecDSP::reset() {
    pc = 0;
    rp = rp_mask;
    fa = Flags{};
    fb = Flags{};
    sr = 0;
    budget = 0;
}

void NecDSP::run(int64_t master_clocks) {
    budget += master_clocks * clock_hz;
    while (budget > 0) {
        step();
        budget -= kMasterHz;
    }
}

void NecDSP::push(uint16_t v) {
    for (int i = stack_size - 1; i > 0; --i) stack[i] = stack[i - 1];
    stack[0] = v;
}

uint16_t NecDSP::pop() {
    const uint16_t v = stack[0];
    for (int i = 0; i + 1 < stack_size; ++i) stack[i] = stack[i + 1];
    return v;
}

void NecDSP::step() {
    const uint32_t op = program[pc & pc_mask];
    pc = (uint16_t)((pc + 1) & pc_mask);
    switch (op >> 22) {
    case 0: case 1: alu(op); break;
    case 2: jump(op); break;
    default: writeDst(op & 15, (uint16_t)(op >> 6)); break;
    }
    const int32_t product = (int32_t)(int16_t)k * (int16_t)l * 2;
    m = (uint16_t)(product >> 16);
    n = (uint16_t)product;
}

uint16_t NecDSP::readSrc(int src) {
    switch (src) {
    case 0: return trb;
    case 1: return a;
    case 2: return b;
    case 3: return tr;
    case 4: return dp;
    case 5: return rp;
    case 6: return data_rom[rp & (data_rom.size() - 1)];
    case 7: return (uint16_t)(0x8000 - (fa.s1 ? 1 : 0));
    case 8: sr |= RQM; return dr;
    case 9: return dr;
    case 10: return sr;
    case 11: case 12: return si;
    case 13: return k;
    case 14: return l;
    default: return ramWord(dp);
    }
}

void NecDSP::writeDst(int dst, uint16_t v) {
    switch (dst) {
    case 0: break;
    case 1: a = v; break;
    case 2: b = v; break;
    case 3: tr = v; break;
    case 4: dp = v & dp_mask; break;
    case 5: rp = v & rp_mask; break;
    case 6: dr = v; sr |= RQM; break;
    case 7: sr = (uint16_t)((sr & 0x9000) | (v & 0x6F83)); break;
    case 8: case 9: so = v; break;
    case 10: k = v; break;
    case 11: k = v; l = data_rom[rp & (data_rom.size() - 1)]; break;
    case 12: l = v; k = ramWord((uint16_t)(dp | 0x40)); break;
    case 13: l = v; break;
    case 14: trb = v; break;
    default: setRamWord(dp, v); break;
    }
}

void NecDSP::alu(uint32_t op) {
    const int pselect = (op >> 20) & 3, fn = (op >> 16) & 15;
    const bool use_b = (op >> 15) & 1;
    const int dpl = (op >> 13) & 3, dph = (op >> 9) & 15;
    const uint16_t idb = readSrc((op >> 4) & 15);
    const int dst = op & 15;

    if (fn) {
        uint16_t p = 0;
        switch (pselect) {
        case 0: p = ramWord(dp); break;
        case 1: p = idb; break;
        case 2: p = m; break;
        default: p = n; break;
        }
        uint16_t& acc = use_b ? b : a;
        Flags& f = use_b ? fb : fa;
        const bool other_c = use_b ? fa.c : fb.c;
        const uint16_t q = acc;
        uint32_t r = 0;
        bool arith = false, carry = false;
        switch (fn) {
        case 1: r = q | p; break;
        case 2: r = q & p; break;
        case 3: r = q ^ p; break;
        case 4: r = (uint32_t)q - p; arith = true; break;
        case 5: r = (uint32_t)q + p; arith = true; break;
        case 6: r = (uint32_t)q - p - other_c; arith = true; break;
        case 7: r = (uint32_t)q + p + other_c; arith = true; break;
        case 8: p = 1; r = (uint32_t)q - 1; arith = true; break;
        case 9: p = 1; r = (uint32_t)q + 1; arith = true; break;
        case 10: r = (uint16_t)~q; break;
        case 11: r = (uint16_t)((int16_t)q >> 1); carry = q & 1; break;
        case 12: r = (uint16_t)(q << 1 | other_c); carry = q >> 15; break;
        case 13: r = (uint16_t)(q << 2 | 3); break;
        case 14: r = (uint16_t)(q << 4 | 15); break;
        default: r = (uint16_t)(q << 8 | q >> 8); break;
        }
        const uint16_t result = (uint16_t)r;
        f.s0 = result & 0x8000;
        f.z = result == 0;
        if (arith) {
            const bool subtract = fn == 4 || fn == 6 || fn == 8;
            f.c = (r >> 16) & 1;
            const bool overflow = subtract ? ((q ^ p) & (q ^ result) & 0x8000) : (~(q ^ p) & (q ^ result) & 0x8000);
            f.ov0 = overflow;
            if (overflow) {
                f.s1 = f.s0;
                f.ov1 = !f.ov1;
            }
        } else {
            f.c = carry;
            f.ov0 = f.ov1 = false;
            f.s1 = f.s0;
        }
        acc = result;
    }

    writeDst(dst, idb);

    if (dst != 4) {
        switch (dpl) {
        case 1: dp = (uint16_t)((dp & ~0xF) | ((dp + 1) & 0xF)); break;
        case 2: dp = (uint16_t)((dp & ~0xF) | ((dp - 1) & 0xF)); break;
        case 3: dp &= (uint16_t)~0xF; break;
        default: break;
        }
        dp = (uint16_t)((dp ^ (dph << 4)) & dp_mask);
    }
    if (dst != 5 && ((op >> 8) & 1)) rp = (uint16_t)((rp - 1) & rp_mask);
    if (op & 0x400000) pc = pop() & pc_mask;
}

void NecDSP::jump(uint32_t op) {
    const int brch = (op >> 13) & 0x1FF;
    uint16_t na = (op >> 2) & 0x7FF;
    if (kind == Model::uPD96050) na |= (uint16_t)((op & 3) << 11);
    bool take = false;
    switch (brch) {
    case 0x000: if (kind == Model::uPD96050) pc = so & pc_mask; return;
    case 0x100: pc = na & pc_mask; return;
    case 0x101: pc = (uint16_t)((0x2000 | na) & pc_mask); return;
    case 0x140: push(pc); pc = na & pc_mask; return;
    case 0x141: push(pc); pc = (uint16_t)((0x2000 | na) & pc_mask); return;
    case 0x080: take = !fa.c; break;
    case 0x082: take = fa.c; break;
    case 0x084: take = !fb.c; break;
    case 0x086: take = fb.c; break;
    case 0x088: take = !fa.z; break;
    case 0x08A: take = fa.z; break;
    case 0x08C: take = !fb.z; break;
    case 0x08E: take = fb.z; break;
    case 0x090: take = !fa.ov0; break;
    case 0x092: take = fa.ov0; break;
    case 0x094: take = !fb.ov0; break;
    case 0x096: take = fb.ov0; break;
    case 0x098: take = !fa.ov1; break;
    case 0x09A: take = fa.ov1; break;
    case 0x09C: take = !fb.ov1; break;
    case 0x09E: take = fb.ov1; break;
    case 0x0A0: take = !fa.s0; break;
    case 0x0A2: take = fa.s0; break;
    case 0x0A4: take = !fb.s0; break;
    case 0x0A6: take = fb.s0; break;
    case 0x0A8: take = !fa.s1; break;
    case 0x0AA: take = fa.s1; break;
    case 0x0AC: take = !fb.s1; break;
    case 0x0AE: take = fb.s1; break;
    case 0x0B0: take = (dp & 0xF) == 0x0; break;
    case 0x0B1: take = (dp & 0xF) != 0x0; break;
    case 0x0B2: take = (dp & 0xF) == 0xF; break;
    case 0x0B3: take = (dp & 0xF) != 0xF; break;
    case 0x0B4: take = true; break;
    case 0x0B8: take = true; break;
    case 0x0BC: take = !(sr & RQM); break;
    case 0x0BE: take = sr & RQM; break;
    default: break;
    }
    if (take) pc = kind == Model::uPD96050 ? (uint16_t)((pc & 0x2000) | (na & 0x1FFF)) : (uint16_t)(na & pc_mask);
}

uint8_t NecDSP::readData() {
    if (sr & DRC) {
        sr &= (uint16_t)~RQM;
        return (uint8_t)dr;
    }
    if (!(sr & DRS)) {
        sr |= DRS;
        return (uint8_t)dr;
    }
    sr &= (uint16_t)~(DRS | RQM);
    return (uint8_t)(dr >> 8);
}

void NecDSP::writeData(uint8_t v) {
    if (sr & DRC) {
        dr = (uint16_t)((dr & 0xFF00) | v);
        sr &= (uint16_t)~RQM;
        return;
    }
    if (!(sr & DRS)) {
        dr = (uint16_t)((dr & 0xFF00) | v);
        sr |= DRS;
        return;
    }
    dr = (uint16_t)((dr & 0x00FF) | v << 8);
    sr &= (uint16_t)~(DRS | RQM);
}

uint8_t NecDSP::readRAM(uint16_t address) const {
    const uint16_t w = ramWord((uint16_t)(address >> 1));
    return (address & 1) ? (uint8_t)(w >> 8) : (uint8_t)w;
}

void NecDSP::writeRAM(uint16_t address, uint8_t value) {
    ram[((address >> 1) & ram_mask) * 2 + (address & 1)] = value;
}

void NecDSP::serialize(State& s) {
    s.tag("NDSP");
    s.all(pc, rp, dp, stack, a, b, tr, trb, k, l, m, n, fa, fb, sr, dr, si, so, budget);
    if (!own_ram.empty()) s.io(own_ram);
}

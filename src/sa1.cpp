#include "sa1.hpp"
#include "state.hpp"

#include "mirror.hpp"

SA1::SA1(const uint8_t* rom_data, std::size_t size, std::vector<uint8_t>& bw)
    : rom(rom_data), rom_size(size), bwram(bw) {
    cpu.connectBus(&bus);
    cpu.setInternalClocks(2);
    reset();
}

void SA1::reset() {
    iram.fill(0);
    budget = 0;
    ccnt = 0x20;
    sie = scnt = cie = 0;
    sfr_flags = cfr_flags = 0;
    crv = cnv = civ = snv = siv = 0;
    prev_nmi = false;
    tmc = 0;
    hcnt = vcnt = 0;
    timer_h = timer_v = timer_clock = 0;
    latched_h = latched_v = 0;
    mmc = {{0, 1, 2, 3}};
    bmaps = bmap = 0;
    sbwe = cbwe = bwpa = 0;
    siwp = ciwp = 0;
    dcnt = cdma = 0;
    sda = dda = 0;
    dtc = 0;
    bbf = 0;
    brf.fill(0);
    brf_row = brf_tile = 0;
    mcnt = 0;
    ma = mb = 0;
    mr = 0;
    overflow = false;
    vbd = 0;
    vda = 0;
    vbit = 0;
}

std::size_t SA1::romOffset(uint8_t bank, uint16_t addr) const {
    if (!(bank & 0x40)) {
        // LoROM windows: $00-$1F -> C, $20-$3F -> D, $80-$9F -> E, $A0-$BF -> F
        const int area = ((bank >> 6) & 2) | ((bank >> 5) & 1);
        const uint8_t reg = mmc[area];
        const std::size_t block = (reg & 0x80) ? (reg & 7) : (std::size_t)area;
        return block * 0x100000 + (std::size_t)(bank & 0x1F) * 0x8000 + (addr & 0x7FFF);
    }
    const int area = (bank >> 4) & 3;                  // $C0/$D0/$E0/$F0
    return (std::size_t)(mmc[area] & 7) * 0x100000 + ((std::size_t)(bank & 0x0F) << 16) + addr;
}

uint8_t SA1::romByte(std::size_t offset) const {
    return rom_size ? rom[mirrorOffset(offset, rom_size)] : 0;
}

uint8_t SA1::bwByte(std::size_t offset) const {
    return bwram.empty() ? 0 : bwram[mirrorOffset(offset, bwram.size())];
}

void SA1::bwWrite(std::size_t offset, uint8_t v, bool from_snes) {
    if (bwram.empty()) return;
    offset = mirrorOffset(offset, bwram.size());
    const std::size_t protected_size = (std::size_t)256 << (bwpa & 0x0F);
    const bool enabled = from_snes ? (sbwe & 0x80) : (cbwe & 0x80);
    if (!enabled && offset < protected_size) return;
    bwram[offset] = v;
}

// The $60-$6F view packs 2 or 4 pixels into each BW-RAM byte.
uint8_t SA1::bitmapRead(std::size_t pixel) const {
    if (bbf & 0x80) return (bwByte(pixel >> 2) >> ((pixel & 3) * 2)) & 3;
    return (bwByte(pixel >> 1) >> ((pixel & 1) * 4)) & 15;
}

void SA1::bitmapWrite(std::size_t pixel, uint8_t v) {
    if (bwram.empty()) return;
    if (bbf & 0x80) {
        const std::size_t at = mirrorOffset(pixel >> 2, bwram.size());
        const int shift = (int)(pixel & 3) * 2;
        bwram[at] = (uint8_t)((bwram[at] & ~(3 << shift)) | ((v & 3) << shift));
    } else {
        const std::size_t at = mirrorOffset(pixel >> 1, bwram.size());
        const int shift = (int)(pixel & 1) * 4;
        bwram[at] = (uint8_t)((bwram[at] & ~(15 << shift)) | ((v & 15) << shift));
    }
}

void SA1::iramWrite(uint16_t offset, uint8_t v, bool from_snes) {
    offset &= 0x7FF;
    const uint8_t mask = from_snes ? siwp : ciwp;
    if (!((mask >> (offset >> 8)) & 1)) return;
    iram[offset] = v;
}

bool SA1::snesRead(uint32_t address, uint8_t& value) {
    const uint8_t bank = (uint8_t)(address >> 16);
    const uint16_t a = (uint16_t)address;

    // character conversion type 1 hands out converted tiles to the SNES DMA
    const bool converting = (dcnt & 0xB0) == 0xA0 && !(cdma & 0x80);

    if (!(bank & 0x40)) {
        if (a == 0x230E) return false;
        if (a >= 0x2200 && a < 0x2400) { value = readRegister(a, true); return true; }
        if (a >= 0x3000 && a < 0x3800) { value = iram[a & 0x7FF]; return true; }
        if (a >= 0x6000 && a < 0x8000) {
            const std::size_t off = (std::size_t)(bmaps & 0x1F) * 0x2000 + (a - 0x6000);
            const std::size_t start = (sda >> 16) >= 0x40 ? (sda & 0x0FFFFF) : (std::size_t)(bmaps & 0x1F) * 0x2000 + ((sda & 0xFFFF) - 0x6000);
            value = (converting && off >= start) ? charConvertByte(off - start) : bwByte(off);
            return true;
        }
        if (a >= 0x8000) { value = romByte(romOffset(bank, a)); return true; }
        return false;
    }
    if (bank >= 0xC0) { value = romByte(romOffset(bank, a)); return true; }
    if (bank >= 0x40 && bank < 0x50) {
        const std::size_t off = ((std::size_t)(bank & 0x0F) << 16) | a;
        const std::size_t start = sda & 0x0FFFFF;
        value = (converting && (sda >> 16) >= 0x40 && off >= start) ? charConvertByte(off - start) : bwByte(off);
        return true;
    }
    return false;
}

bool SA1::snesWrite(uint32_t address, uint8_t value) {
    const uint8_t bank = (uint8_t)(address >> 16);
    const uint16_t a = (uint16_t)address;
    if (!(bank & 0x40)) {
        if (a >= 0x2200 && a < 0x2400) { writeRegister(a, value, true); return true; }
        if (a >= 0x3000 && a < 0x3800) { iramWrite(a, value, true); return true; }
        if (a >= 0x6000 && a < 0x8000) { bwWrite((std::size_t)(bmaps & 0x1F) * 0x2000 + (a - 0x6000), value, true); return true; }
        return a >= 0x8000;
    }
    if (bank >= 0x40 && bank < 0x50) {
        bwWrite(((std::size_t)(bank & 0x0F) << 16) | a, value, true);
        return true;
    }
    return bank >= 0xC0;
}

bool SA1::snesVector(uint32_t address, uint8_t& value) {
    if ((address >> 16) != 0) return false;
    const uint16_t a = (uint16_t)address;
    if ((scnt & 0x10) && (a == 0xFFEA || a == 0xFFEB)) {
        value = (a & 1) ? (uint8_t)(snv >> 8) : (uint8_t)snv;
        return true;
    }
    if ((scnt & 0x40) && (a == 0xFFEE || a == 0xFFEF)) {
        value = (a & 1) ? (uint8_t)(siv >> 8) : (uint8_t)siv;
        return true;
    }
    return false;
}

bool SA1::snesIRQ() const {
    return ((sfr_flags & 0x80) && (sie & 0x80)) || ((sfr_flags & 0x20) && (sie & 0x20));
}

uint8_t SA1::Bus::read(uint32_t address) { return sa1.sa1Read(address); }
void SA1::Bus::write(uint32_t address, uint8_t value) { sa1.sa1Write(address, value); }

uint8_t SA1::Bus::readVector(uint32_t address) {
    const uint16_t a = (uint16_t)address;
    switch (a) {
    case 0xFFFC: return (uint8_t)sa1.crv;
    case 0xFFFD: return (uint8_t)(sa1.crv >> 8);
    case 0xFFEA: case 0xFFFA: return (uint8_t)sa1.cnv;
    case 0xFFEB: case 0xFFFB: return (uint8_t)(sa1.cnv >> 8);
    case 0xFFEE: case 0xFFFE: return (uint8_t)sa1.civ;
    case 0xFFEF: case 0xFFFF: return (uint8_t)(sa1.civ >> 8);
    default: return sa1.sa1Read(address);
    }
}

int SA1::Bus::accessClocks(uint32_t address) const {
    const uint8_t bank = (uint8_t)(address >> 16);
    const uint16_t a = (uint16_t)address;
    if ((bank >= 0x40 && bank < 0x70) || (!(bank & 0x40) && a >= 0x6000 && a < 0x8000)) return 4;   // BW-RAM
    return 2;
}

uint8_t SA1::sa1Read(uint32_t address) {
    const uint8_t bank = (uint8_t)(address >> 16);
    const uint16_t a = (uint16_t)address;
    if (!(bank & 0x40)) {
        if (a < 0x0800) return iram[a];
        if (a >= 0x2200 && a < 0x2400) return readRegister(a, false);
        if (a >= 0x3000 && a < 0x3800) return iram[a & 0x7FF];
        if (a >= 0x6000 && a < 0x8000) {
            if (bmap & 0x80) return bitmapRead((std::size_t)(bmap & 0x7F) * 0x2000 + (a - 0x6000));
            return bwByte((std::size_t)(bmap & 0x1F) * 0x2000 + (a - 0x6000));
        }
        if (a >= 0x8000) return romByte(romOffset(bank, a));
        return 0;
    }
    if (bank >= 0xC0) return romByte(romOffset(bank, a));
    if (bank < 0x50) return bwByte(((std::size_t)(bank & 0x0F) << 16) | a);
    if (bank >= 0x60 && bank < 0x70) return bitmapRead(((std::size_t)(bank & 0x0F) << 16) | a);
    return 0;
}

void SA1::sa1Write(uint32_t address, uint8_t value) {
    const uint8_t bank = (uint8_t)(address >> 16);
    const uint16_t a = (uint16_t)address;
    if (!(bank & 0x40)) {
        if (a < 0x0800) { iramWrite(a, value, false); return; }
        if (a >= 0x2200 && a < 0x2400) { writeRegister(a, value, false); return; }
        if (a >= 0x3000 && a < 0x3800) { iramWrite(a, value, false); return; }
        if (a >= 0x6000 && a < 0x8000) {
            if (bmap & 0x80) bitmapWrite((std::size_t)(bmap & 0x7F) * 0x2000 + (a - 0x6000), value);
            else bwWrite((std::size_t)(bmap & 0x1F) * 0x2000 + (a - 0x6000), value, false);
        }
        return;
    }
    if (bank >= 0x40 && bank < 0x50) bwWrite(((std::size_t)(bank & 0x0F) << 16) | a, value, false);
    else if (bank >= 0x60 && bank < 0x70) bitmapWrite(((std::size_t)(bank & 0x0F) << 16) | a, value);
}

uint8_t SA1::readRegister(uint16_t addr, bool from_snes) {
    switch (addr) {
    case 0x2300: return (uint8_t)(sfr_flags | (scnt & 0x5F));
    case 0x2301: return (uint8_t)(cfr_flags | (ccnt & 0x0F));
    case 0x2302: latched_h = (uint16_t)timer_h; latched_v = (uint16_t)timer_v; return (uint8_t)latched_h;
    case 0x2303: return (uint8_t)(latched_h >> 8);
    case 0x2304: return (uint8_t)latched_v;
    case 0x2305: return (uint8_t)(latched_v >> 8);
    case 0x2306: case 0x2307: case 0x2308: case 0x2309: case 0x230A:
        return (uint8_t)((uint64_t)mr >> ((addr - 0x2306) * 8));
    case 0x230B: return overflow ? 0x80 : 0x00;
    case 0x230C: return (uint8_t)vlPeek();
    case 0x230D: {
        const uint8_t v = (uint8_t)(vlPeek() >> 8);
        if (vbd & 0x80) vbit += (vbd & 0x0F) ? (vbd & 0x0F) : 16;
        return v;
    }
    case 0x230E: return 0x23;
    default:
        (void)from_snes;
        return 0;
    }
}

void SA1::writeRegister(uint16_t addr, uint8_t v, bool from_snes) {
    (void)from_snes;
    switch (addr) {
    case 0x2200: {
        const uint8_t old = ccnt;
        ccnt = v;
        if (v & 0x80) cfr_flags |= 0x80;
        if (v & 0x10) cfr_flags |= 0x10;
        if ((old & 0x20) && !(v & 0x20)) startCPU();
        break;
    }
    case 0x2201: sie = v; break;
    case 0x2202:
        if (v & 0x80) sfr_flags &= (uint8_t)~0x80;
        if (v & 0x20) sfr_flags &= (uint8_t)~0x20;
        break;
    case 0x2203: crv = (uint16_t)((crv & 0xFF00) | v); break;
    case 0x2204: crv = (uint16_t)((crv & 0x00FF) | (v << 8)); break;
    case 0x2205: cnv = (uint16_t)((cnv & 0xFF00) | v); break;
    case 0x2206: cnv = (uint16_t)((cnv & 0x00FF) | (v << 8)); break;
    case 0x2207: civ = (uint16_t)((civ & 0xFF00) | v); break;
    case 0x2208: civ = (uint16_t)((civ & 0x00FF) | (v << 8)); break;
    case 0x2209:
        scnt = v;
        if (v & 0x80) sfr_flags |= 0x80;
        break;
    case 0x220A: cie = v; break;
    case 0x220B: cfr_flags &= (uint8_t)~(v & 0xF0); break;
    case 0x220C: snv = (uint16_t)((snv & 0xFF00) | v); break;
    case 0x220D: snv = (uint16_t)((snv & 0x00FF) | (v << 8)); break;
    case 0x220E: siv = (uint16_t)((siv & 0xFF00) | v); break;
    case 0x220F: siv = (uint16_t)((siv & 0x00FF) | (v << 8)); break;
    case 0x2210: tmc = v; break;
    case 0x2211: timer_h = timer_v = 0; timer_clock = 0; break;
    case 0x2212: hcnt = (uint16_t)((hcnt & 0x100) | v); break;
    case 0x2213: hcnt = (uint16_t)((hcnt & 0x0FF) | ((v & 1) << 8)); break;
    case 0x2214: vcnt = (uint16_t)((vcnt & 0x100) | v); break;
    case 0x2215: vcnt = (uint16_t)((vcnt & 0x0FF) | ((v & 1) << 8)); break;
    case 0x2220: case 0x2221: case 0x2222: case 0x2223: mmc[addr - 0x2220] = v; break;
    case 0x2224: bmaps = v; break;
    case 0x2225: bmap = v; break;
    case 0x2226: sbwe = v; break;
    case 0x2227: cbwe = v; break;
    case 0x2228: bwpa = v; break;
    case 0x2229: siwp = v; break;
    case 0x222A: ciwp = v; break;
    case 0x2230: dcnt = v; break;
    case 0x2231:
        cdma = v;
        if (v & 0x80) { dcnt &= (uint8_t)~0x80; brf_row = brf_tile = 0; }   // end of character conversion
        break;
    case 0x2232: sda = (sda & 0xFFFF00) | v; break;
    case 0x2233: sda = (sda & 0xFF00FF) | ((uint32_t)v << 8); break;
    case 0x2234: sda = (sda & 0x00FFFF) | ((uint32_t)v << 16); break;
    case 0x2235: dda = (dda & 0xFFFF00) | v; break;
    case 0x2236:
        dda = (dda & 0xFF00FF) | ((uint32_t)v << 8);
        if (dcnt & 0x80) {
            if (dcnt & 0x20) {
                if (!(dcnt & 0x10)) sfr_flags |= 0x20;   // type 1: tell the SNES to start its DMA
                brf_row = brf_tile = 0;
            } else if (!(dcnt & 0x04)) {
                runDMA();
            }
        }
        break;
    case 0x2237:
        dda = (dda & 0x00FFFF) | ((uint32_t)v << 16);
        if ((dcnt & 0xA4) == 0x84) runDMA();
        break;
    case 0x2238: dtc = (uint16_t)((dtc & 0xFF00) | v); break;
    case 0x2239: dtc = (uint16_t)((dtc & 0x00FF) | (v << 8)); break;
    case 0x223F: bbf = v; break;
    case 0x2250:
        if (v & 0x02) {
            mr = 0;
            if (!(mcnt & 0x02)) overflow = false;
        }
        mcnt = v;
        break;
    case 0x2251: ma = (uint16_t)((ma & 0xFF00) | v); break;
    case 0x2252: ma = (uint16_t)((ma & 0x00FF) | (v << 8)); break;
    case 0x2253: mb = (uint16_t)((mb & 0xFF00) | v); break;
    case 0x2254: mb = (uint16_t)((mb & 0x00FF) | (v << 8)); runMath(); break;
    case 0x2258:
        vbd = v;
        if (!(v & 0x80)) vbit += (v & 0x0F) ? (v & 0x0F) : 16;
        break;
    case 0x2259: vda = (vda & 0xFFFF00) | v; break;
    case 0x225A: vda = (vda & 0xFF00FF) | ((uint32_t)v << 8); break;
    case 0x225B: vda = (vda & 0x00FFFF) | ((uint32_t)v << 16); vbit = 0; break;
    default:
        if (addr >= 0x2240 && addr < 0x2250) {
            brf[addr - 0x2240] = v;
            if ((addr & 7) == 7) charConvertRow();
        }
        break;
    }
}

void SA1::startCPU() {
    cpu.reset();
    prev_nmi = false;
}

void SA1::updateCPUInterrupts() {
    const bool irq = ((cfr_flags & 0x80) && (cie & 0x80)) || ((cfr_flags & 0x40) && (cie & 0x40)) ||
                     ((cfr_flags & 0x20) && (cie & 0x20));
    cpu.setIRQLine(irq);
    const bool nmi = (cfr_flags & 0x10) && (cie & 0x10);
    if (nmi && !prev_nmi) cpu.nmi();
    prev_nmi = nmi;
}

void SA1::runDMA() {
    const int source = dcnt & 3;
    for (uint32_t i = 0; i < dtc; ++i) {
        uint8_t v = 0;
        const uint32_t s = sda + i;
        switch (source) {
        case 0: v = romByte(romOffset((uint8_t)(s >> 16), (uint16_t)s)); break;
        case 1: v = bwByte(s & 0x0FFFFF); break;
        default: v = iram[s & 0x7FF]; break;
        }
        if (dcnt & 0x04) bwWrite((dda + i) & 0x0FFFFF, v, false);
        else iram[(dda + i) & 0x7FF] = v;
    }
    cfr_flags |= 0x20;
}

void SA1::runMath() {
    if (mcnt & 0x02) {                                      // multiply-accumulate (40-bit)
        mr += (int64_t)(int16_t)ma * (int16_t)mb;
        const int64_t limit = (int64_t)1 << 39;
        if (mr >= limit || mr < -limit) {
            overflow = true;
            mr &= (((int64_t)1 << 40) - 1);
            if (mr >= limit) mr -= (int64_t)1 << 40;
        }
    } else if (mcnt & 0x01) {                               // signed / unsigned divide
        if (mb == 0) {
            mr = 0;
        } else {
            int32_t q = (int16_t)ma / (int32_t)mb;
            int32_t r = (int16_t)ma % (int32_t)mb;
            if (r < 0) { r += mb; --q; }
            mr = (int64_t)(((uint32_t)(uint16_t)r << 16) | (uint16_t)q);
        }
        ma = 0;
    } else {                                                // signed multiply
        mr = (int64_t)(int16_t)ma * (int16_t)mb;
    }
    mb = 0;
}

uint8_t SA1::charConvertByte(std::size_t index) const {
    const int bpp = (cdma & 3) == 0 ? 8 : ((cdma & 3) == 1 ? 4 : 2);
    const std::size_t per_line = (std::size_t)1 << ((cdma >> 2) & 7);
    const std::size_t char_bytes = (std::size_t)bpp * 8;
    const std::size_t ch = index / char_bytes, b = index % char_bytes;
    const std::size_t tx = ch % per_line, ty = ch / per_line;
    const int plane = (int)((b >> 4) * 2 + (b & 1));
    const std::size_t row = (b >> 1) & 7;
    const std::size_t line_bytes = per_line * (std::size_t)bpp;
    std::size_t base = (sda >> 16) >= 0x40 ? (sda & 0x0FFFFF) : (std::size_t)(bmaps & 0x1F) * 0x2000 + ((sda & 0xFFFF) - 0x6000);
    base += (ty * 8 + row) * line_bytes + tx * (std::size_t)bpp;

    uint8_t out = 0;
    for (int px = 0; px < 8; ++px) {
        uint8_t value;
        if (bpp == 8) value = bwByte(base + px);
        else if (bpp == 4) value = (bwByte(base + (px >> 1)) >> ((px & 1) * 4)) & 15;
        else value = (bwByte(base + (px >> 2)) >> ((px & 3) * 2)) & 3;
        out |= (uint8_t)(((value >> plane) & 1) << (7 - px));
    }
    return out;
}

void SA1::charConvertRow() {
    const int bpp = (cdma & 3) == 0 ? 8 : ((cdma & 3) == 1 ? 4 : 2);
    const int half = brf_row & 1;                           // rows alternate between the two halves
    const uint32_t char_bytes = (uint32_t)bpp * 8;
    const uint32_t base = dda + (uint32_t)brf_tile * char_bytes + (uint32_t)(brf_row & 7) * 2;
    for (int p = 0; p < bpp; ++p) {
        uint8_t bits = 0;
        for (int px = 0; px < 8; ++px) bits |= (uint8_t)(((brf[half * 8 + px] >> p) & 1) << (7 - px));
        iram[(base + (p >> 1) * 16 + (p & 1)) & 0x7FF] = bits;
    }
    if (++brf_row == 8) {
        brf_row = 0;
        ++brf_tile;
    }
}

uint16_t SA1::vlPeek() const {
    const uint32_t byte = vda + (vbit >> 3);
    uint32_t bits = 0;
    for (int i = 0; i < 3; ++i) {
        const uint32_t a = byte + (uint32_t)i;
        const uint8_t bank = (uint8_t)(a >> 16);
        bits |= (uint32_t)romByte(romOffset(bank, (uint16_t)a)) << (8 * i);
    }
    return (uint16_t)(bits >> (vbit & 7));
}

void SA1::tickTimer(int clocks) {
    if (!(tmc & 0x03)) return;
    timer_clock += clocks;
    while (timer_clock >= 4) {
        timer_clock -= 4;
        if (++timer_h >= 341) {
            timer_h = 0;
            if (++timer_v >= 262) timer_v = 0;
        }
        const bool h_ok = !(tmc & 0x01) || timer_h == hcnt;
        const bool v_ok = !(tmc & 0x02) || timer_v == vcnt;
        if (h_ok && v_ok && ((tmc & 0x01) || timer_h == 0)) cfr_flags |= 0x40;
    }
}

void SA1::run(int64_t master_clocks) {
    tickTimer((int)master_clocks);
    if (!running()) {
        budget = 0;
        return;
    }
    budget += master_clocks;
    while (budget > 0 && running()) {
        updateCPUInterrupts();
        budget -= cpu.step();
    }
}

void SA1::serialize(State& s) {
    s.tag("SA1 ");
    s.all(iram, budget, ccnt, sie, scnt, cie, sfr_flags, cfr_flags, crv, cnv, civ, snv, siv, prev_nmi);
    s.all(tmc, hcnt, vcnt, timer_h, timer_v, timer_clock, latched_h, latched_v);
    s.all(mmc, bmaps, bmap, sbwe, cbwe, bwpa, siwp, ciwp);
    s.all(dcnt, cdma, sda, dda, dtc, bbf, brf, brf_row, brf_tile, mcnt, ma, mb, mr, overflow, vbd, vda, vbit);
    cpu.serialize(s);
}

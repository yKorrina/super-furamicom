#include "bus.hpp"
#include "state.hpp"

#include "apu.hpp"
#include "cartridge.hpp"
#include "ppu.hpp"

#include <algorithm>
#include <random>

namespace {

constexpr int kLineClocks = 1364;
constexpr int kRenderPoint = 1100;
constexpr int kHDMASetupPoint = 12;
constexpr int kHDMAPoint = 1104;
constexpr int kHDMADMARequestDelay = 16;
constexpr int kVIRQPoint = 10;
constexpr int kNMIFlagPoint = 2;
constexpr int kNMIEdgePoint = kNMIFlagPoint + 4;
constexpr int kIRQHoldClocks = 4;
constexpr int kAutoJoyTick = 128;
constexpr int kAutoJoyLast = 33;

constexpr int refreshPoint(int line) {
    const int phase = ((unsigned)line * kLineClocks) & 7;
    return 538 - phase;
}

// B-bus register offsets touched by each DMA transfer mode
constexpr uint8_t kPattern[8][4] = {
    {0, 0, 0, 0}, {0, 1, 0, 1}, {0, 0, 0, 0}, {0, 0, 1, 1},
    {0, 1, 2, 3}, {0, 1, 0, 1}, {0, 0, 0, 0}, {0, 0, 1, 1},
};
constexpr int kUnitSize[8] = {1, 2, 2, 4, 4, 4, 2, 4};

} // namespace

Bus::Bus(PPU& p, APU& a) : ppu(p), apu(a), wram(0x20000, 0) {
    reset();
}

void Bus::setTraceEnabled(bool on) {
    if (on == trace_enabled) return;
    if (on) trace_data = std::make_unique<Trace>();
    else trace_data.reset();
    trace_enabled = on;
}

const Bus::Trace& Bus::trace() const {
    static constexpr Trace empty{};
    return trace_enabled ? *trace_data : empty;
}

void Bus::decayTrace() {
    if (!trace_enabled) return;
    Trace& t = *trace_data;
    const auto fade = [](auto& heat) {
        for (auto& v : heat) v = (v * 15) >> 4;
    };
    fade(t.wram_r);
    fade(t.wram_w);
    fade(t.bus_r);
    fade(t.bus_w);
    fade(t.bbus_r);
    fade(t.bbus_w);
    t.dma_mask_frame = 0;
    t.nmi_seen = t.irq_seen = t.reset_seen = false;
}

static void bump(uint8_t& heat) {
    if (heat != 255) ++heat;
}

void Bus::traceAccess(uint32_t address, uint8_t value, bool writing) {
    Trace& t = *trace_data;
    t.has_access = true;
    t.last_addr = address & 0xFFFFFF;
    t.last_data = value;
    t.last_write = writing;
    bump((writing ? t.bus_w : t.bus_r)[t.last_addr >> 8]);
    const uint8_t bank = (uint8_t)(address >> 16);
    const uint16_t a = (uint16_t)address;
    auto& heat = writing ? t.wram_w : t.wram_r;
    if (bank == 0x7E || bank == 0x7F) bump(heat[((bank & 1) << 11) | (a >> 5)]);
    else if (!(bank & 0x40) && a < 0x2000) bump(heat[a >> 5]);
}

void Bus::traceBAccess(uint8_t reg, uint8_t value, bool writing) {
    Trace& t = *trace_data;
    t.has_b_access = true;
    t.last_b_addr = reg;
    t.last_b_data = value;
    t.last_b_write = writing;
    bump((writing ? t.bbus_w : t.bbus_r)[reg]);
    if (reg < 0x40) t.ppu = {reg, value, writing, true};
    else if (reg < 0x80) t.apu = {reg, value, writing, true};
    else if (reg == 0x80) {
        const uint32_t offset = writing ? wram_addr : (wram_addr - 1) & 0x1FFFF;
        bump((writing ? t.wram_w : t.wram_r)[offset >> 5]);
    }
}

void Bus::reset() {
    switch (power_on_ram) {
    case PowerOnRAM::Pattern:
        std::fill(wram.begin(), wram.end(), (uint8_t)0x55);
        break;
    case PowerOnRAM::Zero:
        std::fill(wram.begin(), wram.end(), (uint8_t)0x00);
        break;
    case PowerOnRAM::Random: {
        uint32_t seed = (uint32_t)std::random_device{}() | 1u;
        for (auto& b : wram) {
            seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
            b = (uint8_t)seed;
        }
        break;
    }
    }
    resetRegisters();
}

void Bus::softReset() {
    // the reset line clears the CPU-side registers but leaves RAM alone
    resetRegisters();
}

void Bus::resetRegisters() {
    if (trace_enabled) {
        *trace_data = {};
        trace_data->reset_seen = true;
    }
    wram_addr = 0;
    mdr = 0;
    h = 0;
    event_at = 0;
    v = 0;
    stall = 0;
    frames = 0;
    frame_ready = false;
    in_vblank = false;
    irq_control = 0;
    htime = vtime = 0x1FF;
    nmi_flag = irq_flag = nmi_edge = false;
    nmi_poll_pending = false;
    irq_hold_until = 0;
    mul_a = 0xFF;
    dividend = 0xFFFF;
    quotient = product = 0;
    wrio = 0xFF;
    fast_rom = false;
    hdma_enable = 0;
    cpu_dma_request = 0;
    cpu_dma_armed = false;
    dma_pending = 0;
    dma_transferring = false;
    hdma_request = 0;
    for (auto& c : channels) c = DMAChannel{};
    for (auto& p : ports) p.reset();
    auto_read = {};
    strobe = false;
    autojoy_active = false;
    autojoy_sample = 0;
    visible_lines = 224;
}

void Bus::setPAL(bool pal) {
    lines_per_frame = pal ? 312 : 262;
}

int Bus::accessClocks(uint32_t address) const {
    const uint8_t bank = (uint8_t)(address >> 16);
    const uint16_t a = (uint16_t)address;
    if (!(bank & 0x40)) {
        if (a < 0x2000) return 8;
        if (a < 0x4000) return 6;
        if (a < 0x4200) return 12;           // old-style joypad ports are slow
        if (a < 0x6000) return 6;
        if (a < 0x8000) return 8;
        return ((bank & 0x80) && fast_rom) ? 6 : 8;
    }
    if (bank >= 0xC0) return fast_rom ? 6 : 8;
    return 8;
}

uint8_t Bus::readCart(uint32_t address) {
    uint8_t value = mdr;
    if (cartridge && cartridge->read(address, value)) return value;
    return mdr;
}

uint8_t Bus::read(uint32_t address) {
    const uint8_t bank = (uint8_t)(address >> 16);
    const uint16_t a = (uint16_t)address;
    uint8_t value;
    if (bank == 0x7E || bank == 0x7F) {
        value = wram[((bank & 1) << 16) | a];
    } else if (!(bank & 0x40) && a < 0x2000) {
        value = wram[a];
    } else if (!(bank & 0x40) && a >= 0x2100 && a < 0x2200) {
        value = readB((uint8_t)a);
    } else if (!(bank & 0x40) && a >= 0x4000 && a < 0x4400) {
        value = readIO(a);
    } else {
        value = readCart(address);
    }
    mdr = value;
    if (trace_enabled) traceAccess(address, value, false);
    return value;
}

void Bus::write(uint32_t address, uint8_t value) {
    const uint8_t bank = (uint8_t)(address >> 16);
    const uint16_t a = (uint16_t)address;
    mdr = value;
    if (trace_enabled) traceAccess(address, value, true);
    if (bank == 0x7E || bank == 0x7F) {
        wram[((bank & 1) << 16) | a] = value;
    } else if (!(bank & 0x40) && a < 0x2000) {
        wram[a] = value;
    } else if (!(bank & 0x40) && a >= 0x2100 && a < 0x2200) {
        writeB((uint8_t)a, value);
    } else if (!(bank & 0x40) && a >= 0x4000 && a < 0x4400) {
        writeIO(a, value);
    } else if (cartridge) {
        cartridge->write(address, value);
    }
}

void Bus::cpuWrite(uint32_t address, uint8_t value) {
    if ((address & 0x40FFFF) != 0x420B) {
        write(address, value);
        return;
    }
    mdr = value;
    cpu_dma_request = value;
    cpu_dma_armed = false;
}

void Bus::cycle(int clocks) {
    if (cpu_dma_armed) {
        const uint8_t request = cpu_dma_request;
        cpu_dma_armed = false;
        cpu_dma_request = 0;
        const auto line = (frames - in_vblank) * lines_per_frame + v;
        const int alignment = 8 - ((line * kLineClocks + h) & 7);
        const int dma_clocks = runDMA(request, alignment);
        // The first resumed CPU cycle starts on the next edge, even at an exact multiple.
        advance(clocks - dma_clocks % clocks);
    } else if (cpu_dma_request) {
        // A request lets one more CPU cycle complete before DMA takes the bus.
        cpu_dma_armed = true;
    }
    advance(clocks);
}

uint8_t Bus::readVector(uint32_t address) {
    uint8_t value;
    if (cartridge && cartridge->vectorOverride(address, value)) {
        mdr = value;
        if (trace_enabled) traceAccess(address, value, false);
        return value;
    }
    return read(address);
}

uint8_t Bus::peek(uint32_t address) {
    const uint8_t bank = (uint8_t)(address >> 16);
    const uint16_t a = (uint16_t)address;
    if (bank == 0x7E || bank == 0x7F) return wram[((bank & 1) << 16) | a];
    if (!(bank & 0x40) && a < 0x2000) return wram[a];
    if (!(bank & 0x40) && a >= 0x2000 && a < 0x6000) return 0;    // don't poke I/O from a viewer
    uint8_t value = 0;
    if (cartridge && !cartridge->volatileAt(address)) cartridge->read(address, value);
    return value;
}

uint8_t Bus::readB(uint8_t reg) {
    uint8_t value = mdr;
    if (reg < 0x40) {
        if (reg == 0x37) {                                 // SLHV: latch the counters
            if (wrio & 0x80) ppu.latchCounters((uint16_t)(h >> 2), (uint16_t)v);
        } else {
            value = ppu.read(reg, mdr);
        }
    } else if (reg < 0x80) {
        apu.sync();
        value = apu.readPort(reg & 3);
    } else if (reg == 0x80) {
        value = wram[wram_addr];
        wram_addr = (wram_addr + 1) & 0x1FFFF;
    } else if (reg >= 0x88 && reg < 0xA0 && cartridge) {
        if (!cartridge->readB(reg, value)) value = mdr;
    }
    if (trace_enabled) traceBAccess(reg, value, false);
    return value;
}

void Bus::writeB(uint8_t reg, uint8_t value) {
    if (trace_enabled) traceBAccess(reg, value, true);
    if (reg < 0x40) {
        if (reg != 0x15 && reg != 0x16 && reg != 0x17 && reg != 0x21) ppu.catchUp(h);
        ppu.write(reg, value);
        return;
    }
    if (reg < 0x80) {
        apu.sync();
        apu.writePort(reg & 3, value);
        return;
    }
    switch (reg) {
    case 0x80:
        wram[wram_addr] = value;
        wram_addr = (wram_addr + 1) & 0x1FFFF;
        break;
    case 0x81: wram_addr = (wram_addr & 0x1FF00) | value; break;
    case 0x82: wram_addr = (wram_addr & 0x100FF) | (uint32_t)(value << 8); break;
    case 0x83: wram_addr = (wram_addr & 0x0FFFF) | (uint32_t)((value & 1) << 16); break;
    default:
        if (reg >= 0x88 && reg < 0xA0 && cartridge) cartridge->writeB(reg, value);
        break;
    }
}

// DMA's A-bus side cannot see the B-bus or the CPU's own registers
uint8_t Bus::readA(uint32_t address) {
    const uint8_t bank = (uint8_t)(address >> 16);
    const uint16_t a = (uint16_t)address;
    if (!(bank & 0x40) && ((a >= 0x2100 && a < 0x2200) || (a >= 0x4000 && a < 0x4400))) return mdr;
    return read(address);
}

void Bus::writeA(uint32_t address, uint8_t value) {
    const uint8_t bank = (uint8_t)(address >> 16);
    const uint16_t a = (uint16_t)address;
    if (!(bank & 0x40) && ((a >= 0x2100 && a < 0x2200) || (a >= 0x4000 && a < 0x4400))) return;
    write(address, value);
}

bool Bus::transferDMA(uint32_t address, uint8_t reg, bool to_a, uint8_t dma_mask) {
    const bool conflict = reg == 0x80 &&
                          ((address & 0xFE0000) == 0x7E0000 || (address & 0x40E000) == 0);
    if (dma_mask) {
        advance(4);
        if (!(dma_pending & dma_mask)) {
            advance(4);
            return false;
        }
    }
    const uint8_t value = to_a ? (conflict ? mdr : readB(reg)) : readA(address);
    if (dma_mask) {
        advance(4);
        if (!(dma_pending & dma_mask)) return false;
    }
    if (to_a) writeA(address, value);
    else if (!conflict) writeB(reg, value);
    return true;
}

uint8_t Bus::readIO(uint16_t a) {
    if (a == 0x4016) return (uint8_t)((mdr & 0xFC) | ports[0].clock(wrio & 0x40));
    if (a == 0x4017) return (uint8_t)((mdr & 0xE0) | 0x1C | ports[1].clock(wrio & 0x80));
    if (a >= 0x4300 && a < 0x4380) {
        const DMAChannel& c = channels[(a >> 4) & 7];
        switch (a & 0x0F) {
        case 0x0: return c.control;
        case 0x1: return c.bbus;
        case 0x2: return (uint8_t)c.a_addr;
        case 0x3: return (uint8_t)(c.a_addr >> 8);
        case 0x4: return c.a_bank;
        case 0x5: return (uint8_t)c.count;
        case 0x6: return (uint8_t)(c.count >> 8);
        case 0x7: return c.indirect_bank;
        case 0x8: return (uint8_t)c.table;
        case 0x9: return (uint8_t)(c.table >> 8);
        case 0xA: return c.line;
        case 0xB: case 0xF: return c.spare;
        default: return mdr;
        }
    }
    switch (a) {
    case 0x4210: {
        const uint8_t value = (uint8_t)((nmi_flag ? 0x80 : 0) | (mdr & 0x70) | 0x02);
        if (!nmi_poll_pending) nmi_flag = false;
        return value;
    }
    case 0x4211: {
        const uint8_t value = (uint8_t)((irq_flag ? 0x80 : 0) | (mdr & 0x7F));
        if (h >= irq_hold_until) irq_flag = false;
        return value;
    }
    case 0x4212: {
        const bool busy = (irq_control & 1) && autojoy_active;
        return (uint8_t)((vBlank() ? 0x80 : 0) | (hBlank() ? 0x40 : 0) | (busy ? 0x01 : 0) | (mdr & 0x3E));
    }
    case 0x4213: return wrio;
    case 0x4214: return (uint8_t)quotient;
    case 0x4215: return (uint8_t)(quotient >> 8);
    case 0x4216: return (uint8_t)product;
    case 0x4217: return (uint8_t)(product >> 8);
    case 0x4218: return (uint8_t)auto_read[0];
    case 0x4219: return (uint8_t)(auto_read[0] >> 8);
    case 0x421A: return (uint8_t)auto_read[1];
    case 0x421B: return (uint8_t)(auto_read[1] >> 8);
    case 0x421C: return (uint8_t)auto_read[2];
    case 0x421D: return (uint8_t)(auto_read[2] >> 8);
    case 0x421E: return (uint8_t)auto_read[3];
    case 0x421F: return (uint8_t)(auto_read[3] >> 8);
    default: return mdr;
    }
}

void Bus::writeIO(uint16_t a, uint8_t value) {
    if (a == 0x4016) {
        strobe = value & 1;
        setJoyLatch((irq_control & 1) && autojoy_active && autoJoyClock() < kAutoJoyTick);
        return;
    }
    if (a >= 0x4300 && a < 0x4380) {
        DMAChannel& c = channels[(a >> 4) & 7];
        switch (a & 0x0F) {
        case 0x0: c.control = value; break;
        case 0x1: c.bbus = value; break;
        case 0x2: c.a_addr = (uint16_t)((c.a_addr & 0xFF00) | value); break;
        case 0x3: c.a_addr = (uint16_t)((c.a_addr & 0x00FF) | (value << 8)); break;
        case 0x4: c.a_bank = value; break;
        case 0x5: c.count = (uint16_t)((c.count & 0xFF00) | value); break;
        case 0x6: c.count = (uint16_t)((c.count & 0x00FF) | (value << 8)); break;
        case 0x7: c.indirect_bank = value; break;
        case 0x8: c.table = (uint16_t)((c.table & 0xFF00) | value); break;
        case 0x9: c.table = (uint16_t)((c.table & 0x00FF) | (value << 8)); break;
        case 0xA: c.line = value; break;
        case 0xB: case 0xF: c.spare = value; break;
        default: break;
        }
        return;
    }
    switch (a) {
    case 0x4200: {
        const bool nmi_was = irq_control & 0x80;
        irq_control = value;
        if (autojoy_active) {
            const int elapsed = autoJoyClock();
            if (elapsed < kAutoJoyTick) setJoyLatch(value & 1);
            else if (elapsed >= 2 * kAutoJoyTick && !(value & 1)) autojoy_active = false;
        }
        event_at = 0;
        if (!(value & 0x30)) {
            irq_flag = false;
            irq_hold_until = 0;
        }
        if (!nmi_was && (value & 0x80) && nmi_flag && !nmi_poll_pending) raiseNMI();
        break;
    }
    case 0x4201:
        if ((wrio & 0x80) && !(value & 0x80)) ppu.latchCounters((uint16_t)(h >> 2), (uint16_t)v);
        wrio = value;
        break;
    case 0x4202: mul_a = value; break;
    case 0x4203:
        product = (uint16_t)(mul_a * value);
        quotient = value;
        break;
    case 0x4204: dividend = (uint16_t)((dividend & 0xFF00) | value); break;
    case 0x4205: dividend = (uint16_t)((dividend & 0x00FF) | (value << 8)); break;
    case 0x4206:
        if (value == 0) {
            quotient = 0xFFFF;
            product = dividend;
        } else {
            quotient = (uint16_t)(dividend / value);
            product = (uint16_t)(dividend % value);
        }
        break;
    case 0x4207: htime = (uint16_t)((htime & 0x100) | value); event_at = 0; break;
    case 0x4208: htime = (uint16_t)((htime & 0x0FF) | ((value & 1) << 8)); event_at = 0; break;
    case 0x4209: vtime = (uint16_t)((vtime & 0x100) | value); break;
    case 0x420A: vtime = (uint16_t)((vtime & 0x0FF) | ((value & 1) << 8)); break;
    case 0x420B: runDMA(value); break;
    case 0x420C: hdma_enable = value; break;
    case 0x420D: fast_rom = value & 1; break;
    default: break;
    }
}

int Bus::runDMA(uint8_t mask, int alignment) {
    if (!mask) return 0;
    if (trace_enabled) trace_data->dma_mask_frame |= mask;
    dma_pending = mask;
    dma_transferring = alignment != 0;
    int dma_clocks = advance(alignment + 8);
    if (alignment) {
        // Service HDMA at the end of global setup, before any channel starts.
        dma_transferring = false;
        dma_clocks += serviceDMAHDMA(true);
    }
    dma_transferring = true;
    for (int n = 0; n < 8; ++n) {
        if (!(dma_pending & (1 << n))) continue;
        DMAChannel& c = channels[n];
        const int mode = c.control & 7;
        const bool to_a = c.control & 0x80;
        const bool fixed = c.control & 0x08;
        const int step = (c.control & 0x10) ? -1 : 1;
        dma_clocks += advance(8);
        dma_clocks += serviceDMAHDMA();
        if (!(dma_pending & (1 << n))) continue;
        if (cartridge && !to_a) cartridge->dmaBegin(n, (uint32_t)c.a_bank << 16 | c.a_addr);
        int i = 0;
        do {
            const uint8_t reg = (uint8_t)(c.bbus + kPattern[mode][i & 3]);
            const uint32_t addr = ((uint32_t)c.a_bank << 16) | c.a_addr;
            dma_clocks += 8;
            if (!transferDMA(addr, reg, to_a, (uint8_t)(1 << n))) break;
            if (!fixed) c.a_addr = (uint16_t)(c.a_addr + step);
            dma_clocks += serviceDMAHDMA();
            if (!(dma_pending & (1 << n))) break;
            --c.count;
            ++i;
        } while (c.count != 0);
        if (cartridge && !to_a) cartridge->dmaEnd(n);
        dma_pending &= (uint8_t)~(1 << n);
    }
    dma_pending = 0;
    dma_transferring = false;
    return dma_clocks + serviceDMAHDMA();
}

int Bus::serviceDMAHDMA(bool during_dma_startup) {
    if (!hdma_request || (dma_transferring && h - hdma_request < kHDMADMARequestDelay)) return 0;
    const int point = hdma_request;
    hdma_request = 0;
    if (point == kHDMASetupPoint) hdmaInit(during_dma_startup);
    else hdmaLine(during_dma_startup);
    const int clocks = stall;
    stall = 0;
    return advance(clocks);
}

void Bus::cancelDMA(uint8_t mask) {
    dma_pending &= (uint8_t)~mask;
    cpu_dma_request &= (uint8_t)~mask;
    if (!cpu_dma_request) cpu_dma_armed = false;
}

void Bus::hdmaInit(bool bus_owned) {
    for (auto& c : channels) {
        c.finished = false;
        c.do_transfer = false;
    }
    if (!hdma_enable) return;
    cancelDMA(hdma_enable);
    stall += bus_owned ? 8 : 18;
    for (int n = 0; n < 8; ++n) {
        if (!(hdma_enable & (1 << n))) continue;
        DMAChannel& c = channels[n];
        c.table = c.a_addr;
        hdmaReload(n);
        stall += 8;
    }
}

void Bus::hdmaLine(bool bus_owned) {
    if (!hdma_enable) return;
    uint8_t active = 0;
    for (int n = 0; n < 8; ++n) {
        DMAChannel& c = channels[n];
        if (!(hdma_enable & (1 << n)) || c.finished) continue;
        cancelDMA((uint8_t)(1 << n));
        active |= (uint8_t)(1 << n);
        const bool indirect = c.control & 0x40;
        if (c.do_transfer) {
            const int mode = c.control & 7;
            for (int i = 0; i < kUnitSize[mode]; ++i) {
                const uint8_t reg = (uint8_t)(c.bbus + kPattern[mode][i]);
                const uint32_t addr = indirect ? (((uint32_t)c.indirect_bank << 16) | c.count++)
                                               : (((uint32_t)c.a_bank << 16) | c.table++);
                transferDMA(addr, reg, c.control & 0x80);
                stall += 8;
            }
        }
    }
    for (int n = 0; n < 8; ++n) {
        if (!(active & (1 << n))) continue;
        DMAChannel& c = channels[n];
        stall += 8;
        --c.line;
        c.do_transfer = c.line & 0x80;
        if ((c.line & 0x7F) == 0) hdmaReload(n);
    }
    if (active) stall += bus_owned ? 8 : 18;
}

void Bus::hdmaReload(int n) {
    DMAChannel& c = channels[n];
    const uint32_t bank = (uint32_t)c.a_bank << 16;
    c.line = readA(bank | c.table++);
    c.finished = c.line == 0;
    c.do_transfer = true;
    if (!(c.control & 0x40)) return;

    const uint8_t first = readA(bank | c.table++);
    stall += 8;
    if (c.finished) {
        int next = n + 1;
        while (next < 8 && (!(hdma_enable & (1 << next)) || channels[next].finished)) ++next;
        if (next == 8) {
            c.count = (uint16_t)(first << 8);
            return;
        }
    }
    c.count = (uint16_t)(first | (readA(bank | c.table++) << 8));
    stall += 8;
}

int Bus::irqPoint() const {
    switch ((irq_control >> 4) & 3) {
    case 1: case 3: return htime < 340 ? htime * 4 + 14 : -1;
    case 2: return kVIRQPoint;
    default: return -1;
    }
}

bool Bus::irqLine() const {
    return irq_flag || (cartridge && cartridge->irqLine());
}

void Bus::startVBlank() {
    in_vblank = true;
    nmi_poll_pending = true;
    ppu.vblankStart();
    frame_ready = true;
    ++frames;
}

void Bus::attach(Cartridge* cart) {
    cartridge = cart;
    clocked_cart = cart && cart->clocked() ? cart : nullptr;
}

void Bus::startFrame() {
    in_vblank = false;
    nmi_flag = false;
    ppu.frameStart();
    visible_lines = ppu.overscan() ? 239 : 224;
}

void Bus::raiseNMI() {
    nmi_edge = true;
    if (trace_enabled) trace_data->nmi_seen = true;
}

void Bus::handleEvent(int point) {
    if (point == refreshPoint(v)) stall += 40;
    if (point == irqPoint()) {
        const int mode = (irq_control >> 4) & 3;
        if (mode == 1 || v == vtime) {
            irq_flag = true;
            if (trace_enabled) trace_data->irq_seen = true;
            irq_hold_until = (uint16_t)(h + kIRQHoldClocks);
        }
    }
    switch (point) {
    case kNMIFlagPoint:
        nmi_flag = true;
        break;
    case kNMIEdgePoint:
        nmi_poll_pending = false;
        if (irq_control & 0x80) raiseNMI();
        break;
    case kHDMASetupPoint:
        if (v == 0) {
            if (dma_transferring) hdma_request = point;
            else hdmaInit();
        }
        break;
    case kRenderPoint:
        ppu.lineEnd();
        break;
    case kHDMAPoint:
        if (v <= visible_lines) {
            if (dma_transferring) hdma_request = point;
            else hdmaLine();
        }
        break;
    case kLineClocks:
        h = 0;
        irq_hold_until = (uint16_t)std::max(0, irq_hold_until - kLineClocks);
        ++v;
        apu.sync();
        if (v == visible_lines + 1) startVBlank();
        scopeCheck();
        if (v >= lines_per_frame) {
            v = 0;
            startFrame();
        }
        if (v >= 1 && v <= visible_lines) ppu.lineStart(v);
        break;
    default:
        break;
    }
    if (autojoy_active || v == visible_lines + 1) {
        const int elapsed = autoJoyClock();
        if (elapsed >= 0 && elapsed % kAutoJoyTick == 0 && (autojoy_active || elapsed == 0))
            autoJoyStep(elapsed / kAutoJoyTick);
    }
}

int Bus::nextEvent() const {
    int next = kLineClocks;
    const auto consider = [&](int p) { if (p > h && p < next) next = p; };
    if (nmi_poll_pending) {
        consider(kNMIFlagPoint);
        consider(kNMIEdgePoint);
    }
    if (v == 0) consider(kHDMASetupPoint);
    consider(refreshPoint(v));
    consider(kRenderPoint);
    consider(kHDMAPoint);
    consider(irqPoint());
    if (autojoy_active || v == visible_lines + 1) {
        const int elapsed = autoJoyClock();
        if (elapsed < 0) consider(h - elapsed);
        else if (autojoy_active) consider(h + kAutoJoyTick - elapsed % kAutoJoyTick);
    }
    return next;
}

int Bus::advance(int clocks) {
    int bus_clocks = clocks;
    while (clocks > 0) {
        if (event_at <= h) event_at = nextEvent();
        const int step = std::min(clocks, event_at - h);
        h += step;
        clocks -= step;
        apu.addMasterClocks(step);
        if (clocked_cart) clocked_cart->run(step);
        if (h == event_at) {
            const int point = event_at;
            event_at = 0;
            handleEvent(point);
            if (stall && point != refreshPoint(v)) bus_clocks += stall;
            clocks += stall;
            stall = 0;
        }
    }
    return bus_clocks;
}

void Bus::serialize(State& s) {
    s.tag("BUS ");
    s.io(wram);
    s.all(wram_addr, mdr, h, v, lines_per_frame, visible_lines, stall, frames, frame_ready, in_vblank);
    s.all(irq_control, htime, vtime, nmi_flag, irq_flag, nmi_edge, mul_a, dividend, quotient, product);
    std::array<uint16_t, 2> joy12 = {auto_read[0], auto_read[1]};
    uint16_t hold = h < irq_hold_until ? irq_hold_until : 0;
    // Older states have only the NMI bit and always saved a zero DMA mask.
    uint16_t pending = nmi_poll_pending | (cpu_dma_armed << 1);
    s.all(wrio, fast_rom, hdma_enable, cpu_dma_request, channels, hold, pending, joy12, strobe);
    irq_hold_until = hold;
    nmi_poll_pending = pending & 1;
    cpu_dma_armed = (pending & 2) && cpu_dma_request;
    auto_read[0] = joy12[0];
    auto_read[1] = joy12[1];
    if (!s.saving) {
        autojoy_active = false;
        autojoy_sample = 0;
    }
    event_at = 0;
}

void Bus::serializePorts(State& s) {
    s.tag("PADS");
    s.all(auto_read[2], auto_read[3]);
    ports[0].serialize(s);
    ports[1].serialize(s);
}

void Bus::serializeAutoJoy(State& s) {
    if (!s.saving && !s.more()) return;
    s.tag("AJOY");
    uint8_t sample = autojoy_active ? autojoy_sample : 0x80;
    s.io(sample);
    if (!s.saving) {
        autojoy_active = !(sample & 0x80);
        autojoy_sample = sample & 0x0F;
    }
}

void Bus::setJoyLatch(bool auto_latch) {
    ports[0].strobe(strobe || auto_latch);
    ports[1].strobe(strobe || auto_latch);
}

int Bus::autoJoyClock() const {
    const int vblank_line = visible_lines + 1;
    const int phase = (int)((((frames - in_vblank) * lines_per_frame + vblank_line) * kLineClocks) & 255);
    const int start = 130 + ((256 - ((phase + 130) & 255)) & 255);
    return (v - vblank_line) * kLineClocks + h - start;
}

void Bus::autoJoyStep(int phase) {
    if (phase == 0) {
        if (!(irq_control & 1)) return;
        autojoy_active = true;
        setJoyLatch(true);
        auto_read = {};
    } else if (phase == 1) {
        setJoyLatch(false);
    } else if (!(irq_control & 1)) {
        autojoy_active = false;
    } else if (!(phase & 1)) {
        const uint8_t a = ports[0].clock(wrio & 0x40), b = ports[1].clock(wrio & 0x80);
        autojoy_sample = (uint8_t)((a & 1) | ((b & 1) << 1) | ((a & 2) << 1) | ((b & 2) << 2));
    } else {
        for (int i = 0; i < 4; ++i)
            auto_read[i] = (uint16_t)(auto_read[i] << 1 | ((autojoy_sample >> i) & 1));
        if (phase == kAutoJoyLast) autojoy_active = false;
    }
}

// A Super Scope in port 2 pulls the I/O line low as the beam passes where it
// points, which latches the PPU counters (if the line is left as an input).
void Bus::scopeCheck() {
    int x, y;
    if (!ports[1].scopeSees(x, y) || v != y + 1) return;
    ports[1].scopeLatched();
    if (wrio & 0x80) ppu.latchCounters((uint16_t)(x + 40), (uint16_t)v);
}

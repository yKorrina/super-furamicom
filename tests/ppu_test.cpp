#include "../src/system.hpp"
#include "../src/state.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

static int testDisplayBrightness() {
    PPU ppu;
    ppu.write(0x21, 0);
    ppu.write(0x22, 0x41);
    ppu.write(0x22, 0x7C); // backdrop RGB555 = (1, 2, 31)
    struct Sample { uint8_t brightness; uint32_t pixel; };
    const Sample samples[] = {
        {0, 0xFF000000u}, {8, 0xFF08088Cu}, {14, 0xFF0810EFu}, {15, 0xFF0810FFu},
    };
    int failures = 0;
    for (const auto& sample : samples) {
        ppu.write(0x00, sample.brightness);
        ppu.lineStart(1);
        ppu.lineEnd();
        if (ppu.frame()[0] != sample.pixel ||
            ppu.rawFrame()[0] != ((uint32_t)sample.brightness << 16 | 0x7C41u)) {
            std::printf("FAIL: brightness %u: pixel=%08X raw=%08X (expected pixel=%08X)\n",
                        sample.brightness, ppu.frame()[0], ppu.rawFrame()[0], sample.pixel);
            ++failures;
        }
    }
    return failures;
}

static int testTimeupReadHold() {
    System sys;
    Bus& bus = sys.bus;
    int failures = 0;
    const auto expect = [&](bool ok, const char* what) {
        if (!ok) {
            std::printf("FAIL: %s\n", what);
            ++failures;
        }
    };
    bus.write(0x4207, 2);
    bus.write(0x4208, 0);
    bus.write(0x4200, 0x10);
    bus.advance(21);
    expect(!bus.irqLine() && !(bus.read(0x4211) & 0x80), "TIMEUP is clear before the H IRQ");
    bus.advance(1);
    bus.write(0x000000, 0x35);
    expect(bus.read(0x4211) == 0xB5, "TIMEUP reports the IRQ and CPU open bus");
    expect(bus.irqLine(), "TIMEUP read at the IRQ edge leaves IRQ asserted");
    bus.write(0x4207, 4);
    const auto saved = sys.saveState();
    bus.advance(4);
    bus.read(0x4211);
    sys.restoreState(saved);
    bus.advance(3);
    expect((bus.read(0x4211) & 0x80) && bus.irqLine(), "TIMEUP still holds after timer rewrite and state restore");
    bus.advance(1);
    expect((bus.read(0x4211) & 0x80) && !bus.irqLine(), "TIMEUP clears four clocks after the edge");
    expect(!(bus.read(0x4211) & 0x80), "TIMEUP stays clear after acknowledgement");

    bus.reset();
    bus.write(0x4207, 337 & 0xFF);
    bus.write(0x4208, 1);
    bus.write(0x4200, 0x10);
    while (bus.hClock() < 1362) bus.advance(1);
    bus.advance(3);
    expect((bus.read(0x4211) & 0x80) && bus.irqLine(), "TIMEUP hold survives the scanline boundary");
    bus.advance(1);
    expect((bus.read(0x4211) & 0x80) && !bus.irqLine(), "TIMEUP hold expires on the next scanline");
    return failures;
}

static int testHiddenSpriteTiles() {
    int failures = 0;
    for (int hidden_x : {256, 257}) {
        PPU ppu;
        ppu.write(0x00, 0x80);
        ppu.write(0x01, 0x40);
        ppu.write(0x15, 0x80);
        for (int word = 0; word < 8 * 16; ++word) {
            ppu.write(0x18, 0xFF);
            ppu.write(0x19, 0);
        }
        ppu.write(0x21, 133);
        ppu.write(0x22, 0x1F);
        ppu.write(0x22, 0);
        for (int s = 0; s < 128; ++s) {
            ppu.write(0x04, s >= 1 && s <= 4 ? (uint8_t)hidden_x : 0);
            ppu.write(0x04, s <= 4 ? 9 : 240);
            ppu.write(0x04, 0);
            ppu.write(0x04, 0);
        }
        ppu.write(0x04, 0xFE); // four large sprites; only sprite 0 is on-screen
        ppu.write(0x04, 0x03); // fifth large sprite, also hidden
        ppu.write(0x2C, 0x10);
        ppu.write(0x00, 0x0F);
        ppu.frameStart();
        ppu.lineStart(10);
        ppu.lineEnd();

        const uint32_t* row = ppu.frame() + 9 * PPU::kWidth;
        const bool overflow = hidden_x == 256;
        const uint8_t status = ppu.read(0x3E, 0);
        if ((status & 0xC0) != (overflow ? 0x80 : 0) || row[15 * 2] != 0xFFFF0000u ||
            row[16 * 2] != (overflow ? 0xFF000000u : 0xFFFF0000u)) {
            std::printf("FAIL: hidden sprites at X=%d: STAT77 %02X, pixels %08X %08X\n",
                        hidden_x, status, row[15 * 2], row[16 * 2]);
            ++failures;
        }
    }
    return failures;
}

static bool loadNMITestROM(System& sys) {
    std::vector<uint8_t> rom(0x8000, 0xEA);
    const uint8_t program[] = {0xA9, 0x80, 0x8D, 0x00, 0x42, 0x80, 0xFE};
    for (size_t i = 0; i < sizeof program; ++i) rom[i] = program[i];
    rom[0x0040] = 0xE6; // INC $10; RTI
    rom[0x0041] = 0x10;
    rom[0x0042] = 0x40;
    rom[0x7FD5] = 0x20;
    rom[0x7FFA] = 0x40;
    rom[0x7FFB] = 0x80;
    rom[0x7FFC] = 0x00;
    rom[0x7FFD] = 0x80;
    sys.cart = std::make_unique<Cartridge>();
    std::string error;
    if (!sys.cart->loadFromMemory(rom, error)) {
        std::printf("FAIL: NMI test ROM: %s\n", error.c_str());
        return false;
    }
    sys.bus.attach(sys.cart.get());
    sys.powerCycle();
    sys.bus.write(0x10, 0);
    return true;
}

static int testNMIEarlyEnable() {
    int failures = 0;
    for (int clock : {2, 4}) {
        System sys;
        if (!loadNMITestROM(sys)) return 1;
        sys.cpu.step(); // LDA #$80
        while (sys.bus.vLine() != 224 || sys.bus.hClock() < 1364 + clock - 30)
            sys.bus.advance(1);
        sys.cpu.step(); // STA $4200
        if (sys.bus.vLine() != 225 || sys.bus.hClock() != clock) {
            std::printf("FAIL: STA $4200 landed at line %d clock %d, expected line 225 clock %d\n",
                        sys.bus.vLine(), sys.bus.hClock(), clock);
            ++failures;
            continue;
        }
        sys.runFrame();
        const unsigned count = sys.bus.peek(0x10);
        if (count != 1) {
            std::printf("FAIL: enabling NMI at VBlank clock %d ran the handler %u times\n", clock, count);
            ++failures;
        }
    }
    return failures;
}

static int testNMIVBlankState() {
    int failures = 0;
    for (bool legacy : {true, false}) {
        for (int clock : {0, 2, 4}) {
            System sys;
            if (!loadNMITestROM(sys)) return 1;
            sys.cpu.step(); // LDA #$80
            sys.cpu.step(); // STA $4200
            while (!sys.bus.frameDone()) sys.bus.advance(1);
            sys.bus.advance(legacy ? 6 : clock);
            auto saved = sys.saveState();
            if (legacy) {
                // Before delayed polling, these same flag and edge values were saved at clock zero.
                State processors;
                sys.cpu.serialize(processors);
                sys.ppu.serialize(processors);
                sys.apu.serialize(processors);
                const size_t busOffset = 3 * sizeof(uint32_t) + processors.data().size();
                const size_t hOffset = 3 * sizeof(uint32_t) + 0x20000 + sizeof(uint8_t);
                std::memcpy(saved.data() + busOffset + hOffset, &clock, sizeof clock);
            }
            sys.bus.advance(6);
            std::string error;
            if (!sys.loadState(saved, error) || sys.bus.hClock() != clock) {
                std::printf("FAIL: restoring NMI state at clock %d: %s\n", clock, error.c_str());
                ++failures;
                continue;
            }
            sys.runFrame();
            const unsigned count = sys.bus.peek(0x10);
            if (count != 1) {
                std::printf("FAIL: %s NMI state at VBlank clock %d ran the handler %u times\n",
                            legacy ? "legacy" : "new", clock, count);
                ++failures;
            }
        }
    }
    return failures;
}

static int testNMIEdges() {
    int failures = 0;
    for (bool enabled : {false, true}) {
        PPU ppu;
        APU apu;
        Bus bus(ppu, apu);
        const auto expect = [&](bool ok, const char* what) {
            if (!ok) {
                std::printf("FAIL: %s (NMI %s)\n", what, enabled ? "enabled" : "disabled");
                ++failures;
            }
        };
        bus.write(0x4200, enabled ? 0x80 : 0);
        while (!bus.frameDone()) bus.advance(1);
        expect((bus.read(0x4212) & 0x80) != 0, "HVBJOY reports VBlank at line start");
        expect((bus.read(0x4210) & 0x80) == 0, "RDNMI is clear at line start");
        expect(!bus.takeNMI(), "no NMI edge at line start");
        bus.advance(2);
        expect((bus.read(0x4210) & 0x80) != 0, "RDNMI sets two clocks into VBlank");
        expect(!bus.takeNMI(), "no NMI edge on the first RDNMI poll");
        bus.advance(2);
        expect((bus.read(0x4210) & 0x80) != 0, "early read cannot clear RDNMI");
        bus.advance(2);
        expect(bus.takeNMI() == enabled, "NMI edge at clock six if enabled");
        if (!enabled) {
            bus.write(0x4200, 0x80);
            expect(bus.takeNMI(), "enabling NMI with RDNMI set raises an edge");
        }
        expect((bus.read(0x4210) & 0x80) != 0, "RDNMI remains set until acknowledged");
        expect((bus.read(0x4210) & 0x80) == 0, "read after the hold clears RDNMI");
        bus.write(0x4200, 0);
        bus.write(0x4200, 0x80);
        expect(!bus.takeNMI(), "enabling NMI after acknowledgement does not raise an edge");
    }
    return failures;
}

static int testWRAMPortDMA() {
    int failures = 0;
    for (bool hdma : {false, true}) {
        for (bool reverse : {false, true}) {
            PPU ppu;
            APU apu;
            Bus bus(ppu, apu);
            const uint32_t source = hdma ? 0x801000 : 0x7F1000;
            const uint32_t target = source + (hdma ? 1 : 0);
            bus.write(target, 0x5A);
            bus.write(0x7E0000, 0xA5);
            bus.write(0x7E0001, 0xC3);
            bus.write(0x4300, reverse ? 0x80 : 0);
            bus.write(0x4301, 0x80);
            bus.write(0x4302, (uint8_t)source);
            bus.write(0x4303, (uint8_t)(source >> 8));
            bus.write(0x4304, (uint8_t)(source >> 16));
            if (hdma) {
                bus.write(source, 1);
                bus.write(source + 2, 0);
                bus.write(0x420C, 1);
                bus.advance(262 * 1364 + 1104);
            } else {
                bus.write(0x4305, 1);
                bus.write(0x4306, 0);
                bus.write(0x420B, 1);
            }
            const uint8_t port = bus.read(0x2180);
            const uint8_t data = bus.peek(target);
            const uint8_t expected = reverse ? 1 : 0x5A;
            if (port != 0xA5 || data != expected) {
                std::printf("FAIL: %s WRAM conflict (%s): port %02X, A-bus WRAM %02X (expected %02X)\n",
                            hdma ? "HDMA" : "DMA", reverse ? "B to A" : "A to B", port, data, expected);
                ++failures;
            }
        }
    }
    return failures;
}

static int testCPUResumeAfterDMA() {
    // bsnes 115 latch intervals (dots), indexed by pre-trigger read-end phase
    // 0/2/4/6 and by transfer size. The second latch calibrates that phase.
    constexpr int expected[2][4][9] = {
        {
            {42, 52, 54, 56, 58, 60, 62, 64, 66},
            {42, 50, 52, 54, 56, 58, 60, 62, 64},
            {42, 50, 52, 54, 56, 58, 60, 62, 64},
            {42, 50, 52, 54, 56, 58, 60, 62, 64},
        },
        {
            {33, 42, 44, 47, 48, 50, 53, 54, 56},
            {34, 43, 44, 46, 49, 50, 52, 55, 56},
            {33, 41, 44, 45, 47, 50, 51, 53, 56},
            {34, 41, 43, 46, 47, 49, 52, 53, 55},
        },
    };
    const uint8_t program[] = {
        0xAD, 0x3F, 0x21, 0xAD, 0x37, 0x21, 0xAD, 0x3C, 0x21, 0x8D, 0x02, 0x01,
        0xAD, 0x3F, 0x21, 0xAD, 0x37, 0x21, 0xAD, 0x3C, 0x21, 0x8D, 0x00, 0x01,
        0xA9, 0x01, 0x8D, 0x0B, 0x42,
        0xAD, 0x3F, 0x21, 0xAD, 0x37, 0x21, 0xAD, 0x3C, 0x21, 0x8D, 0x01, 0x01,
    };
    std::vector<uint8_t> rom(0x8000, 0xEA);
    std::memcpy(rom.data(), program, sizeof program);
    rom[0x7FD5] = 0x30;
    rom[0x7FFC] = 0x00;
    rom[0x7FFD] = 0x80;
    System sys;
    sys.cart = std::make_unique<Cartridge>();
    std::string error;
    if (!sys.cart->loadFromMemory(rom, error)) {
        std::printf("FAIL: CPU resume test ROM: %s\n", error.c_str());
        return 1;
    }
    sys.bus.attach(sys.cart.get());
    int failures = 0;
    for (int fast = 0; fast < 2; ++fast) {
        const int latch_spacing = fast ? 98 : 122;
        unsigned phases = 0;
        for (int offset = 0; offset < 8; offset += 2) {
            for (int size = 0; size <= 8; ++size) {
                sys.powerCycle();
                auto regs = sys.cpu.getRegisters();
                regs.pb = 0x80;
                sys.cpu.setRegisters(regs);
                auto& bus = sys.bus;
                bus.write(0x420D, fast);
                bus.write(0x4300, 0x08);
                bus.write(0x4301, 0x22);
                bus.write(0x4302, 0);
                bus.write(0x4303, 0);
                bus.write(0x4304, 0x7E);
                bus.write(0x4305, size);
                bus.write(0x4306, 0);
                while (bus.vLine() == 0) bus.advance(2);
                bus.advance(16 + offset);
                for (int i = 0; i < 9; ++i) sys.cpu.step();
                if (!size) {
                    regs = sys.cpu.getRegisters();
                    regs.a = 0;
                    sys.cpu.setRegisters(regs);
                }
                sys.cpu.step();  // STA $420B
                const bool pending = bus.dma(0).count == size;
                if (size == 1) sys.restoreState(sys.saveState());
                for (int i = 0; i < 4; ++i) sys.cpu.step();
                const int before = bus.peek(0x100), after = bus.peek(0x101), calibration = bus.peek(0x102);
                const int low = before - calibration > latch_spacing / 4 ? 2 : 0;
                const int phase = (4 * calibration + low + latch_spacing) & 7;
                phases |= 1u << (phase / 2);
                const int interval = after - before;
                if (!pending || bus.dma(0).count != 0 || interval != expected[fast][phase / 2][size]) {
                    std::printf("FAIL: %sROM DMA size %d phase %d: %d dots, expected %d; pending=%d count=%u\n",
                                fast ? "Fast" : "Slow", size, phase, interval, expected[fast][phase / 2][size],
                                pending, bus.dma(0).count);
                    ++failures;
                }
            }
        }
        if (phases != 0xF) {
            std::printf("FAIL: %sROM DMA probe tested phase mask %X\n", fast ? "Fast" : "Slow", phases);
            ++failures;
        }
    }
    return failures;
}

static int testDMASourceReadPhase() {
    PPU ppu;
    APU apu;
    Bus bus(ppu, apu);
    bus.write(0x4300, 0x80);
    bus.write(0x4301, 0x37);
    bus.write(0x4302, 0);
    bus.write(0x4303, 0x10);
    bus.write(0x4304, 0x7E);
    bus.write(0x4305, 2);
    bus.write(0x4306, 0);
    bus.advance(100);
    bus.write(0x420B, 1);
    const uint8_t latched = bus.read(0x213C);
    if (latched != 32 || bus.hClock() != 132 || bus.dma(0).a_addr != 0x1002 || bus.dma(0).count != 0) {
        std::printf("FAIL: DMA source phase: latched H=%u at end clock %d, A1T=%04X DAS=%04X\n",
                    latched, bus.hClock(), bus.dma(0).a_addr, bus.dma(0).count);
        return 1;
    }
    return 0;
}

static int testDMASourceReadAcrossHDMA() {
    PPU ppu;
    APU apu;
    Bus bus(ppu, apu);
    bus.write(0x2121, 0);
    bus.write(0x2122, 0x34);
    bus.write(0x2122, 0x12);
    bus.write(0x2121, 0);
    bus.write(0x1000, 2);
    bus.write(0x1001, 0xEE);
    bus.write(0x7E2010, 0xEE);
    bus.write(0x4300, 0x80);
    bus.write(0x4301, 0x3B);
    bus.write(0x4302, 0);
    bus.write(0x4303, 0x10);
    bus.write(0x4304, 0x7E);
    bus.write(0x420C, 1);
    while (bus.hClock() < 1082) bus.advance(1);
    bus.write(0x4302, 0x10);
    bus.write(0x4303, 0x20);
    bus.write(0x4305, 1);
    bus.write(0x4306, 0);
    bus.write(0x420B, 1);
    const uint8_t dma = bus.peek(0x7E2010);
    const uint8_t hdma = bus.peek(0x7E1001);
    if (dma != 0x34 || hdma != 0x12) {
        std::printf("FAIL: HDMA interrupted a CGRAM byte: DMA=%02X HDMA=%02X (expected 34 12)\n", dma, hdma);
        return 1;
    }
    return 0;
}

static int testIndirectHDMATerminator() {
    int failures = 0;
    for (bool at_init : {true, false}) {
        for (bool higher_active : {false, true}) {
            PPU ppu;
            APU apu;
            Bus bus(ppu, apu);
            const uint16_t terminator = at_init ? 0x1000 : 0x1003;
            bus.write(0x1000, 1);
            bus.write(0x1001, 0);
            bus.write(0x1002, 0x12);
            bus.write(0x1200, 0x0F);
            bus.write(terminator, 0);
            bus.write(terminator + 1, 0x56);
            bus.write(terminator + 2, 0x78);
            bus.write(0x4300, 0x40);
            bus.write(0x4301, 0x00);
            bus.write(0x4302, 0x00);
            bus.write(0x4303, 0x10);
            bus.write(0x4304, 0x00);
            bus.write(0x4307, 0x00);
            if (higher_active) {
                bus.write(0x1100, 2);
                bus.write(0x1101, 0x0F);
                bus.write(0x4310, 0x00);
                bus.write(0x4311, 0x00);
                bus.write(0x4312, 0x00);
                bus.write(0x4313, 0x11);
                bus.write(0x4314, 0x00);
            }
            bus.write(0x420C, higher_active ? 3 : 1);
            while (bus.vLine() != 261 || bus.hClock() < 1200) bus.advance(1);
            bus.advance(1364 - bus.hClock());
            bus.advance(12);
            if (!at_init) {
                if (bus.dma(0).count != 0x1200) {
                    std::printf("FAIL: nonzero indirect HDMA entry did not load both address bytes\n");
                    ++failures;
                }
                while (bus.hClock() < 1103) bus.advance(1);
                bus.advance(1);
            }
            const int stall = bus.hClock() - (at_init ? 12 : 1104);
            const int expected_stall = at_init ? (higher_active ? 50 : 34) : (higher_active ? 66 : 42);
            const uint16_t expected_addr = higher_active ? 0x7856 : 0x5600;
            const uint16_t expected_table = terminator + (higher_active ? 3 : 2);
            const auto& channel = bus.dma(0);
            if (!channel.finished || stall != expected_stall || channel.count != expected_addr ||
                channel.table != expected_table) {
                std::printf("FAIL: indirect HDMA terminator (%s, higher channel %s): stall %d/%d, DAS %04X/%04X, A2A %04X/%04X\n",
                            at_init ? "init" : "scanline", higher_active ? "active" : "disabled",
                            stall, expected_stall, channel.count, expected_addr, channel.table, expected_table);
                ++failures;
            }
        }
    }
    return failures;
}

static int testHDMAChannelOrder() {
    int failures = 0;
    for (uint8_t dest : {2, 3}) {
        PPU ppu;
        APU apu;
        Bus bus(ppu, apu);
        bus.write(0x7E1000, 1);
        bus.write(0x7E1001, 0x0F);
        bus.write(0x7E1002, 2);
        bus.write(0x7E1003, 0x55);
        bus.write(0x4300, 0);
        bus.write(0x4301, 0);
        bus.write(0x4302, 0);
        bus.write(0x4303, 0x10);
        bus.write(0x4304, 0x7E);

        bus.write(0x7E1100, 1);
        bus.write(0x7E1101, dest);
        bus.write(0x7E1102, 0x10);
        bus.write(0x7E1103, 0);
        bus.write(0x4310, 0xC0);
        bus.write(0x4311, 0x34);
        bus.write(0x4312, 0);
        bus.write(0x4313, 0x11);
        bus.write(0x4314, 0x7E);
        bus.write(0x4317, 0x7E);
        bus.write(0x420C, 3);

        while (bus.hClock() < 1104) bus.advance(1);
        const uint8_t line = dest == 2 ? 0 : 2;
        if (bus.peek(0x7E1000 + dest) != 0 || bus.dma(0).line != line || bus.dma(0).finished != (line == 0)) {
            std::printf("FAIL: HDMA reload after channel 1 writes $7E100%u: NTRL %02X, expected %02X\n",
                        (unsigned)dest, bus.dma(0).line, line);
            ++failures;
        }
    }
    return failures;
}

static int testHDMADuringDMAAlignment() {
    int failures = 0;
    for (bool overlap : {false, true}) {
        PPU ppu;
        APU apu;
        Bus bus(ppu, apu);
        bus.write(0x2121, 0);
        bus.write(0x2122, 0x34);
        bus.write(0x2122, 0x12);
        bus.write(0x2121, 0);
        bus.write(0x1000, 0x82);
        bus.write(0x1002, 0xEE);
        bus.write(0x7E2010, 0xEE);
        bus.write(0x4300, 0x80);
        bus.write(0x4301, 0x3B);
        bus.write(0x4302, 0x00);
        bus.write(0x4303, 0x10);
        bus.write(0x4304, 0x7E);
        bus.write(0x420C, 1);
        while (bus.vLine() == 0 || bus.hClock() < 1096) bus.advance(1);
        bus.write(0x4302, 0x10);
        bus.write(0x4303, 0x20);
        bus.write(0x4305, 1);
        bus.write(0x4306, 0);
        bus.write(0x4310, 0x80);
        bus.write(0x4311, 0x37);
        bus.write(0x4312, 0x11);
        bus.write(0x4313, 0x20);
        bus.write(0x4314, 0x7E);
        bus.write(0x4315, 1);
        bus.write(0x4316, 0);
        if (!overlap) bus.write(0x420C, 0);
        bus.cpuWrite(0x420B, 3);
        bus.cycle(6);
        bus.cycle(8);
        const uint8_t hdma = bus.peek(0x1002), dma = bus.peek(0x7E2010);
        const uint8_t low = bus.read(0x213C);
        const int latched = low | ((bus.read(0x213C) & 1) << 8);
        const int resume = bus.hClock();
        if (hdma != (overlap ? 0x12 : 0xEE) || (dma == 0xEE) != overlap ||
            bus.dma(0).count != overlap || bus.dma(1).count != 0 || latched != (overlap ? 288 : 286) ||
            resume != (overlap ? 1166 : 1158)) {
            std::printf("FAIL: HDMA during DMA alignment (overlap=%d): HDMA=%02X DMA=%02X DAS0=%04X DAS1=%04X H=%d resume=%d\n",
                        overlap, hdma, dma, bus.dma(0).count, bus.dma(1).count, latched, resume);
            ++failures;
        }
    }
    return failures;
}

static int testHDMADuringQueuedDMA() {
    int failures = 0;
    for (bool setup : {false, true}) {
        for (bool survivor : {false, true}) {
            PPU ppu;
            APU apu;
            Bus bus(ppu, apu);
            bus.write(0x2121, 0);
            bus.write(0x2122, 0x34);
            bus.write(0x2122, 0x12);
            bus.write(0x2121, 0);
            bus.write(0x1000, 0x82);
            bus.write(0x1001, 0xEE);
            bus.write(0x7E2010, 0xEE);
            bus.write(0x7E2011, 0xEE);
            for (unsigned ch : {0x4300u, 0x4310u}) {
                bus.write(ch, 0x80);
                bus.write(ch + 1, 0x3B);
                bus.write(ch + 4, 0x7E);
                bus.write(ch + 5, 1);
                bus.write(ch + 6, 0);
            }
            bus.write(0x4302, 0);
            bus.write(0x4303, 0x10);
            bus.write(0x4312, 0x11);
            bus.write(0x4313, 0x20);
            bus.write(0x420C, 1);
            if (setup) {
                bus.advance(8);
            } else {
                while (bus.hClock() < 1100) bus.advance(1);
                bus.write(0x4302, 0x10);
                bus.write(0x4303, 0x20);
            }
            bus.cpuWrite(0x420B, survivor ? 3 : 1);
            bus.cycle(6);
            const int before = bus.hClock();
            bus.cycle(8);
            if (bus.dma(0).count != 1 || bus.peek(setup ? 0x1000 : 0x7E2010) != (setup ? 0x82 : 0xEE) ||
                bus.peek(0x1001) != (setup ? 0xEE : 0x34) ||
                bus.dma(1).count != !survivor || bus.peek(0x7E2011) != (survivor ? (setup ? 0x34 : 0x12) : 0xEE) ||
                (!survivor && bus.hClock() != before + 8)) {
                std::printf("FAIL: HDMA during queued DMA (setup=%d survivor=%d): DAS0=%04X DAS1=%04X H=%d->%d\n",
                            setup, survivor, bus.dma(0).count, bus.dma(1).count, before, bus.hClock());
                ++failures;
            }
        }
    }
    return failures;
}

static int testHDMARequestDuringDMA() {
    int failures = 0;
    for (uint16_t count : {1, 7}) {
        PPU ppu;
        APU apu;
        Bus bus(ppu, apu);
        bus.write(0x1000, 2);
        bus.write(0x1001, 0x0F);
        bus.write(0x4300, 0);
        bus.write(0x4301, 0);
        bus.write(0x4302, 0);
        bus.write(0x4303, 0x10);
        bus.write(0x4304, 0);
        bus.write(0x420C, 1);
        while (bus.hClock() < 1080) bus.advance(1);
        bus.write(0x4302, 0);
        bus.write(0x4303, 0x11);
        bus.write(0x4305, (uint8_t)count);
        bus.write(0x4306, 0);
        bus.write(0x420B, 1);
        const auto& ch = bus.dma(0);
        const uint16_t address = count == 1 ? 0x1101 : 0x1103;
        const uint16_t remaining = count == 1 ? 0 : 5;
        if (ch.a_addr != address || ch.count != remaining || ch.table != 0x1002 || ppu.inidisp() != 0x0F) {
            std::printf("FAIL: HDMA during %u-byte DMA: A1T=%04X DAS=%04X A2A=%04X INIDISP=%02X\n",
                        count, ch.a_addr, ch.count, ch.table, ppu.inidisp());
            ++failures;
        }
    }
    return failures;
}

static int testMemorySpeedAndRefresh() {
    PPU ppu;
    APU apu;
    Bus bus(ppu, apu);
    int failures = 0;
    const struct { uint32_t address; int slow, fast; } timings[] = {
        {0x001FFF, 8, 8}, {0x002000, 6, 6}, {0x003FFF, 6, 6},
        {0x004000, 12, 12}, {0x0041FF, 12, 12}, {0x004200, 6, 6},
        {0x005FFF, 6, 6}, {0x006000, 8, 8}, {0x007FFF, 8, 8}, {0x008000, 8, 8},
        {0x400000, 8, 8}, {0x7E8000, 8, 8}, {0x7FFFFF, 8, 8},
        {0x804016, 12, 12}, {0x80420D, 6, 6}, {0x807FFF, 8, 8}, {0x808000, 8, 6},
        {0xBFFFFF, 8, 6}, {0xC00000, 8, 6}, {0xFFFFFF, 8, 6},
    };
    for (int memsel : {0, 1, 0xFE}) {
        bus.write(0x80420D, (uint8_t)memsel);
        for (const auto& timing : timings) {
            const int expected = (memsel & 1) ? timing.fast : timing.slow;
            const int actual = bus.accessClocks(timing.address);
            if (actual != expected) {
                std::printf("FAIL: MEMSEL %02X at $%06X: %d clocks, expected %d\n",
                            memsel, timing.address, actual, expected);
                ++failures;
            }
        }
    }
    for (int line : {0, 1, 2, 3}) {
        const int start = (line & 1) ? 534 : 538;
        bus.advance(start - 1);
        const int before = bus.hClock();
        bus.advance(1);
        const int after = bus.hClock();
        bus.advance(600 - start - 40);
        if (before != start - 1 || after != start + 40 || bus.hClock() != 600) {
            std::printf("FAIL: WRAM refresh line %d: H %d/%d/%d, expected %d/%d/600\n",
                        line, before, after, bus.hClock(), start - 1, start + 40);
            ++failures;
        }
        bus.advance(1364 - bus.hClock());
    }
    return failures;
}

static int testHDMASetupPosition() {
    int failures = 0;
    for (int frame : {0, 1}) {
        PPU ppu;
        APU apu;
        Bus bus(ppu, apu);
        if (frame) while (bus.vLine() < 261) bus.advance(1);
        bus.write(0x4300, 0);
        bus.write(0x4302, 0x00);
        bus.write(0x4303, 0x10);
        bus.write(0x4304, 0x7E);
        bus.write(0x4308, 0x34);
        bus.write(0x4309, 0x12);
        bus.write(0x7E1000, 1);
        bus.write(0x7E1001, 2);
        bus.write(0x420C, 1);
        while (bus.frameCount() < (uint64_t)frame || bus.vLine() != 0) bus.advance(1);
        bus.advance(10);
        const auto before = bus.dma(0).table;
        bus.write(0x4302, 1);
        bus.advance(2);
        const auto after = bus.dma(0).table;
        if (before != 0x1234 || after != 0x1002 || bus.dma(0).line != 2 || bus.hClock() != 38) {
            std::printf("FAIL: HDMA setup frame %d: A2A %04X before / %04X after, NTRL %02X, H %d\n",
                        frame, before, after, bus.dma(0).line, bus.hClock());
            ++failures;
        }
    }
    return failures;
}

int main() {
    std::vector<uint8_t> rom(0x8000, 0xEA);
    auto put = [&](uint32_t offset, std::initializer_list<int> bytes) {
        for (int b : bytes) rom[offset++] = (uint8_t)b;
    };
    const char title[] = "PPU MIDLINE TEST     ";
    for (int i = 0; i < 21; ++i) rom[0x7FC0 + i] = (uint8_t)title[i];
    put(0x7FD5, {0x20, 0x00, 0x08, 0x00, 0x01, 0x00, 0x00});
    put(0x7FFC, {0x00, 0x80});
    put(0x0000, {
        0x78, 0x18, 0xFB, 0xE2, 0x30,
        0xA9, 0x0F, 0x8D, 0x00, 0x21,
        0x9C, 0x2C, 0x21,
        0x9C, 0x21, 0x21, 0xA9, 0x1F, 0x8D, 0x22, 0x21, 0x9C, 0x22, 0x21,
        0x9C, 0x21, 0x21, 0x9C, 0x22, 0x21, 0xA9, 0x7C, 0x8D, 0x22, 0x21,
        0x80, 0xE8,
    });

    System sys;
    sys.cart = std::make_unique<Cartridge>();
    std::string error;
    if (!sys.cart->loadFromMemory(rom, error)) { std::printf("load: %s\n", error.c_str()); return 1; }
    sys.bus.attach(sys.cart.get());
    sys.powerCycle();
    for (int f = 0; f < 4; ++f) sys.runFrame();

    int failures = testWRAMPortDMA();
    failures += testCPUResumeAfterDMA();
    failures += testDMASourceReadPhase();
    failures += testDMASourceReadAcrossHDMA();
    failures += testIndirectHDMATerminator();
    failures += testHDMAChannelOrder();
    failures += testHDMADuringDMAAlignment();
    failures += testHDMADuringQueuedDMA();
    failures += testHDMARequestDuringDMA();
    failures += testHDMASetupPosition();
    failures += testHiddenSpriteTiles();
    failures += testNMIEdges();
    failures += testNMIEarlyEnable();
    failures += testNMIVBlankState();
    failures += testTimeupReadHold();
    failures += testDisplayBrightness();
    failures += testMemorySpeedAndRefresh();
    for (int row = 20; row < 200; row += 30) {
        const uint32_t* line = sys.ppu.frame() + row * PPU::kWidth;
        int red = 0, blue = 0;
        for (int x = 0; x < PPU::kWidth; ++x) {
            if (line[x] == 0xFFFF0000u) ++red;
            if (line[x] == 0xFF0000FFu) ++blue;
        }
        if (red < 40 || blue < 40) {
            std::printf("FAIL row %d: red %d blue %d\n", row, red, blue);
            ++failures;
        }
    }
    // Mid-line OAM change: sprite 0 moves from X=20 to X=140 mid-line, and both halves show on the same line
    {
        PPU ppu;
        ppu.write(0x00, 0x80); // force blank for VRAM upload
        ppu.write(0x15, 0x80); // VMAIN +1 on high byte
        ppu.write(0x16, 0x00); ppu.write(0x17, 0x00); // VRAM word 0: solid color 1 4bpp tile
        for (int i = 0; i < 8; ++i) { ppu.write(0x18, 0xFF); ppu.write(0x19, 0x00); }
        for (int i = 0; i < 8; ++i) { ppu.write(0x18, 0x00); ppu.write(0x19, 0x00); }
        ppu.write(0x21, 0x00); ppu.write(0x22, 0x00); ppu.write(0x22, 0x00); // backdrop black
        ppu.write(0x21, 0x81); ppu.write(0x22, 0xE0); ppu.write(0x22, 0x03); // OBJ pal 0 color 1 = green
        ppu.write(0x01, 0x00); // 8x8 sprites at VRAM 0
        ppu.write(0x2C, 0x10); // OBJ on main screen
        // Hide sprites 1..127 offscreen (Y=240), put sprite 0 at X=20, Y=9 (shows on line 10)
        ppu.write(0x02, 0x00); ppu.write(0x03, 0x00);
        ppu.write(0x04, 20); ppu.write(0x04, 9); ppu.write(0x04, 0); ppu.write(0x04, 0x30);
        for (int s = 1; s < 128; ++s) {
            ppu.write(0x04, 0); ppu.write(0x04, 240); ppu.write(0x04, 0); ppu.write(0x04, 0);
        }
        ppu.write(0x00, 0x0F); // display on
        ppu.frameStart();
        ppu.lineStart(10);
        ppu.catchUp(84 + 80 * 4); // draw x=0..80 (captures sprite at X=20)
        // Mid-line OAM edit: move sprite 0 to X=140
        ppu.write(0x02, 0x00); ppu.write(0x03, 0x00);
        ppu.write(0x04, 140); ppu.write(0x04, 9);
        ppu.lineEnd(); // draws x=80..256 (should now see sprite at X=140 on the SAME line!)
        const uint32_t* row = ppu.frame() + 9 * PPU::kWidth;
        if (row[20 * 2] != 0xFF00FF00u || row[140 * 2] != 0xFF00FF00u) {
            std::printf("FAIL: mid-line OAM change (%08X, %08X)\n", row[20 * 2], row[140 * 2]);
            ++failures;
        }
    }

    for (bool increment_high : {false, true}) {
        PPU ppu;
        const auto address = [&](uint16_t word) {
            ppu.write(0x16, (uint8_t)word);
            ppu.write(0x17, (uint8_t)(word >> 8));
        };
        const auto readWord = [&]() {
            const uint8_t first = ppu.read(increment_high ? 0x39 : 0x3A, 0);
            const uint8_t second = ppu.read(increment_high ? 0x3A : 0x39, 0);
            return increment_high ? (second << 8) | first : (first << 8) | second;
        };
        const auto expectWord = [&](int want, const char* when) {
            const int got = readWord();
            if (got != want) {
                std::printf("FAIL: VRAM %s, increment on %s: %04X instead of %04X\n",
                            when, increment_high ? "high" : "low", got, want);
                ++failures;
            }
        };
        ppu.write(0x15, 0x80);
        address(0x0100);
        for (int word : {0x1234, 0x5678, 0x9ABC}) {
            ppu.write(0x18, (uint8_t)word);
            ppu.write(0x19, (uint8_t)(word >> 8));
        }
        ppu.write(0x15, increment_high ? 0x80 : 0x00);
        address(0x0100);
        ppu.write(0x00, 0x0F);
        ppu.frameStart();
        ppu.lineStart(10);
        expectWord(0x1234, "latched before active display");
        expectWord(0x0000, "refilled during active display");
        ppu.lineEnd();
        ppu.vblankStart();
        expectWord(0x0000, "entering VBlank");
        expectWord(0x9ABC, "refilled in VBlank after active increments");

        address(0x0100);
        ppu.frameStart();
        ppu.lineStart(10);
        ppu.write(0x16, 0x01);
        expectWord(0x0000, "after writing VMADDL in active display");
        ppu.lineEnd();
        ppu.vblankStart();
        address(0x0100);
        ppu.frameStart();
        ppu.lineStart(10);
        ppu.write(0x17, 0x01);
        expectWord(0x0000, "after writing VMADDH in active display");
    }

    if (failures) return 1;
    std::printf("ppu_test: ok\n");
    return 0;
}

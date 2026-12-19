#include "../src/spc7110.hpp"
#include "../src/state.hpp"
#include "../src/system.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

int failures = 0;

void expect(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

// The same 64 bytes packed by each of the three modes.
const char* kPlain = "Test123.ABCDABCDAAAAAAAAaaaabbbbccccdddd7654321076543210.Test123";
const std::vector<uint8_t> kPacked[3] = {
    {0x68, 0x91, 0x36, 0x15, 0xF8, 0xBF, 0x42, 0x35, 0x2F, 0x67, 0x3D, 0xB7, 0xAA, 0x05, 0xB4, 0xF7, 0x70, 0x7A, 0x26, 0x20, 0xEA, 0x58, 0x2C,
     0x09, 0x61, 0x00, 0xC5, 0x00, 0x8C, 0x6F, 0xFF, 0xD1, 0x42, 0x9D, 0xEE, 0x7F, 0x72, 0x87, 0xDF, 0xD6, 0x5F, 0x92, 0x65, 0x00, 0x00},
    {0x4B, 0xF6, 0x80, 0x1E, 0x3A, 0x4C, 0x42, 0x6C, 0xDA, 0x16, 0x0F, 0xC6, 0x44, 0xED, 0x64, 0x10, 0x77, 0xAF, 0x50, 0x00, 0x05, 0xC0,
     0x01, 0x27, 0x22, 0xB0, 0x83, 0x51, 0x05, 0x32, 0x4A, 0x1E, 0x74, 0x93, 0x08, 0x76, 0x07, 0xE5, 0x32, 0x12, 0xB4, 0x99, 0x9E, 0x55,
     0xA3, 0xF8, 0x00},
    {0x13, 0xB3, 0x27, 0xA6, 0xF4, 0x5C, 0xD8, 0xED, 0x6C, 0x6D, 0xF8, 0x76, 0x80, 0xA7, 0x87, 0x20, 0x39, 0x4B, 0x37, 0x1A, 0xCC, 0x3F,
     0xE4, 0x3D, 0xBE, 0x65, 0x2D, 0x89, 0x7E, 0x0B, 0x0A, 0xD3, 0x46, 0xD5, 0x0C, 0x1F, 0xD3, 0x81, 0xF3, 0xAD, 0xDD, 0xE8, 0x5C, 0xC0,
     0xBD, 0x62, 0xAA, 0xCB, 0xF8, 0xB5, 0x38, 0x00}};

uint8_t rd(SPC7110& c, uint32_t a) {
    uint8_t v = 0xEE;
    c.read(a, v);
    return v;
}

} // namespace

int main() {
    {
        RTC4513 clock;
        State bad;
        bad.tag("RCLK");
        int64_t time = 0, clocks = 21477272;
        bad.all(time, clocks);
        const auto bytes = bad.data();
        State input(bytes);
        clock.serializeClock(input);
        expect(!input.finished(), "RTC4513 rejects a clock remainder of one second");
    }

    // a cartridge: 1 MB program ROM, then data ROM with a directory at $0000
    // and the three packed streams behind it
    std::vector<uint8_t> rom(0x300000, 0), sram(0x2000, 0);
    uint32_t at = 0x100;
    for (int mode = 0; mode < 3; ++mode) {
        uint8_t* entry = &rom[0x100000 + mode * 4];
        entry[0] = (uint8_t)mode;
        entry[1] = (uint8_t)(at >> 16);
        entry[2] = (uint8_t)(at >> 8);
        entry[3] = (uint8_t)at;
        std::memcpy(&rom[0x100000 + at], kPacked[mode].data(), kPacked[mode].size());
        at += 0x100;
    }
    for (int i = 0; i < 0x100000; ++i) rom[0x200000 + i] = (uint8_t)(i * 7 + 3);
    rom[0x0123] = 0x5A;

    SPC7110 chip(rom, sram, true);

    // decompression through the ports, from the start and from an offset
    for (int mode = 0; mode < 3; ++mode) {
        for (int offset : {0, 3}) {
            chip.write(0x004801, 0x00);
            chip.write(0x004802, 0x00);
            chip.write(0x004803, 0x00);
            chip.write(0x004804, (uint8_t)mode);
            chip.write(0x004805, (uint8_t)offset);
            chip.write(0x004806, 0x00);
            expect(rd(chip, 0x00480C) & 0x80, "decompression ready");
            const int skip = offset << mode;
            std::string got;
            for (int i = skip; i < 64; ++i) got += (char)rd(chip, i & 1 ? 0x504000 : 0x004800);
            if (got != std::string(kPlain + skip)) {
                std::printf("FAIL: mode %d offset %d gave \"%s\"\n", mode, offset, got.c_str());
                ++failures;
            }
        }
    }

    // a save state taken mid-stream carries on identically
    chip.write(0x004804, 0x02);
    chip.write(0x004805, 0x00);
    chip.write(0x004806, 0x00);
    for (int i = 0; i < 20; ++i) rd(chip, 0x004800);
    State save;
    chip.serialize(save);
    std::string first, second;
    for (int i = 20; i < 64; ++i) first += (char)rd(chip, 0x004800);
    const std::vector<uint8_t> bytes = save.data();
    State load(bytes);
    chip.serialize(load);
    for (int i = 20; i < 64; ++i) second += (char)rd(chip, 0x004800);
    expect(load.finished() && first == second && first == std::string(kPlain + 20), "state mid-stream");

    // the data port: plain stepping, stepping by $4816, and pointer + adjust
    chip.write(0x004834, 0x01);
    chip.write(0x004811, 0x10);
    chip.write(0x004812, 0x00);
    chip.write(0x004813, 0x10);
    chip.write(0x004818, 0x00);
    expect(rd(chip, 0x004810) == rom[0x200010] && rd(chip, 0x004810) == rom[0x200011], "data port +1");
    chip.write(0x004816, 0x05);
    chip.write(0x004817, 0x00);
    chip.write(0x004818, 0x01);
    expect(rd(chip, 0x004810) == rom[0x200012] && rd(chip, 0x004810) == rom[0x200017], "data port +step");
    expect(rd(chip, 0x004811) == 0x1C, "pointer moved by step");
    chip.write(0x004818, 0x0A);
    chip.write(0x004814, 0xFE);
    chip.write(0x004815, 0xFF);
    expect(rd(chip, 0x00481A) == rom[0x20001A], "signed adjust read");
    chip.write(0x004818, 0x60);
    chip.write(0x004814, 0x04);
    chip.write(0x004815, 0x00);
    expect(rd(chip, 0x00481A) == rom[0x200020] && rd(chip, 0x004811) == 0x20, "adjust after $481A");

    // multiply and divide, unsigned and signed
    chip.write(0x004820, 0x34);
    chip.write(0x004821, 0x12);
    chip.write(0x004824, 0x78);
    chip.write(0x004825, 0x56);
    uint32_t r = rd(chip, 0x4828) | rd(chip, 0x4829) << 8 | rd(chip, 0x482A) << 16 | (uint32_t)rd(chip, 0x482B) << 24;
    expect(r == 0x1234u * 0x5678u && !(rd(chip, 0x482F) & 0x80), "multiply");
    chip.write(0x00482E, 0x01);
    chip.write(0x004820, 0xFE);
    chip.write(0x004821, 0xFF);
    chip.write(0x004824, 0x03);
    chip.write(0x004825, 0x00);
    r = rd(chip, 0x4828) | rd(chip, 0x4829) << 8 | rd(chip, 0x482A) << 16 | (uint32_t)rd(chip, 0x482B) << 24;
    expect(r == (uint32_t)-6, "signed multiply");
    chip.write(0x00482E, 0x00);
    for (int i = 0; i < 4; ++i) chip.write(0x004820 + i, (uint8_t)(1000003u >> (i * 8)));
    chip.write(0x004826, 0xE8);
    chip.write(0x004827, 0x03);
    r = rd(chip, 0x4828) | rd(chip, 0x4829) << 8 | rd(chip, 0x482A) << 16 | (uint32_t)rd(chip, 0x482B) << 24;
    expect(r == 1000 && (rd(chip, 0x482C) | rd(chip, 0x482D) << 8) == 3, "divide");

    // memory map: program ROM, banked data ROM, SRAM behind its enable
    expect(rd(chip, 0xC00123) == 0x5A && rd(chip, 0x008123) != 0x5A, "program ROM");
    chip.write(0x004831, 0x01);
    expect(rd(chip, 0xD00004) == rom[0x200004], "data bank switch");
    uint8_t v = 0;
    expect(!chip.read(0x006000, v), "SRAM off at power on");
    chip.write(0x004830, 0x80);
    chip.write(0x306001, 0x42);
    expect(rd(chip, 0x006001) == 0x42 && sram[1] == 0x42, "SRAM on");

    {
        std::vector<uint8_t> image(0x400000, 0);
        image[0x100000] = 0x11;
        image[0x200000] = 0x22;
        image[0x300000] = 0x33;
        SPC7110 mapper(image, sram, false);
        mapper.write(0x004831, 0x01);
        expect(rd(mapper, 0xD00000) == 0x11, "1 MiB data window at reset");
        mapper.write(0x004834, 0x01);
        expect(rd(mapper, 0xD00000) == 0x22, "2 MiB data window exposes the second megabyte");

        mapper.write(0x004834, 0x02);
        mapper.write(0x004831, 0x03);
        expect(rd(mapper, 0xD00000) == 0x33, "3 MiB data ROM mirrors its last megabyte in a 4 MiB window");
        mapper.write(0x004831, 0x04);
        expect(rd(mapper, 0xD00000) == 0x00, "4 MiB data window does not select addresses with bit 22 set");
        mapper.write(0x004834, 0x03);
        expect(rd(mapper, 0xD00000) == 0x11, "8 MiB data window selects addresses with bit 22 set");

        mapper.write(0x004834, 0x00);
        mapper.write(0x004811, 0x00);
        mapper.write(0x004812, 0x00);
        mapper.write(0x004813, 0x10);
        expect(rd(mapper, 0x004810) == 0x11, "data port uses the same size window");
    }

    // RTC: write a date, read it back
    RTC4513* clock = chip.rtc();
    expect(clock != nullptr, "RTC present");
    chip.write(0x004840, 0x01);
    chip.write(0x004841, 0x03);
    chip.write(0x004841, 0x0F);
    chip.write(0x004841, 0x04);     // 24-hour clock, then the index wraps to 0
    const uint8_t date[16] = {5, 4, 9, 5, 3, 2, 1, 3, 2, 1, 5, 9, 3, 0, 0, 4};
    for (int i = 0; i < 13; ++i) chip.write(0x004841, date[i]);
    chip.write(0x004840, 0x00);
    chip.write(0x004840, 0x01);
    chip.write(0x004841, 0x0C);
    chip.write(0x004841, 0x02);
    uint8_t got[11];
    for (auto& g : got) g = rd(chip, 0x004841);
    chip.write(0x004840, 0x00);
    expect(got[0] == 9 && got[1] == 5 && got[2] == 3 && got[3] == 2 && got[4] == 1 && got[5] == 3 && got[6] == 2 && got[7] == 1 && got[8] == 5 &&
               got[9] == 9 && got[10] == 3,
           "RTC keeps the date it was given");

    // Emulated time advances RTC4513 deterministically (45s + 15s = next minute/day/year roll)
    {
        State s0;
        clock->serialize(s0);
        clock->serializeClock(s0);
        clock->run(21477272ll * 2);  // +2 seconds: 23:59:45 -> 23:59:47
        chip.write(0x004840, 0x01);
        chip.write(0x004841, 0x0C);
        chip.write(0x004841, 0x00);
        const uint8_t s_lo = rd(chip, 0x004841);
        const uint8_t s_hi = rd(chip, 0x004841);
        chip.write(0x004840, 0x00);
        expect(s_lo == 7 && s_hi == 4, "RTC4513 advances from emulated clocks");

        const auto bytes0 = s0.data();
        State load0(bytes0);
        clock->serialize(load0);
        clock->serializeClock(load0);
        chip.write(0x004840, 0x01);
        chip.write(0x004841, 0x0C);
        chip.write(0x004841, 0x00);
        const uint8_t r_lo = rd(chip, 0x004841);
        const uint8_t r_hi = rd(chip, 0x004841);
        chip.write(0x004840, 0x00);
        expect(r_lo == 5 && r_hi == 4, "RTC4513 save state restores emulated time");

        clock->run(21477272 + 1);
        State before, after;
        clock->serializeClock(before);
        chip.reset();
        clock->serializeClock(after);
        expect(before.data() == after.data(), "SPC7110 reset preserves RTC time and fractional clocks");
    }

    // the whole machine: a HiROM program that DMAs the mode 2 stream from
    // $4800 into WRAM and copies the mode 1 stream out of bank $50 by hand
    {
        std::vector<uint8_t> image = rom;
        const char title[] = "SPC7110 TEST         ";
        for (int i = 0; i < 21; ++i) image[0xFFC0 + i] = (uint8_t)title[i];
        const uint8_t head[] = {0x3A, 0xF5, 0x0C, 0x03, 0x00, 0x33, 0x00};
        std::memcpy(&image[0xFFD5], head, sizeof head);
        image[0xFFBF] = 0x00;
        image[0xFFFC] = 0x00;
        image[0xFFFD] = 0x80;
        const uint8_t program[] = {
            0x78, 0x18, 0xFB, 0xC2, 0x10, 0xE2, 0x20,           // SEI CLC XCE REP #$10 SEP #$20
            0x9C, 0x01, 0x48, 0x9C, 0x02, 0x48, 0x9C, 0x03, 0x48, // directory at 0
            0xA9, 0x02, 0x8D, 0x04, 0x48,                       // entry 2 (mode 2)
            0x9C, 0x05, 0x48, 0x9C, 0x06, 0x48,                 // offset 0, go
            0x9C, 0x81, 0x21, 0xA9, 0x20, 0x8D, 0x82, 0x21, 0x9C, 0x83, 0x21, // WRAM $2000
            0xA9, 0x08, 0x8D, 0x00, 0x43, 0xA9, 0x80, 0x8D, 0x01, 0x43,       // fixed source -> $2180
            0x9C, 0x02, 0x43, 0xA9, 0x48, 0x8D, 0x03, 0x43, 0x9C, 0x04, 0x43, // from $00:4800
            0xA9, 0x40, 0x8D, 0x05, 0x43, 0x9C, 0x06, 0x43,     // 64 bytes
            0xA9, 0x01, 0x8D, 0x0B, 0x42,                       // DMA
            0xA9, 0x01, 0x8D, 0x04, 0x48, 0x9C, 0x05, 0x48, 0x9C, 0x06, 0x48, // entry 1
            0xA2, 0x00, 0x00,                                   // LDX #0
            0xBF, 0x00, 0x00, 0x50, 0x9F, 0x00, 0x30, 0x7E,     // LDA $500000,X / STA $7E3000,X
            0xE8, 0xE0, 0x40, 0x00, 0xD0, 0xF2,                 // INX CPX #64 BNE
            0x80, 0xFE,                                         // BRA *
        };
        std::memcpy(&image[0x8000], program, sizeof program);

        System sys;
        sys.cart = std::make_unique<Cartridge>();
        std::string error;
        expect(sys.cart->loadFromMemory(image, error), "test cartridge loads");
        expect(sys.cart->info().chip == Cartridge::Chip::SPC7110, "SPC7110 detected");
        sys.bus.attach(sys.cart.get());
        sys.powerCycle();
        for (int f = 0; f < 3; ++f) sys.runFrame();
        const uint8_t* wram = sys.bus.wramData();
        expect(std::memcmp(wram + 0x2000, kPlain, 64) == 0, "DMA from $4800");
        expect(std::memcmp(wram + 0x3000, kPlain, 64) == 0, "reads from bank $50");
    }

    if (failures) return 1;
    std::printf("spc7110_test: ok\n");
    return 0;
}

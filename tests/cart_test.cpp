// Cartridge boards that need more than a header to set up.

#include "../src/srtc.hpp"
#include "../src/state.hpp"
#include "../src/system.hpp"

#include <cstdio>
#include <cstring>

namespace {

int failures = 0;

void expect(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

std::vector<uint8_t> sufamiBios() {
    std::vector<uint8_t> bios(0x40000, 0xEA);
    std::memcpy(&bios[0], "BANDAI SFC-ADX", 14);
    std::memcpy(&bios[0x7FC0], "ADD-ON BASE CASSETE  ", 21);
    bios[0x7FD5] = 0x30;
    bios[0x7FFC] = 0x00;
    bios[0x7FFD] = 0x81;
    // reset: copy slot A's first ROM byte past the header into WRAM, then
    // write a mark into slot A's save RAM and read it back into WRAM
    const uint8_t code[] = {
        0x78, 0x18, 0xFB, 0xE2, 0x30,        // SEI CLC XCE SEP #$30
        0xAF, 0x40, 0x80, 0x20,              // LDA $208040
        0x8F, 0x00, 0x00, 0x7E,              // STA $7E0000
        0xA9, 0x5A, 0x8F, 0x10, 0x80, 0x60,  // LDA #$5A, STA $608010
        0xAF, 0x10, 0x80, 0x60,              // LDA $608010
        0x8F, 0x01, 0x00, 0x7E,              // STA $7E0001
        0x80, 0xFE,                          // BRA *
    };
    std::memcpy(&bios[0x0100], code, sizeof code);
    return bios;
}

std::vector<uint8_t> sufamiGame() {
    std::vector<uint8_t> game(0x80000, 0);
    std::memcpy(&game[0], "BANDAI SFC-ADX", 14);
    std::memcpy(&game[0x10], "TEST GAME     ", 14);
    game[0x36] = 0x04;      // 512 KB
    game[0x37] = 0x04;      // 8 KB of save RAM
    game[0x40] = 0xC3;
    return game;
}

} // namespace

int main() {
    {
        SRTC rtc;
        State bad;
        bad.tag("SCLK");
        int64_t time = 0, clocks = -1;
        bad.all(time, clocks);
        const auto bytes = bad.data();
        State input(bytes);
        rtc.serializeClock(input);
        expect(!input.finished(), "S-RTC rejects a negative clock remainder");
    }

    {
        Cartridge cart;
        std::string error;
        expect(cart.loadFromMemory(sufamiBios(), error) && cart.info().mapper == Cartridge::Mapper::SufamiTurbo,
               "standalone BIOS uses the Sufami Turbo mapper");
        uint8_t byte = 0;
        expect(cart.read(0x808000, byte) && byte == 'B', "standalone BIOS is still mapped");
        expect(!cart.read(0x208000, byte) && !cart.read(0xA08000, byte) && !cart.read(0x408000, byte),
               "standalone BIOS leaves both game slots empty");
    }

    // BIOS and game given separately
    {
        System sys;
        sys.cart = std::make_unique<Cartridge>();
        std::string error;
        expect(sys.cart->loadSufami(sufamiBios(), sufamiGame(), error), "Sufami Turbo loads");
        expect(sys.cart->info().mapper == Cartridge::Mapper::SufamiTurbo && sys.cart->info().title == "TEST GAME", "header");
        expect(sys.cart->hasBattery() && sys.cart->saveRAM().size() == 0x2000, "save RAM from the game's header");
        sys.bus.attach(sys.cart.get());
        sys.powerCycle();
        sys.runFrame();
        const uint8_t* w = sys.bus.wramData();
        expect(w[0] == 0xC3, "slot A ROM at $20:8000");
        expect(w[1] == 0x5A && sys.cart->saveRAM()[0x10] == 0x5A, "slot A save RAM at $60:8000");
    }
    // the same as one image with the BIOS and its mirrors in front
    {
        std::vector<uint8_t> image(0x100000);
        const auto bios = sufamiBios();
        for (int i = 0; i < 4; ++i) std::memcpy(&image[(std::size_t)i * 0x40000], bios.data(), bios.size());
        const auto game = sufamiGame();
        image.insert(image.end(), game.begin(), game.end());
        Cartridge cart;
        std::string error;
        expect(cart.loadFromMemory(image, error) && cart.info().mapper == Cartridge::Mapper::SufamiTurbo, "combined image");
    }

    // combined image whose BIOS header at $7FC0 was patched (e.g. [h1][o1] dumps)
    {
        std::vector<uint8_t> image(0x100000, 0xFF);
        auto bios = sufamiBios();
        std::memcpy(&bios[0], "BANDAI SFC-ADX\0\0SFC-ADX BACKUP", 30);
        std::memcpy(&bios[0x7FC0], "HACKED TITLE         ", 21);
        std::memcpy(image.data(), bios.data(), bios.size());
        const auto game = sufamiGame();
        image.insert(image.end(), game.begin(), game.end());
        Cartridge cart;
        std::string error;
        expect(cart.loadFromMemory(image, error) && cart.info().mapper == Cartridge::Mapper::SufamiTurbo &&
                   cart.info().title == "TEST GAME",
               "combined image with patched BIOS header");
    }
    {
        std::vector<uint8_t> image(0x400000, 0);
        std::memcpy(&image[0x7FC0], "SDD1 TEST            ", 21);
        image[0x7FD5] = 0x32;
        image[0x7FD6] = 0x43;
        image[0x7FD7] = 0x0C;
        image[0x7FFC] = 0x00;
        image[0x7FFD] = 0x80;
        image[0x000000] = 0x78;
        image[0x100000] = 0x11;
        image[0x200000] = 0x22;
        image[0x300000] = 0x33;

        System sys;
        sys.cart = std::make_unique<Cartridge>();
        std::string error;
        expect(sys.cart->loadFromMemory(image, error) && sys.cart->info().chip == Cartridge::Chip::SDD1,
               "S-DD1 cartridge loads");
        sys.bus.attach(sys.cart.get());
        sys.powerCycle();
        expect(sys.bus.read(0x208000) == 0x11 && sys.bus.read(0xA08000) == 0x11, "S-DD1 LoROM banks at reset");
        sys.bus.write(0x004805, 0xF2);
        expect(sys.bus.read(0x804805) == 0x82, "S-DD1 $4805 preserves bit 7 and the bank number");
        expect(sys.bus.read(0x208000) == 0x78 && sys.bus.read(0xA08000) == 0x11, "S-DD1 $4805 mirrors only $20-$3F");
        expect(sys.bus.read(0xD00000) == 0x22, "S-DD1 $4805 bit 7 does not affect $D0 bank selection");

        sys.bus.write(0x804807, 0x83);
        sys.bus.write(0x004805, 0x02);
        expect(sys.bus.read(0x208000) == 0x11 && sys.bus.read(0xA08000) == 0x78, "S-DD1 $4807 mirrors only $A0-$BF");
        expect(sys.bus.read(0xF00000) == 0x33, "S-DD1 $4807 bit 7 does not affect $F0 bank selection");
    }

    // S-RTC deterministic emulated time and state restore
    {
        SRTC rtc;
        rtc.write(0x0E);
        rtc.write(0x00);
        // Set 1996-03-14 12:34:56
        const uint8_t set[12] = {6, 5, 4, 3, 2, 1, 4, 1, 3, 6, 9, 9};
        for (uint8_t d : set) rtc.write(d);
        State s0;
        rtc.serialize(s0);
        rtc.serializeClock(s0);

        rtc.run(21477272ll * 5); // +5 seconds -> 12:35:01
        rtc.write(0x0D);
        expect(rtc.read() == 0x0F, "S-RTC read header");
        uint8_t out[13];
        for (auto& d : out) d = rtc.read();
        expect(out[0] == 1 && out[1] == 0 && out[2] == 5 && out[3] == 3, "S-RTC advances from emulated clocks");

        const auto bytes0 = s0.data();
        State load0(bytes0);
        rtc.serialize(load0);
        rtc.serializeClock(load0);
        rtc.write(0x0D);
        rtc.read();
        const uint8_t s_lo = rtc.read();
        const uint8_t s_hi = rtc.read();
        expect(s_lo == 6 && s_hi == 5, "S-RTC save state restores emulated time");

        rtc.run(21477272 + 1);
        State before, after;
        rtc.serializeClock(before);
        rtc.reset();
        rtc.serializeClock(after);
        expect(before.data() == after.data(), "S-RTC reset preserves time and fractional clocks");
    }

    if (failures) return 1;
    std::printf("cart_test: ok\n");
    return 0;
}

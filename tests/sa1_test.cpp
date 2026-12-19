// Builds a tiny SA-1 cartridge in memory: the SNES starts the SA-1, the
// SA-1 runs the multiplier, writes I-RAM, runs a DMA and posts a message.
#include "../src/system.hpp"

#include <cstdio>
#include <vector>

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { ++failures; std::printf("FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

int main() {
    std::vector<uint8_t> rom(0x10000, 0xEA);
    auto put = [&](uint32_t offset, std::initializer_list<int> bytes) {
        for (int b : bytes) rom[offset++] = (uint8_t)b;
    };
    // header
    const char title[] = "SA1 UNIT TEST        ";
    for (int i = 0; i < 21; ++i) rom[0x7FC0 + i] = (uint8_t)title[i];
    put(0x7FD5, {0x23, 0x34, 0x06, 0x03, 0x01, 0x00, 0x00});
    put(0x7FFC, {0x00, 0x80});

    // SNES program at $00:8000
    put(0x0000, {
        0x78, 0x18, 0xFB, 0xE2, 0x30,       // sei clc xce sep #$30
        0xA9, 0xFF, 0x8D, 0x29, 0x22,       // SIWP = $FF
        0xA9, 0x00, 0x8D, 0x03, 0x22,       // CRV low
        0xA9, 0x90, 0x8D, 0x04, 0x22,       // CRV high -> $9000
        0xA9, 0x00, 0x8D, 0x00, 0x22,       // release the SA-1
        0xAD, 0x00, 0x23, 0x29, 0x0F,       // wait: lda $2300 ; and #$0F
        0xC9, 0x05, 0xD0, 0xF7,             //       cmp #5 ; bne wait
        0x80, 0xFE,                         // done: bra done
    });
    // SA-1 program at $00:9000
    put(0x1000, {
        0x78, 0x18, 0xFB, 0xE2, 0x30,       // sei clc xce sep #$30
        0xA9, 0xFF, 0x8D, 0x2A, 0x22,       // CIWP = $FF
        0xA9, 0x00, 0x8D, 0x50, 0x22,       // MCNT = multiply
        0xA9, 0x34, 0x8D, 0x51, 0x22, 0xA9, 0x12, 0x8D, 0x52, 0x22,   // MA = $1234
        0xA9, 0x10, 0x8D, 0x53, 0x22, 0xA9, 0x00, 0x8D, 0x54, 0x22,   // MB = $0010
        0xAD, 0x06, 0x23, 0x8D, 0x00, 0x30,  // I-RAM[0..2] = result
        0xAD, 0x07, 0x23, 0x8D, 0x01, 0x30,
        0xAD, 0x08, 0x23, 0x8D, 0x02, 0x30,
        0xA9, 0xAB, 0x8D, 0x10, 0x00,       // I-RAM[$10] via the low mirror
        0xA9, 0x80, 0x8D, 0x30, 0x22,       // DCNT: ROM -> I-RAM
        0xA9, 0x00, 0x8D, 0x32, 0x22, 0xA9, 0x80, 0x8D, 0x33, 0x22, 0xA9, 0x00, 0x8D, 0x34, 0x22,  // SDA = $00:8000
        0xA9, 0x08, 0x8D, 0x38, 0x22, 0xA9, 0x00, 0x8D, 0x39, 0x22,   // DTC = 8
        0xA9, 0x00, 0x8D, 0x35, 0x22, 0xA9, 0x01, 0x8D, 0x36, 0x22,   // DDA = $0100 -> go
        0x20, 0x00, 0x92,                   // JSR $9200
        0xA9, 0x05, 0x8D, 0x09, 0x22,       // message 5 to the SNES
        0x80, 0xFE,
    });
    uint32_t code = 0x1200;
    int result = 0x20;
    const auto writeMath = [&](int reg, int value) {
        put(code, {0xA9, value, 0x8D, reg, 0x22});
        code += 5;
    };
    const auto recordResult = [&]() {
        for (int reg : {0x06, 0x07, 0x08, 0x09}) {
            put(code, {0xAD, reg, 0x23, 0x8D, result++, 0x30});
            code += 6;
        }
    };
    writeMath(0x54, 1);
    recordResult();                         // $1234 * $0100, after the earlier multiply
    writeMath(0x50, 2);
    writeMath(0x51, 3);
    writeMath(0x52, 0);
    writeMath(0x53, 5);
    writeMath(0x54, 0);                     // sum = 15
    writeMath(0x54, 0);
    recordResult();                         // sum unchanged: MB was cleared
    writeMath(0x50, 2);
    recordResult();                         // writing the same mode clears the sum
    writeMath(0x50, 1);
    writeMath(0x51, 9);
    writeMath(0x53, 2);
    writeMath(0x54, 0);
    recordResult();                         // 9 / 2
    writeMath(0x51, 2);
    writeMath(0x52, 2);
    writeMath(0x54, 1);
    recordResult();                         // $0202 / $0100, without rewriting MBL
    writeMath(0x53, 2);
    writeMath(0x54, 0);
    recordResult();                         // 0 / 2, without rewriting MA
    put(code, {0x60});

    System sys;
    sys.cart = std::make_unique<Cartridge>();
    std::string error;
    CHECK(sys.cart->loadFromMemory(rom, error), "load: %s", error.c_str());
    CHECK(sys.cart->info().mapper == Cartridge::Mapper::SA1, "not detected as SA-1");
    sys.bus.attach(sys.cart.get());
    sys.powerCycle();
    for (int f = 0; f < 5; ++f) sys.runFrame();

    const auto peek = [&](uint32_t a) { return sys.bus.read(a); };
    CHECK((sys.cpu.getProgramCounter() & 0xFFFF) == 0x8022, "SNES didn't see the message (PC %06X)", sys.cpu.getProgramCounter());
    CHECK(peek(0x3000) == 0x40 && peek(0x3001) == 0x23 && peek(0x3002) == 0x01, "multiply result %02X %02X %02X",
          peek(0x3000), peek(0x3001), peek(0x3002));
    CHECK(peek(0x3010) == 0xAB, "I-RAM low mirror write %02X", peek(0x3010));
    bool dma_ok = true;
    for (int i = 0; i < 8; ++i) dma_ok &= peek(0x3100 + i) == rom[i];
    CHECK(dma_ok, "DMA copy mismatch");
    sys.bus.write(0x7E1000, 0x5A);
    CHECK(peek(0x00230E) == 0x5A, "S-CPU $230E should preserve the bus value");
    sys.bus.write(0x7E1000, 0xA5);
    CHECK(peek(0x80230E) == 0xA5, "mirrored S-CPU $230E should preserve the bus value");
    const uint32_t expected[] = {0x00123400, 15, 0, 0x00010004, 0x00020002, 0};
    result = 0x3020;
    for (uint32_t want : expected) {
        uint32_t got = 0;
        for (int byte = 0; byte < 4; ++byte) got |= (uint32_t)peek(result + byte) << (byte * 8);
        CHECK(got == want, "math result at %04X: %08X instead of %08X", result, got, want);
        result += 4;
    }
    std::printf("sa1_test: %s\n", failures ? "FAILED" : "ok");
    return failures ? 1 : 0;
}

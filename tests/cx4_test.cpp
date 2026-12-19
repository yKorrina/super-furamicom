#include "../src/cx4.hpp"
#include "../src/state.hpp"

#include <cstdio>
#include <vector>

namespace {

int failures = 0;

void expect(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

// programs live at SNES $02:8000 (LoROM), one 256-word page each
struct Cart {
    std::vector<uint8_t> rom = std::vector<uint8_t>(0x40000, 0);
    void put(int page, std::initializer_list<uint16_t> words) {
        std::size_t at = 0x10000 + (std::size_t)page * 0x200;
        for (uint16_t w : words) {
            rom[at++] = (uint8_t)w;
            rom[at++] = (uint8_t)(w >> 8);
        }
    }
};

void start(Cx4& chip, int page, int pc) {
    chip.write(0x7F49, 0x00);
    chip.write(0x7F4A, 0x80);
    chip.write(0x7F4B, 0x02);
    chip.write(0x7F4D, (uint8_t)page);
    chip.write(0x7F4E, (uint8_t)(page >> 8));
    chip.write(0x7F4F, (uint8_t)pc);
}

void setReg(Cx4& chip, int n, uint32_t v) {
    for (int i = 0; i < 3; ++i) chip.write((uint16_t)(0x7F80 + n * 3 + i), (uint8_t)(v >> (i * 8)));
}

uint32_t getReg(Cx4& chip, int n) {
    return chip.read((uint16_t)(0x7F80 + n * 3)) | chip.read((uint16_t)(0x7F81 + n * 3)) << 8 |
           chip.read((uint16_t)(0x7F82 + n * 3)) << 16;
}

} // namespace

int main() {
    const auto table = Cx4::builtInDataRom();
    expect(table[0x000] == 0xFFFFFF && table[0x0FF] == 0x008080, "reciprocal table");
    expect(table[0x1FF] == 0xFF7FDF, "square root table");
    expect(table[0x27F] == 0xFFFB10 && table[0x2FF] == 0x75CEB4, "sine and arcsine tables");
    expect(table[0x37F] == 0x517BB5 && table[0x380] == 0xFFFFFF && table[0x3FF] == 0x03243A, "tangent and cosine tables");
    expect(table[0x340] == 0x010000, "tan(45) is exactly one");
    // CRC-32 of the table laid out as the chip stores it (3 bytes per entry,
    // low byte first); this is the checksum of a dump of the real chip
    uint32_t crc = 0xFFFFFFFFu;
    for (uint32_t v : table)
        for (int i = 0; i < 3; ++i) {
            crc ^= (v >> (i * 8)) & 0xFF;
            for (int b = 0; b < 8; ++b) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
        }
    expect(~crc == 0xB6E76A6Au, "whole table matches the real chip");

    Cart cart;
    // page 0: R1:R2 = R0 * R0 (signed), like the chip's own self test
    cart.put(0, {0x6060, 0x9860, 0x0000, 0x6001, 0xE061, 0x6002, 0xE062, 0xFC00});
    // page 1: R3 = 1 + 2 + ... + 10 with a compare-and-branch loop
    cart.put(1, {
        0x6400,           // 00 mov A, 0
        0xE063,           // 01 mov R3, A
        0x6401,           // 02 mov A, 1
        0xE064,           // 03 mov R4, A           (counter)
        0x6063,           // 04 loop: mov A, R3
        0x8064,           // 05 add A, R4
        0xE063,           // 06 mov R3, A
        0x6064,           // 07 mov A, R4
        0x8401,           // 08 add A, 1
        0xE064,           // 09 mov R4, A
        0x540B,           // 0A cmp A, 11
        0x0C0D,           // 0B jz done
        0x0804,           // 0C jmp loop
        0xFC00,           // 0D done: stop
    });
    // page 2: call into page 3 through P, which doubles R5; then a table read
    cart.put(2, {
        0x7C03,           // 00 mov P.lsb, 3
        0x7D00,           // 01 mov P.msb, 0
        0x2A00,           // 02 call far 3:00
        0x64FF,           // 03 mov A, $FF
        0x7000,           // 04 mov rom_dta, table[A]
        0x6008,           // 05 mov A, rom_dta
        0xE066,           // 06 mov R6, A
        0xFC00,           // 07 stop
    });
    cart.put(3, {0x6065, 0x8100, 0xE065, 0x3C00});   // A = R5; A = A*2 + A ... R5 = 3*R5; ret
    // page 4: copy three bytes from the cartridge ROM into RAM through ext_ptr
    cart.put(4, {
        0x6013,           // 00 mov A, ext_ptr   (A = 0 at first)
        0x6067,           // 01 mov A, R7         (SNES address)
        0xE013,           // 02 mov ext_ptr, A
        0x612E,           // 03 mov ext_dta, [ext_ptr]
        0x4000,           // 04 inc ext_ptr
        0x1C00,           // 05 finish
        0x6003,           // 06 mov A, ext_dta
        0xE00C,           // 07 mov ram_dta, A
        0x6610,           // 08 mov ram_ptr, $10
        0xEC00,           // 09 movb [ram_ptr+0], ram_dta.lsb
        0x612E,           // 0A
        0x4000,           // 0B
        0x1C00,           // 0C
        0x6003,           // 0D
        0xE00C,           // 0E
        0xEC01,           // 0F movb [ram_ptr+1], ram_dta.lsb
        0x6C00,           // 10 movb ram_dta.lsb, [ram_ptr+0]
        0x6D01,           // 11 movb ram_dta.mid, [ram_ptr+1]
        0x600C,           // 12 mov A, ram_dta
        0xE068,           // 13 mov R8, A
        0xFC00,           // 14 stop
    });
    cart.rom[0x7123] = 0xAB;     // $00:F123
    cart.rom[0x7124] = 0xCD;

    Cx4 chip(cart.rom);
    setReg(chip, 0, 0xFFFFFD);   // -3
    start(chip, 0, 0);
    expect(!(chip.read(0x7F5E) & 0x40), "stopped");
    expect(getReg(chip, 1) == 0x000000 && getReg(chip, 2) == 9, "signed square");
    setReg(chip, 0, 0x123456);
    start(chip, 0, 0);
    const uint64_t square = (uint64_t)0x123456 * 0x123456;
    expect(getReg(chip, 2) == (square & 0xFFFFFF) && getReg(chip, 1) == (square >> 24), "large square");

    start(chip, 1, 0);
    expect(getReg(chip, 3) == 55, "loop sum");

    setReg(chip, 5, 7);
    start(chip, 2, 0);
    expect(getReg(chip, 5) == 21, "far call and return");
    expect(getReg(chip, 6) == 0x008080, "table read");

    setReg(chip, 7, 0x00F123);
    start(chip, 4, 0);
    expect(chip.read(0x6010) == 0xAB && chip.read(0x6011) == 0xCD, "bytes from ROM into RAM");
    expect(getReg(chip, 8) == 0xCDAB, "RAM back into a register");

    // DMA from ROM into the chip's RAM
    chip.write(0x7F40, 0x23);
    chip.write(0x7F41, 0xF1);
    chip.write(0x7F42, 0x00);
    chip.write(0x7F43, 0x02);
    chip.write(0x7F44, 0x00);
    chip.write(0x7F45, 0x00);
    chip.write(0x7F46, 0x68);
    chip.write(0x7F47, 0x00);
    expect(chip.read(0x6800) == 0xAB && chip.read(0x6801) == 0xCD, "DMA");

    expect(chip.read(0x7800) == 0xAB && chip.read(0x7801) == 0xCD, "DMA data visible in the RAM mirror");
    chip.write(0x7000, 0x5A);
    chip.write(0x7BFF, 0xA5);
    chip.write(0x7C00, 0xFF);
    expect(chip.read(0x6000) == 0x5A && chip.read(0x6BFF) == 0xA5, "RAM mirror writes share the same memory");
    expect(chip.read(0x7C00) == 0 && chip.read(0x7000) == 0x5A, "RAM mirror stops before $7C00");

    State save;
    chip.serialize(save);
    expect(save.ok && !save.data().empty(), "state");

    if (failures) return 1;
    std::printf("cx4_test: ok\n");
    return 0;
}

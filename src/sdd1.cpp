#include "sdd1.hpp"

#include "mirror.hpp"
#include "state.hpp"

namespace {

const uint8_t kCodeSize[33] = {0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 0, 1, 2, 3, 4, 5, 6, 7};
const uint8_t kMpsNext[33] = {25, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17,
                              18, 19, 20, 21, 22, 23, 24, 24, 26, 27, 28, 29, 30, 31, 32, 24};
const uint8_t kLpsNext[33] = {25, 1, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
                              16, 17, 18, 19, 20, 21, 22, 23, 1, 2, 4, 8, 12, 16, 18, 22};
const uint8_t kRun[128] = {
    128, 64, 96, 32, 112, 48, 80, 16, 120, 56, 88, 24, 104, 40, 72, 8,
    124, 60, 92, 28, 108, 44, 76, 12, 116, 52, 84, 20, 100, 36, 68, 4,
    126, 62, 94, 30, 110, 46, 78, 14, 118, 54, 86, 22, 102, 38, 70, 6,
    122, 58, 90, 26, 106, 42, 74, 10, 114, 50, 82, 18, 98, 34, 66, 2,
    127, 63, 95, 31, 111, 47, 79, 15, 119, 55, 87, 23, 103, 39, 71, 7,
    123, 59, 91, 27, 107, 43, 75, 11, 115, 51, 83, 19, 99, 35, 67, 3,
    125, 61, 93, 29, 109, 45, 77, 13, 117, 53, 85, 21, 101, 37, 69, 5,
    121, 57, 89, 25, 105, 41, 73, 9, 113, 49, 81, 17, 97, 33, 65, 1,
};

} // namespace

void SDD1::reset() {
    enable1 = enable2 = 0;
    bank = {{0, 1, 2, 3}};
    spare = {};
    active = false;
}

bool SDD1::readIO(uint16_t a, uint8_t& v) const {
    if (a < 0x4800 || a > 0x4807) return false;
    switch (a & 7) {
    case 0: v = enable1; break;
    case 1: v = enable2; break;
    case 2: case 3: v = spare[a & 1]; break;
    default: v = bank[a & 3]; break;
    }
    return true;
}

bool SDD1::writeIO(uint16_t a, uint8_t v) {
    if (a < 0x4800 || a > 0x4807) return false;
    switch (a & 7) {
    case 0: enable1 = v; break;
    case 1: enable2 = v; break;
    case 2: case 3: spare[a & 1] = v; break;
    default: bank[a & 3] = v & 0x8F; break;
    }
    return true;
}

uint8_t SDD1::mapped(uint32_t address) const {
    const std::size_t offset = (std::size_t)(bank[(address >> 20) & 3] & 0x0F) * 0x100000 + (address & 0xFFFFF);
    return rom[mirrorOffset(offset, rom.size())];
}

uint8_t SDD1::romRead(uint32_t address) {
    if (!(address & 0x400000)) {
        unsigned rom_bank = (address >> 16) & 0x3F;
        if (bank[address & 0x800000 ? 3 : 1] & 0x80) rom_bank &= 0x1F;
        const std::size_t offset = rom_bank * 0x8000 + (address & 0x7FFF);
        return rom[mirrorOffset(offset, rom.size())];
    }
    if (active) return nextByte();
    return mapped(address);
}

void SDD1::dmaBegin(int channel, uint32_t source) {
    if (!((enable1 & enable2) >> channel & 1)) return;
    if ((source >> 16) < 0xC0) return;
    start(source);
}

void SDD1::dmaEnd(int channel) {
    if (!active) return;
    active = false;
    enable2 &= (uint8_t)~(1 << channel);
}

void SDD1::start(uint32_t address) {
    src = address;
    const uint8_t head = mapped(src++);
    switch (head & 0xC0) {
    case 0x00: planes = 2; break;
    case 0x40: planes = 8; break;
    case 0x80: planes = 4; break;
    default: planes = 0; break;
    }
    switch (head & 0x30) {
    case 0x00: high_bits = 0x01C0; low_bits = 0x0001; break;
    case 0x10: high_bits = 0x0180; low_bits = 0x0001; break;
    case 0x20: high_bits = 0x00C0; low_bits = 0x0001; break;
    default: high_bits = 0x0180; low_bits = 0x0003; break;
    }
    const uint8_t second = mapped(src++);
    input = (uint16_t)(head << 11 | second << 3);
    valid_bits = 5;
    bit_ctr.fill(0);
    prev_bits.fill(0);
    states.fill(0);
    mps.fill(0);
    plane = yloc = 0;
    raw = 0;
    active = true;
}

uint8_t SDD1::codeword(int size) {
    if (valid_bits == 0) {
        input |= mapped(src++);
        valid_bits = 8;
    }
    input = (uint16_t)(input << 1);
    --valid_bits;
    if (!(input & 0x8000)) return (uint8_t)(0x80 + (1 << size));
    const int index = ((input >> 8) & 0x7F) | (0x7F >> size);
    input = (uint16_t)(input << size);
    valid_bits -= size;
    if (valid_bits < 0) {
        input |= (uint16_t)(mapped(src++) << -valid_bits);
        valid_bits += 8;
    }
    return kRun[index];
}

int SDD1::probBit(int context) {
    const uint8_t state = states[context];
    const int size = kCodeSize[state];
    if (!(bit_ctr[size] & 0x7F)) bit_ctr[size] = codeword(size);
    int bit = mps[context];
    --bit_ctr[size];
    if (bit_ctr[size] == 0x00) {
        states[context] = kLpsNext[state];
        bit ^= 1;
        if (state < 2) mps[context] = (uint8_t)bit;
    } else if (bit_ctr[size] == 0x80) {
        states[context] = kMpsNext[state];
    }
    return bit;
}

void SDD1::getBit(int p) {
    int context = (p & 1) << 4;
    context |= (prev_bits[p] & high_bits) >> 5;
    context |= prev_bits[p] & low_bits;
    const int bit = probBit(context);
    prev_bits[p] = (uint16_t)(prev_bits[p] << 1 | bit);
    if (planes == 0) raw = (uint8_t)(raw >> 1 | bit << 7);
}

uint8_t SDD1::nextByte() {
    if (planes == 0) {
        for (int p = 0; p < 8; ++p) getBit(p);
        return raw;
    }
    if ((plane & 1) == 0) {
        for (int i = 0; i < 8; ++i) {
            getBit(plane);
            getBit(plane + 1);
        }
        return (uint8_t)prev_bits[plane++];
    }
    const uint8_t out = (uint8_t)prev_bits[plane--];
    if (++yloc == 8) {
        yloc = 0;
        plane = (plane + 2) & (planes - 1);
    }
    return out;
}

void SDD1::serialize(State& s) {
    s.tag("SDD1");
    s.all(enable1, enable2, bank, spare, active, src, input, valid_bits, planes, high_bits, low_bits);
    s.all(bit_ctr, prev_bits, states, mps, plane, yloc, raw);
}

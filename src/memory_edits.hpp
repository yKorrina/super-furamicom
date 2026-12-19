#pragma once

#include "system.hpp"

#include <array>
#include <cstdint>

class MemoryEdits {
public:
    enum Region { WRAM, ARAM, VRAM, OAM, CGRAM };
    struct Freeze {
        Region region;
        int address;
        uint8_t value;
    };
    static constexpr int capacity = 8;

    static int size(Region region) {
        constexpr int sizes[] = {0x20000, 0x10000, 0x10000, 544, 512};
        return region >= WRAM && region <= CGRAM ? sizes[region] : 0;
    }

    static int read(const System& sys, Region region, int address) {
        if (address < 0 || address >= size(region)) return -1;
        switch (region) {
        case WRAM: return sys.bus.wramData()[address];
        case ARAM: return sys.apu.ram()[address];
        case OAM: return sys.ppu.oamBytes()[address];
        case VRAM: case CGRAM: {
            const auto* words = region == VRAM ? sys.ppu.vramWords() : sys.ppu.cgramWords();
            return (words[address / 2] >> ((address & 1) * 8)) & 0xFF;
        }
        }
        return -1;
    }

    static bool poke(System& sys, Region region, int address, uint8_t value) {
        if (address < 0 || address >= size(region)) return false;
        switch (region) {
        case WRAM: sys.bus.wramData()[address] = value; break;
        case ARAM: sys.apu.ram()[address] = value; break;
        case OAM: sys.ppu.oamBytes()[address] = value; break;
        case VRAM: case CGRAM: {
            auto* words = region == VRAM ? sys.ppu.vramWords() : sys.ppu.cgramWords();
            if (region == CGRAM && (address & 1)) value &= 0x7F;
            const int shift = (address & 1) * 8;
            auto& word = words[address / 2];
            word = uint16_t((word & ~(0xFF << shift)) | (value << shift));
            break;
        }
        }
        return true;
    }

    int count() const { return used; }
    const Freeze& at(int i) const { return entries[i]; }
    int find(Region region, int address) const {
        for (int i = 0; i < used; ++i)
            if (entries[i].region == region && entries[i].address == address) return i;
        return -1;
    }
    bool freeze(const System& sys, Region region, int address) {
        if (used == capacity || find(region, address) >= 0) return false;
        const int value = read(sys, region, address);
        if (value < 0) return false;
        entries[used++] = {region, address, uint8_t(value)};
        return true;
    }
    void unfreeze(int i) {
        if (i < 0 || i >= used) return;
        for (--used; i < used; ++i) entries[i] = entries[i + 1];
    }
    void clear() { used = 0; }
    void apply(System& sys) const {
        for (int i = 0; i < used; ++i) {
            const auto& e = entries[i];
            poke(sys, e.region, e.address, e.value);
        }
    }

private:
    std::array<Freeze, capacity> entries{};
    int used = 0;
};

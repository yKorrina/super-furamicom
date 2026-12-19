#include "memory_edits.hpp"

#include <cstdio>
#include <memory>

int main() {
    auto sys = std::make_unique<System>();
    MemoryEdits edits;
    int failures = 0;
    const auto expect = [&](bool ok, const char* message) {
        if (ok) return;
        std::printf("FAIL: %s\n", message);
        ++failures;
    };
    using M = MemoryEdits;
    expect(edits.count() == 0, "starts with no freezes");
    M::poke(*sys, M::WRAM, 0, 0x24);
    edits.apply(*sys);
    expect(sys->bus.read(0x7E0000) == 0x24, "poke updates live WRAM; empty apply leaves it alone");
    M::poke(*sys, M::ARAM, 0xFFFF, 0x61);
    M::poke(*sys, M::OAM, 543, 0x62);
    expect(sys->apu.ram()[0xFFFF] == 0x61 && sys->ppu.oamBytes()[543] == 0x62, "pokes live ARAM and OAM");
    M::poke(*sys, M::VRAM, 0xFFFE, 0x63);
    M::poke(*sys, M::VRAM, 0xFFFF, 0x91);
    expect(sys->ppu.vramWords()[0x7FFF] == 0x9163 && M::read(*sys, M::VRAM, 0xFFFF) == 0x91,
           "VRAM stores little-endian bytes without disturbing its neighbor");
    M::poke(*sys, M::CGRAM, 510, 0x64);
    M::poke(*sys, M::CGRAM, 511, 0xFF);
    expect(sys->ppu.cgramWords()[255] == 0x7F64 && M::read(*sys, M::CGRAM, 511) == 0x7F,
           "CGRAM retains only 15 color bits");
    expect(M::read(*sys, M::OAM, 544) == -1 && !M::poke(*sys, M::OAM, 544, 0xFF) &&
           !edits.freeze(*sys, M::WRAM, -1) && edits.count() == 0, "invalid byte addresses are rejected");
    expect(edits.freeze(*sys, M::WRAM, 0) && !edits.freeze(*sys, M::WRAM, 0), "freeze captures the value once");
    for (int i = 1; i < M::capacity; ++i) edits.freeze(*sys, M::WRAM, i);
    expect(edits.count() == M::capacity && !edits.freeze(*sys, M::WRAM, M::capacity), "freeze list has eight entries");
    sys->bus.write(0x7E0000, 0x00);
    edits.apply(*sys);
    expect(sys->bus.read(0x7E0000) == 0x24, "freeze restores the captured byte after the game changes it");
    edits.unfreeze(0);
    sys->bus.write(0x7E0000, 0x00);
    edits.apply(*sys);
    expect(edits.count() == M::capacity - 1 && edits.at(0).address == 1 && sys->bus.read(0x7E0000) == 0,
           "unfreeze removes only the selected byte");
    edits.clear();
    expect(edits.count() == 0, "clear removes all freezes");
    return failures != 0;
}

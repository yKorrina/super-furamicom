// Wires the processors together and runs whole frames.

#pragma once

#include "apu.hpp"
#include "bus.hpp"
#include "cartridge.hpp"
#include "cpu.hpp"
#include "ppu.hpp"

#include <memory>
#include <string>

class System {
public:
    enum class RegionChoice { Auto, NTSC, PAL };

    System();

    bool load(const std::string& rom_path, std::string& error);
    bool loaded() const { return cart != nullptr; }
    void powerCycle();
    void softReset();
    void runFrame();

    void setRegion(RegionChoice choice) { region_choice = choice; }
    bool isPAL() const { return bus.isPAL(); }
    double frameRate() const { return isPAL() ? 21281370.0 / (1364.0 * 312.0) : 21477272.0 / (1364.0 * 262.0); }

    // battery saves go next to the ROM as .srm
    std::string savePath() const { return save_path; }
    bool flushSave();
    void markSaveCheck();

    CPU cpu;
    PPU ppu;
    APU apu;
    Bus bus{ppu, apu};
    std::unique_ptr<Cartridge> cart;
    std::string rom_path;

private:
    std::string save_path;
    RegionChoice region_choice = RegionChoice::Auto;
    std::vector<uint8_t> saved_copy;
    void applyRegion();
};

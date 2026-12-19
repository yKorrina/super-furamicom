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

    // an existing save that other emulators may have left (game.srm,
    // game.sfc.srm, saves/game.srm, ...); otherwise game.srm next to the ROM
    static std::string findSave(const std::string& rom_path, bool* found = nullptr);
    std::string savePath() const { return save_path; }
    bool hasFlashPack() const { return !flash_save_path.empty(); }
    bool flushSave();
    void markSaveCheck();

    std::vector<uint8_t> saveState();
    void saveState(std::vector<uint8_t>& out);
    bool loadState(const std::vector<uint8_t>& data, std::string& error);
    // for states this session just made: no checks, no undo copy
    void restoreState(const std::vector<uint8_t>& data);
    std::string statePath(int slot) const;
    std::string basePath() const { return base_path; }

    // the CPU is running through memory where nothing answers
    bool cpuLost();
    uint32_t romCRC() const { return rom_crc; }

    CPU cpu;
    PPU ppu;
    APU apu;
    Bus bus{ppu, apu};
    std::unique_ptr<Cartridge> cart;
    std::string rom_path;

private:
    std::string save_path;
    std::string flash_save_path;
    std::string base_path;
    uint32_t rom_crc = 0;
    uint32_t legacy_rom_crc = 0;
    RegionChoice region_choice = RegionChoice::Auto;
    std::vector<uint8_t> saved_copy;
    std::vector<uint8_t> saved_flash;
    int64_t saved_clock = 0;
    void applyRegion();
};

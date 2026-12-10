// Game pak: ROM image, header detection, memory mapping, battery RAM and
// any coprocessor on the board (SuperFX, SA-1, DSP-1).

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class SuperFX;
class SA1;
class DSP1;
class MSU1;

class Cartridge {
public:
    enum class Mapper : uint8_t { LoROM, HiROM, ExHiROM, SuperFX, SA1 };
    enum class Region : uint8_t { NTSC, PAL };

    struct Info {
        std::string title;
        Mapper mapper = Mapper::LoROM;
        Region region = Region::NTSC;
        uint8_t map_mode = 0;
        uint8_t chipset = 0;
        uint8_t country = 0;
        bool fast_rom = false;
        bool battery = false;
        bool has_dsp1 = false;
        bool checksum_ok = false;
        bool copier_header = false;
        std::size_t rom_size = 0;
        std::size_t ram_size = 0;
        uint16_t checksum = 0;
    };

    Cartridge();
    ~Cartridge();

    bool load(const std::string& path, std::string& error);
    // reads just enough of a file to fill in Info (for the game list)
    static bool probe(const std::string& path, Info& info);
    bool loadFromMemory(std::vector<uint8_t> image, std::string& error);
    const Info& info() const { return meta; }
    std::string mapperName() const;

    void reset();
    void run(int64_t master_clocks);
    bool irqLine() const;

    // Returns false when nothing on the cart answers (open bus).
    bool read(uint32_t address, uint8_t& value);
    bool write(uint32_t address, uint8_t value);
    bool vectorOverride(uint32_t address, uint8_t& value);

    // battery RAM
    bool hasBattery() const { return meta.battery && !sram.empty(); }
    bool loadSave(const std::string& path);
    bool writeSave(const std::string& path) const;
    const std::vector<uint8_t>& saveRAM() const { return sram; }

    SuperFX* superfx() { return gsu.get(); }
    const SuperFX* superfx() const { return gsu.get(); }
    SA1* sa1() { return sa1chip.get(); }
    const SA1* sa1() const { return sa1chip.get(); }
    MSU1* msu1() { return msu.get(); }
    DSP1* dsp1() { return dsp.get(); }
    const DSP1* dsp1() const { return dsp.get(); }
    const std::vector<uint8_t>& romData() const { return rom; }

private:
    std::vector<uint8_t> rom;
    std::vector<uint8_t> sram;
    Info meta;
    std::unique_ptr<SuperFX> gsu;
    std::unique_ptr<SA1> sa1chip;
    std::unique_ptr<DSP1> dsp;
    std::unique_ptr<MSU1> msu;

    std::size_t header_offset = 0;
    bool dsp_high_banks = false;      // DSP-1 at $60-$6F instead of $30-$3F

    int scoreHeader(std::size_t at, Mapper as) const;
    void parseHeader();
    void setUpBoard();

    uint8_t romRead(std::size_t offset) const;
    bool sramRead(std::size_t offset, uint8_t& v) const;
    bool sramWrite(std::size_t offset, uint8_t v);
    bool dspAccess(uint8_t bank, uint16_t addr, bool write, uint8_t& v);
};

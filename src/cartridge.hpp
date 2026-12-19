// Game pak: ROM image, header detection, memory mapping, battery RAM and
// any coprocessor on the board.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class State;

class SuperFX;
class SA1;
class DSP1;
class NecDSP;
class SDD1;
class SRTC;
class SPC7110;
class Cx4;
class BSX;
class MSU1;

class Cartridge {
public:
    enum class Mapper : uint8_t { LoROM, HiROM, ExHiROM, SuperFX, SA1, SufamiTurbo, BSX };
    enum class Region : uint8_t { NTSC, PAL };
    enum class Chip : uint8_t { None, DSP1, DSP2, DSP3, DSP4, ST010, ST011, ST018, OBC1, SDD1, SRTC, CX4, SPC7110, SGB, BSX };

    struct Info {
        std::string title;
        Mapper mapper = Mapper::LoROM;
        Region region = Region::NTSC;
        uint8_t map_mode = 0;
        uint8_t chipset = 0;
        uint8_t country = 0;
        bool fast_rom = false;
        bool battery = false;
        Chip chip = Chip::None;
        bool checksum_ok = false;
        bool copier_header = false;
        std::size_t rom_size = 0;
        std::size_t ram_size = 0;
        uint16_t checksum = 0;
    };

    Cartridge();
    ~Cartridge();

    // where firmware files (dsp1b.rom, st010.rom, ...) are looked for, besides the ROM's own folder
    static void setFirmwareFolders(const std::vector<std::string>& folders);
    bool load(const std::string& path, std::string& error);
    static const char* chipName(Chip c);
    // empty when everything the cartridge needs is there
    const std::string& notice() const { return missing; }
    // reads just enough of a file to fill in Info (for the game list)
    static bool probe(const std::string& path, Info& info);
    bool loadFromMemory(std::vector<uint8_t> image, std::string& error);
    // Sufami Turbo: the adaptor's BIOS plus the mini cartridge in slot A
    bool loadSufami(std::vector<uint8_t> bios, std::vector<uint8_t> game, std::string& error);
    static bool isSufamiGame(const std::vector<uint8_t>& image);
    static bool isSufamiBios(const std::vector<uint8_t>& image);
    static std::vector<uint8_t> findSufamiBios(const std::vector<std::string>& folders);
    // BS-X Satellaview: the BS-X BIOS plus an optional 8M flash memory pack (.bs)
    bool loadBsx(std::vector<uint8_t> bios, std::vector<uint8_t> flash, std::string& error);
    static bool isBsxBios(const std::vector<uint8_t>& image);
    static std::vector<uint8_t> findBsxBios(const std::vector<std::string>& folders);
    const Info& info() const { return meta; }
    static std::string mapperLabel(const Info& info);
    std::string mapperName() const;

    void reset();
    void serialize(State& s);
    void serializeClock(State& s);
    void run(int64_t master_clocks);
    void dmaBegin(int channel, uint32_t source);
    void dmaEnd(int channel);
    bool irqLine() const;

    // Returns false when nothing on the cart answers (open bus).
    bool read(uint32_t address, uint8_t& value);
    bool write(uint32_t address, uint8_t value);
    bool readB(uint8_t reg, uint8_t& value);
    bool writeB(uint8_t reg, uint8_t value);
    bool vectorOverride(uint32_t address, uint8_t& value);

    // battery RAM
    bool hasBattery() const { return meta.battery && !sram.empty(); }
    // seconds between the game's clock and the real one (0 without a clock)
    int64_t clockOffset() const;
    bool clocked() const;
    // reading here changes the chip's state (a debugger must not)
    bool volatileAt(uint32_t address) const { return spc && (address >> 16) == 0x50; }
    bool loadSave(const std::string& path);
    bool writeSave(const std::string& path) const;
    void loadFlashSave(const std::string& path);
    bool writeFlashSave(const std::string& path) const;
    const std::vector<uint8_t>& flashData() const;
    const std::vector<uint8_t>& saveRAM() const { return sram; }

    SuperFX* superfx() { return gsu.get(); }
    const SuperFX* superfx() const { return gsu.get(); }
    SA1* sa1() { return sa1chip.get(); }
    const SA1* sa1() const { return sa1chip.get(); }
    MSU1* msu1() { return msu.get(); }
    DSP1* dsp1() { return dsp.get(); }
    const DSP1* dsp1() const { return dsp.get(); }
    const NecDSP* necDSP() const { return nec.get(); }
    const std::vector<uint8_t>& romData() const { return rom; }
    const std::vector<uint8_t>& slotData() const { return slot_a; }
    const std::vector<uint8_t>& bsxPackData() const { return bsx_flash; }

private:
    std::vector<uint8_t> rom;
    std::vector<uint8_t> slot_a;     // Sufami Turbo mini cartridge (rom holds the BIOS)
    std::vector<uint8_t> bsx_flash;  // BS-X 8M Flash memory pack (.bs)
    std::vector<uint8_t> sram;
    Info meta;
    std::unique_ptr<SuperFX> gsu;
    std::unique_ptr<SA1> sa1chip;
    std::unique_ptr<DSP1> dsp;
    std::unique_ptr<NecDSP> nec;
    std::unique_ptr<SDD1> sdd1;
    std::unique_ptr<SRTC> rtc;
    std::unique_ptr<SPC7110> spc;
    std::unique_ptr<Cx4> cx4;
    std::unique_ptr<BSX> bsx;
    std::unique_ptr<MSU1> msu;
    std::array<uint8_t, 8> obc1{};
    std::string missing;

    std::size_t header_offset = 0;
    std::vector<uint8_t> appended_firmware;
    bool dsp_high_banks = false;      // DSP-1 at $60-$6F instead of $30-$3F

    int scoreHeader(std::size_t at, Mapper as) const;
    void parseHeader();
    void setUpBoard();

    uint8_t romRead(std::size_t offset) const;
    bool sramRead(std::size_t offset, uint8_t& v) const;
    bool sramWrite(std::size_t offset, uint8_t v);
    bool dspAccess(uint8_t bank, uint16_t addr, bool write, uint8_t& v);
    bool obc1Access(uint16_t addr, bool write, uint8_t& v);
    void loadFirmware(const std::string& rom_folder);
};

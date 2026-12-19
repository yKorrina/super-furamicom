// Satellaview BS-X base cartridge (MCC mapper, PSRAM, 32 KB SRAM, 8M Flash
// memory pack) and expansion-port base unit ($2188-$219F).

#pragma once

#include <array>
#include <cstdint>
#include <vector>

class State;

class BSX {
public:
    BSX(const std::vector<uint8_t>& bios, std::vector<uint8_t>& sram, std::vector<uint8_t> flash = {});

    void reset();
    void serialize(State& s);
    void run(int64_t master_clocks);

    // cartridge A-bus space
    bool read(uint32_t address, uint8_t& value);
    bool write(uint32_t address, uint8_t value);

    // expansion port B-bus ($2188-$219F)
    bool readB(uint8_t reg, uint8_t& value);
    bool writeB(uint8_t reg, uint8_t value);

    int64_t clockOffset() const;
    void setClockOffset(int64_t seconds);
    bool hasFlash() const { return !flash.empty(); }
    const std::vector<uint8_t>& flashData() const { return flash; }
    void restoreFlash(std::vector<uint8_t>& data) { if (data.size() == flash.size()) flash.swap(data); }

private:
    const std::vector<uint8_t>& bios;
    std::vector<uint8_t>& sram;
    std::vector<uint8_t> psram;      // 512 KB
    std::vector<uint8_t> flash;      // optional 8M Memory Pack (.bs)

    // MCC registers $00-$0F (bit 7 of each); writes stage until $0E commits
    std::array<uint8_t, 16> mcc_staged{};
    std::array<uint8_t, 16> mcc{};

    // Sharp 8M Flash memory pack command state
    enum class FlashMode : uint8_t { Array, Status, Vendor, WriteByte, EraseConfirm, ResetConfirm };
    FlashMode flash_mode = FlashMode::Array;
    uint8_t flash_status = 0x80;
    uint8_t flash_page_buf = 0;

    // Base unit ($2188-$219F)
    struct Stream {
        uint8_t ch_lo = 0;
        uint8_t ch_hi = 0;
        uint8_t queue_count = 0;
        uint8_t status_byte = 0;
        uint8_t pos = 0;
        bool active = false;
        std::array<uint8_t, 22> packet{};
    };
    std::array<Stream, 2> stream{};
    uint8_t r2194 = 0;
    uint8_t r2196 = 0;
    uint8_t r2197 = 0x80;
    uint8_t r2198 = 0;
    uint8_t r2199 = 0;

    // Deterministic emulated session clock (seconds since 1970-01-01 local civil)
    int64_t sim_seconds = 0;
    int64_t sim_clocks = 0;
    int64_t saved_offset = 0;

    uint8_t flashRead(uint32_t offset);
    void flashWrite(uint32_t offset, uint8_t value);
    void tuneStream(int idx);
    void fillTimePacket(Stream& st) const;
    static int64_t hostSeconds();
};

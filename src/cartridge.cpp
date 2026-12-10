#include "cartridge.hpp"

#include "dsp1.hpp"
#include "mirror.hpp"
#include "msu1.hpp"
#include "sa1.hpp"
#include "superfx.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <iterator>

namespace {

constexpr std::size_t kLoROMHeader = 0x7FC0;
constexpr std::size_t kHiROMHeader = 0xFFC0;
constexpr std::size_t kExHiROMHeader = 0x40FFC0;

bool looksLikeEntryOpcode(uint8_t op) {
    switch (op) {
    case 0x78: case 0x18: case 0x38: case 0x9C: case 0x4C: case 0x5C: case 0xC2:
    case 0xE2: case 0xA9: case 0xA2: case 0x20: case 0x22: case 0x80: case 0xAD:
    case 0x8D: case 0xD8: case 0xFB:
        return true;
    default:
        return false;
    }
}

std::size_t bytesForSizeCode(uint8_t code) {
    return (code == 0 || code > 12) ? 0 : (std::size_t)1024 << code;
}

std::string upperTitle(const std::string& t) {
    std::string out = t;
    for (char& c : out) c = (char)std::toupper((unsigned char)c);
    return out;
}

} // namespace

Cartridge::Cartridge() = default;
Cartridge::~Cartridge() = default;

bool Cartridge::load(const std::string& path, std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "can't open " + path;
        return false;
    }
    std::vector<uint8_t> image((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!loadFromMemory(std::move(image), error)) return false;
    const std::size_t dot = path.find_last_of('.');
    const std::size_t slash = path.find_last_of("/\\");
    const std::string base = (dot != std::string::npos && (slash == std::string::npos || dot > slash)) ? path.substr(0, dot) : path;
    if (MSU1::presentFor(base)) msu = std::make_unique<MSU1>(base);
    return true;
}

bool Cartridge::loadFromMemory(std::vector<uint8_t> image, std::string& error) {
    meta = Info{};
    msu.reset();
    if ((image.size() & 0x3FF) == 0x200) {               // 512-byte copier header
        image.erase(image.begin(), image.begin() + 0x200);
        meta.copier_header = true;
    }
    if (image.size() < 0x8000) {
        error = "file is too small to be a SNES ROM";
        return false;
    }
    rom = std::move(image);
    parseHeader();
    setUpBoard();
    reset();
    return true;
}

bool Cartridge::probe(const std::string& path, Info& out) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const std::streamoff size = in.tellg();
    if (size < 0x8000 || size > 0x800000) return false;
    in.seekg(0);
    Cartridge c;
    c.rom.resize((std::size_t)size);
    in.read(reinterpret_cast<char*>(c.rom.data()), size);
    if ((c.rom.size() & 0x3FF) == 0x200) {
        c.rom.erase(c.rom.begin(), c.rom.begin() + 0x200);
        c.meta.copier_header = true;
    }
    c.parseHeader();
    out = c.meta;
    return true;
}

int Cartridge::scoreHeader(std::size_t at, Mapper as) const {
    if (at + 0x40 > rom.size()) return -1000;
    const uint8_t* h = &rom[at];
    const uint8_t map = h[0x15];
    const uint16_t complement = (uint16_t)(h[0x1C] | (h[0x1D] << 8));
    const uint16_t checksum = (uint16_t)(h[0x1E] | (h[0x1F] << 8));
    const uint16_t reset = (uint16_t)(h[0x3C] | (h[0x3D] << 8));

    int score = 0;
    if ((uint16_t)(checksum + complement) == 0xFFFF && checksum != 0 && complement != 0) score += 4;
    const int kind = map & 0x0F;
    if (as == Mapper::LoROM && (kind == 0 || kind == 2 || kind == 3)) score += 2;
    if (as == Mapper::HiROM && kind == 1) score += 2;
    if (as == Mapper::ExHiROM && kind == 5) score += 3;
    if ((map & 0xE0) == 0x20) score += 1;
    if (reset >= 0x8000) score += 2; else score -= 4;
    if (h[0x17] >= 0x07 && h[0x17] <= 0x0D) score += 1;
    if (h[0x18] <= 0x08) score += 1;

    bool printable = true;
    for (int i = 0; i < 21; ++i)
        if (h[i] < 0x20 || h[i] > 0x7E) printable = false;
    if (printable) score += 1;

    std::size_t entry = 0;
    switch (as) {
    case Mapper::HiROM: entry = reset; break;
    case Mapper::ExHiROM: entry = 0x400000 + reset; break;
    default: entry = reset >= 0x8000 ? reset - 0x8000 : 0; break;
    }
    if (entry < rom.size()) {
        if (looksLikeEntryOpcode(rom[entry])) score += 2;
        if (rom[entry] == 0x00 || rom[entry] == 0xFF) score -= 2;
    }
    return score;
}

void Cartridge::parseHeader() {
    struct Candidate { std::size_t at; Mapper as; };
    const Candidate options[] = {
        {kLoROMHeader, Mapper::LoROM}, {kHiROMHeader, Mapper::HiROM}, {kExHiROMHeader, Mapper::ExHiROM}};
    int best = -10000;
    Mapper chosen = Mapper::LoROM;
    for (const auto& c : options) {
        const int s = scoreHeader(c.at, c.as);
        if (s > best) {
            best = s;
            chosen = c.as;
            header_offset = c.at;
        }
    }

    const uint8_t* h = &rom[header_offset];
    std::string title(reinterpret_cast<const char*>(h), 21);
    for (char& ch : title) if ((unsigned char)ch < 0x20 || (unsigned char)ch > 0x7E) ch = ' ';
    while (!title.empty() && title.back() == ' ') title.pop_back();
    meta.title = title;
    meta.map_mode = h[0x15];
    meta.chipset = h[0x16];
    meta.country = h[0x19];
    meta.fast_rom = h[0x15] & 0x10;
    meta.region = (meta.country >= 0x02 && meta.country <= 0x0C) ? Region::PAL : Region::NTSC;
    meta.checksum = (uint16_t)(h[0x1E] | (h[0x1F] << 8));
    meta.rom_size = rom.size();

    unsigned sum = 0;
    for (uint8_t b : rom) sum += b;
    meta.checksum_ok = (uint16_t)sum == meta.checksum;

    const uint8_t chip = meta.chipset;
    const uint8_t co = chip >> 4, mem = chip & 0x0F;
    meta.battery = mem == 0x2 || mem == 0x5 || mem == 0x6 || mem == 0xA;
    meta.mapper = chosen;
    if (co == 0x1 && (mem == 0x3 || mem == 0x4 || mem == 0x5 || mem == 0xA) && chosen == Mapper::LoROM)
        meta.mapper = Mapper::SuperFX;
    else if (co == 0x3 || (meta.map_mode & 0x0F) == 0x3)
        meta.mapper = Mapper::SA1;

    const std::string up = upperTitle(title);
    const bool other_dsp = up.find("DUNGEON MASTER") != std::string::npos ||
                           up.find("SD GUNDAM GX") != std::string::npos ||
                           up.find("TOP GEAR 3000") != std::string::npos;
    meta.has_dsp1 = co == 0x0 && mem >= 0x3 && mem <= 0x6 && !other_dsp &&
                    (meta.mapper == Mapper::LoROM || meta.mapper == Mapper::HiROM);

    meta.ram_size = bytesForSizeCode(h[0x18]);
    if (meta.mapper == Mapper::SuperFX) {
        // GSU work RAM size lives in the extended header ($FFBD) when present
        std::size_t gsu_ram = 0;
        if (h[0x1A] == 0x33 && header_offset >= 3) gsu_ram = bytesForSizeCode(rom[header_offset - 3]);
        if (gsu_ram == 0) gsu_ram = (chip == 0x13) ? 32 * 1024 : 64 * 1024;
        meta.ram_size = std::max(meta.ram_size, gsu_ram);
    }
    if (meta.mapper == Mapper::SA1 && meta.ram_size == 0) meta.ram_size = 8 * 1024;
}

void Cartridge::setUpBoard() {
    sram.assign(meta.ram_size, 0x00);
    gsu.reset();
    sa1chip.reset();
    dsp.reset();
    dsp_high_banks = false;

    if (meta.mapper == Mapper::SuperFX) {
        SuperFX::Chip chip = SuperFX::Chip::GSU2;
        if (meta.chipset == 0x13) chip = SuperFX::Chip::MarioChip;
        else if (meta.chipset == 0x14) chip = SuperFX::Chip::GSU1;
        gsu = std::make_unique<SuperFX>(chip, rom.data(), rom.size(), sram.data(), sram.size());
    } else if (meta.mapper == Mapper::SA1) {
        sa1chip = std::make_unique<SA1>(rom.data(), rom.size(), sram);
    }
    if (meta.has_dsp1) {
        dsp = std::make_unique<DSP1>();
        dsp_high_banks = meta.mapper == Mapper::LoROM && rom.size() > 0x100000;
    }
}

std::string Cartridge::mapperName() const {
    std::string name;
    switch (meta.mapper) {
    case Mapper::LoROM: name = "LoROM"; break;
    case Mapper::HiROM: name = "HiROM"; break;
    case Mapper::ExHiROM: name = "ExHiROM"; break;
    case Mapper::SuperFX: name = "SuperFX"; break;
    case Mapper::SA1: name = "SA-1"; break;
    }
    if (meta.has_dsp1) name += " + DSP-1";
    if (msu) name += " + MSU-1";
    return name;
}

void Cartridge::reset() {
    if (msu) msu->reset();
    if (gsu) gsu->reset();
    if (sa1chip) sa1chip->reset();
    if (dsp) dsp->reset();
}

void Cartridge::run(int64_t master_clocks) {
    if (gsu) gsu->run(master_clocks);
    if (sa1chip) sa1chip->run(master_clocks);
}

bool Cartridge::irqLine() const {
    if (gsu && gsu->irqLine()) return true;
    if (sa1chip && sa1chip->snesIRQ()) return true;
    return false;
}

bool Cartridge::vectorOverride(uint32_t address, uint8_t& value) {
    return sa1chip && sa1chip->snesVector(address, value);
}

uint8_t Cartridge::romRead(std::size_t offset) const {
    return rom[mirrorOffset(offset, rom.size())];
}

bool Cartridge::sramRead(std::size_t offset, uint8_t& v) const {
    if (sram.empty()) return false;
    v = sram[mirrorOffset(offset, sram.size())];
    return true;
}

bool Cartridge::sramWrite(std::size_t offset, uint8_t v) {
    if (sram.empty()) return false;
    sram[mirrorOffset(offset, sram.size())] = v;
    return true;
}

bool Cartridge::dspAccess(uint8_t bank, uint16_t addr, bool write, uint8_t& v) {
    const uint8_t b = bank & 0x7F;
    bool status = false;
    if (meta.mapper == Mapper::HiROM) {
        if (b >= 0x20 || addr < 0x6000 || addr >= 0x8000) return false;
        status = addr >= 0x7000;
    } else if (dsp_high_banks) {
        if (b < 0x60 || b >= 0x70 || addr >= 0x8000) return false;
        status = addr >= 0x4000;
    } else {
        if (b < 0x20 || b >= 0x40 || addr < 0x8000) return false;
        status = addr >= 0xC000;
    }
    if (write) {
        if (!status) dsp->writeData(v);
    } else {
        v = status ? dsp->readStatus() : dsp->readData();
    }
    return true;
}

bool Cartridge::read(uint32_t address, uint8_t& value) {
    const uint8_t bank = (uint8_t)(address >> 16);
    const uint16_t a = (uint16_t)address;
    const uint8_t b = bank & 0x7F;

    if (msu && !(bank & 0x40) && (a & 0xFFF8) == 0x2000) { value = msu->read(a); return true; }
    if (sa1chip) return sa1chip->snesRead(address, value);
    if (dsp && dspAccess(bank, a, false, value)) return true;

    switch (meta.mapper) {
    case Mapper::SuperFX:
        if (b < 0x40) {
            if (a >= 0x3000 && a < 0x3500) { value = gsu->readIO(a); return true; }
            if (a >= 0x6000 && a < 0x8000) {
                if (gsu->ramBusy()) return false;
                return sramRead(a - 0x6000, value);
            }
            if (a >= 0x8000) {
                value = gsu->romBusy() ? SuperFX::busyVectorByte(a) : romRead((std::size_t)b * 0x8000 + (a - 0x8000));
                return true;
            }
            return false;
        }
        if (b < 0x60) {
            value = gsu->romBusy() ? SuperFX::busyVectorByte(a) : romRead(((std::size_t)(b - 0x40) << 16) | a);
            return true;
        }
        if (b == 0x70 || b == 0x71) {
            if (gsu->ramBusy()) return false;
            return sramRead(((std::size_t)(b & 1) << 16) | a, value);
        }
        return false;

    case Mapper::LoROM:
        if (b >= 0x70 && a < 0x8000) return sramRead((std::size_t)(b - 0x70) * 0x8000 + a, value);
        if (a >= 0x8000) { value = romRead((std::size_t)b * 0x8000 + (a - 0x8000)); return true; }
        if (b >= 0x40) { value = romRead((std::size_t)b * 0x8000 + a); return true; }
        return false;

    case Mapper::HiROM:
        if (b < 0x40) {
            if (a >= 0x8000) { value = romRead(((std::size_t)b << 16) | a); return true; }
            if (a >= 0x6000 && b >= 0x20) return sramRead((std::size_t)(b & 0x1F) * 0x2000 + (a - 0x6000), value);
            return false;
        }
        value = romRead(((std::size_t)(b & 0x3F) << 16) | a);
        return true;

    case Mapper::ExHiROM: {
        const std::size_t upper = (bank & 0x80) ? 0 : 0x400000;   // banks $00-$7D hold the top 4 MB
        if (b < 0x40) {
            if (a >= 0x8000) { value = romRead(upper + ((std::size_t)(b & 0x3F) << 16) + a); return true; }
            if (a >= 0x6000 && b >= 0x20 && (bank & 0x80)) return sramRead((std::size_t)(b & 0x1F) * 0x2000 + (a - 0x6000), value);
            return false;
        }
        value = romRead(upper + ((std::size_t)(b & 0x3F) << 16) + a);
        return true;
    }
    default:
        return false;
    }
}

bool Cartridge::write(uint32_t address, uint8_t value) {
    const uint8_t bank = (uint8_t)(address >> 16);
    const uint16_t a = (uint16_t)address;
    const uint8_t b = bank & 0x7F;

    if (msu && !(bank & 0x40) && (a & 0xFFF8) == 0x2000) { msu->write(a, value); return true; }
    if (sa1chip) return sa1chip->snesWrite(address, value);
    if (dsp && dspAccess(bank, a, true, value)) return true;

    switch (meta.mapper) {
    case Mapper::SuperFX:
        if (b < 0x40) {
            if (a >= 0x3000 && a < 0x3500) { gsu->writeIO(a, value); return true; }
            if (a >= 0x6000 && a < 0x8000 && !gsu->ramBusy()) return sramWrite(a - 0x6000, value);
            return false;
        }
        if ((b == 0x70 || b == 0x71) && !gsu->ramBusy()) return sramWrite(((std::size_t)(b & 1) << 16) | a, value);
        return false;
    case Mapper::LoROM:
        if (b >= 0x70 && a < 0x8000) return sramWrite((std::size_t)(b - 0x70) * 0x8000 + a, value);
        return false;
    case Mapper::HiROM:
        if (b >= 0x20 && b < 0x40 && a >= 0x6000 && a < 0x8000)
            return sramWrite((std::size_t)(b & 0x1F) * 0x2000 + (a - 0x6000), value);
        return false;
    case Mapper::ExHiROM:
        if ((bank & 0x80) && b >= 0x20 && b < 0x40 && a >= 0x6000 && a < 0x8000)
            return sramWrite((std::size_t)(b & 0x1F) * 0x2000 + (a - 0x6000), value);
        return false;
    default:
        return false;
    }
}

bool Cartridge::loadSave(const std::string& path) {
    if (sram.empty()) return false;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (data.empty()) return false;
    std::copy_n(data.begin(), std::min(data.size(), sram.size()), sram.begin());
    return true;
}

bool Cartridge::writeSave(const std::string& path) const {
    if (!hasBattery()) return false;
    const std::string temp = path + ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(reinterpret_cast<const char*>(sram.data()), (std::streamsize)sram.size());
        if (!out) return false;
    }
    std::remove(path.c_str());
    return std::rename(temp.c_str(), path.c_str()) == 0;
}

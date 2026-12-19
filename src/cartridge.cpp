#include "cartridge.hpp"
#include "state.hpp"

#include "dsp1.hpp"
#include "mirror.hpp"
#include "msu1.hpp"
#include "necdsp.hpp"
#include "sa1.hpp"
#include "sdd1.hpp"
#include "bsx.hpp"
#include "cx4.hpp"
#include "spc7110.hpp"
#include "srtc.hpp"
#include "superfx.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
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

std::vector<std::string>& firmwareFolders() {
    static std::vector<std::string> folders;
    return folders;
}

std::vector<uint8_t> readWhole(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

} // namespace

Cartridge::Cartridge() = default;
Cartridge::~Cartridge() = default;

void Cartridge::setFirmwareFolders(const std::vector<std::string>& folders) { firmwareFolders() = folders; }

const char* Cartridge::chipName(Chip c) {
    switch (c) {
    case Chip::DSP1: return "DSP-1";
    case Chip::DSP2: return "DSP-2";
    case Chip::DSP3: return "DSP-3";
    case Chip::DSP4: return "DSP-4";
    case Chip::ST010: return "ST010";
    case Chip::ST011: return "ST011";
    case Chip::ST018: return "ST018";
    case Chip::OBC1: return "OBC1";
    case Chip::SDD1: return "S-DD1";
    case Chip::SRTC: return "S-RTC";
    case Chip::CX4: return "Cx4";
    case Chip::SPC7110: return "SPC7110";
    case Chip::SGB: return "Super Game Boy";
    case Chip::BSX: return "Satellaview";
    default: return "";
    }
}

void Cartridge::loadFirmware(const std::string& rom_folder) {
    const char* names[3] = {};
    NecDSP::Model model = NecDSP::Model::uPD7725;
    switch (meta.chip) {
    case Chip::DSP1: names[0] = "dsp1b.rom"; names[1] = "dsp1.rom"; break;
    case Chip::DSP2: names[0] = "dsp2.rom"; break;
    case Chip::DSP3: names[0] = "dsp3.rom"; break;
    case Chip::DSP4: names[0] = "dsp4.rom"; break;
    case Chip::ST010: names[0] = "st010.rom"; model = NecDSP::Model::uPD96050; break;
    case Chip::ST011: names[0] = "st011.rom"; model = NecDSP::Model::uPD96050; break;
    case Chip::CX4: {
        // optional: the generated table is used without it
        std::vector<std::string> folders = {rom_folder};
        for (const auto& f : firmwareFolders()) folders.push_back(f);
        for (const auto& folder : folders)
            if (cx4 && cx4->loadDataRom(readWhole(folder + "cx4.rom"))) break;
        return;
    }
    default: return;
    }
    std::vector<uint8_t> image = appended_firmware;
    std::vector<std::string> folders = {rom_folder};
    for (const auto& f : firmwareFolders()) folders.push_back(f);
    for (const auto& folder : folders) {
        for (const char* name : names) {
            if (!image.empty() || !name) break;
            image = readWhole(folder + name);
            if (image.size() != NecDSP::firmwareSize(model)) image.clear();
        }
    }
    if (!image.empty()) {
        auto chip = std::make_unique<NecDSP>(model, model == NecDSP::Model::uPD96050 ? sram.data() : nullptr);
        if (chip->loadFirmware(image)) {
            nec = std::move(chip);
            dsp.reset();
            missing.clear();
        }
    }
}

bool Cartridge::load(const std::string& path, std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "can't open " + path;
        return false;
    }
    std::vector<uint8_t> image((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if ((image.size() & 0x3FF) == 0x200 && isSufamiGame(std::vector<uint8_t>(image.begin() + 0x200, image.end())))
        image.erase(image.begin(), image.begin() + 0x200);
    std::string ext = std::filesystem::path(path).extension().string();
    for (char& ch : ext) ch = (char)std::tolower((unsigned char)ch);
    if (ext == ".bs") {
        const std::size_t cut = path.find_last_of("/\\");
        std::vector<std::string> folders = {cut == std::string::npos ? std::string() : path.substr(0, cut + 1)};
        for (const auto& f : firmwareFolders()) folders.push_back(f);
        std::vector<uint8_t> bios = findBsxBios(folders);
        if (bios.empty()) {
            error = "This Satellaview game needs the BS-X BIOS. Put it in the firmware folder or next to the game.";
            return false;
        }
        if (!loadBsx(std::move(bios), std::move(image), error)) return false;
    } else if (isSufamiGame(image)) {
        // a mini cartridge on its own: it needs the adaptor's BIOS
        const std::size_t cut = path.find_last_of("/\\");
        std::vector<std::string> folders = {cut == std::string::npos ? std::string() : path.substr(0, cut + 1)};
        for (const auto& f : firmwareFolders()) folders.push_back(f);
        std::vector<uint8_t> bios = findSufamiBios(folders);
        if (bios.empty()) {
            error = "This Sufami Turbo game needs the Sufami Turbo BIOS. Put it in the firmware folder or next to the game.";
            return false;
        }
        if (!loadSufami(std::move(bios), std::move(image), error)) return false;
    } else if (!loadFromMemory(std::move(image), error)) {
        return false;
    }
    const std::size_t dot = path.find_last_of('.');
    const std::size_t slash = path.find_last_of("/\\");
    loadFirmware(slash == std::string::npos ? std::string() : path.substr(0, slash + 1));
    const std::string base = (dot != std::string::npos && (slash == std::string::npos || dot > slash)) ? path.substr(0, dot) : path;
    if (MSU1::presentFor(base)) msu = std::make_unique<MSU1>(base);
    return true;
}

bool Cartridge::loadFromMemory(std::vector<uint8_t> image, std::string& error) {
    // Sufami Turbo images that carry the BIOS (and its mirrors) in front of the game
    bool had_copier = false;
    if ((image.size() & 0x3FF) == 0x200) {               // 512-byte copier header
        image.erase(image.begin(), image.begin() + 0x200);
        had_copier = true;
    }
    if (isSufamiBios(image) && image.size() >= 0x108000) {
        std::vector<uint8_t> game(image.begin() + 0x100000, image.begin() + (std::ptrdiff_t)std::min<std::size_t>(image.size(), 0x200000));
        if (isSufamiGame(game)) {
            image.resize(0x40000);
            return loadSufami(std::move(image), std::move(game), error);
        }
    }
    meta = Info{};
    meta.copier_header = had_copier;
    msu.reset();
    slot_a.clear();
    bsx_flash.clear();
    if (image.size() < 0x8000) {
        error = "file is too small to be a SNES ROM";
        return false;
    }
    appended_firmware.clear();
    for (std::size_t extra : {NecDSP::firmwareSize(NecDSP::Model::uPD7725), NecDSP::firmwareSize(NecDSP::Model::uPD96050)}) {
        if (image.size() > extra && (image.size() - extra) % 0x8000 == 0 && image.size() % 0x8000 != 0) {
            appended_firmware.assign(image.end() - (std::ptrdiff_t)extra, image.end());
            image.resize(image.size() - extra);
            break;
        }
    }
    rom = std::move(image);
    parseHeader();
    setUpBoard();
    reset();
    return true;
}

// any file in these folders that holds the BIOS, whatever it's called
std::vector<uint8_t> Cartridge::findSufamiBios(const std::vector<std::string>& folders) {
    namespace fs = std::filesystem;
    for (const auto& folder : folders) {
        std::error_code ec;
        for (fs::directory_iterator it(folder.empty() ? "." : folder, ec), end; it != end && !ec; it.increment(ec)) {
            const auto size = it->is_regular_file(ec) ? it->file_size(ec) : 0;
            if (size != 0x40000 && size != 0x40200) continue;
            std::vector<uint8_t> image = readWhole(it->path().string());
            if (image.size() == 0x40200) image.erase(image.begin(), image.begin() + 0x200);
            if (isSufamiBios(image)) return image;
        }
    }
    return {};
}

bool Cartridge::isSufamiBios(const std::vector<uint8_t>& image) {
    static const char kTitle[] = "ADD-ON BASE CASSET";
    static const char kBackup[] = "BANDAI SFC-ADX\0\0SFC-ADX BACKUP";
    if (image.size() < 0x8000) return false;
    return std::equal(kTitle, kTitle + 18, image.begin() + 0x7FC0) ||
           std::equal(kBackup, kBackup + 30, image.begin());
}

bool Cartridge::isSufamiGame(const std::vector<uint8_t>& image) {
    static const char kId[] = "BANDAI SFC-ADX";
    return image.size() >= 0x8000 && std::equal(kId, kId + 14, image.begin()) && !isSufamiBios(image);
}

bool Cartridge::isBsxBios(const std::vector<uint8_t>& image) {
    if (image.size() < 0x10000) return false;
    const uint8_t* h = &image[kLoROMHeader];
    if ((h[0x16] >> 4) != 0x0E) return false;
    std::string title(reinterpret_cast<const char*>(h), 21);
    return upperTitle(title).find("BS-X") != std::string::npos;
}

std::vector<uint8_t> Cartridge::findBsxBios(const std::vector<std::string>& folders) {
    namespace fs = std::filesystem;
    for (const auto& folder : folders) {
        std::error_code ec;
        for (fs::directory_iterator it(folder.empty() ? "." : folder, ec), end; it != end && !ec; it.increment(ec)) {
            const auto size = it->is_regular_file(ec) ? it->file_size(ec) : 0;
            if (size != 0x100000 && size != 0x100200) continue;
            std::vector<uint8_t> image = readWhole(it->path().string());
            if (image.size() == 0x100200) image.erase(image.begin(), image.begin() + 0x200);
            if (isBsxBios(image)) return image;
        }
    }
    return {};
}

std::string bsxTitle(const std::vector<uint8_t>& flash) {
    for (std::size_t at : {kLoROMHeader, kHiROMHeader}) {
        if (at + 0x40 > flash.size()) continue;
        const uint8_t* h = &flash[at];
        if (h[0x1A] == 0x33 || h[0x15] == 0x20 || h[0x15] == 0x21 || h[0x15] == 0x30 || h[0x15] == 0x31) {
            std::string t(reinterpret_cast<const char*>(h), 16);
            for (char& ch : t) if ((unsigned char)ch < 0x20 || (unsigned char)ch > 0x7E) ch = ' ';
            while (!t.empty() && t.back() == ' ') t.pop_back();
            if (!t.empty()) return t;
        }
    }
    return {};
}

bool Cartridge::loadBsx(std::vector<uint8_t> bios, std::vector<uint8_t> flash, std::string& error) {
    if ((bios.size() & 0x3FF) == 0x200) bios.erase(bios.begin(), bios.begin() + 0x200);
    if ((flash.size() & 0x3FF) == 0x200) flash.erase(flash.begin(), flash.begin() + 0x200);
    if (!isBsxBios(bios)) {
        error = "not a BS-X BIOS image";
        return false;
    }
    meta = Info{};
    msu.reset();
    slot_a.clear();
    appended_firmware.clear();
    rom = std::move(bios);
    bsx_flash = std::move(flash);
    parseHeader();
    meta.mapper = Mapper::BSX;
    meta.chip = Chip::BSX;
    meta.ram_size = 32 * 1024;
    meta.battery = true;
    if (!bsx_flash.empty()) {
        const std::string t = bsxTitle(bsx_flash);
        if (!t.empty()) meta.title = t;
        meta.rom_size = bsx_flash.size();
    }
    setUpBoard();
    reset();
    return true;
}

namespace {

std::string sufamiTitle(const std::vector<uint8_t>& game) {
    std::string t;
    for (int i = 0x10; i < 0x1E; ++i) t += (game[i] >= 0x20 && game[i] < 0x7F) ? (char)game[i] : ' ';
    while (!t.empty() && t.back() == ' ') t.pop_back();
    return t;
}

} // namespace

bool Cartridge::loadSufami(std::vector<uint8_t> bios, std::vector<uint8_t> game, std::string& error) {
    if ((game.size() & 0x3FF) == 0x200) game.erase(game.begin(), game.begin() + 0x200);
    if ((bios.size() & 0x3FF) == 0x200) bios.erase(bios.begin(), bios.begin() + 0x200);
    if (!isSufamiBios(bios) || !isSufamiGame(game)) {
        error = "not a Sufami Turbo BIOS and game";
        return false;
    }
    meta = Info{};
    msu.reset();
    appended_firmware.clear();
    rom = std::move(bios);
    slot_a = std::move(game);
    meta.title = sufamiTitle(slot_a);
    meta.mapper = Mapper::SufamiTurbo;
    meta.map_mode = 0x30;
    meta.fast_rom = slot_a[0x34] != 0;
    meta.rom_size = slot_a.size();
    meta.ram_size = (std::size_t)slot_a[0x37] * 2048;
    meta.battery = meta.ram_size > 0;
    meta.checksum_ok = true;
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
    if (isSufamiBios(c.rom) && c.rom.size() >= 0x108000) {
        std::vector<uint8_t> game(c.rom.begin() + 0x100000, c.rom.begin() + (std::ptrdiff_t)std::min<std::size_t>(c.rom.size(), 0x200000));
        if (isSufamiGame(game)) c.rom = std::move(game);
    }
    if (isSufamiGame(c.rom)) {
        out = Info{};
        out.title = sufamiTitle(c.rom);
        out.mapper = Mapper::SufamiTurbo;
        out.rom_size = c.rom.size();
        out.ram_size = (std::size_t)c.rom[0x37] * 2048;
        out.battery = out.ram_size > 0;
        out.checksum_ok = true;
        return true;
    }
    std::string ext = std::filesystem::path(path).extension().string();
    for (char& ch : ext) ch = (char)std::tolower((unsigned char)ch);
    if (ext == ".bs") {
        out = Info{};
        out.title = bsxTitle(c.rom);
        out.mapper = Mapper::BSX;
        out.chip = Chip::BSX;
        out.rom_size = c.rom.size();
        out.ram_size = 32 * 1024;
        out.battery = true;
        out.checksum_ok = true;
        return true;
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
    if (as == Mapper::HiROM && (kind == 1 || kind == 0xA)) score += 2;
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

    // Odd sizes are summed the way they're mirrored: the largest power-of-two
    // part, then the rest repeated to fill the same size again. Hudson's
    // SPC7110 carts sum their 3 MB twice and 5 MB once.
    unsigned sum = 0;
    for (uint8_t b : rom) sum += b;
    std::size_t whole = 1;
    while (whole * 2 <= rom.size()) whole *= 2;
    unsigned mirrored = sum;
    if (whole < rom.size()) {
        unsigned head = 0;
        for (std::size_t i = 0; i < whole; ++i) head += rom[i];
        mirrored = head + (sum - head) * (unsigned)(whole / (rom.size() - whole));
    }
    meta.checksum_ok = (uint16_t)sum == meta.checksum || (uint16_t)mirrored == meta.checksum || (uint16_t)(sum * 2) == meta.checksum;

    const uint8_t chip = meta.chipset;
    const uint8_t co = chip >> 4, mem = chip & 0x0F;
    meta.battery = mem == 0x2 || mem == 0x5 || mem == 0x6 || mem == 0x9 || mem == 0xA;
    meta.mapper = chosen;
    if (co == 0x1 && (mem == 0x3 || mem == 0x4 || mem == 0x5 || mem == 0xA) && chosen == Mapper::LoROM)
        meta.mapper = Mapper::SuperFX;
    else if (co == 0x3 || (meta.map_mode & 0x0F) == 0x3)
        meta.mapper = Mapper::SA1;

    const std::string up = upperTitle(title);
    const auto has = [&](const char* text) { return up.find(text) != std::string::npos; };
    const uint8_t sub = header_offset >= 1 ? rom[header_offset - 1] : 0;
    meta.chip = Chip::None;
    if (co == 0x0 && mem >= 0x3 && mem <= 0x6 && (meta.mapper == Mapper::LoROM || meta.mapper == Mapper::HiROM)) {
        if (has("DUNGEON MASTER")) meta.chip = Chip::DSP2;
        else if (up.rfind("SD", 0) == 0 && has("GX")) meta.chip = Chip::DSP3;
        else if (has("TOP GEAR 3000") || has("TG3000")) meta.chip = Chip::DSP4;
        else meta.chip = Chip::DSP1;
    } else if (co == 0x2 && mem >= 0x3) {
        meta.chip = Chip::OBC1;
    } else if (co == 0x4) {
        meta.chip = Chip::SDD1;
    } else if (co == 0x5) {
        meta.chip = Chip::SRTC;
        meta.battery = true;
    } else if (chip == 0xE3) {
        meta.chip = Chip::SGB;
    } else if (co == 0xE && has("BS-X")) {
        meta.chip = Chip::BSX;
    } else if (co == 0xF) {
        if (sub == 0x00 || (meta.map_mode & 0x0F) == 0x0A) meta.chip = Chip::SPC7110;
        else if (sub == 0x01) meta.chip = (has("SHOUGI") || has("SHOGI") || has("MORITA")) ? Chip::ST011 : Chip::ST010;
        else if (sub == 0x02) meta.chip = Chip::ST018;
        else if (sub == 0x10) meta.chip = Chip::CX4;
    }

    meta.ram_size = bytesForSizeCode(h[0x18]);
    if (meta.mapper == Mapper::SuperFX) {
        // GSU work RAM size lives in the extended header ($FFBD) when present
        std::size_t gsu_ram = 0;
        if (h[0x1A] == 0x33 && header_offset >= 3) gsu_ram = bytesForSizeCode(rom[header_offset - 3]);
        if (gsu_ram == 0) gsu_ram = (chip == 0x13) ? 32 * 1024 : 64 * 1024;
        meta.ram_size = std::max(meta.ram_size, gsu_ram);
    }
    if (meta.mapper == Mapper::SA1 && meta.ram_size == 0) meta.ram_size = 8 * 1024;
    if (meta.chip == Chip::ST010 || meta.chip == Chip::ST011) {
        meta.ram_size = 4 * 1024;
        meta.battery = true;
    }
    if (meta.chip == Chip::OBC1 && meta.ram_size < 8 * 1024) meta.ram_size = 8 * 1024;
    if (meta.chip == Chip::BSX) {
        meta.mapper = Mapper::BSX;
        meta.ram_size = 32 * 1024;
        meta.battery = true;
    }
    if (meta.chip == Chip::SPC7110) {
        meta.mapper = Mapper::HiROM;
        if (meta.ram_size < 8 * 1024) meta.ram_size = 8 * 1024;
    }
    if (rom.size() == 0x40000 && isSufamiBios(rom)) meta.mapper = Mapper::SufamiTurbo;
}

void Cartridge::setUpBoard() {
    sram.assign(meta.ram_size, 0x00);
    gsu.reset();
    sa1chip.reset();
    dsp.reset();
    nec.reset();
    sdd1.reset();
    rtc.reset();
    spc.reset();
    cx4.reset();
    bsx.reset();
    obc1.fill(0);
    missing.clear();
    dsp_high_banks = meta.mapper == Mapper::LoROM && rom.size() > 0x100000;

    if (meta.mapper == Mapper::SuperFX) {
        SuperFX::Chip chip = SuperFX::Chip::GSU2;
        if (meta.chipset == 0x13) chip = SuperFX::Chip::MarioChip;
        else if (meta.chipset == 0x14) chip = SuperFX::Chip::GSU1;
        gsu = std::make_unique<SuperFX>(chip, rom.data(), rom.size(), sram.data(), sram.size());
    } else if (meta.mapper == Mapper::SA1) {
        sa1chip = std::make_unique<SA1>(rom.data(), rom.size(), sram);
    }
    switch (meta.chip) {
    case Chip::DSP1: dsp = std::make_unique<DSP1>(); break;
    case Chip::DSP2: missing = "This game needs the DSP-2 firmware (dsp2.rom)."; break;
    case Chip::DSP3: missing = "This game needs the DSP-3 firmware (dsp3.rom)."; break;
    case Chip::DSP4: missing = "This game needs the DSP-4 firmware (dsp4.rom)."; break;
    case Chip::ST010: missing = "This game needs the ST010 firmware (st010.rom)."; break;
    case Chip::ST011: missing = "This game needs the ST011 firmware (st011.rom)."; break;
    case Chip::SDD1: sdd1 = std::make_unique<SDD1>(rom); break;
    case Chip::SRTC: rtc = std::make_unique<SRTC>(); break;
    case Chip::SPC7110: {
        spc = std::make_unique<SPC7110>(rom, sram, meta.chipset == 0xF9);
        // Hudson's factory test leaves this mark in the save RAM; without it
        // the games open their test program instead of starting
        static const char kChecked[] = "SPC7110 CHECK OK";
        if (sram.size() >= 0x2000) std::copy(kChecked, kChecked + 16, sram.begin() + 0x1FF0);
        break;
    }
    case Chip::CX4: cx4 = std::make_unique<Cx4>(rom); break;
    case Chip::BSX: bsx = std::make_unique<BSX>(rom, sram, bsx_flash); break;
    case Chip::None: case Chip::OBC1: break;
    default: missing = std::string("The ") + chipName(meta.chip) + " chip in this cartridge isn't emulated yet."; break;
    }
}

std::string Cartridge::mapperLabel(const Info& info) {
    std::string name;
    switch (info.mapper) {
    case Mapper::LoROM: name = "LoROM"; break;
    case Mapper::HiROM: name = "HiROM"; break;
    case Mapper::ExHiROM: name = "ExHiROM"; break;
    case Mapper::SuperFX: name = "SuperFX"; break;
    case Mapper::SA1: name = "SA-1"; break;
    case Mapper::SufamiTurbo: name = "Sufami Turbo"; break;
    case Mapper::BSX: name = "BS-X"; break;
    }
    if (info.chip != Chip::None && !(info.mapper == Mapper::BSX && info.chip == Chip::BSX))
        name += std::string(" + ") + chipName(info.chip);
    return name;
}

std::string Cartridge::mapperName() const {
    std::string name = mapperLabel(meta);
    if (msu) name += " + MSU-1";
    return name;
}

void Cartridge::reset() {
    if (msu) msu->reset();
    if (gsu) gsu->reset();
    if (sa1chip) sa1chip->reset();
    if (dsp) dsp->reset();
    if (nec) nec->reset();
    if (sdd1) sdd1->reset();
    if (rtc) rtc->reset();
    if (spc) spc->reset();
    if (cx4) cx4->reset();
    if (bsx) bsx->reset();
}

bool Cartridge::clocked() const {
    return gsu || sa1chip || nec || bsx || rtc || (spc && spc->rtc());
}

void Cartridge::run(int64_t master_clocks) {
    if (gsu) gsu->run(master_clocks);
    if (sa1chip) sa1chip->run(master_clocks);
    if (nec) nec->run(master_clocks);
    if (bsx) bsx->run(master_clocks);
    if (rtc) rtc->run(master_clocks);
    if (spc && spc->rtc()) spc->rtc()->run(master_clocks);
}

void Cartridge::dmaBegin(int channel, uint32_t source) {
    if (sdd1) sdd1->dmaBegin(channel, source);
}

void Cartridge::dmaEnd(int channel) {
    if (sdd1) sdd1->dmaEnd(channel);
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
    if (meta.chip == Chip::ST010 || meta.chip == Chip::ST011) {
        if (b >= 0x68 && b < 0x70 && addr < 0x8000) {
            if (write) nec->writeRAM(addr & 0x0FFF, v);
            else v = nec->readRAM(addr & 0x0FFF);
            return true;
        }
        if (b < 0x60 || b >= 0x68 || addr >= 0x8000) return false;
        status = addr & 1;
    } else if (meta.mapper == Mapper::HiROM) {
        if (b >= 0x20 || addr < 0x6000 || addr >= 0x8000) return false;
        status = addr >= 0x7000;
    } else if (dsp_high_banks) {
        if (b < 0x60 || b >= 0x70 || addr >= 0x8000) return false;
        status = addr >= 0x4000;
    } else {
        const uint8_t first = sram.empty() ? 0x30 : 0x20;
        if (b < first || b >= 0x40 || addr < 0x8000) return false;
        status = addr >= 0xC000;
    }
    if (nec) {
        if (write) { if (!status) nec->writeData(v); }
        else v = status ? nec->readStatus() : nec->readData();
    } else {
        if (write) { if (!status) dsp->writeData(v); }
        else v = status ? dsp->readStatus() : dsp->readData();
    }
    return true;
}

bool Cartridge::obc1Access(uint16_t addr, bool write, uint8_t& v) {
    const std::size_t offset = addr & 0x1FFF;
    if (offset < 0x1FF0 || offset > 0x1FF7) {
        if (write) return sramWrite(offset, v);
        return sramRead(offset, v);
    }
    const std::size_t base = (obc1[5] & 1) ? 0x1800 : 0x1C00;
    const std::size_t index = obc1[6] & 0x7F;
    const int reg = (int)(offset & 7);
    if (reg < 4) {
        const std::size_t at = base + index * 4 + reg;
        if (write) sram[at] = v;
        else v = sram[at];
        return true;
    }
    if (reg == 4) {
        const std::size_t at = base + 0x200 + index / 4;
        if (write) {
            const int shift = (int)(index & 3) * 2;
            sram[at] = (uint8_t)((sram[at] & ~(3 << shift)) | ((v & 3) << shift));
        } else {
            v = sram[at];
        }
        return true;
    }
    if (write) obc1[reg] = v;
    else v = obc1[reg];
    return true;
}

bool Cartridge::read(uint32_t address, uint8_t& value) {
    const uint8_t bank = (uint8_t)(address >> 16);
    const uint16_t a = (uint16_t)address;
    const uint8_t b = bank & 0x7F;

    if (msu && !(bank & 0x40) && (a & 0xFFF8) == 0x2000) { value = msu->read(a); return true; }
    if (sa1chip) return sa1chip->snesRead(address, value);
    if (spc) return spc->read(address, value);
    if (bsx) return bsx->read(address, value);
    if ((dsp || nec) && dspAccess(bank, a, false, value)) return true;
    if (rtc && !(bank & 0x40) && a == 0x2800) { value = (uint8_t)((value & 0xF0) | rtc->read()); return true; }
    if (sdd1) {
        if (!(bank & 0x40) && sdd1->readIO(a, value)) return true;
        if (bank >= 0xC0 || (!(bank & 0x40) && a >= 0x8000)) {
            value = sdd1->romRead(address);
            return true;
        }
    }
    if (meta.chip == Chip::OBC1 && b < 0x40 && a >= 0x6000 && a < 0x8000) return obc1Access(a, false, value);
    if (cx4 && b < 0x40 && a >= 0x6000 && a < 0x8000) { value = cx4->read(a); return true; }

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

    case Mapper::SufamiTurbo:
        // BIOS, slot A ROM, slot B ROM (empty), slot A save RAM, slot B save RAM
        if (a < 0x8000) return false;
        if (b < 0x20) { value = romRead((std::size_t)b * 0x8000 + (a - 0x8000)); return true; }
        if (b < 0x40) {
            if (slot_a.empty()) return false;
            value = slot_a[((std::size_t)(b - 0x20) * 0x8000 + (a - 0x8000)) % slot_a.size()];
            return true;
        }
        if (b >= 0x60 && b < 0x64) return sramRead((std::size_t)(b - 0x60) * 0x8000 + (a - 0x8000), value);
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
    if (spc) return spc->write(address, value);
    if (bsx) return bsx->write(address, value);
    if ((dsp || nec) && dspAccess(bank, a, true, value)) return true;
    if (rtc && !(bank & 0x40) && a == 0x2801) { rtc->write(value); return true; }
    if (sdd1 && !(bank & 0x40) && sdd1->writeIO(a, value)) return true;
    if (meta.chip == Chip::OBC1 && b < 0x40 && a >= 0x6000 && a < 0x8000) return obc1Access(a, true, value);
    if (cx4 && b < 0x40 && a >= 0x6000 && a < 0x8000) { cx4->write(a, value); return true; }

    switch (meta.mapper) {
    case Mapper::SuperFX:
        if (b < 0x40) {
            if (a >= 0x3000 && a < 0x3500) { gsu->writeIO(a, value); return true; }
            if (a >= 0x6000 && a < 0x8000 && !gsu->ramBusy()) return sramWrite(a - 0x6000, value);
            return false;
        }
        if ((b == 0x70 || b == 0x71) && !gsu->ramBusy()) return sramWrite(((std::size_t)(b & 1) << 16) | a, value);
        return false;
    case Mapper::SufamiTurbo:
        if (b >= 0x60 && b < 0x64 && a >= 0x8000) return sramWrite((std::size_t)(b - 0x60) * 0x8000 + (a - 0x8000), value);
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

bool Cartridge::readB(uint8_t reg, uint8_t& value) {
    return bsx && bsx->readB(reg, value);
}

bool Cartridge::writeB(uint8_t reg, uint8_t value) {
    return bsx && bsx->writeB(reg, value);
}

bool Cartridge::loadSave(const std::string& path) {
    if (sram.empty()) return false;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (data.empty()) return false;
    std::copy_n(data.begin(), std::min(data.size(), sram.size()), sram.begin());
    if (data.size() >= sram.size() + 8) {
        int64_t offset = 0;
        for (int i = 0; i < 8; ++i) offset |= (int64_t)data[sram.size() + i] << (i * 8);
        if (rtc) rtc->setOffset(offset);
        if (bsx) bsx->setClockOffset(offset);
        if (spc && spc->rtc()) {
            spc->rtc()->setOffset(offset);
            if (data.size() >= sram.size() + 12) spc->rtc()->restoreSettings(&data[sram.size() + 8]);
        }
    }
    return true;
}

int64_t Cartridge::clockOffset() const {
    if (rtc) return rtc->offset();
    if (bsx) return bsx->clockOffset();
    if (spc && spc->rtc()) return spc->rtc()->offset();
    return 0;
}

bool Cartridge::writeSave(const std::string& path) const {
    if (!hasBattery()) return false;
    const std::string temp = path + ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(reinterpret_cast<const char*>(sram.data()), (std::streamsize)sram.size());
        if (rtc || bsx || (spc && spc->rtc())) {
            const int64_t offset = clockOffset();
            uint8_t clock[8];
            for (int i = 0; i < 8; ++i) clock[i] = (uint8_t)(offset >> (i * 8));
            out.write(reinterpret_cast<const char*>(clock), 8);
            if (spc && spc->rtc()) {
                const auto extra = spc->rtc()->settings();
                out.write(reinterpret_cast<const char*>(extra.data()), 4);
            }
        }
        if (!out) return false;
    }
    std::remove(path.c_str());
    return std::rename(temp.c_str(), path.c_str()) == 0;
}

const std::vector<uint8_t>& Cartridge::flashData() const {
    static const std::vector<uint8_t> empty;
    return bsx ? bsx->flashData() : empty;
}

void Cartridge::loadFlashSave(const std::string& path) {
    if (!bsx || !bsx->hasFlash()) return;
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    const auto size = (std::streamsize)bsx->flashData().size();
    if (!in || in.tellg() != size) return;
    std::vector<uint8_t> data((std::size_t)size);
    in.seekg(0);
    if (in.read(reinterpret_cast<char*>(data.data()), size)) bsx->restoreFlash(data);
}

bool Cartridge::writeFlashSave(const std::string& path) const {
    if (!bsx || !bsx->hasFlash()) return false;
    const std::string temp = path + ".tmp";
    const auto& data = bsx->flashData();
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(reinterpret_cast<const char*>(data.data()), (std::streamsize)data.size());
    out.close();
    std::error_code ec;
    if (out) {
        std::filesystem::rename(temp, path, ec);
        if (!ec) return true;
    }
    std::filesystem::remove(temp, ec);
    return false;
}

void Cartridge::serialize(State& s) {
    s.tag("CART");
    s.io(sram);
    if (gsu) gsu->serialize(s);
    if (sa1chip) sa1chip->serialize(s);
    if (dsp) dsp->serialize(s);
    if (nec) nec->serialize(s);
    if (sdd1) sdd1->serialize(s);
    if (rtc) rtc->serialize(s);
    if (spc) spc->serialize(s);
    if (cx4) cx4->serialize(s);
    if (bsx) bsx->serialize(s);
    s.io(obc1);
    if (msu) msu->serialize(s);
}

void Cartridge::serializeClock(State& s) {
    if (rtc) rtc->serializeClock(s);
    if (spc && spc->rtc()) spc->rtc()->serializeClock(s);
}

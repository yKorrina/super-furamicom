#include "system.hpp"

#include "msu1.hpp"
#include "state.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>

namespace {

constexpr uint32_t kStateMagic = 0x54534653;   // "SFST"
constexpr uint32_t kStateVersion = 1;
constexpr uint32_t kBsxPackStateVersion = 2;

uint32_t crc32(const std::vector<uint8_t>& data) {
    uint32_t crc = 0xFFFFFFFFu;
    for (uint8_t b : data) {
        crc ^= b;
        for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
    }
    return ~crc;
}

} // namespace

std::string System::findSave(const std::string& rom_path, bool* found) {
    namespace fs = std::filesystem;
    const fs::path rom(rom_path);
    const fs::path dir = rom.parent_path();
    const std::string stem = rom.stem().string();
    const std::string file = rom.filename().string();
    std::vector<fs::path> spots = {dir / (stem + ".srm"), dir / (file + ".srm"), dir / (stem + ".sav")};
    for (const char* sub : {"saves", "Saves", "SAVES", "save", "Save", "sram", "SRAM"}) {
        spots.push_back(dir / sub / (stem + ".srm"));
        spots.push_back(dir / sub / (stem + ".sav"));
        if (dir.has_parent_path() && dir.parent_path() != dir) spots.push_back(dir.parent_path() / sub / (stem + ".srm"));
    }
    std::error_code ec;
    for (const auto& spot : spots) {
        if (fs::is_regular_file(spot, ec) && fs::file_size(spot, ec) > 0) {
            if (found) *found = true;
            return spot.string();
        }
    }
    if (found) *found = false;
    return spots[0].string();
}

System::System() {
    cpu.connectBus(&bus);
}

bool System::load(const std::string& path, std::string& error) {
    auto next = std::make_unique<Cartridge>();
    if (!next->load(path, error)) return false;
    if (cart) flushSave();
    cart = std::move(next);
    rom_path = path;
    const std::size_t dot = path.find_last_of('.');
    const std::size_t slash = path.find_last_of("/\\");
    base_path = dot != std::string::npos && (slash == std::string::npos || dot > slash) ? path.substr(0, dot) : path;
    save_path = findSave(path);
    legacy_rom_crc = crc32(cart->romData()) ^ crc32(cart->slotData());
    rom_crc = legacy_rom_crc ^ crc32(cart->bsxPackData());
    if (cart->hasBattery()) cart->loadSave(save_path);
    flash_save_path.clear();
    if (!cart->flashData().empty()) {
        char suffix[sizeof(".00000000.flash")];
        std::snprintf(suffix, sizeof suffix, ".%08x.flash", (unsigned)crc32(cart->flashData()));
        flash_save_path = path + suffix;
        cart->loadFlashSave(flash_save_path);
    }
    saved_copy = cart->saveRAM();
    saved_flash = cart->flashData();
    saved_clock = cart->clockOffset();
    bus.attach(cart.get());
    apu.setExtraSource(cart->msu1());
    powerCycle();
    return true;
}

void System::applyRegion() {
    bool pal = false;
    if (region_choice == RegionChoice::PAL) pal = true;
    else if (region_choice == RegionChoice::Auto && cart) pal = cart->info().region == Cartridge::Region::PAL;
    bus.setPAL(pal);
    ppu.setPAL(pal);
    apu.setPAL(pal);
}

void System::powerCycle() {
    applyRegion();
    ppu.reset();
    apu.reset();
    bus.reset();
    if (cart) cart->reset();
    cpu.reset();
}

void System::softReset() {
    // the reset button only restarts the CPUs; memory keeps its contents
    applyRegion();
    bus.softReset();
    if (cart) cart->reset();
    apu.reset();
    cpu.reset();
}

void System::runFrame() {
    if (!cart) return;
    bus.clearFrameDone();
    int guard = 0;
    while (!bus.frameDone() && ++guard < 4000000) {
        cpu.setIRQLine(bus.irqLine());
        if (bus.takeNMI()) cpu.nmi();
        cpu.step();
    }
}

bool System::flushSave() {
    if (!cart) return false;
    bool saved = false;
    bool failed = false;
    if (hasFlashPack() && cart->flashData() != saved_flash) {
        if (cart->writeFlashSave(flash_save_path)) {
            saved_flash = cart->flashData();
            saved = true;
        } else {
            failed = true;
        }
    }
    // a clock set by the game counts as a change too
    if (cart->hasBattery() && (cart->saveRAM() != saved_copy || cart->clockOffset() != saved_clock)) {
        if (!cart->writeSave(save_path)) return false;
        saved_copy = cart->saveRAM();
        saved_clock = cart->clockOffset();
        saved = true;
    }
    return saved && !failed;
}

bool System::cpuLost() {
    if (!cart || cpu.isHalted()) return false;
    const uint32_t pc = cpu.getProgramCounter();
    const uint8_t bank = (uint8_t)(pc >> 16);
    if (bank == 0x7E || bank == 0x7F) return false;
    if (!(bank & 0x40) && (pc & 0xFFFF) < 0x8000) return false;   // RAM, I/O and expansion: leave alone
    uint8_t value = 0;
    return !cart->read(pc, value);
}

std::string System::statePath(int slot) const {
    return base_path + ".st" + std::to_string(slot);
}

std::vector<uint8_t> System::saveState() {
    std::vector<uint8_t> out;
    saveState(out);
    return out;
}

void System::saveState(std::vector<uint8_t>& out) {
    State s(out);
    uint32_t magic = kStateMagic, crc = rom_crc;
    uint32_t version = cart && !cart->bsxPackData().empty() ? kBsxPackStateVersion : kStateVersion;
    s.all(magic, version, crc);
    cpu.serialize(s);
    ppu.serialize(s);
    apu.serialize(s);
    bus.serialize(s);
    if (cart) cart->serialize(s);
    bus.serializePorts(s);
    if (cart) cart->serializeClock(s);
    bus.serializeAutoJoy(s);
}

void System::restoreState(const std::vector<uint8_t>& data) {
    State s(data);
    uint32_t magic = 0, version = 0, crc = 0;
    s.all(magic, version, crc);
    cpu.serialize(s);
    ppu.serialize(s);
    apu.serialize(s);
    bus.serialize(s);
    if (cart) cart->serialize(s);
    if (s.more()) bus.serializePorts(s);
    if (cart && s.more()) cart->serializeClock(s);
    bus.serializeAutoJoy(s);
}

bool System::loadState(const std::vector<uint8_t>& data, std::string& error) {
    if (!cart) {
        error = "No game is running.";
        return false;
    }
    State s(data);
    uint32_t magic = 0, version = 0, crc = 0;
    s.all(magic, version, crc);
    if (!s.ok || magic != kStateMagic) {
        error = "That isn't a Super Furamicom save state.";
        return false;
    }
    const bool with_pack = !cart->bsxPackData().empty();
    if (version != kStateVersion && !(with_pack && version == kBsxPackStateVersion)) {
        error = "The save state is from a different version.";
        return false;
    }
    const uint32_t expected_crc = version == kStateVersion ? legacy_rom_crc : rom_crc;
    if (crc != expected_crc) {
        error = "The save state belongs to a different game.";
        return false;
    }
    const std::vector<uint8_t> before = saveState();
    cpu.serialize(s);
    ppu.serialize(s);
    apu.serialize(s);
    bus.serialize(s);
    cart->serialize(s);
    if (s.more()) bus.serializePorts(s);
    if (s.more()) cart->serializeClock(s);
    bus.serializeAutoJoy(s);
    if (!s.finished()) {
        State undo(before);
        uint32_t m = 0, v = 0, c = 0;
        undo.all(m, v, c);
        cpu.serialize(undo);
        ppu.serialize(undo);
        apu.serialize(undo);
        bus.serialize(undo);
        cart->serialize(undo);
        bus.serializePorts(undo);
        cart->serializeClock(undo);
        bus.serializeAutoJoy(undo);
        error = "The save state is damaged.";
        return false;
    }
    apu.clearAudio();
    return true;
}

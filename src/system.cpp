#include "system.hpp"

#include "msu1.hpp"

#include <algorithm>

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
    save_path = (dot != std::string::npos && (slash == std::string::npos || dot > slash) ? path.substr(0, dot) : path) + ".srm";
    if (cart->hasBattery()) cart->loadSave(save_path);
    saved_copy = cart->saveRAM();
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
        int clocks;
        if (bus.hasStall()) {
            clocks = bus.takeStall();
        } else {
            cpu.setIRQLine(bus.irqLine());
            if (bus.takeNMI()) cpu.nmi();
            clocks = cpu.step();
        }
        const int left = bus.advance(clocks);
        if (left > 0) bus.addStall(left);         // finish the rest next frame
    }
}

bool System::flushSave() {
    if (!cart || !cart->hasBattery()) return false;
    if (cart->saveRAM() == saved_copy) return false;
    if (!cart->writeSave(save_path)) return false;
    saved_copy = cart->saveRAM();
    return true;
}

#include "runahead.hpp"
#include "system.hpp"

void RunAhead::runAhead(System& sys, const Inputs& in, bool show) {
    Frame f;
    if (!spare.empty()) {
        f = std::move(spare.back());
        spare.pop_back();
    }
    f.sound.clear();
    sys.ppu.setRendering(show);
    sys.apu.setCapture(&f.sound);
    sys.bus.setInput(0, in[0]);
    sys.bus.setInput(1, in[1]);
    sys.runFrame();
    sys.apu.setCapture(nullptr);
    sys.saveState(f.state);
    chain.push_back(std::move(f));
}

void RunAhead::frame(System& sys, int ahead, const Inputs& in) {
    if (ahead <= 0) {
        settle(sys);
        sys.ppu.setRendering(true);
        sys.bus.setInput(0, in[0]);
        sys.bus.setInput(1, in[1]);
        sys.runFrame();
        return;
    }

    if (valid && in == held && (int)chain.size() == ahead) {
        // the input held: the first frame run ahead is the real next frame
        Frame& next = chain.front();
        sys.apu.queueSamples(next.sound);
        real.swap(next.state);
        spare.push_back(std::move(next));
        chain.pop_front();
        runAhead(sys, in, true);
    } else {
        // new input: back to the real frame, run it, then run ahead again
        if (valid) {
            sys.restoreState(real);
            ++rerun_count;
        }
        while (!chain.empty()) {
            spare.push_back(std::move(chain.front()));
            chain.pop_front();
        }
        sys.ppu.setRendering(false);
        sys.bus.setInput(0, in[0]);
        sys.bus.setInput(1, in[1]);
        sys.runFrame();
        sys.saveState(real);
        for (int i = 0; i < ahead; ++i) runAhead(sys, in, i == ahead - 1);
    }
    sys.ppu.setRendering(true);
    held = in;
    valid = true;
}

bool RunAhead::flushSave(System& sys) const {
    if (!valid) return sys.flushSave();
    if (!sys.cart || (!sys.cart->hasBattery() && !sys.hasFlashPack())) return false;
    const auto shown = sys.saveState();
    sys.restoreState(real);
    const bool saved = sys.flushSave();
    sys.restoreState(shown);
    return saved;
}

void RunAhead::settle(System& sys) {
    if (valid) sys.restoreState(real);
    forget();
}

void RunAhead::forget() {
    valid = false;
    while (!chain.empty()) {
        spare.push_back(std::move(chain.front()));
        chain.pop_front();
    }
}

void RunAhead::powerCycle(System& sys) {
    settle(sys);
    sys.powerCycle();
}

// Run-ahead: show the picture from a few frames after the one the game is
// really on, worked out with the buttons held right now. Most games react to
// a press a frame or two after reading it; this way the reaction is on screen
// the very next frame.
//
// The frames run ahead are kept with their sound. While the buttons stay
// the same they are exactly the frames the game goes through next, so they
// are taken as real instead of being run again. Only when the input changes
// does the console go back to the real frame and run ahead anew.

#pragma once

#include "controller.hpp"

#include <cstdint>
#include <deque>
#include <vector>

class System;

class RunAhead {
public:
    // run one shown frame `ahead` frames ahead (0 = plain)
    void frame(System& sys, int ahead, const Inputs& in);
    void frame(System& sys, int ahead, uint16_t p1, uint16_t p2) { frame(sys, ahead, padsOnly(p1, p2)); }

    // the console is showing a frame ahead of the real one
    bool active() const { return valid; }
    // state of the real frame (only while active)
    const std::vector<uint8_t>& realState() const { return real; }
    bool flushSave(System& sys) const;

    // put the console back on the real frame and stop running ahead
    void settle(System& sys);
    // something replaced the console's state (load, reset): start over
    void forget();
    void powerCycle(System& sys);

    int reruns() const { return rerun_count; }

private:
    struct Frame {
        std::vector<uint8_t> state;
        std::vector<int16_t> sound;
    };

    std::vector<uint8_t> real;
    std::deque<Frame> chain;
    std::vector<Frame> spare;
    bool valid = false;
    Inputs held{};
    int rerun_count = 0;

    void runAhead(System& sys, const Inputs& in, bool show);
};

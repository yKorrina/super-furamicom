// Live switches for the sound voices, background/sprite layers and a few
// effects, so you can pull a game's picture and music apart (F10).

#pragma once

#include "toolwindow.hpp"

class System;
struct Settings;

class Manipulator : public ToolWindow {
public:
    void draw(System& sys, Settings& settings);
};

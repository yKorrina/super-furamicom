// User settings, stored as a plain key=value text file.

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <SDL2/SDL.h>

// SNES pad bits in the order the controller shifts them out.
enum PadBit : uint16_t {
    PadB = 0x8000, PadY = 0x4000, PadSelect = 0x2000, PadStart = 0x1000,
    PadUp = 0x0800, PadDown = 0x0400, PadLeft = 0x0200, PadRight = 0x0100,
    PadA = 0x0080, PadX = 0x0040, PadL = 0x0020, PadR = 0x0010,
};

struct ButtonInfo {
    const char* name;      // shown in the dialog
    const char* key;       // used in the settings file
    uint16_t mask;
    SDL_Scancode fallback;
};

constexpr int kButtonCount = 12;
const std::array<ButtonInfo, kButtonCount>& buttonTable();

enum Hotkey { HotPause, HotFastForward, HotReset, HotScreenshot, HotFullscreen, HotVisualizer, HotManipulator, HotCount };

struct HotkeyInfo {
    const char* name;
    const char* key;
    SDL_Scancode fallback;
};
const std::array<HotkeyInfo, HotCount>& hotkeyTable();

struct Settings {
    // look
    std::string theme = "Cloud";
    int ui_scale = 1;

    // video
    int aspect = 0;                 // 0 = 8:7 pixels, 1 = 4:3 stretch, 2 = square pixels
    bool integer_scale = false;
    bool smooth = false;
    bool vsync = true;
    bool fullscreen = false;
    bool show_fps = false;
    bool menu_in_game = true;
    int window_w = 900, window_h = 700;

    // audio
    bool audio = true;
    int volume = 80;                // percent
    int latency_ms = 64;
    bool interpolation = true;
    bool echo = true;

    // emulation
    int region = 0;                 // 0 auto, 1 NTSC, 2 PAL
    bool sprite_limit = true;
    int superfx_speed = 100;        // percent of the real clock
    int fast_forward = 4;           // frames per frame while held
    bool pause_unfocused = true;
    int save_interval = 10;         // seconds between battery save checks
    int power_on_ram = 0;           // 0 console pattern, 1 zeros, 2 random
    bool allow_opposite = false;    // let left+right / up+down through

    // tools
    bool visualizer = false;
    bool manipulator = false;

    // input
    std::array<SDL_Scancode, kButtonCount> keys{};
    std::array<SDL_Scancode, HotCount> hotkeys{};
    bool gamepads = true;

    // library
    std::vector<std::string> rom_folders;
    std::vector<std::string> recent;
    std::string screenshot_folder = "screenshots";

    Settings();
    bool load(const std::string& path);
    // Reads controls.cfg / launcher.cfg from older builds, if they are in
    // `folder`. Used once, when there is no furamicom.ini yet.
    bool importOld(const std::string& folder);
    bool save(const std::string& path) const;
    void addRecent(const std::string& rom);
};

uint16_t padFromKeyboard(const uint8_t* keys, const Settings& s);
std::string settingsPath();

// User settings, stored as a plain key=value text file.

#pragma once

#include "crt.hpp"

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

enum Hotkey {
    HotPause, HotFastForward, HotRewind, HotReset, HotSaveState, HotLoadState, HotNextSlot,
    HotScreenshot, HotFullscreen, HotVisualizer, HotManipulator, HotCount
};

struct HotkeyInfo {
    const char* name;
    const char* key;
    SDL_Scancode fallback;
};
const std::array<HotkeyInfo, HotCount>& hotkeyTable();

struct Settings {
    // look
    std::string theme = "Cloud";
    int ui_scale = 0;               // percent, 0 = follow the system setting
    bool show_advanced = false;     // advanced rows in the settings window

    // video
    int aspect = 0;                 // 0 = 8:7 pixels, 1 = 4:3 stretch, 2 = square pixels
    bool integer_scale = false;
    int filter = 0;                 // 0 sharp, 1 nearest, 2 smooth
    bool vsync = true;
    bool fullscreen = false;
    bool show_fps = false;
    bool show_frametime = false;
    bool menu_in_game = true;
    int window_w = 960, window_h = 720;
    int video_out = 0;              // 0 RGB, 1 component, 2 S-Video, 3 composite
    bool crt = false;
    int crt_preset = 1;              // Custom, Consumer TV, PVM, Arcade, Living Room
    int crt_mask = 2;                // None, Aperture Grille, Slot Mask, Shadow Mask
    int crt_scanlines = 45;
    int crt_mask_strength = 25;
    int crt_bloom = 20;
    int crt_curvature = 12;
    int crt_vignette = 18;
    int crt_convergence = 0;
    int crt_gamma = 240;             // hundredths
    int crt_brightness = 0;
    int crt_contrast = 100;
    int crt_saturation = 100;
    int crt_noise = 0;
    int video_sharpness = 50;
    int video_hue = 0;               // degrees
    bool video_comb = true;
    bool video_rgb_bw = false;
    bool frame_delay = true;        // start each frame as late as is safe before the refresh
    int run_ahead = 1;              // frames

    // audio
    bool audio = true;
    int volume = 80;                // percent
    int audio_ms = 24;              // sound queue depth to start from
    bool interpolation = true;
    bool echo = true;

    // emulation
    int region = 0;                 // 0 auto, 1 NTSC, 2 PAL
    bool sprite_limit = true;
    int superfx_speed = 100;        // percent of the real clock
    int fast_forward = 4;           // frames per frame while held
    bool pause_unfocused = false;
    int save_interval = 10;         // seconds between battery save checks
    int power_on_ram = 0;           // 0 console pattern, 1 zeros, 2 random
    bool allow_opposite = false;    // let left+right / up+down through
    bool rewind = true;
    int rewind_seconds = 30;
    int state_slot = 1;

    // tools
    bool visualizer = false;
    bool manipulator = false;

    // input
    std::array<SDL_Scancode, kButtonCount> keys{};
    std::array<SDL_Scancode, HotCount> hotkeys{};
    bool gamepads = true;
    int port1 = 0;                  // 0 automatic, 1 pad, 2 mouse
    int port2 = 0;                  // 0 automatic, 1 pad, 2 mouse, 3 Super Scope, 4 multitap

    // library
    std::vector<std::string> rom_folders;
    std::vector<std::string> recent;
    std::string screenshot_folder = "screenshots";

    Settings();
    crt::Params crtParams() const;
    void applyCrtPreset(int preset);
    void refreshCrtPreset();
    bool load(const std::string& path);
    // Reads controls.cfg / launcher.cfg from older builds, if they are in
    // `folder`. Used once, when there is no furamicom.ini yet.
    bool importOld(const std::string& folder);
    bool save(const std::string& path) const;
    void addRecent(const std::string& rom);
};

uint16_t padFromKeyboard(const uint8_t* keys, const Settings& s);
std::string settingsPath();

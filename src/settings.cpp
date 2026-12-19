#include "settings.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <tuple>

const std::array<ButtonInfo, kButtonCount>& buttonTable() {
    static const std::array<ButtonInfo, kButtonCount> table = {{
        {"Up", "up", PadUp, SDL_SCANCODE_UP},
        {"Down", "down", PadDown, SDL_SCANCODE_DOWN},
        {"Left", "left", PadLeft, SDL_SCANCODE_LEFT},
        {"Right", "right", PadRight, SDL_SCANCODE_RIGHT},
        {"A", "a", PadA, SDL_SCANCODE_S},
        {"B", "b", PadB, SDL_SCANCODE_X},
        {"X", "x", PadX, SDL_SCANCODE_A},
        {"Y", "y", PadY, SDL_SCANCODE_Z},
        {"L", "l", PadL, SDL_SCANCODE_Q},
        {"R", "r", PadR, SDL_SCANCODE_W},
        {"Start", "start", PadStart, SDL_SCANCODE_RETURN},
        {"Select", "select", PadSelect, SDL_SCANCODE_BACKSPACE},
    }};
    return table;
}

const std::array<HotkeyInfo, HotCount>& hotkeyTable() {
    static const std::array<HotkeyInfo, HotCount> table = {{
        {"Pause", "pause", SDL_SCANCODE_P},
        {"Fast forward (hold)", "fast_forward", SDL_SCANCODE_TAB},
        {"Rewind (hold)", "rewind", SDL_SCANCODE_R},
        {"Reset", "reset", SDL_SCANCODE_F2},
        {"Save state", "save_state", SDL_SCANCODE_F5},
        {"Load state", "load_state", SDL_SCANCODE_F7},
        {"Next state slot", "next_slot", SDL_SCANCODE_F6},
        {"Screenshot", "screenshot", SDL_SCANCODE_F12},
        {"Fullscreen", "fullscreen", SDL_SCANCODE_F11},
        {"Visualizer", "visualizer", SDL_SCANCODE_F9},
        {"Manipulator", "manipulator", SDL_SCANCODE_F10},
    }};
    return table;
}

Settings::Settings() {
    for (int i = 0; i < kButtonCount; ++i) keys[i] = buttonTable()[i].fallback;
    for (int i = 0; i < HotCount; ++i) hotkeys[i] = hotkeyTable()[i].fallback;
    applyCrtPreset(crt_preset);
}

namespace {

bool asBool(const std::string& v) { return v == "1" || v == "true" || v == "yes" || v == "on"; }

std::string trim(const std::string& s) {
    const auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    const auto b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

} // namespace

bool Settings::importOld(const std::string& folder) {
    bool found = false;
    std::string line;
    std::ifstream controls(folder + "controls.cfg");
    while (controls && std::getline(controls, line)) {
        line = trim(line);
        const auto eq = line.find('=');
        if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
        std::string k = trim(line.substr(0, eq));
        std::transform(k.begin(), k.end(), k.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        const int code = std::atoi(trim(line.substr(eq + 1)).c_str());
        if (code <= 0 || code >= SDL_NUM_SCANCODES) continue;
        for (int i = 0; i < kButtonCount; ++i)
            if (k == buttonTable()[i].key) { keys[i] = (SDL_Scancode)code; found = true; }
    }
    std::ifstream launcher(folder + "launcher.cfg");
    while (launcher && std::getline(launcher, line)) {
        line = trim(line);
        const auto eq = line.find('=');
        if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
        const std::string k = trim(line.substr(0, eq));
        const std::string v = trim(line.substr(eq + 1));
        if (k == "THEME") theme = v;
        else if (k == "VISUALIZE") visualizer = asBool(v);
        else if (k == "MANIPULATOR") manipulator = asBool(v);
        else if (k == "INTEGER_SCALING") integer_scale = asBool(v);
        else if (k == "LAST_ROM" && !v.empty()) recent.insert(recent.begin(), v);
        else continue;
        found = true;
    }
    return found;
}

crt::Params Settings::crtParams() const {
    return {crt, static_cast<crt::Mask>(crt_mask), crt_scanlines / 100.0f, crt_mask_strength / 100.0f,
            crt_bloom / 100.0f, crt_curvature / 100.0f, crt_vignette / 100.0f, crt_convergence / 100.0f,
            crt_gamma / 100.0f, crt_brightness / 100.0f, crt_contrast / 100.0f, crt_saturation / 100.0f,
            crt_noise / 100.0f};
}

void Settings::applyCrtPreset(int preset) {
    if (preset < 1 || preset > 4) return;
    const auto p = crt::presetParams(static_cast<crt::Preset>(preset));
    const auto percent = [](float v) { return int(std::lround(v * 100.0f)); };
    crt_preset = preset;
    crt_mask = static_cast<int>(p.mask);
    crt_scanlines = percent(p.scanline_strength);
    crt_mask_strength = percent(p.mask_strength);
    crt_bloom = percent(p.bloom);
    crt_curvature = percent(p.curvature);
    crt_vignette = percent(p.vignette);
    crt_convergence = percent(p.convergence);
    crt_gamma = percent(p.gamma);
    crt_brightness = percent(p.brightness);
    crt_contrast = percent(p.contrast);
    crt_saturation = percent(p.saturation);
    crt_noise = percent(p.noise);
}

void Settings::refreshCrtPreset() {
    if (crt_preset == 0) return;
    const auto tuning = [](const crt::Params& p) {
        return std::make_tuple(p.mask, p.scanline_strength, p.mask_strength, p.bloom,
                               p.curvature, p.vignette, p.convergence, p.gamma, p.brightness,
                               p.contrast, p.saturation, p.noise);
    };
    if (tuning(crtParams()) != tuning(crt::presetParams(static_cast<crt::Preset>(crt_preset))))
        crt_preset = 0;
}

bool Settings::load(const std::string& path) {
    std::array<bool, HotCount> seen{};
    std::ifstream in(path);
    if (!in) return false;
    std::string line;
    rom_folders.clear();
    recent.clear();
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = trim(line.substr(0, eq));
        const std::string v = trim(line.substr(eq + 1));
        const int n = std::atoi(v.c_str());

        if (k == "theme") theme = v;
        else if (k == "ui_scale") ui_scale = n <= 3 ? (n <= 1 ? 0 : n * 100) : std::clamp(n, 100, 300);
        else if (k == "show_advanced") show_advanced = asBool(v);
        else if (k == "video_out") video_out = std::clamp(n, 0, 3);
        else if (k == "crt") crt = asBool(v);
        else if (k == "crt_preset") crt_preset = std::clamp(n, 0, 4);
        else if (k == "crt_mask") crt_mask = std::clamp(n, 0, 3);
        else if (k == "crt_scanlines") crt_scanlines = std::clamp(n, 0, 100);
        else if (k == "crt_mask_strength") crt_mask_strength = std::clamp(n, 0, 100);
        else if (k == "crt_bloom") crt_bloom = std::clamp(n, 0, 100);
        else if (k == "crt_curvature") crt_curvature = std::clamp(n, 0, 100);
        else if (k == "crt_vignette") crt_vignette = std::clamp(n, 0, 100);
        else if (k == "crt_convergence") crt_convergence = std::clamp(n, 0, 100);
        else if (k == "crt_gamma") crt_gamma = std::clamp(n, 180, 280);
        else if (k == "crt_brightness") crt_brightness = std::clamp(n, -50, 50);
        else if (k == "crt_contrast") crt_contrast = std::clamp(n, 50, 150);
        else if (k == "crt_saturation") crt_saturation = std::clamp(n, 0, 200);
        else if (k == "crt_noise") crt_noise = std::clamp(n, 0, 100);
        else if (k == "video_sharpness") video_sharpness = std::clamp(n, 0, 100);
        else if (k == "video_hue") video_hue = std::clamp(n, -45, 45);
        else if (k == "video_comb") video_comb = asBool(v);
        else if (k == "video_rgb_bw") video_rgb_bw = asBool(v);
        else if (k == "rewind") rewind = asBool(v);
        else if (k == "rewind_seconds") rewind_seconds = std::clamp(n, 5, 300);
        else if (k == "state_slot") state_slot = std::clamp(n, 1, 9);
        else if (k == "aspect") aspect = std::clamp(n, 0, 2);
        else if (k == "integer_scale") integer_scale = asBool(v);
        else if (k == "smooth") filter = asBool(v) ? 2 : 0;
        else if (k == "filter") filter = std::clamp(n, 0, 2);
        else if (k == "vsync") vsync = asBool(v);
        else if (k == "fullscreen") fullscreen = asBool(v);
        else if (k == "show_fps") show_fps = asBool(v);
        else if (k == "show_frametime") show_frametime = asBool(v);
        else if (k == "menu_in_game") menu_in_game = asBool(v);
        else if (k == "window_w") window_w = std::clamp(n, 320, 8000);
        else if (k == "window_h") window_h = std::clamp(n, 240, 8000);
        else if (k == "audio") audio = asBool(v);
        else if (k == "volume") volume = std::clamp(n, 0, 100);
        else if (k == "audio_buffer_ms") audio_ms = std::clamp(n, 16, 128);
        else if (k == "frame_delay") frame_delay = asBool(v);
        else if (k == "run_ahead") run_ahead = std::clamp(n, 0, 4);
        else if (k == "interpolation") interpolation = asBool(v);
        else if (k == "echo") echo = asBool(v);
        else if (k == "region") region = std::clamp(n, 0, 2);
        else if (k == "sprite_limit") sprite_limit = asBool(v);
        else if (k == "superfx_speed") superfx_speed = std::clamp(n, 100, 400);
        else if (k == "power_on_ram") power_on_ram = std::clamp(n, 0, 2);
        else if (k == "allow_opposite") allow_opposite = asBool(v);
        else if (k == "fast_forward") fast_forward = std::clamp(n, 2, 10);
        else if (k == "pause_unfocused") pause_unfocused = asBool(v);
        else if (k == "save_interval") save_interval = std::clamp(n, 1, 600);
        else if (k == "visualizer") visualizer = asBool(v);
        else if (k == "manipulator") manipulator = asBool(v);
        else if (k == "gamepads") gamepads = asBool(v);
        else if (k == "port1") port1 = std::clamp(n, 0, 2);
        else if (k == "port2") port2 = std::clamp(n, 0, 4);
        else if (k == "rom_folder") rom_folders.push_back(v);
        else if (k == "recent") { if (recent.size() < 10) recent.push_back(v); }
        else if (k == "screenshot_folder") screenshot_folder = v;
        else if (k.rfind("key_", 0) == 0) {
            for (int i = 0; i < kButtonCount; ++i)
                if (k == std::string("key_") + buttonTable()[i].key) keys[i] = SDL_GetScancodeFromName(v.c_str());
        } else if (k.rfind("hotkey_", 0) == 0) {
            for (int i = 0; i < HotCount; ++i)
                if (k == std::string("hotkey_") + hotkeyTable()[i].key) {
                    hotkeys[i] = SDL_GetScancodeFromName(v.c_str());
                    seen[i] = true;
                }
        }
    }
    // older files had the tool windows on F5/F6, where the save states are now
    if (!seen[HotSaveState] && hotkeys[HotVisualizer] == SDL_SCANCODE_F5 && hotkeys[HotManipulator] == SDL_SCANCODE_F6) {
        hotkeys[HotVisualizer] = SDL_SCANCODE_F9;
        hotkeys[HotManipulator] = SDL_SCANCODE_F10;
    }
    for (int i = 0; i < HotCount; ++i) {
        if (seen[i]) continue;
        for (int j = 0; j < HotCount; ++j)
            if (j != i && seen[j] && hotkeys[j] == hotkeys[i]) hotkeys[i] = SDL_SCANCODE_UNKNOWN;
    }
    for (int i = 0; i < kButtonCount; ++i)
        if (keys[i] == SDL_SCANCODE_UNKNOWN) keys[i] = buttonTable()[i].fallback;
    return true;
}

bool Settings::save(const std::string& path) const {
    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;
    out << "# Super Furamicom settings\n";
    out << "theme=" << theme << "\nui_scale=" << ui_scale << "\nshow_advanced=" << show_advanced
        << "\n\n";
    out << "video_out=" << video_out << "\nvideo_sharpness=" << video_sharpness << "\nvideo_hue=" << video_hue
        << "\nvideo_comb=" << video_comb << "\nvideo_rgb_bw=" << video_rgb_bw << "\n\n";
    out << "crt=" << crt << "\ncrt_preset=" << crt_preset << "\ncrt_mask=" << crt_mask
        << "\ncrt_scanlines=" << crt_scanlines << "\ncrt_mask_strength=" << crt_mask_strength
        << "\ncrt_bloom=" << crt_bloom << "\ncrt_curvature=" << crt_curvature << "\ncrt_vignette=" << crt_vignette
        << "\ncrt_convergence=" << crt_convergence << "\ncrt_gamma=" << crt_gamma << "\ncrt_brightness=" << crt_brightness
        << "\ncrt_contrast=" << crt_contrast << "\ncrt_saturation=" << crt_saturation << "\ncrt_noise=" << crt_noise << "\n\n";
    out << "aspect=" << aspect << "\ninteger_scale=" << integer_scale << "\nfilter=" << filter
        << "\nvsync=" << vsync << "\nframe_delay=" << frame_delay << "\nrun_ahead=" << run_ahead
        << "\nfullscreen=" << fullscreen << "\nshow_fps=" << show_fps
        << "\nshow_frametime=" << show_frametime
        << "\nmenu_in_game=" << menu_in_game << "\nwindow_w=" << window_w << "\nwindow_h=" << window_h << "\n\n";
    out << "audio=" << audio << "\nvolume=" << volume << "\naudio_buffer_ms=" << audio_ms
        << "\ninterpolation=" << interpolation << "\necho=" << echo << "\n\n";
    out << "region=" << region << "\nsprite_limit=" << sprite_limit << "\nsuperfx_speed=" << superfx_speed
        << "\nfast_forward=" << fast_forward << "\npause_unfocused=" << pause_unfocused
        << "\nsave_interval=" << save_interval << "\npower_on_ram=" << power_on_ram
        << "\nallow_opposite=" << allow_opposite << "\nrewind=" << rewind << "\nrewind_seconds=" << rewind_seconds
        << "\nstate_slot=" << state_slot << "\n\n";
    out << "visualizer=" << visualizer << "\nmanipulator=" << manipulator << "\ngamepads=" << gamepads
        << "\nport1=" << port1 << "\nport2=" << port2 << "\n\n";
    for (int i = 0; i < kButtonCount; ++i)
        out << "key_" << buttonTable()[i].key << "=" << SDL_GetScancodeName(keys[i]) << "\n";
    for (int i = 0; i < HotCount; ++i)
        out << "hotkey_" << hotkeyTable()[i].key << "=" << SDL_GetScancodeName(hotkeys[i]) << "\n";
    out << "\n";
    for (const auto& f : rom_folders) out << "rom_folder=" << f << "\n";
    for (const auto& r : recent) out << "recent=" << r << "\n";
    out << "screenshot_folder=" << screenshot_folder << "\n";
    return (bool)out;
}

void Settings::addRecent(const std::string& rom) {
    recent.erase(std::remove(recent.begin(), recent.end(), rom), recent.end());
    recent.insert(recent.begin(), rom);
    if (recent.size() > 10) recent.resize(10);
}

uint16_t padFromKeyboard(const uint8_t* state, const Settings& s) {
    uint16_t pad = 0;
    for (int i = 0; i < kButtonCount; ++i)
        if (s.keys[i] != SDL_SCANCODE_UNKNOWN && state[s.keys[i]]) pad |= buttonTable()[i].mask;
    return pad;
}

std::string settingsPath() {
    std::string base;
    if (char* p = SDL_GetBasePath()) {
        base = p;
        SDL_free(p);
    }
    return base + "furamicom.ini";
}

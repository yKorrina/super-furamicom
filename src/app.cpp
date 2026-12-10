#include "app.hpp"

#include "sa1.hpp"
#include "superfx.hpp"
#include "version.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#include <SDL2/SDL_syswm.h>
#endif

namespace fs = std::filesystem;
using ui::Rect;

namespace {

enum MenuId {
    MOpenRom = 1, MAddFolder, MRefresh, MCloseGame, MExit,
    MPlay, MPause, MReset, MPower, MRegionAuto, MRegionNTSC, MRegionPAL, MSpriteLimit,
    MFx100, MFx200, MFx300, MFx400,
    MIntegerScale, MAspect87, MAspect43, MAspectSquare, MSmooth, MFullscreen, MShowFps, MMenuInGame,
    MSettings, MVisualizer, MManipulator, MScreenshot, MControls, MAbout,
    MTheme = 500,
    MRecent = 1000,
};

std::atomic<int> g_volume{80};

#include "icon_data.inc"

std::string sizeText(std::size_t bytes) {
    char buf[32];
    if (bytes >= 1024 * 1024) std::snprintf(buf, sizeof buf, "%.1f MB", bytes / (1024.0 * 1024.0));
    else std::snprintf(buf, sizeof buf, "%u KB", (unsigned)(bytes / 1024));
    return buf;
}

std::string baseDir() {
    std::string base;
    if (char* p = SDL_GetBasePath()) {
        base = p;
        SDL_free(p);
    }
    return base;
}

} // namespace

// ---------------------------------------------------------------- setup

int App::run(const Options& options) {
    if (!init(options)) return 1;
    if (!options.rom.empty()) startGame(options.rom);
    if (options.visualizer) settings.visualizer = true;
    if (options.manipulator) settings.manipulator = true;
    if (in_game) {
        if (settings.visualizer) vis.open("Visualizer", 980, 720, window);
        if (settings.manipulator) man.open("Manipulator", 640, 400, window);
    }

    perf_last = SDL_GetPerformanceCounter();
    fps_since = SDL_GetTicks();
#ifdef SF_DEV_HOOKS
    if (const char* vt = std::getenv("SF_VISTAB")) vis.selectTab(std::atoi(vt));
    // development aid: SF_SNAPSHOT=file.bmp SF_FRAMES=n [SF_DIALOG=settings|about|pause|controls] [SF_MENU=n]
    const char* snap = std::getenv("SF_SNAPSHOT");
    int snap_frames = std::getenv("SF_FRAMES") ? std::atoi(std::getenv("SF_FRAMES")) : 30;
    if (const char* d = std::getenv("SF_DIALOG")) {
        const std::string which = d;
        if (which == "settings") onMenu(MSettings);
        if (which == "controls") onMenu(MControls);
        if (which == "about") dialog = Dialog::About;
        if (which == "pause") dialog = Dialog::Pause;
        if (const char* tab = std::getenv("SF_TAB")) settings_tab = std::atoi(tab);
    }
#endif
    while (running) {
        pumpEvents();
#ifdef SF_DEV_HOOKS
        if (const char* m = std::getenv("SF_MENU")) {
            ctx.in.mx = std::atoi(m);
            ctx.in.my = 10;
            if (snap_frames == 2) { ctx.in.pressed = true; ctx.in.down = true; }
        }
#endif
        emulate();
        render();
#ifdef SF_DEV_HOOKS
        if (snap && --snap_frames == 1) dev_snapshot = snap;
#endif
        const uint32_t now = SDL_GetTicks();
        if (now - last_tool_draw >= 33) {
            last_tool_draw = now;
            vis.setTheme(*ctx.theme);
            man.setTheme(*ctx.theme);
            if (vis.isOpen()) vis.draw(sys);
            if (man.isOpen()) man.draw(sys, settings);
        }
        if (in_game && now - last_save_check >= (uint32_t)settings.save_interval * 1000u) {
            last_save_check = now;
            if (sys.flushSave()) notify("Game saved to " + fs::path(sys.savePath()).filename().string());
        }
    }
    shutdown();
    return 0;
}

bool App::init(const Options& options) {
    settings_file = settingsPath();
    if (!settings.load(settings_file) && settings.importOld(baseDir()))
        settings.save(settings_file);
    if (options.fullscreen) settings.fullscreen = true;
    trace_path = options.trace_path;
    if (settings.rom_folders.empty()) {
        const std::string base = baseDir();
        settings.rom_folders.push_back(base.empty() ? "." : base);
        if (fs::is_directory(base + "roms")) settings.rom_folders.push_back(base + "roms");
    }

    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }
#ifdef _WIN32
    OleInitialize(nullptr);
#endif
    window = SDL_CreateWindow("Super Furamicom", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, settings.window_w, settings.window_h,
                              SDL_WINDOW_RESIZABLE);
    if (!window) {
        std::fprintf(stderr, "can't open a window: %s\n", SDL_GetError());
        return false;
    }
    SDL_SetWindowMinimumSize(window, 640, 480);
    if (SDL_Surface* icon = SDL_CreateRGBSurfaceWithFormatFrom((void*)kIcon32, 32, 32, 32, 32 * 4, SDL_PIXELFORMAT_ARGB8888)) {
        SDL_SetWindowIcon(window, icon);
        SDL_FreeSurface(icon);
    }
    renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | (settings.vsync ? SDL_RENDERER_PRESENTVSYNC : 0));
    if (!renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer) {
        std::fprintf(stderr, "can't create a renderer: %s\n", SDL_GetError());
        return false;
    }
    SDL_EventState(SDL_DROPFILE, SDL_ENABLE);
    applySettings();
    openPads();
    refreshLibrary();
    return true;
}

void App::shutdown() {
    if (in_game) stopGame();
    if (window && !settings.fullscreen) SDL_GetWindowSize(window, &settings.window_w, &settings.window_h);
    settings.save(settings_file);
    vis.close();
    man.close();
    closeAudio();
    for (auto* p : pads) SDL_GameControllerClose(p);
    pads.clear();
    if (game_tex) SDL_DestroyTexture(game_tex);
    if (ui_tex) SDL_DestroyTexture(ui_tex);
    if (renderer) SDL_DestroyRenderer(renderer);
    if (window) SDL_DestroyWindow(window);
#ifdef _WIN32
    OleUninitialize();
#endif
    SDL_Quit();
}

void App::applySettings() {
    ctx.theme = &ui::themeAt(ui::findTheme(settings.theme));
    SDL_SetWindowFullscreen(window, settings.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
#if SDL_VERSION_ATLEAST(2, 0, 18)
    SDL_RenderSetVSync(renderer, settings.vsync ? 1 : 0);
#endif
    g_volume = settings.volume;
    sys.setRegion((System::RegionChoice)settings.region);
    sys.bus.setPowerOnRAM((Bus::PowerOnRAM)settings.power_on_ram);
    sys.ppu.setSpriteLimit(settings.sprite_limit);
    sys.apu.setEchoEnabled(settings.echo);
    sys.apu.setInterpolation(settings.interpolation);
    if (sys.cart && sys.cart->superfx()) sys.cart->superfx()->setSpeedPercent(settings.superfx_speed);
    if (settings.audio && !audio_dev) openAudio();
    if (!settings.audio && audio_dev) closeAudio();
    ensureTextures();
}

void App::audioCallback(void* user, Uint8* stream, int len) {
    auto* self = static_cast<App*>(user);
    int16_t* out = reinterpret_cast<int16_t*>(stream);
    const std::size_t frames = (std::size_t)len / 4;
    self->sys.apu.takeSamples(out, frames);
    const int vol = g_volume.load();
    if (vol != 100)
        for (std::size_t i = 0; i < frames * 2; ++i) out[i] = (int16_t)(out[i] * vol / 100);
}

void App::openAudio() {
    SDL_AudioSpec want{}, got{};
    want.freq = APU::kSampleRate;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 512;
    want.callback = &App::audioCallback;
    want.userdata = this;
    audio_dev = SDL_OpenAudioDevice(nullptr, 0, &want, &got, 0);
    if (!audio_dev) {
        notify(std::string("No sound: ") + SDL_GetError());
        return;
    }
    SDL_PauseAudioDevice(audio_dev, 0);
}

void App::closeAudio() {
    if (audio_dev) SDL_CloseAudioDevice(audio_dev);
    audio_dev = 0;
}

void App::openPads() {
    for (int i = 0; i < SDL_NumJoysticks(); ++i) {
        if (!SDL_IsGameController(i)) continue;
        if (SDL_GameController* c = SDL_GameControllerOpen(i)) pads.push_back(c);
    }
}

void App::ensureTextures() {
    if (!game_tex || game_tex_smooth != settings.smooth) {
        if (game_tex) SDL_DestroyTexture(game_tex);
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, settings.smooth ? "1" : "0");
        game_tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, PPU::kWidth, PPU::kHeight);
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
        game_tex_smooth = settings.smooth;
        new_frame = true;
    }
}

// ---------------------------------------------------------------- library / games

void App::refreshLibrary() {
    std::string keep = (selected >= 0 && selected < (int)games.size()) ? games[selected].path : std::string();
    games = scanLibrary(settings.rom_folders);
    selected = 0;
    for (int i = 0; i < (int)games.size(); ++i)
        if (games[i].path == keep) selected = i;
}

bool App::startGame(const std::string& path) {
    std::string error;
    if (in_game) stopGame();
    if (!sys.load(path, error)) {
        showMessage("Couldn't start the game", error);
        return false;
    }
    if (!trace_path.empty()) sys.cpu.enableTrace(trace_path);
    in_game = true;
    user_paused = false;
    settings.addRecent(path);
    applySettings();
    sys.apu.clearAudio();
    frame_debt = 0;
    last_save_check = SDL_GetTicks();
    const std::string title = sys.cart->info().title.empty() ? fs::path(path).stem().string() : sys.cart->info().title;
    SDL_SetWindowTitle(window, ("Super Furamicom - " + title).c_str());
    if (!sys.cart->info().checksum_ok) notify("Note: the ROM checksum doesn't match its header");
    return true;
}

void App::stopGame() {
    if (!in_game) return;
    sys.flushSave();
    in_game = false;
    sys.apu.clearAudio();
    SDL_SetWindowTitle(window, "Super Furamicom");
}

void App::showMessage(const std::string& title, const std::string& text) {
    message_title = title;
    message_text = text;
    dialog = Dialog::Message;
}

void App::notify(const std::string& text) {
    toast = text;
    toast_until = SDL_GetTicks() + 2500;
}

void App::takeScreenshot() {
    if (!in_game) return;
    std::error_code ec;
    fs::path folder = settings.screenshot_folder;
    if (folder.is_relative()) folder = fs::path(baseDir()) / folder;
    fs::create_directories(folder, ec);
    const int lines = sys.ppu.visibleLines();
    const bool hires = sys.ppu.frameUsedHiRes();
    const int w = hires ? 512 : 256;
    std::vector<uint32_t> pixels((std::size_t)w * lines);
    for (int y = 0; y < lines; ++y)
        for (int x = 0; x < w; ++x) pixels[(std::size_t)y * w + x] = sys.ppu.frame()[y * PPU::kWidth + (hires ? x : x * 2)];
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormatFrom(pixels.data(), w, lines, 32, w * 4, SDL_PIXELFORMAT_ARGB8888);
    if (!s) return;
    std::string stem = fs::path(sys.rom_path).stem().string();
    fs::path file;
    for (int n = 1; n < 10000; ++n) {
        char name[32];
        std::snprintf(name, sizeof name, "-%03d.bmp", n);
        file = folder / (stem + name);
        if (!fs::exists(file, ec)) break;
    }
    if (SDL_SaveBMP(s, file.string().c_str()) == 0) notify("Screenshot saved: " + file.filename().string());
    else notify("Couldn't save the screenshot");
    SDL_FreeSurface(s);
}

// ---------------------------------------------------------------- input

uint16_t App::padState(int port) {
    uint16_t pad = 0;
    if (port == 0) pad = padFromKeyboard(SDL_GetKeyboardState(nullptr), settings);
    if (settings.gamepads && port < (int)pads.size()) {
        SDL_GameController* c = pads[port];
        struct Map { SDL_GameControllerButton b; uint16_t m; };
        // face buttons follow position, not label: south = B, east = A, west = Y, north = X
        static const Map map[] = {
            {SDL_CONTROLLER_BUTTON_A, PadB}, {SDL_CONTROLLER_BUTTON_B, PadA}, {SDL_CONTROLLER_BUTTON_X, PadY},
            {SDL_CONTROLLER_BUTTON_Y, PadX}, {SDL_CONTROLLER_BUTTON_LEFTSHOULDER, PadL}, {SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, PadR},
            {SDL_CONTROLLER_BUTTON_BACK, PadSelect}, {SDL_CONTROLLER_BUTTON_START, PadStart},
            {SDL_CONTROLLER_BUTTON_DPAD_UP, PadUp}, {SDL_CONTROLLER_BUTTON_DPAD_DOWN, PadDown},
            {SDL_CONTROLLER_BUTTON_DPAD_LEFT, PadLeft}, {SDL_CONTROLLER_BUTTON_DPAD_RIGHT, PadRight},
        };
        for (const auto& m : map)
            if (SDL_GameControllerGetButton(c, m.b)) pad |= m.m;
        const int lx = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTX);
        const int ly = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTY);
        if (lx < -16000) pad |= PadLeft;
        if (lx > 16000) pad |= PadRight;
        if (ly < -16000) pad |= PadUp;
        if (ly > 16000) pad |= PadDown;
        if (SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 16000) pad |= PadL;
        if (SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 16000) pad |= PadR;
    }
    // a real d-pad can't press both ways at once, and some games glitch if it happens
    if (!settings.allow_opposite) {
        if ((pad & PadUp) && (pad & PadDown)) pad &= (uint16_t)~(PadUp | PadDown);
        if ((pad & PadLeft) && (pad & PadRight)) pad &= (uint16_t)~(PadLeft | PadRight);
    }
    return pad;
}

void App::pumpEvents() {
    const int scale = std::max(1, settings.ui_scale);
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        // events for the tool windows
        uint32_t wid = 0;
        switch (e.type) {
        case SDL_WINDOWEVENT: wid = e.window.windowID; break;
        case SDL_KEYDOWN: case SDL_KEYUP: wid = e.key.windowID; break;
        case SDL_MOUSEMOTION: wid = e.motion.windowID; break;
        case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: wid = e.button.windowID; break;
        case SDL_MOUSEWHEEL: wid = e.wheel.windowID; break;
        case SDL_TEXTINPUT: wid = e.text.windowID; break;
        default: break;
        }
        if (wid && vis.isOpen() && wid == vis.windowID()) {
            if (e.type == SDL_KEYDOWN && e.key.keysym.scancode == settings.hotkeys[HotVisualizer]) { vis.close(); continue; }
            if (!vis.handleEvent(e)) vis.close();
            continue;
        }
        if (wid && man.isOpen() && wid == man.windowID()) {
            if (e.type == SDL_KEYDOWN && e.key.keysym.scancode == settings.hotkeys[HotManipulator]) { man.close(); continue; }
            if (!man.handleEvent(e)) man.close();
            continue;
        }

        switch (e.type) {
        case SDL_QUIT:
            running = false;
            break;
        case SDL_WINDOWEVENT:
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) focused = true;
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) focused = false;
            if (e.window.event == SDL_WINDOWEVENT_CLOSE) running = false;
            break;
        case SDL_DROPFILE: {
            const std::string path = e.drop.file;
            SDL_free(e.drop.file);
            if (fs::is_directory(path)) {
                settings.rom_folders.push_back(path);
                refreshLibrary();
                notify("Added folder " + path);
            } else {
                startGame(path);
            }
            break;
        }
        case SDL_CONTROLLERDEVICEADDED:
        case SDL_CONTROLLERDEVICEREMOVED:
            for (auto* p : pads) SDL_GameControllerClose(p);
            pads.clear();
            openPads();
            break;
        case SDL_KEYDOWN:
            handleKey(e.key);
            ctx.in.feed(e, scale);
            break;
        default:
            ctx.in.feed(e, scale);
            break;
        }
    }
}

void App::handleKey(const SDL_KeyboardEvent& k) {
    const SDL_Scancode sc = k.keysym.scancode;
    if (binding >= 0) {
        if (sc != SDL_SCANCODE_ESCAPE) {
            if (binding >= 100) edit.hotkeys[binding - 100] = sc;
            else edit.keys[binding] = sc;
        }
        binding = -1;
        return;
    }
    if (k.repeat) return;
    if ((k.keysym.mod & KMOD_ALT) && sc == SDL_SCANCODE_RETURN) {
        settings.fullscreen = !settings.fullscreen;
        applySettings();
        return;
    }
    if (sc == settings.hotkeys[HotFullscreen]) {
        settings.fullscreen = !settings.fullscreen;
        applySettings();
        return;
    }
    if (sc == settings.hotkeys[HotVisualizer]) {
        if (vis.isOpen()) vis.close(); else vis.open("Visualizer", 980, 720, window);
        return;
    }
    if (sc == settings.hotkeys[HotManipulator]) {
        if (man.isOpen()) man.close(); else man.open("Manipulator", 640, 400, window);
        return;
    }
    if ((k.keysym.mod & KMOD_CTRL) && sc == SDL_SCANCODE_O) {
        onMenu(MOpenRom);
        return;
    }
    if (!in_game) return;
    if (sc == SDL_SCANCODE_ESCAPE && dialog == Dialog::None && !ctx.popupOpen()) {
        dialog = Dialog::Pause;
        return;
    }
    if (dialog != Dialog::None) return;
    if (sc == settings.hotkeys[HotPause]) {
        user_paused = !user_paused;
        notify(user_paused ? "Paused" : "Running");
    } else if (sc == settings.hotkeys[HotReset]) {
        sys.softReset();
        notify("Reset");
    } else if (sc == settings.hotkeys[HotScreenshot]) {
        takeScreenshot();
    }
}

// ---------------------------------------------------------------- emulation pacing

void App::emulate() {
    const bool can_run = in_game && !user_paused && dialog == Dialog::None && !ctx.popupOpen() &&
                         (focused || !settings.pause_unfocused || vis.isOpen() || man.isOpen());
    const uint64_t now = SDL_GetPerformanceCounter();
    const double elapsed = (double)(now - perf_last) / (double)SDL_GetPerformanceFrequency();
    perf_last = now;
    if (!can_run) {
        frame_debt = 0;
        SDL_Delay(5);
        return;
    }

    const auto runOne = [&] {
        sys.bus.setPads(padState(0), padState(1));
        sys.runFrame();
        ++fps_frames;
        new_frame = true;
    };

    const uint8_t* keys = SDL_GetKeyboardState(nullptr);
    const bool fast = settings.hotkeys[HotFastForward] != SDL_SCANCODE_UNKNOWN && keys[settings.hotkeys[HotFastForward]];
    if (fast) {
        for (int i = 0; i < settings.fast_forward; ++i) runOne();
        sys.apu.clearAudio();
        frame_debt = 0;
    } else if (audio_dev) {
        // keep the sound buffer at the chosen latency; that sets the pace
        const std::size_t target = (std::size_t)settings.latency_ms * APU::kSampleRate / 1000;
        int ran = 0;
        while (sys.apu.bufferedFrames() < target && ran < 3) {
            runOne();
            ++ran;
        }
        if (!ran && !settings.vsync) SDL_Delay(1);
    } else {
        frame_debt += elapsed * sys.frameRate();
        if (frame_debt > 3) frame_debt = 3;
        int ran = 0;
        while (frame_debt >= 1.0 && ran < 3) {
            runOne();
            frame_debt -= 1.0;
            ++ran;
        }
        sys.apu.clearAudio();
        if (!ran) SDL_Delay(1);
    }

    const uint32_t ticks = SDL_GetTicks();
    if (ticks - fps_since >= 1000) {
        fps = fps_frames * 1000.0 / (ticks - fps_since);
        fps_frames = 0;
        fps_since = ticks;
    }
}

// ---------------------------------------------------------------- drawing

Rect App::gameRect(int out_w, int out_h, int menu_h) const {
    const int lines = sys.ppu.visibleLines();
    const int area_h = out_h - menu_h;
    double ratio;   // display width / height
    switch (settings.aspect) {
    case 1: ratio = 4.0 / 3.0; break;
    case 2: ratio = 256.0 / lines; break;
    default: ratio = (256.0 * 8.0 / 7.0) / lines; break;
    }
    int h, w;
    if (settings.integer_scale) {
        const int k = std::max(1, std::min(area_h / lines, (int)(out_w / (lines * ratio))));
        h = lines * k;
        w = (int)std::lround(h * ratio);
    } else {
        h = area_h;
        w = (int)std::lround(h * ratio);
        if (w > out_w) {
            w = out_w;
            h = (int)std::lround(w / ratio);
        }
    }
    return {(out_w - w) / 2, menu_h + (area_h - h) / 2, w, h};
}

void App::render() {
    int out_w = 0, out_h = 0;
    SDL_GetRendererOutputSize(renderer, &out_w, &out_h);
    const int scale = std::max(1, settings.ui_scale);
    const int cw = std::max(320, out_w / scale), ch = std::max(240, out_h / scale);
    if (cw != canvas.width() || ch != canvas.height()) canvas.resize(cw, ch);

    ctx.block_outside_dialog = dialog != Dialog::None;
    ctx.beginFrame();
    if (in_game) {
        canvas.clear(0x00000000u);
        drawGameOverlay();
    } else {
        drawLibrary();
    }
    drawDialog();
    ctx.endFrame();
    ctx.in.beginFrame();

    if (!ui_tex || ui_tex_w != cw || ui_tex_h != ch) {
        if (ui_tex) SDL_DestroyTexture(ui_tex);
        ui_tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, cw, ch);
        SDL_SetTextureBlendMode(ui_tex, SDL_BLENDMODE_BLEND);
        ui_tex_w = cw;
        ui_tex_h = ch;
    }
    SDL_UpdateTexture(ui_tex, nullptr, canvas.data(), cw * 4);

    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
    if (in_game) {
        if (new_frame) {
            SDL_UpdateTexture(game_tex, nullptr, sys.ppu.frame(), PPU::kWidth * 4);
            new_frame = false;
        }
        const bool menu = settings.menu_in_game && !settings.fullscreen;
        const Rect g = gameRect(out_w, out_h, menu ? 20 * scale : 0);
        const SDL_Rect src{0, 0, PPU::kWidth, sys.ppu.visibleLines()};
        const SDL_Rect dst{g.x, g.y, g.w, g.h};
        SDL_RenderCopy(renderer, game_tex, &src, &dst);
    }
    SDL_RenderCopy(renderer, ui_tex, nullptr, nullptr);
#ifdef SF_DEV_HOOKS
    if (!dev_snapshot.empty()) {
        SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, out_w, out_h, 32, SDL_PIXELFORMAT_ARGB8888);
        SDL_RenderReadPixels(renderer, nullptr, SDL_PIXELFORMAT_ARGB8888, s->pixels, s->pitch);
        SDL_SaveBMP(s, dev_snapshot.c_str());
        SDL_FreeSurface(s);
        vis.dumpCanvas((dev_snapshot + ".vis.bmp").c_str());
        man.dumpCanvas((dev_snapshot + ".man.bmp").c_str());
        dev_snapshot.clear();
        running = false;
        std::fprintf(stderr, "snapshot: %llu frames emulated, %u ms\n", (unsigned long long)sys.bus.frameCount(), SDL_GetTicks());
    }
#endif
    SDL_RenderPresent(renderer);
}

std::vector<ui::Menu> App::menus() const {
    std::vector<ui::Menu> m;
    ui::Menu file{"File", {}};
    file.items.push_back({"Open ROM...", "Ctrl+O", MOpenRom});
    file.items.push_back({"Add ROM Folder...", "", MAddFolder});
    file.items.push_back({"Refresh Game List", "", MRefresh, false, !in_game});
    file.items.push_back({"", "", 0});
    for (std::size_t i = 0; i < settings.recent.size() && i < 6; ++i)
        file.items.push_back({fs::path(settings.recent[i]).filename().string(), "", (int)(MRecent + i)});
    if (!settings.recent.empty()) file.items.push_back({"", "", 0});
    file.items.push_back({"Close Game", "", MCloseGame, false, in_game});
    file.items.push_back({"Exit", "", MExit});
    m.push_back(file);

    ui::Menu emu{"Emulation", {}};
    emu.items.push_back({"Play Selected Game", "Enter", MPlay, false, !in_game && !games.empty()});
    emu.items.push_back({"Pause", SDL_GetScancodeName(settings.hotkeys[HotPause]), MPause, user_paused, in_game});
    emu.items.push_back({"Reset", SDL_GetScancodeName(settings.hotkeys[HotReset]), MReset, false, in_game});
    emu.items.push_back({"Power Cycle", "", MPower, false, in_game});
    emu.items.push_back({"", "", 0});
    emu.items.push_back({"Region: Automatic", "", MRegionAuto, settings.region == 0});
    emu.items.push_back({"Region: NTSC (60 Hz)", "", MRegionNTSC, settings.region == 1});
    emu.items.push_back({"Region: PAL (50 Hz)", "", MRegionPAL, settings.region == 2});
    emu.items.push_back({"", "", 0});
    emu.items.push_back({"Sprite Limit", "", MSpriteLimit, settings.sprite_limit});
    emu.items.push_back({"SuperFX Speed 100%", "", MFx100, settings.superfx_speed == 100});
    emu.items.push_back({"SuperFX Speed 200%", "", MFx200, settings.superfx_speed == 200});
    emu.items.push_back({"SuperFX Speed 300%", "", MFx300, settings.superfx_speed == 300});
    emu.items.push_back({"SuperFX Speed 400%", "", MFx400, settings.superfx_speed == 400});
    m.push_back(emu);

    ui::Menu view{"View", {}};
    view.items.push_back({"Pixel Aspect 8:7", "", MAspect87, settings.aspect == 0});
    view.items.push_back({"Stretch to 4:3", "", MAspect43, settings.aspect == 1});
    view.items.push_back({"Square Pixels", "", MAspectSquare, settings.aspect == 2});
    view.items.push_back({"Integer Scaling", "", MIntegerScale, settings.integer_scale});
    view.items.push_back({"Smooth Scaling", "", MSmooth, settings.smooth});
    view.items.push_back({"", "", 0});
    view.items.push_back({"Fullscreen", SDL_GetScancodeName(settings.hotkeys[HotFullscreen]), MFullscreen, settings.fullscreen});
    view.items.push_back({"Show Frame Rate", "", MShowFps, settings.show_fps});
    view.items.push_back({"Menu Bar While Playing", "", MMenuInGame, settings.menu_in_game});
    view.items.push_back({"", "", 0});
    const int current_theme = ui::findTheme(settings.theme);
    for (int i = 0; i < ui::themeCount(); ++i)
        view.items.push_back({std::string("Theme: ") + ui::themeAt(i).name, "", MTheme + i, i == current_theme});
    m.push_back(view);

    ui::Menu tools{"Tools", {}};
    tools.items.push_back({"Settings...", "", MSettings});
    tools.items.push_back({"", "", 0});
    tools.items.push_back({"Visualizer", SDL_GetScancodeName(settings.hotkeys[HotVisualizer]), MVisualizer, vis.isOpen()});
    tools.items.push_back({"Manipulator", SDL_GetScancodeName(settings.hotkeys[HotManipulator]), MManipulator, man.isOpen()});
    tools.items.push_back({"Save Screenshot", SDL_GetScancodeName(settings.hotkeys[HotScreenshot]), MScreenshot, false, in_game});
    m.push_back(tools);

    ui::Menu help{"Help", {}};
    help.items.push_back({"Controls...", "", MControls});
    help.items.push_back({"About Super Furamicom", "", MAbout});
    m.push_back(help);
    return m;
}

void App::onMenu(int id) {
    if (id >= MRecent && id < MRecent + 10) {
        const std::size_t i = (std::size_t)(id - MRecent);
        if (i < settings.recent.size()) startGame(settings.recent[i]);
        return;
    }
    if (id >= MTheme && id < MTheme + 100) {
        settings.theme = ui::themeAt(id - MTheme).name;
        applySettings();
        settings.save(settings_file);
        return;
    }
    switch (id) {
    case MOpenRom: {
        std::string path;
        if (nativeOpenFile(path)) startGame(path);
        else askForPath(0);
        break;
    }
    case MAddFolder: {
        std::string path;
        if (nativePickFolder(path)) {
            settings.rom_folders.push_back(path);
            refreshLibrary();
            settings.save(settings_file);
        } else {
            askForPath(1);
        }
        break;
    }
    case MRefresh: refreshLibrary(); break;
    case MCloseGame: stopGame(); break;
    case MExit: running = false; break;
    case MPlay:
        if (selected >= 0 && selected < (int)games.size()) startGame(games[selected].path);
        break;
    case MPause: user_paused = !user_paused; break;
    case MReset: sys.softReset(); break;
    case MPower: sys.powerCycle(); break;
    case MRegionAuto: case MRegionNTSC: case MRegionPAL:
        settings.region = id - MRegionAuto;
        applySettings();
        if (in_game) notify("Region applies after Power Cycle");
        break;
    case MSpriteLimit: settings.sprite_limit = !settings.sprite_limit; applySettings(); break;
    case MFx100: settings.superfx_speed = 100; applySettings(); break;
    case MFx200: settings.superfx_speed = 200; applySettings(); break;
    case MFx300: settings.superfx_speed = 300; applySettings(); break;
    case MFx400: settings.superfx_speed = 400; applySettings(); break;
    case MAspect87: settings.aspect = 0; break;
    case MAspect43: settings.aspect = 1; break;
    case MAspectSquare: settings.aspect = 2; break;
    case MIntegerScale: settings.integer_scale = !settings.integer_scale; break;
    case MSmooth: settings.smooth = !settings.smooth; applySettings(); break;
    case MFullscreen: settings.fullscreen = !settings.fullscreen; applySettings(); break;
    case MShowFps: settings.show_fps = !settings.show_fps; break;
    case MMenuInGame: settings.menu_in_game = !settings.menu_in_game; break;
    case MSettings:
        edit = settings;
        dialog = Dialog::Settings;
        break;
    case MVisualizer:
        if (vis.isOpen()) vis.close(); else vis.open("Visualizer", 980, 720, window);
        break;
    case MManipulator:
        if (man.isOpen()) man.close(); else man.open("Manipulator", 640, 400, window);
        break;
    case MScreenshot: takeScreenshot(); break;
    case MControls:
        edit = settings;
        settings_tab = 3;
        dialog = Dialog::Settings;
        break;
    case MAbout: dialog = Dialog::About; break;
    default: break;
    }
}

void App::drawLibrary() {
    const ui::Theme& t = *ctx.theme;
    canvas.clear(t.face);
    const int W = canvas.width(), H = canvas.height();
    const int menu = ctx.menuBar({0, 0, W, 20}, menus());
    canvas.hline(0, 20, W, t.shadow);
    canvas.hline(0, 21, W, t.light);

    const int panel_w = W >= 760 ? 250 : 0;
    const Rect list{8, 30, W - 24 - panel_w - (panel_w ? 0 : -8), H - 30 - 34};
    std::vector<std::vector<std::string>> rows;
    rows.reserve(games.size());
    for (const auto& g : games) rows.push_back({g.title, g.valid ? g.chip : "?", g.region, g.valid ? sizeText(g.size) : "", g.file});
    const int title_w = std::max(160, list.w - 110 - 60 - 70 - 180);
    const std::vector<ui::Column> cols = {{"Title", title_w}, {"Board", 110}, {"Region", 60}, {"Size", 70}, {"File", 180}};
    const bool activate = ctx.listView(ui::id("library"), list, cols, rows, selected, scroll, dialog == Dialog::None && !ctx.popupOpen());
    if (activate && selected >= 0 && selected < (int)games.size()) startGame(games[selected].path);

    if (panel_w) {
        const Rect panel{W - 8 - panel_w, 26, panel_w, H - 26 - 34};
        const Rect info_box{panel.x, panel.y, panel.w, 196};
        ctx.groupBox(info_box, "Game");
        const GameEntry* g = (selected >= 0 && selected < (int)games.size()) ? &games[selected] : nullptr;
        int y = info_box.y + 22;
        const auto row = [&](const std::string& k, const std::string& v) {
            ctx.label({info_box.x + 12, y, 62, 18}, k);
            canvas.textIn({info_box.x + 76, y, info_box.w - 88, 18}, v, t.text, ui::FontId::Regular, -1);
            y += 19;
        };
        if (g) {
            canvas.textIn({info_box.x + 12, y, info_box.w - 24, 18}, g->title, t.text, ui::FontId::Bold, -1);
            y += 24;
            row("Board:", g->valid ? g->chip : "unreadable");
            row("Region:", g->region);
            row("Size:", g->valid ? sizeText(g->size) : "-");
            row("Saves:", g->battery ? "battery RAM" : "none");
            row("File:", g->file);
        } else {
            ctx.label({info_box.x + 12, y, info_box.w - 24, 18}, "Nothing selected.");
        }
        if (ctx.button(ui::id("lib.play"), {info_box.x + 12, info_box.y + info_box.h - 36, 100, 26}, "Play", g != nullptr, true) && g)
            startGame(g->path);
        if (ctx.button(ui::id("lib.open"), {info_box.x + 120, info_box.y + info_box.h - 36, 112, 26}, "Open ROM..."))
            onMenu(MOpenRom);

        const Rect quick{panel.x, info_box.y + info_box.h + 8, panel.w, 150};
        ctx.groupBox(quick, "Options");
        bool changed = false;
        changed |= ctx.checkbox(ui::id("q.vis"), {quick.x + 12, quick.y + 22, quick.w - 24, 20}, "Open Visualizer with game", settings.visualizer);
        changed |= ctx.checkbox(ui::id("q.man"), {quick.x + 12, quick.y + 44, quick.w - 24, 20}, "Open Manipulator with game", settings.manipulator);
        changed |= ctx.checkbox(ui::id("q.int"), {quick.x + 12, quick.y + 66, quick.w - 24, 20}, "Integer scaling", settings.integer_scale);
        changed |= ctx.checkbox(ui::id("q.fps"), {quick.x + 12, quick.y + 88, quick.w - 24, 20}, "Show frame rate", settings.show_fps);
        if (ctx.button(ui::id("q.settings"), {quick.x + 12, quick.y + quick.h - 32, 100, 24}, "Settings...")) onMenu(MSettings);
        if (ctx.button(ui::id("q.keys"), {quick.x + 120, quick.y + quick.h - 32, 100, 24}, "Controls...")) onMenu(MControls);
        if (changed) settings.save(settings_file);

        const Rect folders{panel.x, quick.y + quick.h + 8, panel.w, panel.y + panel.h - (quick.y + quick.h + 8)};
        if (folders.h > 70) {
            ctx.groupBox(folders, "Folders");
            int fy = folders.y + 22;
            for (const auto& f : settings.rom_folders) {
                if (fy + 18 > folders.y + folders.h - 36) break;
                canvas.textIn({folders.x + 12, fy, folders.w - 24, 18}, f, t.text, ui::FontId::Regular, -1);
                fy += 18;
            }
            if (ctx.button(ui::id("lib.addfolder"), {folders.x + 12, folders.y + folders.h - 32, 100, 24}, "Add Folder..."))
                onMenu(MAddFolder);
            if (ctx.button(ui::id("lib.refresh"), {folders.x + 120, folders.y + folders.h - 32, 100, 24}, "Refresh")) refreshLibrary();
        }
    }

    char count[64];
    std::snprintf(count, sizeof count, "%u game%s", (unsigned)games.size(), games.size() == 1 ? "" : "s");
    std::string status = SDL_GetTicks() < toast_until ? toast : "Double-click a game or press Enter to play.";
    ctx.statusBar({0, H - 24, W, 24}, {{count, 110}, {status, 0}, {std::string("Theme: ") + t.name, 130}});

    if (menu) onMenu(menu);
    if (dialog == Dialog::None && !ctx.popupOpen() && ctx.in.key(SDLK_RETURN) && false) onMenu(MPlay);
}

void App::drawGameOverlay() {
    const ui::Theme& t = *ctx.theme;
    const int W = canvas.width();
    const bool menu_shown = settings.menu_in_game && !settings.fullscreen;
    int top = 0;
    if (menu_shown) {
        const int menu = ctx.menuBar({0, 0, W, 20}, menus());
        top = 20;
        if (menu) onMenu(menu);
    }
    if (settings.show_fps || user_paused) {
        char text[64];
        if (user_paused) std::snprintf(text, sizeof text, "Paused");
        else std::snprintf(text, sizeof text, "%.1f fps", fps);
        const int tw = ui::Canvas::textWidth(text) + 12;
        const Rect box{6, top + 6, tw, 18};
        canvas.fill(box, t.face);
        canvas.thinBevel(box, t, false);
        canvas.textIn(box, text, t.text);
    }
    if (SDL_GetTicks() < toast_until) {
        const int tw = ui::Canvas::textWidth(toast) + 16;
        const Rect box{6, canvas.height() - 28, tw, 22};
        canvas.fill(box, t.face);
        canvas.bevel(box, t, false);
        canvas.textIn(box, toast, t.text);
    }
}

// ---------------------------------------------------------------- dialogs

void App::drawDialog() {
    switch (dialog) {
    case Dialog::Settings: settingsDialog(); break;
    case Dialog::About: aboutDialog(); break;
    case Dialog::Pause: pauseDialog(); break;
    case Dialog::Message: messageDialog(); break;
    case Dialog::PathEntry: pathDialog(); break;
    default: break;
    }
}

void App::messageDialog() {
    bool close = false;
    const int w = std::max(320, ui::Canvas::textWidth(message_text) + 40);
    const Rect c = ctx.beginDialog(message_title, std::min(w, canvas.width() - 20), 130, &close);
    ctx.label({c.x + 8, c.y + 8, c.w - 16, 40}, message_text);
    if (ctx.button(ui::id("msg.ok"), {c.x + c.w / 2 - 40, c.y + c.h - 32, 80, 26}, "OK", true, true) || close ||
        ctx.in.key(SDLK_RETURN) || ctx.in.key(SDLK_ESCAPE))
        dialog = Dialog::None;
}

void App::aboutDialog() {
    bool close = false;
    const Rect c = ctx.beginDialog("About Super Furamicom", 440, 300, &close);
    canvas.textIn({c.x, c.y + 6, c.w, 20}, "Super Furamicom " SF_VERSION_STRING, ctx.theme->text, ui::FontId::Bold, 0);
    const char* lines[] = {
        "A Super Nintendo / Super Famicom emulator.",
        "",
        "65C816, SPC700 and S-DSP, PPU with all eight modes,",
        "DMA/HDMA, SuperFX (GSU-1/2), SA-1, DSP-1 and MSU-1.",
        "",
        "Written from public hardware documentation and",
        "tested against public test ROMs.",
        "",
        "Released under the MIT license. Uses SDL2 (zlib license)",
        "and bitmap fonts made from DejaVu Sans.",
    };
    int y = c.y + 36;
    for (const char* l : lines) {
        ctx.label({c.x, y, c.w, 16}, l, 0);
        y += 16;
    }
    if (ctx.button(ui::id("about.ok"), {c.x + c.w / 2 - 40, c.y + c.h - 30, 80, 26}, "OK", true, true) || close ||
        ctx.in.key(SDLK_RETURN) || ctx.in.key(SDLK_ESCAPE))
        dialog = Dialog::None;
}

void App::pauseDialog() {
    bool close = false;
    const Rect c = ctx.beginDialog("Paused", 260, 252, &close);
    int y = c.y + 4;
    const auto btn = [&](const char* id, const char* text, bool def = false) {
        const bool hit = ctx.button(ui::id(id), {c.x + 20, y, c.w - 40, 26}, text, true, def);
        y += 31;
        return hit;
    };
    if (btn("p.resume", "Resume", true) || close || ctx.in.key(SDLK_ESCAPE)) dialog = Dialog::None;
    if (btn("p.reset", "Reset")) { sys.softReset(); dialog = Dialog::None; }
    if (btn("p.power", "Power Cycle")) { sys.powerCycle(); dialog = Dialog::None; }
    if (btn("p.shot", "Save Screenshot")) { takeScreenshot(); dialog = Dialog::None; }
    if (btn("p.settings", "Settings...")) { edit = settings; dialog = Dialog::Settings; }
    if (btn("p.library", "Back to Game List")) { stopGame(); dialog = Dialog::None; }
    if (btn("p.quit", "Quit")) running = false;
}

void App::askForPath(int purpose) {
    path_purpose = purpose;
    path_text.clear();
    dialog = Dialog::PathEntry;
    SDL_StartTextInput();
}

void App::pathDialog() {
    bool close = false;
    const Rect c = ctx.beginDialog(path_purpose == 0 ? "Open ROM" : "Add ROM Folder", 480, 140, &close);
    ctx.label({c.x + 4, c.y + 2, c.w - 8, 18}, path_purpose == 0 ? "Type the path of a ROM file:" : "Type the path of a folder with ROMs:");
    const bool enter = ctx.textField(ui::id("path.field"), {c.x + 4, c.y + 24, c.w - 8, 22}, path_text, true);
    const bool ok = ctx.button(ui::id("path.ok"), {c.x + c.w - 172, c.y + c.h - 30, 80, 26}, "OK", true, true) || enter;
    const bool cancel = ctx.button(ui::id("path.cancel"), {c.x + c.w - 84, c.y + c.h - 30, 80, 26}, "Cancel") || close ||
                        ctx.in.key(SDLK_ESCAPE);
    if (ok && !path_text.empty()) {
        SDL_StopTextInput();
        dialog = Dialog::None;
        if (path_purpose == 0) {
            startGame(path_text);
        } else if (fs::is_directory(path_text)) {
            settings.rom_folders.push_back(path_text);
            refreshLibrary();
            settings.save(settings_file);
        } else {
            showMessage("Folder not found", path_text);
        }
    } else if (cancel) {
        SDL_StopTextInput();
        dialog = Dialog::None;
    }
}

void App::settingsDialog() {
    bool close = false;
    const Rect c = ctx.beginDialog("Settings", std::min(560, canvas.width() - 20), std::min(470, canvas.height() - 20), &close);
    static const std::vector<std::string> tabs = {"Video", "Audio", "Emulation", "Controls", "Folders"};
    const Rect tab_area{c.x, c.y, c.w, c.h - 40};
    ctx.tabs(ui::id("set.tabs"), tab_area, tabs, settings_tab);
    const Rect p{tab_area.x + 14, tab_area.y + 32, tab_area.w - 28, tab_area.h - 44};
    int y = p.y;
    const auto check = [&](const char* id, const char* text, bool& v) {
        ctx.checkbox(ui::id(id), {p.x, y, p.w, 20}, text, v);
        y += 24;
    };
    const auto combo = [&](const char* id, const char* text, int& index, const std::vector<std::string>& items) {
        ctx.label({p.x, y, 150, 22}, text);
        ctx.combo(ui::id(id), {p.x + 160, y, 220, 22}, index, items);
        y += 30;
    };

    switch (settings_tab) {
    case 0: {
        combo("set.aspect", "Shape:", edit.aspect, {"Pixel aspect 8:7 (like a TV)", "Stretch to 4:3", "Square pixels"});
        int scale_index = edit.ui_scale - 1;
        combo("set.uiscale", "Interface size:", scale_index, {"100%", "200%", "300%"});
        edit.ui_scale = scale_index + 1;
        check("set.int", "Integer scaling (sharpest picture)", edit.integer_scale);
        check("set.smooth", "Smooth scaling", edit.smooth);
        check("set.vsync", "Wait for vertical sync", edit.vsync);
        check("set.full", "Fullscreen", edit.fullscreen);
        check("set.fps", "Show frame rate", edit.show_fps);
        check("set.menu", "Show the menu bar while playing", edit.menu_in_game);
        break;
    }
    case 1: {
        check("set.audio", "Sound output", edit.audio);
        ctx.label({p.x, y, 150, 22}, "Volume:");
        ctx.slider(ui::id("set.vol"), {p.x + 160, y, 220, 24}, edit.volume, 0, 100);
        ctx.label({p.x + 390, y, 50, 22}, std::to_string(edit.volume) + "%");
        y += 32;
        static const int latencies[] = {32, 48, 64, 96, 128};
        int li = 2;
        for (int i = 0; i < 5; ++i) if (latencies[i] == edit.latency_ms) li = i;
        combo("set.lat", "Buffer:", li, {"32 ms (fast PC)", "48 ms", "64 ms", "96 ms", "128 ms (safest)"});
        edit.latency_ms = latencies[li];
        check("set.interp", "Smooth samples (hardware-style interpolation)", edit.interpolation);
        check("set.echo", "Echo / reverb", edit.echo);
        y += 6;
        ctx.label({p.x, y, p.w, 18}, "Single voices can be muted in Tools > Manipulator.", -1, ui::FontId::Regular, false);
        break;
    }
    case 2: {
        combo("set.region", "Region:", edit.region, {"Automatic (from the ROM)", "NTSC, 60 Hz", "PAL, 50 Hz"});
        static const int fx[] = {100, 150, 200, 300, 400};
        int fi = 0;
        for (int i = 0; i < 5; ++i) if (fx[i] == edit.superfx_speed) fi = i;
        combo("set.fx", "SuperFX speed:", fi, {"100% (real hardware)", "150%", "200%", "300%", "400%"});
        edit.superfx_speed = fx[fi];
        int ff = edit.fast_forward - 2;
        combo("set.ff", "Fast forward:", ff, {"2x", "3x", "4x", "5x", "6x", "7x", "8x"});
        edit.fast_forward = ff + 2;
        static const int saves[] = {5, 10, 30, 60};
        int si = 1;
        for (int i = 0; i < 4; ++i) if (saves[i] == edit.save_interval) si = i;
        combo("set.save", "Write saves every:", si, {"5 seconds", "10 seconds", "30 seconds", "60 seconds"});
        edit.save_interval = saves[si];
        combo("set.ram", "RAM at power on:", edit.power_on_ram, {"Console pattern (55)", "All zeros", "Random"});
        check("set.limit", "Sprite limit (hardware flicker, 32 sprites / 34 tiles per line)", edit.sprite_limit);
        check("set.bg", "Pause when the window is in the background", edit.pause_unfocused);
        check("set.opp", "Allow left+right and up+down at the same time", edit.allow_opposite);
        y += 6;
        ctx.label({p.x, y, p.w, 18}, "The RAM pattern is used the next time the console is powered on.", -1, ui::FontId::Regular, false);
        break;
    }
    case 3: {
        ctx.label({p.x, y, p.w, 18}, "Click a key, then press the new key (Esc cancels).");
        y += 22;
        const int col_w = (p.w - 10) / 2;
        for (int i = 0; i < kButtonCount; ++i) {
            const int cx = p.x + (i % 2) * (col_w + 10);
            const int cy = y + (i / 2) * 26;
            ctx.label({cx, cy, 60, 22}, buttonTable()[i].name);
            const std::string key = binding == i ? "press a key..." : SDL_GetScancodeName(edit.keys[i]);
            if (ctx.button(ui::id("set.key", i), {cx + 62, cy, col_w - 66, 22}, key)) binding = i;
        }
        y += 6 * 26 + 8;
        for (int i = 0; i < HotCount; ++i) {
            const int cx = p.x + (i % 2) * (col_w + 10);
            const int cy = y + (i / 2) * 26;
            ctx.label({cx, cy, 120, 22}, hotkeyTable()[i].name);
            const std::string key = binding == 100 + i ? "press a key..." : SDL_GetScancodeName(edit.hotkeys[i]);
            if (ctx.button(ui::id("set.hot", i), {cx + 122, cy, col_w - 126, 22}, key)) binding = 100 + i;
        }
        y += ((HotCount + 1) / 2) * 26 + 4;
        ctx.checkbox(ui::id("set.pads"), {p.x, y, 260, 20}, "Use game controllers", edit.gamepads);
        if (ctx.button(ui::id("set.keydefaults"), {p.x + p.w - 130, y - 2, 130, 24}, "Default Keys")) {
            const Settings fresh;
            edit.keys = fresh.keys;
            edit.hotkeys = fresh.hotkeys;
        }
        break;
    }
    default: {
        ctx.label({p.x, y, p.w, 18}, "Games are listed from these folders (and their subfolders):");
        y += 24;
        static int folder_sel = 0, folder_scroll = 0;
        std::vector<std::vector<std::string>> rows;
        for (const auto& f : edit.rom_folders) rows.push_back({f});
        ctx.listView(ui::id("set.folders"), {p.x, y, p.w, p.h - 90}, {{"Folder", p.w - 20}}, rows, folder_sel, folder_scroll, false);
        const int by = p.y + p.h - 52;
        if (ctx.button(ui::id("set.addf"), {p.x, by, 100, 24}, "Add...")) {
            std::string path;
            if (nativePickFolder(path)) edit.rom_folders.push_back(path);
        }
        if (ctx.button(ui::id("set.remf"), {p.x + 108, by, 100, 24}, "Remove", !edit.rom_folders.empty()) && folder_sel >= 0 &&
            folder_sel < (int)edit.rom_folders.size())
            edit.rom_folders.erase(edit.rom_folders.begin() + folder_sel);
        ctx.label({p.x, by + 30, p.w, 18}, "Screenshots go to: " + edit.screenshot_folder, -1, ui::FontId::Regular, false);
        break;
    }
    }

    const bool ok = ctx.button(ui::id("set.ok"), {c.x + c.w - 260, c.y + c.h - 30, 80, 26}, "OK", true, true);
    const bool cancel = ctx.button(ui::id("set.cancel"), {c.x + c.w - 172, c.y + c.h - 30, 80, 26}, "Cancel") || close ||
                        (binding < 0 && ctx.in.key(SDLK_ESCAPE));
    const bool apply = ctx.button(ui::id("set.apply"), {c.x + c.w - 84, c.y + c.h - 30, 80, 26}, "Apply");
    if (ok || apply) {
        const bool folders_changed = edit.rom_folders != settings.rom_folders;
        settings = edit;
        applySettings();
        settings.save(settings_file);
        if (folders_changed) refreshLibrary();
    }
    if (ok || cancel) {
        binding = -1;
        dialog = in_game && !ok && !cancel ? Dialog::Pause : Dialog::None;
    }
}

// ---------------------------------------------------------------- native pickers

bool App::nativeOpenFile(std::string& out) {
#ifdef _WIN32
    SDL_SysWMinfo wm;
    SDL_VERSION(&wm.version);
    HWND owner = SDL_GetWindowWMInfo(window, &wm) ? wm.info.win.window : nullptr;
    char file[MAX_PATH] = "";
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = "SNES ROMs (*.sfc, *.smc)\0*.sfc;*.smc;*.swc;*.fig;*.bs\0All files\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = "Open ROM";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameA(&ofn)) {
        out = file;
        return true;
    }
    return false;
#else
    (void)out;
    return false;
#endif
}

bool App::nativePickFolder(std::string& out) {
#ifdef _WIN32
    SDL_SysWMinfo wm;
    SDL_VERSION(&wm.version);
    HWND owner = SDL_GetWindowWMInfo(window, &wm) ? wm.info.win.window : nullptr;
    BROWSEINFOA bi{};
    bi.hwndOwner = owner;
    bi.lpszTitle = "Choose a folder with SNES ROMs";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST id = SHBrowseForFolderA(&bi);
    if (!id) return false;
    char path[MAX_PATH] = "";
    const bool ok = SHGetPathFromIDListA(id, path);
    CoTaskMemFree(id);
    if (ok) out = path;
    return ok;
#else
    (void)out;
    return false;
#endif
}

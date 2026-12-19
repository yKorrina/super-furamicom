#include "app.hpp"

#include "perf_graph.hpp"
#include "sa1.hpp"
#include "superfx.hpp"
#include "version.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "windows_path.hpp"
#include "win32_ui.hpp"
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>
#include <mmsystem.h>
#include <d3d11.h>
#include <SDL2/SDL_syswm.h>
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
#endif

namespace fs = std::filesystem;
using ui::Rect;

namespace {

Device automaticDevice(int port, const Cartridge& cart);

std::atomic<int> g_volume{80};
constexpr int kMenuHeight = 24;

double seconds() {
    return (double)SDL_GetPerformanceCounter() / (double)SDL_GetPerformanceFrequency();
}

// Precise wait for frame delay and timer pacing. On Windows a high-resolution
// waitable timer avoids 15 ms Sleep oversleeps; the last fraction of a
// millisecond is yielded so wake-up lands right on time.
void sleepFor(double wait) {
    const double end = seconds() + wait;
#ifdef _WIN32
    static HANDLE hi_timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    for (;;) {
        const double left = end - seconds();
        if (left <= 0.0) return;
        if (hi_timer && left > 0.001) {
            LARGE_INTEGER due{};
            due.QuadPart = -(LONGLONG)((left - 0.0006) * 1e7);
            if (due.QuadPart < 0 && SetWaitableTimer(hi_timer, &due, 0, nullptr, nullptr, FALSE)) {
                WaitForSingleObject(hi_timer, INFINITE);
                continue;
            }
        } else if (!hi_timer && left > 0.002) {
            SDL_Delay((Uint32)((left - 0.0015) * 1000.0));
            continue;
        }
        if (left > 0.0002) Sleep(0);
    }
#else
    for (;;) {
        const double left = end - seconds();
        if (left <= 0.0) return;
        if (left > 0.002) SDL_Delay((Uint32)((left - 0.0015) * 1000.0));
        else SDL_Delay(0);
    }
#endif
}

#include "icon_data.inc"

std::string baseDir() {
    std::string base;
    if (char* p = SDL_GetBasePath()) {
        base = p;
        SDL_free(p);
    }
    return base;
}

} // namespace

#ifdef _WIN32
App::App() = default;
App::~App() = default;

struct App::WindowMotion {
    static void watch(App& app, SDL_Window* window) {
        SDL_SysWMinfo wm{};
        SDL_VERSION(&wm.version);
        if (SDL_GetWindowWMInfo(window, &wm) && wm.subsystem == SDL_SYSWM_WINDOWS)
            SetWindowSubclass(wm.info.win.window, proc, 0, reinterpret_cast<DWORD_PTR>(&app));
    }

    static LRESULT CALLBACK proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data) {
        static char timer;
        const auto timer_id = reinterpret_cast<UINT_PTR>(&timer);
        auto& app = *reinterpret_cast<App*>(data);
        switch (message) {
        case WM_ENTERSIZEMOVE:
            if (app.pumping_native_events && app.in_game) {
                app.drag_pacer.setGameRate(app.sys.frameRate());
                app.drag_pacer.restart(seconds());
                app.drag_advanced = false;
                SetTimer(hwnd, timer_id, USER_TIMER_MINIMUM, nullptr);
            }
            break;
        case WM_TIMER:
            if (wp == timer_id) {
                app.tickWindowMotion();
                return 0;
            }
            break;
        case WM_EXITSIZEMOVE:
            KillTimer(hwnd, timer_id);
            if (app.drag_advanced) {
                app.pacer.restart(seconds());
                app.perf.interrupt();
                app.drag_advanced = false;
            }
            break;
        case WM_NCDESTROY:
            KillTimer(hwnd, timer_id);
            RemoveWindowSubclass(hwnd, proc, id);
            break;
        }
        return DefSubclassProc(hwnd, message, wp, lp);
    }
};

void App::trackWindowMotion(void* hwnd) {
    SetWindowSubclass(static_cast<HWND>(hwnd), WindowMotion::proc, 0, reinterpret_cast<DWORD_PTR>(this));
}

void App::tickWindowMotion() {
    if (!pumping_native_events || drag_ticking || !running || !canRun()) return;
    const int frames = drag_pacer.framesDue(seconds());
    if (!frames) return;
    drag_ticking = drag_advanced = true;
    emulate(frames);
    if (!(SDL_GetWindowFlags(window) & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED))) {
        int w = 0, h = 0;
        SDL_GetRendererOutputSize(renderer, &w, &h);
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
        drawGame(w, h);
        // Paint the last overlay without dispatching any UI actions from the native loop.
        if (ui_tex && ui_rows_bottom > ui_rows_top) {
            const SDL_Rect rows{0, ui_rows_top, ui_tex_w, ui_rows_bottom - ui_rows_top};
            SDL_RenderCopy(renderer, ui_tex, &rows, &rows);
        }
        present();
    }
    drag_ticking = false;
}
#endif

int App::run(const Options& options) {
    if (!init(options)) return 1;
    if (!options.rom.empty() && startGame(options.rom) && !options.state_path.empty()) loadStateFile(options.state_path);
    if (first_run && !in_game) startSetup();
    if (options.visualizer) settings.visualizer = true;
    if (options.manipulator) settings.manipulator = true;
    if (in_game) {
        if (settings.visualizer) openTool(vis, "Visualizer", 980, 720);
        if (settings.manipulator) openTool(man, "Manipulator", 720, 480);
    }

    fps_since = SDL_GetTicks();
#ifdef SF_DEV_HOOKS
    if (const char* mt = std::getenv("SF_MANTAB")) man.selectTab(std::atoi(mt));
    if (const char* vt = std::getenv("SF_VISTAB")) {
        const char* view = std::getenv("SF_VISVIEW");
        vis.selectTab(std::atoi(vt), view ? std::atoi(view) : 0);
    }
    // development aid: SF_SNAPSHOT=file.bmp SF_FRAMES=n [SF_DIALOG=settings|about|pause|controls|netplay] [SF_MENU=n]
    const char* snap = std::getenv("SF_SNAPSHOT");
    int snap_frames = std::getenv("SF_FRAMES") ? std::atoi(std::getenv("SF_FRAMES")) : 30;
    if (const char* d = std::getenv("SF_DIALOG")) {
        const std::string which = d;
        if (which == "settings") onMenu(MSettings);
        if (which == "controls") onMenu(MControls);
        if (which == "about") dialog = Dialog::About;
        if (which == "pause") dialog = Dialog::Pause;
        if (which == "netplay") dialog = Dialog::Netplay;
        if (which == "setup") {
            startSetup();
            if (const char* pg = std::getenv("SF_SETUP_PAGE")) setup_page = std::atoi(pg);
            setup_custom = setup_page >= 2;
        }
        if (const char* adv = std::getenv("SF_ADVANCED")) edit.show_advanced = settings.show_advanced = std::atoi(adv) != 0;
        if (const char* tab = std::getenv("SF_TAB")) settings_tab = std::atoi(tab);
    }
#endif
    bool was_active = false;
    while (running) {
        pumpEvents(!canRun());
        if (!running) break;
        if (display_changed) {
            display_changed = false;
            pacer.setDisplay(displayRefresh(), settings.vsync);
        }
#ifdef SF_DEV_HOOKS
        if (const char* m = std::getenv("SF_MENU")) {
            ctx.in.mx = std::atoi(m);
            ctx.in.my = 10;
            if (snap_frames == 2) { ctx.in.pressed = true; ctx.in.down = true; }
        }
        // SF_CLICKS="x,y;x,y;..." clicks one point every fourth frame
        if (const char* cl = std::getenv("SF_CLICKS")) {
            static std::vector<std::pair<int, int>> points;
            static int tick = 0;
            if (points.empty())
                for (const char* q = cl; *q;) {
                    int x = 0, y = 0, used = 0;
                    if (std::sscanf(q, "%d,%d%n", &x, &y, &used) != 2) break;
                    points.push_back({x, y});
                    q += used;
                    if (*q == ';') ++q;
                }
            const int k = tick++ - 4;
            if (k >= 0 && k / 4 < (int)points.size()) {
                ctx.in.mx = points[k / 4].first;
                ctx.in.my = points[k / 4].second;
                if (k % 4 == 0) ctx.in.pressed = ctx.in.down = true;
                if (k % 4 == 1) { ctx.in.released = true; ctx.in.down = false; }
            }
        }
#endif
        bool active = canRun();
        if (active && !was_active) pacer.restart(seconds());

        double wait = 0.0, wait_start = 0.0;
        if (active) {
            // start the frame as late as is safe, then read the freshest input
            wait_start = seconds();
            wait = pacer.waitTime(wait_start);
            if (wait > 0.0) {
                sleepFor(wait);
                pumpEvents(false);
                if (!running) break;
                active = canRun();
            }
        }
        if (active != was_active) audio_out.restart();
        was_active = active;

        const bool measure = active && (settings.show_frametime || vis.showingPerf() || man.showingPerf());
        if (!measure) perf.interrupt();
        double work_start = 0.0;
        bool measure_frame = false;
        if (active) {
            work_start = seconds();
            const int frames = pacer.framesDue(work_start);
            emulate(frames);
            measure_frame = measure && frames > 0 && new_frame;
        }
        if (mouse_captured && !allowsGamePointer()) captureMouse(false);
        draw();
        updateCursor();
        if (active && pacer.videoSync()) SDL_RenderFlush(renderer);
        const double submitted = active ? seconds() : 0.0;
        if (active) pacer.workDone(submitted - work_start);
        present();
        if (active) {
            const double presented = seconds();
            pacer.presented(presented, submitted, wait);
            if (measure_frame)
                perf.record(presented, submitted - work_start,
                            (wait > 0.0 ? work_start - wait_start : 0.0) + presented - submitted,
                            audio_dev && !sound_held ? float(audio_out.depthMs()) : 0.0f);
            watchSpeed();
        }
#ifdef SF_DEV_HOOKS
        if (snap && --snap_frames == 1) dev_snapshot = snap;
#endif
        const uint32_t now = SDL_GetTicks();
        if (now - last_tool_draw >= 33) {
            last_tool_draw = now;
            vis.setTheme(*ctx.theme);
            man.setTheme(*ctx.theme);
            if (vis.isOpen()) {
                PerfDisplay timing{};
                if (vis.showingPerf()) {
                    timing = {in_game ? sys.frameRate() : 0.0, pacer.frameDelay() * 1000.0, pacer.videoSync(),
                              !sound_held && trace_path.empty() && !net.active() && !man.hasFreezes() ? run_ahead_now : 0};
                }
                vis.draw(sys, perf, settings, timing, in_game);
            }
            if (man.isOpen() && man.draw(sys, settings, perf, ahead, in_game, net.active())) applySettings();
        }
        if (in_game && now - last_save_check >= (uint32_t)settings.save_interval * 1000u) {
            last_save_check = now;
            if (ahead.flushSave(sys)) {
                notify(sys.hasFlashPack() ? "Game saved" : "Game saved to " + fs::path(sys.savePath()).filename().string());
            }
        }
    }
    shutdown();
    return 0;
}

bool App::canRun() const {
    if (!in_game) return false;
    if (net.active()) return true;
#ifdef _WIN32
    const bool modeless = native_ui && native_ui->hasModelessDialog();
    if (user_paused || (modeless ? dialog == Dialog::Pause : dialog != Dialog::None || ctx.popupOpen()))
        return false;
    if (!settings.pause_unfocused) return true;
    DWORD foreground_process = 0;
    if (HWND foreground = GetForegroundWindow())
        GetWindowThreadProcessId(foreground, &foreground_process);
    return foreground_process == GetCurrentProcessId();
#else
    return !user_paused && dialog == Dialog::None && !ctx.popupOpen() &&
           (!settings.pause_unfocused || SDL_GetKeyboardFocus() == window || vis.isOpen() || man.isOpen());
#endif
}

double App::displayRefresh() const {
    SDL_DisplayMode mode{};
    const int display = std::max(0, SDL_GetWindowDisplayIndex(window));
    if (SDL_GetCurrentDisplayMode(display, &mode) != 0 || mode.refresh_rate <= 0) return 0.0;
    // 59, 119 and so on are the 1000/1001 rates
    if (mode.refresh_rate % 10 == 9) return (mode.refresh_rate + 1) * 1000.0 / 1001.0;
    return mode.refresh_rate;
}

// Keep at most one frame queued in the graphics driver. By default Windows
// lets three pile up, and each one is another frame of lag.
void App::shortenSwapQueue() {
    SDL_RendererInfo info{};
    if (SDL_GetRendererInfo(renderer, &info) != 0 || !info.name) return;
    const std::string name = info.name;
#ifdef _WIN32
    if (name == "direct3d11") {
        if (ID3D11Device* device = SDL_RenderGetD3D11Device(renderer)) {
            static const GUID kDXGIDevice1 = {0x77db970f, 0x6276, 0x48ba, {0xba, 0x28, 0x07, 0x01, 0x43, 0xb4, 0x39, 0x2c}};
            IDXGIDevice1* dxgi = nullptr;
            if (SUCCEEDED(device->QueryInterface(kDXGIDevice1, reinterpret_cast<void**>(&dxgi))) && dxgi) {
                dxgi->SetMaximumFrameLatency(1);
                dxgi->Release();
            }
            device->Release();
        }
    }
#endif
    // with OpenGL, waiting for the GPU after each swap does the same job
    gl_finish = nullptr;
    if (name.rfind("opengl", 0) == 0) gl_finish = reinterpret_cast<void (*)()>(SDL_GL_GetProcAddress("glFinish"));
}

void App::watchSpeed() {
    // input changes make run-ahead redo frames; drop it if this PC can't keep up
    if (run_ahead_now == 0 || man.hasFreezes()) return;
    const double budget = 1.0 / sys.frameRate();
    if (pacer.workPeak() > budget * 0.8) {
        if (++slow_frames > 180) {
            --run_ahead_now;
            slow_frames = 0;
            notify(run_ahead_now ? "Run-ahead lowered to " + std::to_string(run_ahead_now) +
                                   (run_ahead_now == 1 ? " frame" : " frames") + " to keep full speed"
                                 : "Run-ahead turned off to keep full speed");
        }
    } else {
        slow_frames = 0;
    }
}

bool App::init(const Options& options) {
    settings_file = settingsPath();
    if (!settings.load(settings_file)) {
        if (settings.importOld(baseDir())) settings.save(settings_file);
        else first_run = true;
    }
    if (options.fullscreen) settings.fullscreen = true;
    trace_path = options.trace_path;
    if (settings.rom_folders.empty()) {
        const std::string base = baseDir();
        settings.rom_folders.push_back(base.empty() ? "." : base);
        if (fs::is_directory(base + "roms")) settings.rom_folders.push_back(base + "roms");
    }

    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    SDL_SetHint("SDL_WINDOWS_DPI_AWARENESS", "permonitorv2");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }
#ifdef _WIN32
    OleInitialize(nullptr);
    timeBeginPeriod(1);
#endif
    scale = pickScale();
    window = SDL_CreateWindow("Super Furamicom", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, (int)(settings.window_w * scale),
                              (int)(settings.window_h * scale), SDL_WINDOW_RESIZABLE);
    if (!window) {
        std::fprintf(stderr, "can't open a window: %s\n", SDL_GetError());
        return false;
    }
#ifdef _WIN32
    WindowMotion::watch(*this, window);
#endif
    if (SDL_Surface* icon = SDL_CreateRGBSurfaceWithFormatFrom((void*)kIcon32, 32, 32, 32, 32 * 4, SDL_PIXELFORMAT_ARGB8888)) {
        SDL_SetWindowIcon(window, icon);
        SDL_FreeSurface(icon);
    }
#ifdef _WIN32
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "direct3d11");
#endif
    renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | (settings.vsync ? SDL_RENDERER_PRESENTVSYNC : 0));
    if (!renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer) {
        std::fprintf(stderr, "can't create a renderer: %s\n", SDL_GetError());
        return false;
    }
#ifdef _WIN32
    SDL_SysWMinfo wm{};
    SDL_VERSION(&wm.version);
    if (SDL_GetWindowWMInfo(window, &wm) && wm.subsystem == SDL_SYSWM_WINDOWS) {
        native_ui = std::make_unique<Win32Ui>(*this);
        if (!native_ui->init(wm.info.win.window)) native_ui.reset();
    }
#endif
    shortenSwapQueue();
    SDL_SetThreadPriority(SDL_THREAD_PRIORITY_HIGH);
    SDL_EventState(SDL_DROPFILE, SDL_ENABLE);
    applySettings();
    openPads();
    refreshLibrary();
    return true;
}

void App::shutdown() {
    if (in_game) stopGame();
    if (window && !settings.fullscreen) {
        int w = 0, h = 0;
        SDL_GetWindowSize(window, &w, &h);
        settings.window_w = (int)(w / scale);
        settings.window_h = (int)(h / scale);
    }
    settings.save(settings_file);
    vis.close(sys.bus);
    man.close();
    closeAudio();
    for (auto* p : pads) SDL_GameControllerClose(p);
    pads.clear();
    if (game_tex) SDL_DestroyTexture(game_tex);
    if (crt_tex) SDL_DestroyTexture(crt_tex);
    if (sharp_tex) SDL_DestroyTexture(sharp_tex);
    if (ui_tex) SDL_DestroyTexture(ui_tex);
    if (crosshair) {
        SDL_FreeCursor(crosshair);
        crosshair = nullptr;
    }
    if (renderer) SDL_DestroyRenderer(renderer);
#ifdef _WIN32
    native_ui.reset();
#endif
    if (window) SDL_DestroyWindow(window);
#ifdef _WIN32
    timeEndPeriod(1);
    OleUninitialize();
#endif
    SDL_Quit();
}

float App::pickScale() const {
    if (settings.ui_scale > 0) return settings.ui_scale / 100.0f;
    float dpi = 96.0f;
    const int display = window ? SDL_GetWindowDisplayIndex(window) : 0;
    float ddpi = 0, hdpi = 0, vdpi = 0;
    if (SDL_GetDisplayDPI(std::max(0, display), &ddpi, &hdpi, &vdpi) == 0 && hdpi > 0) dpi = hdpi;
    return std::clamp(std::round(dpi / 96.0f * 4.0f) / 4.0f, 1.0f, 3.0f);
}

void App::applySettings() {
    ctx.theme = &ui::themeAt(ui::findTheme(settings.theme));
    scale = pickScale();
    SDL_SetWindowMinimumSize(window, (int)(640 * scale), (int)(480 * scale));
    canvas.setScale(scale);
    vis.setScale(scale);
    man.setScale(scale);
#ifdef _WIN32
    if (native_ui && in_game && settings.fullscreen) native_ui->setMenuVisible(false);
#endif
    SDL_SetWindowFullscreen(window, settings.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
#if SDL_VERSION_ATLEAST(2, 0, 18)
    SDL_RenderSetVSync(renderer, settings.vsync ? 1 : 0);
#endif
    g_volume = settings.volume;
    rewind.setCapacity((std::size_t)settings.rewind_seconds * 30);
    run_ahead_now = settings.run_ahead;
    slow_frames = 0;
    pacer.setFrameDelay(settings.frame_delay);
    display_changed = true;
    sys.apu.setInterpolation(settings.interpolation);
    if (!net.active()) {
        if (in_game) ahead.settle(sys);
        sys.setRegion((System::RegionChoice)settings.region);
        sys.bus.setPowerOnRAM((Bus::PowerOnRAM)settings.power_on_ram);
        sys.ppu.setSpriteLimit(settings.sprite_limit);
        sys.apu.setEchoEnabled(settings.echo);
        if (sys.cart && sys.cart->superfx()) sys.cart->superfx()->setSpeedPercent(settings.superfx_speed);
    }
    if (settings.audio && !audio_dev) openAudio();
    if (!settings.audio && audio_dev) closeAudio();
    if (audio_dev && settings.audio_ms != audio_ms_now) {
        SDL_LockAudioDevice(audio_dev);
        audio_out.configure(audio_rate, settings.audio_ms * APU::kSampleRate / 1000);
        SDL_UnlockAudioDevice(audio_dev);
        audio_ms_now = settings.audio_ms;
    }
    choosePorts();
    ensureTextures();
    new_frame = true;
}

void App::audioCallback(void* user, Uint8* stream, int len) {
    auto* self = static_cast<App*>(user);
    self->audio_out.render(self->sys.apu, reinterpret_cast<int16_t*>(stream), (std::size_t)len / 4, g_volume.load());
}

void App::openAudio() {
    SDL_AudioSpec want{}, got{};
    want.freq = 48000;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 256;
#ifdef SF_DEV_HOOKS
    if (const char* n = std::getenv("SF_AUDIO_SAMPLES")) want.samples = (Uint16)std::atoi(n);
#endif
    want.callback = &App::audioCallback;
    want.userdata = this;
    audio_dev = SDL_OpenAudioDevice(nullptr, 0, &want, &got, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
    if (!audio_dev) {
        notify(std::string("No sound: ") + SDL_GetError());
        return;
    }
    audio_rate = got.freq;
    audio_out.configure(audio_rate, settings.audio_ms * APU::kSampleRate / 1000);
    audio_ms_now = settings.audio_ms;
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

void App::openTool(ToolWindow& tool, const char* title, int width, int height) {
    if (!tool.open(title, width, height, window)) return;
    if (&tool == &man) SDL_SetWindowMinimumSize(SDL_GetWindowFromID(tool.windowID()), (int)(600 * scale), (int)(408 * scale));
#ifdef _WIN32
    WindowMotion::watch(*this, SDL_GetWindowFromID(tool.windowID()));
#endif
}

void App::ensureTextures() {
    if (!game_tex) {
        game_tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, PPU::kWidth, PPU::kHeight);
        new_frame = true;
    }
    SDL_SetTextureScaleMode(game_tex, settings.filter == 2 ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
    sharp_dirty = true;
}

// Sharp scaling: blow the picture up by whole numbers with plain pixels, then
// let the last, fractional step blend. Every pixel comes out the same size
// and scrolling doesn't shimmer, without the blur of smooth scaling.
void App::drawPicture(const SDL_Rect& src, const SDL_Rect& dst) {
    if (settings.crt && crt_tex) {
        SDL_SetTextureScaleMode(crt_tex, crt_tex_w == dst.w && crt_tex_h == dst.h ?
                               SDL_ScaleModeNearest : SDL_ScaleModeLinear);
        SDL_RenderCopy(renderer, crt_tex, nullptr, &dst);
        return;
    }
    const int fx = dst.w / src.w, fy = dst.h / src.h;
    const bool whole = dst.w % src.w == 0 && dst.h % src.h == 0;
    if (settings.filter != 0 || whole || fx < 1 || fy < 1) {
        SDL_RenderCopy(renderer, game_tex, &src, &dst);
        return;
    }
    const int w = src.w * fx, h = src.h * fy;
    if (!sharp_tex || sharp_w != w || sharp_h != h) {
        if (sharp_tex) SDL_DestroyTexture(sharp_tex);
        sharp_tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, w, h);
        if (!sharp_tex) {
            SDL_RenderCopy(renderer, game_tex, &src, &dst);
            return;
        }
        SDL_SetTextureScaleMode(sharp_tex, SDL_ScaleModeLinear);
        sharp_w = w;
        sharp_h = h;
        sharp_dirty = true;
    }
    if (sharp_dirty) {
        SDL_SetRenderTarget(renderer, sharp_tex);
        SDL_RenderCopy(renderer, game_tex, &src, nullptr);
        SDL_SetRenderTarget(renderer, nullptr);
        sharp_dirty = false;
    }
    SDL_RenderCopy(renderer, sharp_tex, nullptr, &dst);
}

void App::refreshLibrary() {
    const GameEntry* current = selectedGame();
    const std::string keep = current ? current->path : std::string();
    library_stamp = libraryStamp(settings.rom_folders);
    games = scanLibrary(settings.rom_folders);
    updateShown();
    selected = 0;
    for (int i = 0; i < (int)shown.size(); ++i)
        if (games[shown[i]].path == keep) selected = i;
}

void App::addRomFolder(const std::string& path) {
    std::error_code ec;
    for (const auto& f : settings.rom_folders)
        if (f == path || fs::equivalent(f, path, ec)) {
            refreshLibrary();
            return;
        }
    settings.rom_folders.push_back(path);
    settings.save(settings_file);
    const std::size_t before = games.size();
    refreshLibrary();
    const std::size_t added = games.size() - std::min(before, games.size());
    notify(added == 1 ? "1 game added" : std::to_string(added) + " games added");
}

void App::updateShown() {
    shown.clear();
    std::string needle = filter;
    const auto lower = [](unsigned char c) { return (char)std::tolower(c); };
    std::transform(needle.begin(), needle.end(), needle.begin(), lower);
    for (int i = 0; i < (int)games.size(); ++i) {
        std::string hay = games[i].title + " " + games[i].file;
        std::transform(hay.begin(), hay.end(), hay.begin(), lower);
        if (needle.empty() || hay.find(needle) != std::string::npos) shown.push_back(i);
    }
    selected = std::clamp(selected, 0, std::max(0, (int)shown.size() - 1));
#ifdef _WIN32
    if (native_ui) native_ui->invalidateLibrary();
#endif
}

const GameEntry* App::selectedGame() const {
    if (selected < 0 || selected >= (int)shown.size()) return nullptr;
    const int i = shown[selected];
    return i >= 0 && i < (int)games.size() ? &games[i] : nullptr;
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
    perf.reset();
    settings.addRecent(path);
    applySettings();
    sys.apu.clearAudio();
    rewind.clear();
    ahead.forget();
    rewind.setCapacity((std::size_t)settings.rewind_seconds * 30);
    pacer.setGameRate(sys.frameRate());
    auto_port[0] = automaticDevice(0, *sys.cart);
    auto_port[1] = automaticDevice(1, *sys.cart);
    // Yoshi's Safari asks for the Super Scope's turbo switch to be on
    scope_turbo = sys.cart->info().title.find("YOSHI'S SAFARI") != std::string::npos;
    choosePorts();
    crash_reported = false;
    crash_check = lost_count = 0;
    last_save_check = SDL_GetTicks();
    const std::string title = sys.cart->info().title.empty() ? fs::path(path).stem().string() : sys.cart->info().title;
    SDL_SetWindowTitle(window, ("Super Furamicom - " + title).c_str());
    if (!sys.cart->notice().empty()) showMessage("Missing part", sys.cart->notice());
    else if (!sys.cart->info().checksum_ok) notify("Note: the ROM checksum doesn't match its header");
    return true;
}

void App::stopGame() {
    if (!in_game) return;
    captureMouse(false);
    net.stop();
    ahead.settle(sys);
    sys.flushSave();
    in_game = false;
    perf.reset();
    man.clearFreezes();
    sys.bus.setTraceEnabled(false);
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

void App::saveSlot() {
    if (!in_game) return;
    // while running ahead, the console shows a frame that hasn't really happened yet
    const std::vector<uint8_t> data = ahead.active() ? ahead.realState() : sys.saveState();
    const std::string path = sys.statePath(settings.state_slot);
    SDL_RWops* f = SDL_RWFromFile(path.c_str(), "wb");
    const bool ok = f && SDL_RWwrite(f, data.data(), 1, data.size()) == data.size();
    if (f) SDL_RWclose(f);
    notify(ok ? "Saved state " + std::to_string(settings.state_slot) : "Couldn't write " + path);
}

void App::loadSlot() {
    if (!in_game) return;
    const std::string path = sys.statePath(settings.state_slot);
    if (!fs::exists(path)) {
        notify("State " + std::to_string(settings.state_slot) + " is empty");
        return;
    }
    if (loadStateFile(path)) notify("Loaded state " + std::to_string(settings.state_slot));
}

bool App::loadStateFile(const std::string& path) {
    if (!in_game) return false;
    std::vector<uint8_t> data;
    if (SDL_RWops* f = SDL_RWFromFile(path.c_str(), "rb")) {
        const Sint64 size = SDL_RWsize(f);
        if (size > 0) {
            data.resize((std::size_t)size);
            if (SDL_RWread(f, data.data(), 1, data.size()) != data.size()) data.clear();
        }
        SDL_RWclose(f);
    }
    std::string error;
    if (data.empty()) error = "Couldn't read " + fs::path(path).filename().string();
    if (error.empty() && sys.loadState(data, error)) {
        ahead.forget();
        sys.apu.clearAudio();
        notify("Loaded " + fs::path(path).filename().string());
        return true;
    }
    notify(error);
    return false;
}

// When a game crashes into empty memory, keep a state from a little before it
// so the problem can be looked at (and the player can rewind past it).
void App::checkForCrash() {
    if (crash_reported || !in_game || ++crash_check < 30) return;
    crash_check = 0;
    lost_count = sys.cpuLost() ? lost_count + 1 : 0;
    if (lost_count < 2) return;
    crash_reported = true;
    std::vector<uint8_t> before;
    std::string saved;
    if (rewind.peek(300, before)) {
        const std::string path = sys.basePath() + "-before-crash.st";
        if (SDL_RWops* f = SDL_RWFromFile(path.c_str(), "wb")) {
            if (SDL_RWwrite(f, before.data(), 1, before.size()) == before.size()) saved = fs::path(path).filename().string();
            SDL_RWclose(f);
        }
    }
    char where[32];
    std::snprintf(where, sizeof where, "$%06X", (unsigned)sys.cpu.getProgramCounter());
    std::string text = std::string("The game's CPU ran off into empty memory at ") + where + ". That's most likely an emulation bug.";
    if (!saved.empty())
        text += " A save state from about 10 seconds earlier was written to " + saved +
                ". Hold the rewind key to go back, or drop that file on this window to load it.";
    showMessage("The game crashed", text);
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

namespace {

bool romHas(const std::vector<uint8_t>& rom, const char* text) {
    const std::size_t n = std::strlen(text);
    return std::search(rom.begin(), rom.end(), text, text + n) != rom.end();
}

// What a game needs plugged in when the port is left on Automatic. Only games
// that can't be played with a pad get anything else: many mouse games turn
// the pad off once they see a mouse.
Device automaticDevice(int port, const Cartridge& cart) {
    std::string title = cart.info().title;
    for (char& ch : title) ch = (char)std::toupper((unsigned char)ch);
    const auto named = [&](const char* t) { return title.find(t) != std::string::npos; };
    if (port == 0) {
        if ((named("MARIO") && named("PAINT")) || named("MARIO&WARIO") || named("MARIO AND WARIO")) return Device::Mouse;
        return Device::Pad;
    }
    if (named("BATTLE CLASH") || named("SPACE BAZOOKA") || named("SUPER SCOPE") || named("SUPERSCOPE") || named("YOSHI'S SAFARI") ||
        named("X ZONE") || named("X-ZONE") || named("BAZOOKA BLITZKRIEG") || named("METAL COMBAT") ||
        romHas(cart.romData(), "START OF SCOPE BIOS"))
        return Device::SuperScope;
    return Device::Pad;
}

} // namespace

void App::choosePorts() {
    if (!in_game || !sys.cart) return;
    static const Device kPort1[] = {Device::Pad, Device::Pad, Device::Mouse};
    static const Device kPort2[] = {Device::Pad, Device::Pad, Device::Mouse, Device::SuperScope, Device::Multitap};
    for (int i = 0; i < 2; ++i) {
        const int choice = i == 0 ? settings.port1 : settings.port2;
        Device d = choice == 0 ? auto_port[i] : (i == 0 ? kPort1[choice] : kPort2[choice]);
        if (net.active()) d = Device::Pad;           // netplay sends pads only
        if (sys.bus.port(i).device() != d) {
            ahead.settle(sys);
            sys.bus.port(i).setDevice(d);
        }
        port_device[i] = d;
    }
    if (port_device[0] != Device::Mouse && port_device[1] != Device::Mouse) captureMouse(false);
}

bool App::overPicture(int x, int y) const {
    return x >= picture.x && y >= picture.y && x < picture.x + picture.w && y < picture.y + picture.h;
}

bool App::allowsGamePointer() const {
#ifdef _WIN32
    if (native_ui && native_ui->hasModelessDialog()) return dialog != Dialog::Pause;
#endif
    return dialog == Dialog::None;
}

void App::captureMouse(bool on) {
    if (on == mouse_captured) return;
    mouse_captured = on;
    mouse_wait_release = on;
    mouse_dx = mouse_dy = 0.0f;
    SDL_SetRelativeMouseMode(on ? SDL_TRUE : SDL_FALSE);
    if (on) notify("Esc frees the mouse");
}

// The Super Scope aims where the pointer is, so it gets a crosshair there.
void App::updateCursor() {
    int x = 0, y = 0;
    SDL_GetMouseState(&x, &y);
    bool want = in_game && allowsGamePointer() && port_device[1] == Device::SuperScope && overPicture(x, y);
#ifdef _WIN32
    want = want && SDL_GetMouseFocus() == window;
#endif
    if (want == crosshair_shown) return;
    crosshair_shown = want;
    if (want && !crosshair) crosshair = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_CROSSHAIR);
    SDL_SetCursor(want && crosshair ? crosshair : SDL_GetDefaultCursor());
}

Inputs App::gatherInput() {
    Inputs in{};
    int mx = 0, my = 0;
    const uint32_t mb = SDL_GetMouseState(&mx, &my);
    const bool playing = allowsGamePointer() && SDL_GetKeyboardFocus() == window;
    for (int i = 0; i < 2; ++i) {
        PortInput& p = in[i];
        switch (port_device[i]) {
        case Device::Multitap:
            // port 2's adaptor holds players 2-5; in port 1 it would hold 1-4
            for (int k = 0; k < 4; ++k) p.pads[k] = padState(i == 1 ? k + 1 : k);
            break;
        case Device::Mouse: {
            if (!mouse_captured || !playing) break;
            // one count per picture pixel at the slowest setting
            const float zoom = picture.w > 0 ? picture.w / 256.0f : 1.0f;
            const int dx = (int)(mouse_dx / zoom), dy = (int)(mouse_dy / zoom);
            mouse_dx -= dx * zoom;
            mouse_dy -= dy * zoom;
            p.dx = (int16_t)std::clamp(dx, -1000, 1000);
            p.dy = (int16_t)std::clamp(dy, -1000, 1000);
            if (mouse_wait_release) {
                if (!(mb & SDL_BUTTON_LMASK)) mouse_wait_release = false;
            } else if (mb & SDL_BUTTON_LMASK) {
                p.buttons |= PortInput::MouseLeft;
            }
            if (mb & SDL_BUTTON_RMASK) p.buttons |= PortInput::MouseRight;
            break;
        }
        case Device::SuperScope: {
            const uint16_t pad = padState(0);
            const bool select = pad & PadSelect;
            if (select && !select_was) {
                scope_turbo = !scope_turbo;
                notify(scope_turbo ? "Super Scope: turbo" : "Super Scope: normal");
            }
            select_was = select;
            if (scope_turbo) p.buttons |= PortInput::ScopeTurbo;
            if (!playing) break;
            if (overPicture(mx, my) && picture.w > 0 && picture.h > 0) {
                const int lines = sys.ppu.visibleLines();
                if (settings.crt && settings.crt_curvature > 0) {
                    const float nx = (mx - picture.x + 0.5f) * (2.0f / picture.w) - 1.0f;
                    const float ny = (my - picture.y + 0.5f) * (2.0f / picture.h) - 1.0f;
                    const auto [u, v] = crt::warp(nx, ny, settings.crt_curvature / 100.0f);
                    if (std::abs(u) < 1.0f && std::abs(v) < 1.0f) {
                        p.x = int16_t(std::min(255, int((u + 1.0f) * 128.0f)));
                        p.y = int16_t(std::min(lines - 1, int((v + 1.0f) * (0.5f * lines))));
                    }
                } else {
                    p.x = int16_t((mx - picture.x) * 256 / picture.w);
                    p.y = int16_t((my - picture.y) * lines / picture.h);
                }
            }
            if (mb & SDL_BUTTON_LMASK) p.buttons |= PortInput::ScopeFire;
            if (mb & SDL_BUTTON_RMASK) p.buttons |= PortInput::ScopeCursor;
            if ((mb & SDL_BUTTON_MMASK) || (pad & PadStart)) p.buttons |= PortInput::ScopePause;
            break;
        }
        case Device::None:
            break;
        default:
            p.pads[0] = padState(i);
            break;
        }
    }
    if (!mouse_captured) mouse_dx = mouse_dy = 0.0f;
    return in;
}

// player 1 is the keyboard plus the first game controller, the others one
// controller each
uint16_t App::padState(int player) {
    uint16_t pad = 0;
    if (player == 0) pad = padFromKeyboard(SDL_GetKeyboardState(nullptr), settings);
    if (settings.gamepads && player < (int)pads.size()) {
        SDL_GameController* c = pads[player];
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

void App::pumpEvents(bool wait) {
    SDL_Event e;
    auto nextEvent = [&](bool idle) {
#ifdef _WIN32
        pumping_native_events = true;
#endif
        const bool have = idle ? SDL_WaitEventTimeout(&e, 20) == 1 : SDL_PollEvent(&e) == 1;
#ifdef _WIN32
        pumping_native_events = false;
#endif
        return have;
    };
    for (bool have = nextEvent(wait); have; have = nextEvent(false)) {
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
            if (e.type == SDL_KEYDOWN && e.key.keysym.scancode == settings.hotkeys[HotVisualizer]) { vis.close(sys.bus); continue; }
            if (!vis.handleEvent(e)) vis.close(sys.bus);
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
        case SDL_RENDER_TARGETS_RESET:
        case SDL_RENDER_DEVICE_RESET:
            sharp_dirty = true;
            new_frame = true;
            break;
        case SDL_WINDOWEVENT:
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                // pick up ROMs copied into the folders while the window was away
                if (!in_game && libraryStamp(settings.rom_folders) != library_stamp) refreshLibrary();
            }
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                captureMouse(false);
            }
            if (e.window.event == SDL_WINDOWEVENT_CLOSE) running = false;
            if (e.window.event == SDL_WINDOWEVENT_DISPLAY_CHANGED && settings.ui_scale == 0) applySettings();
            if (e.window.event == SDL_WINDOWEVENT_DISPLAY_CHANGED || e.window.event == SDL_WINDOWEVENT_RESTORED ||
                e.window.event == SDL_WINDOWEVENT_SHOWN)
                display_changed = true;
            break;
        case SDL_DROPFILE: {
            const std::string path = e.drop.file;
            SDL_free(e.drop.file);
            const std::string ext = fs::path(path).extension().string();
            if (fs::is_directory(path)) {
                if (dialog == Dialog::Setup && setup_page == 1) {
                    setup_have = path;
                    setup_choice = 0;
                    setup_focus = 0;
                } else {
                    addRomFolder(path);
                }
            } else if (in_game && ext.size() == 4 && (ext.compare(0, 3, ".st") == 0 || ext.compare(0, 3, ".ST") == 0) &&
                       std::isdigit((unsigned char)ext[3])) {
                loadStateFile(path);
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
        case SDL_MOUSEMOTION:
            if (mouse_captured) {
                mouse_dx += (float)e.motion.xrel;
                mouse_dy += (float)e.motion.yrel;
            } else {
                ctx.in.feed(e, scale);
            }
            break;
        case SDL_MOUSEBUTTONDOWN:
            if (mouse_captured) break;
            // a click on the picture hands the mouse to the game's SNES mouse
            if (in_game && allowsGamePointer() && !ctx.popupOpen() && e.button.button == SDL_BUTTON_LEFT &&
                (port_device[0] == Device::Mouse || port_device[1] == Device::Mouse) && overPicture(e.button.x, e.button.y)) {
                captureMouse(true);
                break;
            }
            ctx.in.feed(e, scale);
            break;
        case SDL_MOUSEBUTTONUP:
            if (!mouse_captured) ctx.in.feed(e, scale);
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
#ifdef _WIN32
    if (native_ui) native_ui->dispatch();
#endif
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
        if (vis.isOpen()) vis.close(sys.bus); else openTool(vis, "Visualizer", 980, 720);
        return;
    }
    if (sc == settings.hotkeys[HotManipulator]) {
        if (man.isOpen()) man.close(); else openTool(man, "Manipulator", 720, 480);
        return;
    }
    if ((k.keysym.mod & KMOD_CTRL) && sc == SDL_SCANCODE_O) {
        onMenu(MOpenRom);
        return;
    }
    if (!in_game) return;
    if (sc == SDL_SCANCODE_ESCAPE && mouse_captured) {
        captureMouse(false);
        return;
    }
    if (sc == SDL_SCANCODE_ESCAPE && dialog == Dialog::None && !ctx.popupOpen()) {
        dialog = Dialog::Pause;
        return;
    }
    if (dialog != Dialog::None) return;
    if (net.active() && (sc == settings.hotkeys[HotPause] || sc == settings.hotkeys[HotReset])) return;
    if (sc == settings.hotkeys[HotPause]) {
        user_paused = !user_paused;
        notify(user_paused ? "Paused" : "Running");
    } else if (sc == settings.hotkeys[HotReset]) {
        ahead.settle(sys);
        sys.softReset();
        notify("Reset");
    } else if (sc == settings.hotkeys[HotScreenshot]) {
        takeScreenshot();
    } else if (sc == settings.hotkeys[HotSaveState]) {
        saveSlot();
    } else if (sc == settings.hotkeys[HotLoadState]) {
        if (!net.active()) loadSlot();
    } else if (sc == settings.hotkeys[HotNextSlot]) {
        settings.state_slot = settings.state_slot % 9 + 1;
        notify("State slot " + std::to_string(settings.state_slot));
    }
}

void App::runFrame(const Inputs& in) {
    int frames_ahead = (trace_path.empty() && !net.active()) ? run_ahead_now : 0;
    if (man.hasFreezes() && !net.active()) {
        man.applyFreezes(sys);
        frames_ahead = 0;
    }
    ahead.frame(sys, frames_ahead, in);
    if (settings.rewind && !net.active() && ++rewind_tick >= 2) {
        rewind_tick = 0;
        if (ahead.active()) {
            rewind.push(ahead.realState());
        } else {
            sys.saveState(rewind_state);
            rewind.push(rewind_state);
        }
    }
    ++fps_frames;
    new_frame = true;
    checkForCrash();
}

void App::emulate(int frames) {
    choosePorts();
    const uint8_t* keys = SDL_GetKeyboardState(nullptr);
    const auto held = [&](Hotkey h) { return settings.hotkeys[h] != SDL_SCANCODE_UNKNOWN && keys[settings.hotkeys[h]]; };
    const bool fast = held(HotFastForward) && !net.active();
    rewinding = settings.rewind && held(HotRewind) && !net.active();
    // sound stops during fast forward and rewind; don't count that as running dry
    if ((fast || rewinding) != sound_held) {
        sound_held = fast || rewinding;
        audio_out.restart();
    }

    if (frames > 0 && (rewinding || fast || net.active())) ahead.settle(sys);
    if (frames > 0 && !rewinding && settings.gamepads && !pads.empty()) SDL_GameControllerUpdate();
    if (frames > 0 && rewinding) {
        for (int i = 0; i < frames; ++i) {
            std::string error;
            if (!rewind.pop(rewind_state) || !sys.loadState(rewind_state, error)) break;
            sys.bus.setPads(0, 0);
            sys.runFrame();
            sys.loadState(rewind_state, error);
            new_frame = true;
        }
        sys.apu.clearAudio();
    } else if (frames > 0 && fast) {
        const int n = settings.fast_forward * frames;
        for (int i = 0; i < n; ++i) {
            sys.ppu.setRendering(i == n - 1);
            const Inputs in = gatherInput();
            sys.bus.setInput(0, in[0]);
            sys.bus.setInput(1, in[1]);
            if (man.hasFreezes()) man.applyFreezes(sys);
            sys.runFrame();
            ++fps_frames;
        }
        sys.ppu.setRendering(true);
        new_frame = true;
        sys.apu.clearAudio();
    } else {
        for (int i = 0; i < frames; ++i) {
            if (net.active()) {
                uint16_t p1 = 0, p2 = 0;
                if (!net.pump(sys, padState(0), p1, p2)) {
                    if (net.phase() == Netplay::Phase::Failed) {
                        showMessage("Netplay stopped", net.status());
                        net.stop();
                    }
                    break;
                }
                runFrame(padsOnly(p1, p2));
                net.frameDone(sys);
            } else {
                runFrame(gatherInput());
            }
        }
    }

    const uint32_t ticks = SDL_GetTicks();
    if (ticks - fps_since >= 1000) {
        fps = fps_frames * 1000.0 / (ticks - fps_since);
        fps_frames = 0;
        fps_since = ticks;
    }
}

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

void App::draw() {
#ifdef _WIN32
    if (native_ui) {
        native_library_visible = native_ui->sync();
        if (native_library_visible) {
            ctx.in.beginFrame();
            return;
        }
    }
#endif
    int out_w = 0, out_h = 0;
    SDL_GetRendererOutputSize(renderer, &out_w, &out_h);
    const int cw = std::max(1, out_w), ch = std::max(1, out_h);
    if (cw != canvas.pixelWidth() || ch != canvas.pixelHeight()) {
        canvas.resize(cw, ch);
        ui_rows_top = 0;
        ui_rows_bottom = ch;
    }

    // while playing, the interface is mostly empty: only rows that were drawn
    // on are cleared, uploaded and blended over the picture
    ctx.block_outside_dialog = dialog != Dialog::None;
    ctx.beginFrame();
    if (in_game) {
        canvas.clearRows(ui_rows_top, ui_rows_bottom);
        canvas.resetDirty();
        drawGameOverlay();
    } else {
        canvas.resetDirty();
#ifdef _WIN32
        if (native_ui) canvas.clear(ctx.theme->face);
        else
#endif
        drawLibrary();
    }
#ifdef _WIN32
    if (!native_ui || !native_ui->hasModelessDialog())
#endif
        drawDialog();
    ctx.endFrame();
    ctx.in.beginFrame();

    int top = in_game ? canvas.dirtyTop() : 0, bottom = in_game ? canvas.dirtyBottom() : ch;
    if (!ui_tex || ui_tex_w != cw || ui_tex_h != ch) {
        if (ui_tex) SDL_DestroyTexture(ui_tex);
        ui_tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, cw, ch);
        SDL_SetTextureBlendMode(ui_tex, SDL_BLENDMODE_BLEND);
        ui_tex_w = cw;
        ui_tex_h = ch;
        ui_rows_top = 0;
        ui_rows_bottom = ch;
    }
    // upload what changed: the rows drawn now plus the rows cleared since last time
    const int up_top = std::min(top, ui_rows_top), up_bottom = std::max(bottom, ui_rows_bottom);
    if (up_bottom > up_top) {
        const SDL_Rect rows{0, up_top, cw, up_bottom - up_top};
        SDL_UpdateTexture(ui_tex, &rows, canvas.data() + (std::size_t)up_top * cw, cw * 4);
    }
    ui_rows_top = top;
    ui_rows_bottom = bottom;

    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
    if (in_game) drawGame(out_w, out_h);
    if (bottom > top) {
        const SDL_Rect rows{0, top, cw, bottom - top};
        SDL_RenderCopy(renderer, ui_tex, &rows, &rows);
    }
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
        std::fprintf(stderr, "snapshot: %llu frames emulated, %u ms, %.1f fps, %s, delay %.1f ms, work %.2f ms, ahead %d, audio rate %.4f, underruns %d\n",
                     (unsigned long long)sys.bus.frameCount(), SDL_GetTicks(), fps, pacer.videoSync() ? "video sync" : "timer",
                     pacer.frameDelay() * 1000, pacer.workPeak() * 1000, run_ahead_now, audio_out.rate(), audio_out.underruns());
    }
#endif
}

void App::drawGame(int width, int height) {
    const int lines = sys.ppu.visibleLines();
    bool menu = settings.menu_in_game && !settings.fullscreen;
#ifdef _WIN32
    if (native_ui) menu = false;
#endif
    const Rect g = gameRect(width, height, menu ? (int)std::lround(kMenuHeight * scale) : 0);
    picture = {g.x, g.y, g.w, g.h};
    if (g.w <= 0 || g.h <= 0) return;

    const double crt_scale = std::min({1.0, 1920.0 / g.w, 1080.0 / g.h});
    const int cw = std::max(1, (int)std::lround(g.w * crt_scale));
    const int ch = std::max(1, (int)std::lround(g.h * crt_scale));
    const bool crt_resized = settings.crt && (crt_tex_w != cw || crt_tex_h != ch);
    const bool analog_video = settings.video_out > 0 || settings.video_rgb_bw;
    if (new_frame) {
        decoder.sharpness = settings.video_sharpness / 100.0f;
        decoder.hue_deg = float(settings.video_hue);
        decoder.comb_filter = settings.video_comb;
        decoder.rgb_bandwidth = settings.video_rgb_bw;
        if (analog_video) {
            encoder.encode(sys.ppu.rawFrame(), lines, sys.ppu.interlace(), (analog::Output)settings.video_out, signal);
            tv_picture.resize((std::size_t)PPU::kWidth * PPU::kHeight, 0xFF000000u);
            decoder.decode(signal, lines, tv_picture.data(), PPU::kWidth);
        }
    }
    if (new_frame || crt_resized) {
        const uint32_t* src_frame = analog_video ? tv_picture.data() : sys.ppu.frame();
        if (settings.crt) {
            if (!crt_tex || crt_resized) {
                if (crt_tex) SDL_DestroyTexture(crt_tex);
                crt_tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, cw, ch);
                crt_tex_w = cw;
                crt_tex_h = ch;
            }
            if (crt_tex) {
                crt_picture.resize((std::size_t)cw * ch);
                const uint32_t frame_index = new_frame ? crt_frame_index++ :
                    (crt_frame_index > 0 ? crt_frame_index - 1 : 0);
                crt_filter.apply(src_frame, PPU::kWidth, lines, PPU::kWidth, crt_picture.data(),
                                 cw, ch, cw, settings.crtParams(), sys.ppu.interlace(), frame_index);
                if (SDL_UpdateTexture(crt_tex, nullptr, crt_picture.data(), cw * 4) != 0) {
                    SDL_DestroyTexture(crt_tex);
                    crt_tex = nullptr;
                }
            }
        }
        if (!settings.crt || !crt_tex) SDL_UpdateTexture(game_tex, nullptr, src_frame, PPU::kWidth * 4);
        new_frame = false;
        sharp_dirty = true;
    }
    const SDL_Rect src{0, 0, PPU::kWidth, lines};
    drawPicture(src, picture);
}

void App::present() {
#ifdef _WIN32
    if (native_library_visible) return;
#endif
    SDL_RenderPresent(renderer);
    if (gl_finish) gl_finish();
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

    ui::Menu game{"Game", {}};
    const bool solo = in_game && !net.active();
    if (!in_game) game.items.push_back({"Play", "Enter", MPlay, false, selectedGame() != nullptr});
    game.items.push_back({"Pause", SDL_GetScancodeName(settings.hotkeys[HotPause]), MPause, user_paused, solo});
    game.items.push_back({"Reset", SDL_GetScancodeName(settings.hotkeys[HotReset]), MReset, false, solo});
    game.items.push_back({"Power Cycle", "", MPower, false, solo});
    game.items.push_back({"", "", 0});
    game.items.push_back({"Save State", SDL_GetScancodeName(settings.hotkeys[HotSaveState]), MSaveState, false, in_game});
    game.items.push_back({"Load State", SDL_GetScancodeName(settings.hotkeys[HotLoadState]), MLoadState, false, solo});
    game.items.push_back({"State Slot " + std::to_string(settings.state_slot), SDL_GetScancodeName(settings.hotkeys[HotNextSlot]), MNextSlot});
    game.items.push_back({"", "", 0});
    game.items.push_back({"Rewind", SDL_GetScancodeName(settings.hotkeys[HotRewind]), MRewind, settings.rewind});
    m.push_back(game);

    ui::Menu view{"View", {}};
    view.items.push_back({"TV (8:7)", "", MAspect87, settings.aspect == 0});
    view.items.push_back({"4:3", "", MAspect43, settings.aspect == 1});
    view.items.push_back({"Square Pixels", "", MAspectSquare, settings.aspect == 2});
    view.items.push_back({"", "", 0});
    view.items.push_back({"Sharp", "", MFilter + 0, settings.filter == 0});
    view.items.push_back({"Pixelated", "", MFilter + 1, settings.filter == 1});
    view.items.push_back({"Smooth", "", MFilter + 2, settings.filter == 2});
    view.items.push_back({"Integer Scaling", "", MIntegerScale, settings.integer_scale});
    view.items.push_back({"", "", 0});
    view.items.push_back({"CRT Filter", "", MCrt, settings.crt});
    view.items.push_back({"Signal: RGB", "", MSignal + 0, settings.video_out == 0});
    view.items.push_back({"Signal: Component", "", MSignal + 1, settings.video_out == 1});
    view.items.push_back({"Signal: S-Video", "", MSignal + 2, settings.video_out == 2});
    view.items.push_back({"Signal: Composite", "", MSignal + 3, settings.video_out == 3});
    view.items.push_back({"", "", 0});
    view.items.push_back({"Fullscreen", SDL_GetScancodeName(settings.hotkeys[HotFullscreen]), MFullscreen, settings.fullscreen});
    view.items.push_back({"Show Frame Rate", "", MShowFps, settings.show_fps});
    view.items.push_back({"Show Frametime Graph", "", MShowFrametime, settings.show_frametime});
    m.push_back(view);

    ui::Menu tools{"Tools", {}};
    tools.items.push_back({"Settings...", "", MSettings});
    tools.items.push_back({"Setup...", "", MSetup, false, !in_game});
    tools.items.push_back({"", "", 0});
    tools.items.push_back({"Save Screenshot", SDL_GetScancodeName(settings.hotkeys[HotScreenshot]), MScreenshot, false, in_game});
    tools.items.push_back({"Netplay...", "", MNetplay, net.active()});
    if (net.active()) tools.items.push_back({"Stop Netplay", "", MNetStop});
    tools.items.push_back({"", "", 0});
    tools.items.push_back({"Visualizer", SDL_GetScancodeName(settings.hotkeys[HotVisualizer]), MVisualizer, vis.isOpen()});
    tools.items.push_back({"Manipulator", SDL_GetScancodeName(settings.hotkeys[HotManipulator]), MManipulator, man.isOpen()});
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
    if (id >= MFilter && id < MFilter + 3) {
        settings.filter = id - MFilter;
        applySettings();
        return;
    }
    if (id >= MSignal && id < MSignal + 4) {
        settings.video_out = id - MSignal;
        new_frame = true;
        return;
    }
    switch (id) {
    case MOpenRom: {
        std::string path;
        if (nativeOpenFile(path)) startGame(path);
#ifndef _WIN32
        else askForPath(0);
#endif
        break;
    }
    case MAddFolder: {
        std::string path;
        if (nativePickFolder(path)) addRomFolder(path);
#ifndef _WIN32
        else askForPath(1);
#endif
        break;
    }
    case MRefresh: refreshLibrary(); break;
    case MCloseGame: stopGame(); break;
    case MExit: running = false; break;
    case MPlay:
        if (const GameEntry* g = selectedGame()) startGame(g->path);
        break;
    case MPause: user_paused = !user_paused; break;
    case MReset: ahead.settle(sys); sys.softReset(); break;
    case MPower: ahead.powerCycle(sys); rewind.clear(); break;
    case MSaveState: saveSlot(); break;
    case MLoadState: if (!net.active()) loadSlot(); break;
    case MNextSlot: settings.state_slot = settings.state_slot % 9 + 1; break;
    case MRewind:
        settings.rewind = !settings.rewind;
        if (!settings.rewind) rewind.clear();
        break;
    case MAspect87: settings.aspect = 0; break;
    case MAspect43: settings.aspect = 1; break;
    case MAspectSquare: settings.aspect = 2; break;
    case MIntegerScale: settings.integer_scale = !settings.integer_scale; break;
    case MCrt: settings.crt = !settings.crt; new_frame = true; break;

    case MFullscreen: settings.fullscreen = !settings.fullscreen; applySettings(); break;
    case MShowFps: settings.show_fps = !settings.show_fps; break;
    case MShowFrametime: settings.show_frametime = !settings.show_frametime; break;
    case MSettings:
        edit = settings;
        dialog = Dialog::Settings;
        break;
    case MSetup: startSetup(); break;
    case MVisualizer:
        if (vis.isOpen()) vis.close(sys.bus); else openTool(vis, "Visualizer", 980, 720);
        break;
    case MManipulator:
        if (man.isOpen()) man.close(); else openTool(man, "Manipulator", 720, 480);
        break;
    case MScreenshot: takeScreenshot(); break;
    case MControls:
        edit = settings;
        settings_tab = 2;
        dialog = Dialog::Settings;
        break;
    case MAbout: dialog = Dialog::About; break;
    case MNetplay: dialog = Dialog::Netplay; break;
    case MNetStop: net.stop(); notify("Netplay stopped"); break;
    default: break;
    }
}

void App::drawLibrary() {
    const ui::Theme& t = *ctx.theme;
    canvas.clear(t.face);
    const int W = canvas.width(), H = canvas.height();
    const int menu = ctx.menuBar({0, 0, W, kMenuHeight}, menus());
    canvas.hline(0, kMenuHeight, W, t.shadow);
    canvas.hline(0, kMenuHeight + 1, W, t.light);

    const bool free = dialog == Dialog::None && !ctx.popupOpen();
    if (free) {
        bool changed = false;
        for (char ch : ctx.in.typed)
            if ((uint8_t)ch >= 32) { filter += ch; changed = true; }
        if (ctx.in.key(SDLK_BACKSPACE) && !filter.empty()) { filter.pop_back(); changed = true; }
        if (ctx.in.key(SDLK_ESCAPE) && !filter.empty()) { filter.clear(); changed = true; }
        if (changed) { updateShown(); selected = 0; scroll = 0; }
    }

    const int bar_y = kMenuHeight + 6;
    int bx = 8;
    const auto tool = [&](const char* id, const char* text, bool enabled = true) {
        const int w = ui::Canvas::textWidth(text) + 26;
        const bool hit = ctx.button(ui::id(id), {bx, bar_y, w, 28}, text, enabled);
        bx += w + 6;
        return hit;
    };
    const GameEntry* g = selectedGame();
    if (tool("tb.play", "Play", g != nullptr) && g) startGame(g->path);
    if (tool("tb.open", "Open ROM...")) onMenu(MOpenRom);
    if (tool("tb.folder", "Add Folder...")) onMenu(MAddFolder);
    if (tool("tb.settings", "Settings...")) onMenu(MSettings);

    const int find_w = std::min(260, std::max(140, W - bx - 70));
    const ui::Rect find{W - 8 - find_w, bar_y + 2, find_w, 24};
    ctx.label({find.x - 42, find.y, 40, find.h}, "Find:", 1);
    canvas.fill(find, t.window);
    canvas.bevel(find, t, true);
    if (filter.empty()) canvas.textIn({find.x + 6, find.y, find.w - 12, find.h}, "type to search", t.disabled, ui::FontId::Regular, -1);
    else canvas.textIn({find.x + 6, find.y, find.w - 12, find.h}, filter, t.window_text, ui::FontId::Regular, -1);

    const int body_y = bar_y + 38;
    const int status_h = 26;
    const int panel_w = W >= 820 ? 270 : 0;
    const Rect list{8, body_y, W - 16 - (panel_w ? panel_w + 8 : 0), H - body_y - status_h - 8};
    if (games.empty()) {
        // nothing to list yet: say where games go and offer the obvious buttons
        canvas.fill(list, t.window);
        canvas.bevel(list, t, true);
        std::string where;
        for (const auto& f : settings.rom_folders)
            if (fs::is_directory(f)) { where = f; break; }
        int y = list.y + list.h / 2 - 70;
        canvas.textIn({list.x, y, list.w, 24}, "No games yet", t.window_text, ui::FontId::Bold, 0);
        y += 30;
        if (!where.empty()) {
            canvas.textIn({list.x, y, list.w, 20}, "Put your ROMs in this folder:", t.window_text, ui::FontId::Regular, 0);
            y += 22;
            canvas.textIn({list.x + 10, y, list.w - 20, 20}, ui::Canvas::fit(where, list.w - 20), t.window_text, ui::FontId::Regular, 0);
            y += 34;
        } else {
            y += 20;
        }
        const int bw = 128, gap = 8;
        int x = list.x + (list.w - (2 * bw + gap)) / 2;
        if (where.empty()) {
            if (ctx.button(ui::id("lib.choose"), {x, y, bw, 28}, "Add Folder...")) onMenu(MAddFolder);
            if (ctx.button(ui::id("lib.open"), {x + bw + gap, y, bw, 28}, "Open ROM...")) onMenu(MOpenRom);
        } else {
            if (ctx.button(ui::id("lib.openfolder"), {x, y, bw, 28}, "Open Folder")) openFolder(where);
            if (ctx.button(ui::id("lib.refresh0"), {x + bw + gap, y, bw, 28}, "Refresh")) refreshLibrary();
        }
    } else {
        std::vector<std::vector<std::string>> rows;
        rows.reserve(shown.size());
        for (int i : shown) {
            const GameEntry& e = games[i];
            rows.push_back({e.title, e.valid ? e.country : "?", e.has_save ? "Yes" : "", e.file});
        }
        const int title_w = std::max(170, list.w - 80 - 56 - 200 - 20);
        const std::vector<ui::Column> cols = {{"Title", title_w}, {"Region", 80}, {"Save", 56}, {"File", 200}};
        const bool activate = ctx.listView(ui::id("library"), list, cols, rows, selected, scroll, free);
        g = selectedGame();
        if (activate && g) startGame(g->path);
    }

    if (panel_w) {
        const Rect panel{W - 8 - panel_w, body_y - 6, panel_w, list.h + 6};
        const Rect info_box{panel.x, panel.y, panel.w, games.empty() ? -8 : 176};
        if (!games.empty()) ctx.groupBox(info_box, "Game");
        int y = info_box.y + 26;
        const auto row = [&](const std::string& k, const std::string& v) {
            ctx.label({info_box.x + 14, y, 62, 20}, k);
            canvas.textIn({info_box.x + 78, y, info_box.w - 92, 20}, ui::Canvas::fit(v, info_box.w - 92), t.text,
                          ui::FontId::Regular, -1);
            y += 21;
        };
        if (g && !games.empty()) {
            canvas.textIn({info_box.x + 14, y, info_box.w - 28, 20}, ui::Canvas::fit(g->title, info_box.w - 28, ui::FontId::Bold),
                          t.text, ui::FontId::Bold, -1);
            y += 26;
            row("Region:", g->valid ? g->country + " (" + g->region + ")" : "unknown");
            row("Save:", !g->battery ? "no" : g->has_save ? "found" : "none yet");
            std::string chip = g->valid ? g->chip : "";
            if (chip == "LoROM" || chip == "HiROM" || chip == "ExHiROM") chip.clear();
            const std::size_t plus = chip.find(" + ");
            if (plus != std::string::npos) chip = chip.substr(plus + 3);
            if (!chip.empty()) row("Chip:", chip);
            row("File:", g->file);
        } else if (!games.empty()) {
            ctx.label({info_box.x + 14, y, info_box.w - 28, 20}, "Nothing selected.");
        }

        const Rect folders{panel.x, info_box.y + info_box.h + 8, panel.w, panel.y + panel.h - (info_box.y + info_box.h + 8)};
        if (folders.h > 90) {
            ctx.groupBox(folders, "ROM Folders");
            int fy = folders.y + 26;
            for (const auto& f : settings.rom_folders) {
                if (fy + 20 > folders.y + folders.h - 40) break;
                canvas.textIn({folders.x + 14, fy, folders.w - 28, 20}, ui::Canvas::fit(f, folders.w - 28), t.text,
                              ui::FontId::Regular, -1);
                fy += 20;
            }
            if (ctx.button(ui::id("lib.addfolder"), {folders.x + 14, folders.y + folders.h - 38, 118, 28}, "Add Folder..."))
                onMenu(MAddFolder);
            if (ctx.button(ui::id("lib.refresh"), {folders.x + 140, folders.y + folders.h - 38, 100, 28}, "Refresh")) refreshLibrary();
        }
    }

    char count[64];
    if (filter.empty()) std::snprintf(count, sizeof count, "%u game%s", (unsigned)games.size(), games.size() == 1 ? "" : "s");
    else std::snprintf(count, sizeof count, "%u of %u", (unsigned)shown.size(), (unsigned)games.size());
    ctx.statusBar({0, H - status_h, W, status_h}, {{count, 110}, {SDL_GetTicks() < toast_until ? toast : "", 0}});

    if (menu) onMenu(menu);
}

void App::drawGameOverlay() {
    constexpr uint32_t hud_fill = 0xFF101318u, hud_border = 0xFF3A424Eu, hud_text = 0xFFE6E6E6u;
    const auto badge = [&](Rect box, const std::string& text) {
        canvas.fill(box, hud_fill);
        canvas.frame(box, hud_border);
        canvas.textIn(box, text, hud_text, ui::FontId::Mono);
    };
    const int W = canvas.width();
    bool menu_shown = settings.menu_in_game && !settings.fullscreen;
#ifdef _WIN32
    if (native_ui) menu_shown = false;
#endif
    int top = 0;
    if (menu_shown) {
        const int menu = ctx.menuBar({0, 0, W, kMenuHeight}, menus());
        top = kMenuHeight;
        if (menu) onMenu(menu);
    }
    int badge_right = 0;
    if (settings.show_fps || user_paused || net.active()) {
        char text[160];
        if (net.active()) std::snprintf(text, sizeof text, "%s", net.status().c_str());
        else if (user_paused) std::snprintf(text, sizeof text, "Paused");
        else std::snprintf(text, sizeof text, "%.1f FPS", fps);
        const int tw = ui::Canvas::textWidth(text, ui::FontId::Mono) + 12;
        const Rect box{6, top + 6, tw, 18};
        badge(box, text);
        badge_right = box.x + box.w;
    }
    if (settings.show_frametime && W >= 160) {
        const int width = std::min(268, W - 12);
        const int x = W - width - 6;
        const Rect box{x, top + (x < badge_right + 6 ? 30 : 6), width, 76};
        const double target_ms = 1000.0 / sys.frameRate();
        canvas.fill(box, hud_fill);
        canvas.frame(box, hud_border);
        if (perf.size()) {
            const auto s = perf.summary(target_ms);
            char text[80];
            std::snprintf(text, sizeof text, "%.1f FPS  %.2f ms avg  1%% low %.1f", s.fps, s.avg_ms, s.low_fps);
            canvas.textIn({x + 6, box.y + 2, width - 12, 17}, text, 0xFFE6E6E6u, ui::FontId::Regular, -1);
        } else {
            canvas.text(x + 6, box.y + 4, "Waiting for frame timings", 0xFFE6E6E6u);
        }
        drawPerfGraph(canvas, {x + 6, box.y + 23, width - 12, 47}, perf, 120, target_ms, &PerfSample::frame_ms, false);
    }
    if (SDL_GetTicks() < toast_until) {
        const int tw = ui::Canvas::textWidth(toast, ui::FontId::Mono) + 16;
        const Rect box{6, canvas.height() - 28, tw, 22};
        badge(box, toast);
    }
}

void App::drawDialog() {
    switch (dialog) {
    case Dialog::Settings: settingsDialog(); break;
    case Dialog::About: aboutDialog(); break;
    case Dialog::Pause: pauseDialog(); break;
    case Dialog::Message: messageDialog(); break;
    case Dialog::PathEntry: pathDialog(); break;
    case Dialog::Netplay: netplayDialog(); break;
    case Dialog::Setup: setupDialog(); break;
    default: break;
    }
}

void App::messageDialog() {
    bool close = false;
    const int w = std::min(std::max(340, ui::Canvas::textWidth(message_text) + 48), std::min(520, canvas.width() - 20));
    // break the text into lines that fit
    std::vector<std::string> lines;
    std::string line, word;
    const int room = w - 40;
    for (std::size_t i = 0; i <= message_text.size(); ++i) {
        const char ch = i < message_text.size() ? message_text[i] : ' ';
        if (ch != ' ') {
            word += ch;
            continue;
        }
        if (word.empty()) continue;
        const std::string tryline = line.empty() ? word : line + " " + word;
        if (!line.empty() && ui::Canvas::textWidth(tryline) > room) {
            lines.push_back(line);
            line = word;
        } else {
            line = tryline;
        }
        word.clear();
    }
    if (!line.empty()) lines.push_back(line);
    const int line_h = ui::Canvas::lineHeight() + 3;
    const Rect c = ctx.beginDialog(message_title, w, 104 + (int)lines.size() * line_h, &close);
    for (std::size_t i = 0; i < lines.size(); ++i)
        ctx.label({c.x + 8, c.y + 6 + (int)i * line_h, c.w - 16, line_h}, lines[i], -1);
    if (ctx.button(ui::id("msg.ok"), {c.x + c.w / 2 - 44, c.y + c.h - 34, 88, 28}, "OK", true, true) || close ||
        ctx.in.key(SDLK_RETURN) || ctx.in.key(SDLK_ESCAPE))
        dialog = Dialog::None;
}

namespace {
constexpr const char* aboutVersion = "Super Furamicom " SF_VERSION_STRING;
constexpr const char* aboutLines[] = {
        "A Super Nintendo / Super Famicom emulator.",
        "",
        "65C816, SPC700 and S-DSP, PPU with all eight modes,",
        "DMA/HDMA, SuperFX, SA-1, DSP-1 to DSP-4, ST010/ST011,",
        "S-DD1, OBC1, S-RTC and MSU-1.",
        "",
        "Written from public hardware documentation and",
        "tested against public test ROMs.",
        "",
        "MIT license. Uses SDL (zlib license).",
};
}

std::string App::aboutText() {
    std::string text = std::string(aboutVersion) + "\r\n";
    for (const char* line : aboutLines) text += std::string("\r\n") + line;
    return text;
}

void App::aboutDialog() {
    const char* const title = "About Super Furamicom";
    bool close = false;
    const Rect c = ctx.beginDialog(title, 480, 340, &close);
    canvas.textIn({c.x, c.y + 4, c.w, 24}, aboutVersion, ctx.theme->text, ui::FontId::Bold, 0);
    int y = c.y + 36;
    for (const char* l : aboutLines) {
        ctx.label({c.x, y, c.w, 20}, l, 0);
        y += l[0] ? 20 : 10;
    }
    if (ctx.button(ui::id("about.ok"), {c.x + c.w / 2 - 44, c.y + c.h - 34, 88, 28}, "OK", true, true) || close ||
        ctx.in.key(SDLK_RETURN) || ctx.in.key(SDLK_ESCAPE))
        dialog = Dialog::None;
}

void App::pauseDialog() {
    bool close = false;
    const Rect c = ctx.beginDialog("Paused", 280, 370, &close);
    int y = c.y + 4;
    const bool solo = !net.active();
    const auto btn = [&](const char* id, const char* text, bool def = false, bool enabled = true) {
        const bool hit = ctx.button(ui::id(id), {c.x + 20, y, c.w - 40, 30}, text, enabled, def);
        y += 35;
        return hit;
    };
    if (btn("p.resume", "Resume", true) || close || ctx.in.key(SDLK_ESCAPE)) dialog = Dialog::None;
    if (btn("p.save", "Save State")) { saveSlot(); dialog = Dialog::None; }
    if (btn("p.load", "Load State", false, solo)) { loadSlot(); dialog = Dialog::None; }
    if (btn("p.reset", "Reset", false, solo)) { ahead.settle(sys); sys.softReset(); dialog = Dialog::None; }
    if (btn("p.power", "Power Cycle", false, solo)) { ahead.powerCycle(sys); rewind.clear(); dialog = Dialog::None; }
    if (btn("p.shot", "Save Screenshot")) { takeScreenshot(); dialog = Dialog::None; }
    if (btn("p.settings", "Settings...")) { edit = settings; dialog = Dialog::Settings; }
    if (btn("p.library", "Back to Game List")) { stopGame(); dialog = Dialog::None; }
    if (btn("p.quit", "Quit")) running = false;
}

void App::netplayDialog() {
    bool close = false;
    const Rect c = ctx.beginDialog("Netplay", 520, 300, &close);
    const ui::Theme& t = *ctx.theme;
    int y = c.y + 2;
    ctx.label({c.x + 4, y, c.w - 8, 20}, "Both players need the same game. Player 1 hosts, player 2 joins.");
    y += 28;
    const auto field = [&](int index, Rect r, std::string& text) {
        if (ctx.hovered(r) && ctx.in.pressed) net_focus = index;
        if (net_focus == index) {
            for (char ch : ctx.in.typed)
                if (ch >= 32 && ch < 127) text += ch;
            if (ctx.in.key(SDLK_BACKSPACE) && !text.empty()) text.pop_back();
        }
        canvas.fill(r, t.window);
        canvas.bevel(r, t, true);
        canvas.textIn({r.x + 5, r.y, r.w - 10, r.h}, text + (net_focus == index && (SDL_GetTicks() / 500) % 2 ? "|" : ""), t.window_text,
                      ui::FontId::Regular, -1);
    };
    ctx.groupBox({c.x, y, c.w, 76}, "Host (player 1)");
    ctx.label({c.x + 14, y + 30, 50, 26}, "Port:");
    field(1, {c.x + 64, y + 30, 90, 26}, net_port);
    if (ctx.button(ui::id("net.host"), {c.x + c.w - 150, y + 29, 136, 28}, "Host Game", in_game && !net.active())) {
        hostNetplay();
    }
    y += 86;
    ctx.groupBox({c.x, y, c.w, 76}, "Join (player 2)");
    ctx.label({c.x + 14, y + 30, 64, 26}, "Address:");
    field(0, {c.x + 84, y + 30, 200, 26}, net_address);
    if (ctx.button(ui::id("net.join"), {c.x + c.w - 150, y + 29, 136, 28}, "Join Game", in_game && !net.active())) {
        joinNetplay();
    }
    y += 84;
    const std::string status = !in_game ? "Start the game first." : net.active() ? net.status() : "Not connected.";
    ctx.label({c.x + 4, y, c.w - 8, 20}, status, -1, ui::FontId::Regular, true);
    if (ctx.button(ui::id("net.stop"), {c.x, c.y + c.h - 32, 120, 28}, "Disconnect", net.active())) net.stop();
    if (ctx.button(ui::id("net.close"), {c.x + c.w - 92, c.y + c.h - 32, 88, 28}, "Close", true, true) || close ||
        ctx.in.key(SDLK_ESCAPE))
        if (dialog == Dialog::Netplay) dialog = Dialog::None;
}

void App::hostNetplay() {
    std::string error;
    net.superfx_speed = settings.superfx_speed;
    net.sprite_limit = settings.sprite_limit;
    net.echo = settings.echo;
    if (!net.host((uint16_t)std::atoi(net_port.c_str()), error)) showMessage("Netplay", error);
}

void App::joinNetplay() {
    std::string error;
    std::string address = net_address;
    int port = std::atoi(net_port.c_str());
    const std::size_t colon = address.rfind(':');
    if (colon != std::string::npos && address.find(':') == colon) {
        port = std::atoi(address.c_str() + colon + 1);
        address.resize(colon);
    }
    if (!net.join(address, (uint16_t)port, error)) showMessage("Netplay", error);
}

void App::askForPath(int purpose) {
    path_purpose = purpose;
    path_text.clear();
    dialog = Dialog::PathEntry;
    SDL_StartTextInput();
}

void App::pathDialog() {
    bool close = false;
    const Rect c = ctx.beginDialog(path_purpose == 0 ? "Open ROM" : "Add ROM Folder", 520, 160, &close);
    ctx.label({c.x + 4, c.y + 2, c.w - 8, 20}, path_purpose == 0 ? "Type the path of a ROM file:" : "Type the path of a folder with ROMs:");
    const bool enter = ctx.textField(ui::id("path.field"), {c.x + 4, c.y + 28, c.w - 8, 26}, path_text, true);
    const bool ok = ctx.button(ui::id("path.ok"), {c.x + c.w - 188, c.y + c.h - 34, 88, 28}, "OK", true, true) || enter;
    const bool cancel = ctx.button(ui::id("path.cancel"), {c.x + c.w - 92, c.y + c.h - 34, 88, 28}, "Cancel") || close ||
                        ctx.in.key(SDLK_ESCAPE);
    if (ok && !path_text.empty()) {
        dialog = Dialog::None;
        if (path_purpose == 0) {
            startGame(path_text);
        } else if (fs::is_directory(path_text)) {
            addRomFolder(path_text);
        } else {
            showMessage("Folder not found", path_text);
        }
    } else if (cancel) {
        dialog = Dialog::None;
    }
}

// One page of options. The settings window shows these as tabs and custom
// setup walks through the first three.
void App::optionsPage(int page, const Rect& p) {
    const bool adv = edit.show_advanced;
    int x = p.x, w = p.w, y = p.y;
    const auto check = [&](const char* id, const char* text, bool& v) {
        ctx.checkbox(ui::id(id), {x, y, w, 22}, text, v);
        y += 27;
    };
    const auto combo = [&](const char* id, const char* text, int& index, const std::vector<std::string>& items) {
        const int label_w = std::min(160, w * 2 / 5);
        ctx.label({x, y, label_w - 6, 26}, text);
        const bool changed = ctx.combo(ui::id(id), {x + label_w, y, std::min(260, w - label_w), 26}, index, items);
        y += 33;
        return changed;
    };
    const auto slider = [&](const char* id, const char* text, int& value, int lo, int hi, const char* unit = "%") {
        const int label_w = std::min(160, w * 2 / 5);
        const int track = std::min(260, w - label_w - 50);
        ctx.label({x, y, label_w - 6, 26}, text);
        const bool changed = ctx.slider(ui::id(id), {x + label_w, y, track, 26}, value, lo, hi);
        char shown[24];
        if (unit) std::snprintf(shown, sizeof shown, "%d%s", value, unit);
        else std::snprintf(shown, sizeof shown, "%d.%02d", value / 100, value % 100);
        ctx.label({x + label_w + track + 6, y, 44, 26}, shown);
        y += 34;
        return changed;
    };
    const auto pick = [&](const char* id, const char* text, int& value, const std::vector<int>& values,
                          const std::vector<std::string>& names) {
        int index = 0;
        for (std::size_t i = 0; i < values.size(); ++i)
            if (values[i] == value) index = (int)i;
        combo(id, text, index, names);
        value = values[index];
    };
    int group_y = 0;
    const auto beginAdvanced = [&] {
        y += 6;
        group_y = y;
        y += 26;
        x = p.x + 14;
        w = p.w - 28;
    };
    const auto endAdvanced = [&] {
        y += 4;
        ctx.groupBox({p.x, group_y, p.w, y - group_y}, "Advanced");
        x = p.x;
        w = p.w;
    };
    const auto columns = [&](const auto& left, const auto& right) {
        const int base_x = x, base_y = y, base_w = w, col_w = (w - 12) / 2;
        w = col_w;
        left();
        const int left_end = y;
        x += col_w + 12;
        y = base_y;
        right();
        y = std::max(y, left_end);
        x = base_x;
        w = base_w;
    };

    switch (page) {
    case 0: {
        edit.refreshCrtPreset();
        columns([&] {
            combo("set.aspect", "Shape:", edit.aspect, {"TV (8:7)", "4:3", "Square pixels"});
            combo("set.filter", "Scaling:", edit.filter, {"Sharp", "Pixelated", "Smooth"});
            combo("set.signal", "Video signal:", edit.video_out, {"RGB", "Component", "S-Video", "Composite"});
        }, [&] {
            std::vector<std::string> looks;
            for (int i = 0; i < ui::themeCount(); ++i) looks.push_back(ui::themeAt(i).name);
            int look = ui::findTheme(edit.theme);
            combo("set.theme", "Theme:", look, looks);
            edit.theme = ui::themeAt(look).name;
            pick("set.uiscale", "Interface size:", edit.ui_scale, {0, 100, 125, 150, 175, 200, 250},
                 {"Automatic", "100%", "125%", "150%", "175%", "200%", "250%"});
            if (combo("set.crt_preset", "CRT preset:", edit.crt_preset, {"Custom", "Consumer TV", "PVM", "Arcade", "Living Room"}))
                edit.applyCrtPreset(edit.crt_preset);
            if (slider("set.crt_curvature", "Curvature:", edit.crt_curvature, 0, 100))
                edit.crt_preset = 0;
        });
        const int row = y, column = w / 2;
        w = column / 2;
        check("set.crt", "CRT filter", edit.crt);
        x += w; y = row;
        check("set.full", "Fullscreen", edit.fullscreen);
        x += w; y = row;
        check("set.fps", "Show frame rate", edit.show_fps);
        x = p.x + column; w = p.w - column;
        check("set.frametime", "Show frametime graph", edit.show_frametime);
        x = p.x; w = p.w;
        if (adv) {
            beginAdvanced();
            combo("set.video_group", "Options:", video_advanced_group,
                  {"Phosphors", "Geometry", "Color", "Signal", "Timing and scaling"});
            bool custom = false;
            switch (video_advanced_group) {
            case 0:
                columns([&] {
                    custom |= combo("set.crt_mask", "Phosphor mask:", edit.crt_mask,
                                    {"None", "Aperture Grille", "Slot Mask", "Shadow Mask"});
                    custom |= slider("set.crt_scanlines", "Scanlines:", edit.crt_scanlines, 0, 100);
                }, [&] {
                    custom |= slider("set.crt_mask_strength", "Mask strength:", edit.crt_mask_strength, 0, 100);
                    custom |= slider("set.crt_bloom", "Bloom:", edit.crt_bloom, 0, 100);
                });
                break;
            case 1:
                columns([&] {
                    custom |= slider("set.crt_vignette", "Vignette:", edit.crt_vignette, 0, 100);
                }, [&] {
                    custom |= slider("set.crt_convergence", "Convergence:", edit.crt_convergence, 0, 100);
                });
                break;
            case 2:
                columns([&] {
                    custom |= slider("set.crt_gamma", "Gamma:", edit.crt_gamma, 180, 280, nullptr);
                    custom |= slider("set.crt_brightness", "Brightness:", edit.crt_brightness, -50, 50);
                }, [&] {
                    custom |= slider("set.crt_contrast", "Contrast:", edit.crt_contrast, 50, 150);
                    custom |= slider("set.crt_saturation", "Saturation:", edit.crt_saturation, 0, 200);
                });
                break;
            case 3:
                columns([&] {
                    slider("set.video_sharpness", "Sharpness:", edit.video_sharpness, 0, 100);
                    slider("set.video_hue", "Hue:", edit.video_hue, -45, 45, " deg");
                    custom |= slider("set.crt_noise", "Noise:", edit.crt_noise, 0, 100);
                }, [&] {
                    check("set.video_comb", "Comb filter (Composite)", edit.video_comb);
                    check("set.video_rgb_bw", "RGB cable rolloff", edit.video_rgb_bw);
                });
                break;
            default:
                columns([&] {
                    combo("set.ahead", "Run-ahead:", edit.run_ahead, {"Off", "1 frame", "2 frames", "3 frames", "4 frames"});
                    check("set.delay", "Frame delay", edit.frame_delay);
                    check("set.vsync", "Vertical sync", edit.vsync);
                }, [&] {
                    check("set.int", "Integer scaling", edit.integer_scale);
                    check("set.menu", "Menu bar while playing", edit.menu_in_game);
                });
                break;
            }
            if (custom) edit.crt_preset = 0;
            endAdvanced();
        }
        break;
    }
    case 1: {
        check("set.audio", "Sound", edit.audio);
        slider("set.vol", "Volume:", edit.volume, 0, 100);
        if (adv) {
            beginAdvanced();
            pick("set.lat", "Buffer:", edit.audio_ms, {16, 20, 24, 32, 48, 64, 96},
                 {"16 ms", "20 ms", "24 ms", "32 ms", "48 ms", "64 ms", "96 ms"});
            check("set.interp", "Interpolation", edit.interpolation);
            check("set.echo", "Echo", edit.echo);
            endAdvanced();
        }
        break;
    }
    case 2: {
        const int col_w = (w - 12) / 2;
        const auto keyGrid = [&](int count, int base, int label_w, const auto& name, const auto& key) {
            for (int i = 0; i < count; ++i) {
                const int cx = x + (i % 2) * (col_w + 12);
                const int cy = y + (i / 2) * 27;
                ctx.label({cx, cy, label_w, 24}, name(i));
                const std::string text = binding == base + i ? "press a key..." : SDL_GetScancodeName(key(i));
                if (ctx.button(ui::id("set.key", base + i), {cx + label_w + 2, cy, col_w - label_w - 6, 24}, text))
                    binding = base + i;
            }
            y += ((count + 1) / 2) * 27;
        };
        ctx.label({x, y, 54, 26}, "Port 1:");
        ctx.combo(ui::id("set.port1"), {x + 56, y, col_w - 60, 26}, edit.port1, {"Automatic", "Controller", "Mouse"});
        ctx.label({x + col_w + 12, y, 54, 26}, "Port 2:");
        ctx.combo(ui::id("set.port2"), {x + col_w + 68, y, col_w - 72, 26}, edit.port2,
                  {"Automatic", "Controller", "Mouse", "Super Scope", "Multitap"});
        y += 34;
        keyGrid(kButtonCount, 0, 70, [](int i) { return buttonTable()[i].name; }, [&](int i) { return edit.keys[i]; });
        y += 6;
        canvas.hline(x, y - 1, w, ctx.theme->shadow);
        canvas.hline(x, y, w, ctx.theme->light);
        y += 7;
        keyGrid(HotCount, 100, 140, [](int i) { return hotkeyTable()[i].name; }, [&](int i) { return edit.hotkeys[i]; });
        y += 6;
        ctx.checkbox(ui::id("set.pads"), {x, y, 260, 22}, "Use game controllers", edit.gamepads);
        if (ctx.button(ui::id("set.keydefaults"), {x + w - 130, y - 2, 130, 26}, "Default Keys")) {
            const Settings fresh;
            edit.keys = fresh.keys;
            edit.hotkeys = fresh.hotkeys;
        }
        break;
    }
    case 3: {
        ctx.label({x, y, w, 20}, "ROM folders:");
        y += 24;
        static int folder_sel = 0, folder_scroll = 0;
        std::vector<std::vector<std::string>> rows;
        for (const auto& f : edit.rom_folders) rows.push_back({f});
        const int list_h = adv ? 120 : 170;
        ctx.listView(ui::id("set.folders"), {x, y, w - 110, list_h}, {{"Folder", w - 130}}, rows, folder_sel, folder_scroll, false);
        if (ctx.button(ui::id("set.addf"), {x + w - 100, y, 100, 28}, "Add...")) {
            std::string path;
            if (nativePickFolder(path)) edit.rom_folders.push_back(path);
        }
        if (ctx.button(ui::id("set.remf"), {x + w - 100, y + 34, 100, 28}, "Remove", !edit.rom_folders.empty()) &&
            folder_sel >= 0 && folder_sel < (int)edit.rom_folders.size())
            edit.rom_folders.erase(edit.rom_folders.begin() + folder_sel);
        if (ctx.button(ui::id("set.openf"), {x + w - 100, y + 68, 100, 28}, "Open",
                       folder_sel >= 0 && folder_sel < (int)edit.rom_folders.size()))
            openFolder(edit.rom_folders[folder_sel]);
        y += list_h + 12;
        pick("set.ff", "Fast forward:", edit.fast_forward, {2, 3, 4, 5, 6, 8}, {"2x", "3x", "4x", "5x", "6x", "8x"});
        check("set.rewind", "Rewind", edit.rewind);
        check("set.bg", "Pause in the background", edit.pause_unfocused);
        if (adv) {
            beginAdvanced();
            pick("set.rwlen", "Rewind length:", edit.rewind_seconds, {10, 30, 60, 120},
                 {"10 seconds", "30 seconds", "1 minute", "2 minutes"});
            pick("set.save", "Write saves every:", edit.save_interval, {5, 10, 30, 60},
                 {"5 seconds", "10 seconds", "30 seconds", "60 seconds"});
            endAdvanced();
        }
        break;
    }
    default: {
        combo("set.region", "Region:", edit.region, {"Automatic", "NTSC (60 Hz)", "PAL (50 Hz)"});
        pick("set.fx", "SuperFX speed:", edit.superfx_speed, {100, 150, 200, 300, 400}, {"100%", "150%", "200%", "300%", "400%"});
        combo("set.ram", "RAM at power on:", edit.power_on_ram, {"Console pattern", "Zeros", "Random"});
        check("set.limit", "Sprite limit", edit.sprite_limit);
        check("set.opp", "Allow left+right and up+down", edit.allow_opposite);
        check("set.autovis", "Open the Visualizer with each game", edit.visualizer);
        check("set.automan", "Open the Manipulator with each game", edit.manipulator);
        break;
    }
    }
}

void App::settingsDialog() {
    bool close = false;
    const Rect c = ctx.beginDialog("Settings", std::min(620, canvas.width() - 20), std::min(560, canvas.height() - 20), &close);
    static const std::vector<std::string> basic_tabs = {"Video", "Sound", "Controls", "Games"};
    static const std::vector<std::string> all_tabs = {"Video", "Sound", "Controls", "Games", "Emulation"};
    if (!edit.show_advanced && settings_tab > 3) settings_tab = 0;
    const Rect tab_area{c.x, c.y, c.w, c.h - 44};
    ctx.tabs(ui::id("set.tabs"), tab_area, edit.show_advanced ? all_tabs : basic_tabs, settings_tab);
    optionsPage(settings_tab, {tab_area.x + 16, tab_area.y + 38, tab_area.w - 32, tab_area.h - 50});

    if (ctx.checkbox(ui::id("set.adv"), {c.x + 4, c.y + c.h - 29, 220, 22}, "Show advanced settings", edit.show_advanced)) {
        settings.show_advanced = edit.show_advanced;
        settings.save(settings_file);
    }
    const bool ok = ctx.button(ui::id("set.ok"), {c.x + c.w - 282, c.y + c.h - 32, 88, 28}, "OK", true, true);
    const bool cancel = ctx.button(ui::id("set.cancel"), {c.x + c.w - 186, c.y + c.h - 32, 88, 28}, "Cancel") || close ||
                        (binding < 0 && ctx.in.key(SDLK_ESCAPE));
    const bool apply = ctx.button(ui::id("set.apply"), {c.x + c.w - 90, c.y + c.h - 32, 88, 28}, "Apply");
    if (ok || apply) commitSettings();
    if (ok || cancel) {
        binding = -1;
        dialog = Dialog::None;
    }
}

void App::commitSettings() {
    const bool folders_changed = edit.rom_folders != settings.rom_folders;
    settings = edit;
    applySettings();
    settings.save(settings_file);
    if (folders_changed) refreshLibrary();
}

void App::startSetup() {
    edit = settings;
    setup_page = 0;
    setup_custom = false;
    setup_focus = 0;
    setup_new = baseDir() + "Games";
    setup_have.clear();
    setup_counted.clear();
    setup_games = -1;
    setup_choice = 1;
    // offer the folder the game list already uses, if there are games in it
    for (const auto& f : settings.rom_folders) {
        setup_have = f;
        countSetupFolder();
        if (setup_games > 0) {
            setup_choice = 0;
            break;
        }
    }
    if (setup_choice == 1) {
        setup_have.clear();
        setup_counted.clear();
    }
    dialog = Dialog::Setup;
}

void App::countSetupFolder() {
    if (setup_have == setup_counted) return;
    setup_counted = setup_have;
    setup_games = -1;
    setup_saves = 0;
    std::error_code ec;
    if (setup_have.empty() || !fs::is_directory(setup_have, ec)) return;
    const std::vector<GameEntry> found = scanLibrary({setup_have});
    setup_games = (int)found.size();
    for (const auto& g : found) setup_saves += g.has_save;
}

std::string App::setupFolderStatus() const {
    if (setup_choice != 0 || setup_have.empty() || setup_counted != setup_have) return {};
    if (setup_games < 0) return "Folder not found.";
    if (setup_games == 0) return "No games in this folder yet.";
    const auto games = std::to_string(setup_games) + (setup_games == 1 ? " game" : " games");
    if (setup_saves == 0) return games + " found.";
    return games + " and " + std::to_string(setup_saves) + (setup_saves == 1 ? " save found." : " saves found.");
}

void App::setupDialog() {
    const ui::Theme& t = *ctx.theme;
    bool close = false;
    const int last = setup_custom ? 4 : 1;
    const bool tall = setup_page >= 2;
    const Rect c = ctx.beginDialog("Super Furamicom Setup", std::min(600, canvas.width() - 20),
                                   std::min(tall ? 560 : 330, canvas.height() - 20), &close);

    // the first page has a banner down the left, the others a white band on top
    const Rect band{c.x - 7, c.y - 6, c.w + 14, 58};
    static const char* titles[] = {"Welcome to Super Furamicom", "Where are your games?", "Picture", "Sound", "Controls"};
    const auto drawIcon = [&](Rect r, uint32_t bg) {
        uint32_t icon[32 * 32];
        for (int i = 0; i < 32 * 32; ++i) icon[i] = ui::mix(bg, kIcon32[i] | 0xFF000000u, (int)(kIcon32[i] >> 24));
        canvas.blit(icon, 32, 32, 32, r);
    };
    int left = c.x + 18;
    if (setup_page == 0) {
        const Rect banner{c.x - 7, c.y - 6, 150, c.h - 38};
        canvas.gradient(banner, t.title_a, t.title_b);
        uint32_t icon[32 * 32];
        for (int i = 0; i < 32 * 32; ++i) {
            const uint32_t bg = ui::mix(t.title_a, t.title_b, (43 + (i % 32) * 2) * 256 / (banner.w - 1));
            icon[i] = ui::mix(bg, kIcon32[i] | 0xFF000000u, (int)(kIcon32[i] >> 24));
        }
        canvas.blit(icon, 32, 32, 32, {banner.x + 43, banner.y + 30, 64, 64});
        canvas.vline(banner.x + banner.w, banner.y, banner.h, t.shadow);
        left = banner.x + banner.w + 24;
        canvas.textIn({left, c.y + 8, c.x + c.w - left, 28}, titles[0], t.text, ui::FontId::Bold, -1);
    } else {
        canvas.fill(band, t.window);
        canvas.textIn({band.x + 20, band.y, band.w - 80, band.h}, titles[setup_page], t.window_text, ui::FontId::Bold, -1);
        drawIcon({band.x + band.w - 52, band.y + 13, 32, 32}, t.window);
        canvas.hline(band.x, band.y + band.h, band.w, t.shadow);
        canvas.hline(band.x, band.y + band.h + 1, band.w, t.light);
    }

    const int body_top = setup_page == 0 ? c.y + 56 : band.y + band.h + 18;
    const Rect body{left, body_top, c.x + c.w - 18 - left, c.y + c.h - 52 - body_top};
    int y = body.y;
    std::string problem;
    switch (setup_page) {
    case 0:
        if (ctx.radio(ui::id("su.quick"), {body.x, y, body.w, 24}, "Quick setup (recommended)", !setup_custom)) setup_custom = false;
        y += 32;
        if (ctx.radio(ui::id("su.custom"), {body.x, y, body.w, 24}, "Custom setup", setup_custom)) setup_custom = true;
        break;
    case 1: {
        const int field_w = body.w - 24 - 110;
        const Rect have_field{body.x + 24, y + 30, field_w, 26};
        const Rect new_field{body.x + 24, y + 116, field_w, 26};
        if (ctx.in.pressed && !ctx.popupOpen()) {
            setup_focus = ctx.hovered(have_field) ? 1 : ctx.hovered(new_field) ? 2 : 0;
            if (setup_focus) setup_choice = setup_focus - 1;
        }
        if (setup_choice == 0 && setup_focus != 1) countSetupFolder();
        if (ctx.radio(ui::id("su.have"), {body.x, y, body.w, 24}, "Use a folder I already have", setup_choice == 0)) setup_choice = 0;
        if (ctx.textField(ui::id("su.havepath"), have_field, setup_have, setup_focus == 1)) {
            setup_focus = 0;
            countSetupFolder();
        }
        if (ctx.button(ui::id("su.browse"), {have_field.x + field_w + 8, have_field.y, 102, 26}, "Browse...")) {
            std::string path;
            if (nativePickFolder(path)) {
                setup_have = path;
                setup_choice = 0;
                countSetupFolder();
            }
        }
        if (const auto line = setupFolderStatus(); !line.empty())
            ctx.label({have_field.x, have_field.y + 30, field_w, 20}, line);
        if (ctx.radio(ui::id("su.new"), {body.x, y + 86, body.w, 24}, "Make a new folder", setup_choice == 1)) setup_choice = 1;
        ctx.textField(ui::id("su.newpath"), new_field, setup_new, setup_focus == 2);
        if (ctx.button(ui::id("su.change"), {new_field.x + field_w + 8, new_field.y, 102, 26}, "Change...")) {
            std::string path;
            if (nativePickFolder(path)) {
                setup_new = (fs::path(path) / "Games").string();
                setup_choice = 1;
            }
        }
        if ((setup_choice == 0 && setup_have.empty()) || (setup_choice == 1 && setup_new.empty())) problem = "pick";
        break;
    }
    case 2: optionsPage(0, body); break;
    case 3: optionsPage(1, body); break;
    default: optionsPage(2, body); break;
    }

    canvas.hline(c.x - 7, c.y + c.h - 44, c.w + 14, t.shadow);
    canvas.hline(c.x - 7, c.y + c.h - 43, c.w + 14, t.light);
    if (setup_page >= 2 &&
        ctx.checkbox(ui::id("su.adv"), {c.x + 4, c.y + c.h - 29, 200, 22}, "Show advanced settings", edit.show_advanced))
        binding = -1;
    const int by = c.y + c.h - 32;
    const bool back = ctx.button(ui::id("su.back"), {c.x + c.w - 288, by, 88, 28}, "< Back", setup_page > 0);
    const bool next = ctx.button(ui::id("su.next"), {c.x + c.w - 196, by, 88, 28}, setup_page == last ? "Finish" : "Next >",
                                 problem.empty(), true) ||
                      (binding < 0 && setup_page < 2 && problem.empty() && ctx.in.key(SDLK_RETURN));
    const bool cancel = ctx.button(ui::id("su.cancel"), {c.x + c.w - 90, by, 88, 28}, "Cancel") || close ||
                        (binding < 0 && ctx.in.key(SDLK_ESCAPE));
    if (back && setup_page > 0) {
        --setup_page;
        binding = -1;
    }
    if (cancel) {
        cancelSetup();
        return;
    }
    if (next) advanceSetup();
}

void App::cancelSetup() {
    binding = -1;
    dialog = Dialog::None;
    settings.save(settings_file);
}

void App::advanceSetup() {
    if (setup_page == 1) {
        if ((setup_choice == 0 ? setup_have : setup_new).empty()) return;
        setup_focus = 0;
        if (setup_choice == 0) {
            countSetupFolder();
            if (setup_games < 0) return;
        }
    }
    if (setup_page < (setup_custom ? 4 : 1)) {
        ++setup_page;
        return;
    }

    std::string folder = setup_choice == 0 ? setup_have : setup_new;
    if (setup_choice == 1) {
        std::error_code ec;
        fs::create_directories(folder, ec);
        if (!fs::is_directory(folder, ec)) {
            showMessage("Setup", "Couldn't make the folder " + folder + ".");
            return;
        }
    }
    if (!setup_custom) {
        const bool advanced = edit.show_advanced;
        edit = settings;
        edit.show_advanced = advanced;
    }
    edit.rom_folders = {folder};
    settings = edit;
    binding = -1;
    dialog = Dialog::None;
    applySettings();
    settings.save(settings_file);
    filter.clear();
    refreshLibrary();
}

void App::openFolder(const std::string& path) {
#ifdef _WIN32
    const std::wstring wpath = utf8ToWide(path);
    ShellExecuteW(nullptr, L"open", wpath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
    std::error_code ec;
    const std::string url = "file://" + fs::absolute(path, ec).string();
    SDL_OpenURL(url.c_str());
#endif
}

bool App::nativeOpenFile(std::string& out) {
#ifdef _WIN32
    SDL_SysWMinfo wm;
    SDL_VERSION(&wm.version);
    HWND owner = SDL_GetWindowWMInfo(window, &wm) ? wm.info.win.window : nullptr;
    std::wstring file(4096, L'\0');
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"SNES ROMs (*.sfc, *.smc, *.st, *.bs)\0*.sfc;*.smc;*.swc;*.fig;*.st;*.bs\0All files\0*.*\0";
    ofn.lpstrFile = file.data();
    ofn.nMaxFile = (DWORD)file.size();
    ofn.lpstrTitle = L"Open ROM";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        out = windows_path::wideToUtf8(file.c_str());
        return !out.empty();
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
    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) && dlg) {
        DWORD opts = 0;
        if (SUCCEEDED(dlg->GetOptions(&opts)))
            dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        dlg->SetTitle(L"Choose a folder with SNES ROMs");
        bool ok = false;
        if (SUCCEEDED(dlg->Show(owner))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item)) && item) {
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                    out = windows_path::wideToUtf8(path);
                    ok = !out.empty();
                    CoTaskMemFree(path);
                }
                item->Release();
            }
        }
        dlg->Release();
        return ok;
    }
    BROWSEINFOW bi{};
    bi.hwndOwner = owner;
    bi.lpszTitle = L"Choose a folder with SNES ROMs";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST id = SHBrowseForFolderW(&bi);
    if (!id) return false;
    wchar_t path[MAX_PATH] = L"";
    const bool ok = SHGetPathFromIDListW(id, path);
    CoTaskMemFree(id);
    if (ok) out = windows_path::wideToUtf8(path);
    return ok && !out.empty();
#else
    (void)out;
    return false;
#endif
}

// The desktop front end: game list, menus, settings, the play window,
// audio output, input and the extra tool windows.

#pragma once

#include "analog.hpp"
#include "audioout.hpp"
#include "crt.hpp"
#include "library.hpp"
#include "manipulator.hpp"
#include "netplay.hpp"
#include "pacer.hpp"
#include "perf.hpp"
#include "rewind.hpp"
#include "runahead.hpp"
#include "settings.hpp"
#include "system.hpp"
#include "ui.hpp"
#include "visualizer.hpp"

#include <SDL2/SDL.h>
#include <memory>
#include <string>
#include <vector>

class App {
public:
    struct Options {
        std::string rom;
        bool visualizer = false;
        bool manipulator = false;
        bool fullscreen = false;
        std::string trace_path;
        std::string state_path;
    };

    int run(const Options& options);
#ifdef _WIN32
    App();
    ~App();
#endif

private:
    enum class Dialog { None, Settings, About, Pause, Message, PathEntry, Netplay, Setup };
    enum MenuId {
        MOpenRom = 1, MAddFolder, MRefresh, MCloseGame, MExit,
        MPlay, MPause, MReset, MPower, MSaveState, MLoadState, MNextSlot, MRewind,
        MIntegerScale, MAspect87, MAspect43, MAspectSquare, MFullscreen, MShowFps, MCrt,
        MSettings, MSetup, MVisualizer, MManipulator, MScreenshot, MControls, MAbout, MNetplay, MNetStop,
        MShowFrametime,
        MFilter = 420,
        MSignal = 430,
        MRecent = 1000,
    };

    Settings settings;
    std::string settings_file;

    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    SDL_Texture* game_tex = nullptr;
    SDL_Texture* crt_tex = nullptr;
    int crt_tex_w = 0, crt_tex_h = 0;
    SDL_Texture* ui_tex = nullptr;
    int ui_tex_w = 0, ui_tex_h = 0;
    int ui_rows_top = 0, ui_rows_bottom = 0;
    SDL_Texture* sharp_tex = nullptr;   // the picture at a whole-number size, for sharp scaling
    int sharp_w = 0, sharp_h = 0;
    bool sharp_dirty = true;
    void (*gl_finish)() = nullptr;
    SDL_AudioDeviceID audio_dev = 0;
    int audio_rate = 48000;
    int audio_ms_now = 0;
    AudioOut audio_out;
    Pacer pacer;
    PerfStats perf;
    bool display_changed = true;
    int run_ahead_now = 0;
    bool sound_held = false;
    int crash_check = 0, lost_count = 0;
    bool crash_reported = false;
    int slow_frames = 0;
    RunAhead ahead;
    std::vector<SDL_GameController*> pads;

    ui::Canvas canvas;
    float scale = 1.0f;
    ui::Context ctx{canvas, ui::themeAt(3)};

    System sys;
    bool in_game = false;
    bool user_paused = false;
    bool running = true;
    bool new_frame = false;
    std::string trace_path;
    std::string dev_snapshot;

    std::vector<GameEntry> games;
    uint64_t library_stamp = 0;
    std::vector<int> shown;
    std::string filter;
    int selected = 0, scroll = 0;
    const GameEntry* selectedGame() const;
    void updateShown();

    Dialog dialog = Dialog::None;
    Settings edit;
    int settings_tab = 0;
    int video_advanced_group = 0;
    int binding = -1;                 // key being rebound: 0-11 buttons, 100+ hotkeys
    std::string message_title, message_text;
    std::string path_text;
    int path_purpose = 0;             // 0 open ROM, 1 add folder

    bool first_run = false;
    int setup_page = 0;
    bool setup_custom = false;
    int setup_choice = 0;             // 0 a folder they have, 1 a new one
    int setup_focus = 0;              // which path field takes typing
    std::string setup_have, setup_new, setup_counted;
    int setup_games = -1, setup_saves = 0;

    Visualizer vis;
    Manipulator man;

    analog::Encoder encoder;
    analog::Decoder decoder;
    analog::Signal signal;
    std::vector<uint32_t> tv_picture;
    crt::Filter crt_filter;
    std::vector<uint32_t> crt_picture;
    uint32_t crt_frame_index = 0;

    Netplay net;
    std::string net_address = "127.0.0.1";
    std::string net_port = "7845";
    int net_focus = 0;

    Rewind rewind;
    int rewind_tick = 0;
    bool rewinding = false;
    std::vector<uint8_t> rewind_state;

    std::string toast;
    uint32_t toast_until = 0;
    int fps_frames = 0;
    uint32_t fps_since = 0;
    double fps = 0.0;
    uint32_t last_save_check = 0;
    uint32_t last_tool_draw = 0;

    bool init(const Options& options);
    void shutdown();
    void applySettings();
    float pickScale() const;
    void openAudio();
    void closeAudio();
    void ensureTextures();
    void openPads();
    void openTool(ToolWindow& tool, const char* title, int width, int height);

#ifdef _WIN32
    struct Win32Ui;
    std::unique_ptr<Win32Ui> native_ui;
    bool native_library_visible = false;
    struct WindowMotion;
    Pacer drag_pacer;
    bool pumping_native_events = false;
    bool drag_ticking = false;
    bool drag_advanced = false;
    void tickWindowMotion();
    void trackWindowMotion(void* hwnd);
#endif

    void pumpEvents(bool wait);
    void handleKey(const SDL_KeyboardEvent& k);
    bool canRun() const;
    void emulate(int frames);
    void runFrame(const Inputs& in);
    void watchSpeed();
    double displayRefresh() const;
    void shortenSwapQueue();
    uint16_t padState(int player);
    // what's plugged into the ports, and reading the mouse for it
    Device port_device[2] = {Device::Pad, Device::Pad};
    Device auto_port[2] = {Device::Pad, Device::Pad};   // what Automatic means for this game
    float mouse_dx = 0.0f, mouse_dy = 0.0f;
    bool mouse_captured = false;
    bool mouse_wait_release = false;
    bool scope_turbo = false, select_was = false;
    SDL_Rect picture{0, 0, 0, 0};
    SDL_Cursor* crosshair = nullptr;
    bool crosshair_shown = false;
    void choosePorts();
    Inputs gatherInput();
    void captureMouse(bool on);
    bool overPicture(int x, int y) const;
    bool allowsGamePointer() const;
    void updateCursor();

    bool startGame(const std::string& path);
    void stopGame();
    void refreshLibrary();
    void addRomFolder(const std::string& path);
    void takeScreenshot();
    void saveSlot();
    void loadSlot();
    bool loadStateFile(const std::string& path);
    void checkForCrash();
    void showMessage(const std::string& title, const std::string& text);
    void notify(const std::string& text);

    void draw();
    void drawGame(int width, int height);
    void drawPicture(const SDL_Rect& src, const SDL_Rect& dst);
    void present();
    ui::Rect gameRect(int out_w, int out_h, int menu_h) const;
    void drawLibrary();
    void drawGameOverlay();
    void drawDialog();
    void settingsDialog();
    void commitSettings();
    void optionsPage(int page, const ui::Rect& p);
    void setupDialog();
    void startSetup();
    void countSetupFolder();
    std::string setupFolderStatus() const;
    void cancelSetup();
    void advanceSetup();
    void openFolder(const std::string& path);
    void aboutDialog();
    static std::string aboutText();
    void pauseDialog();
    void messageDialog();
    void pathDialog();
    void netplayDialog();
    void hostNetplay();
    void joinNetplay();
    std::vector<ui::Menu> menus() const;
    void onMenu(int id);

    bool nativeOpenFile(std::string& out);
    bool nativePickFolder(std::string& out);
    void askForPath(int purpose);

    static void audioCallback(void* user, Uint8* stream, int len);
};

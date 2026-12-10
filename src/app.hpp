// The desktop front end: game list, menus, settings, the play window,
// audio output, input and the extra tool windows.

#pragma once

#include "library.hpp"
#include "manipulator.hpp"
#include "settings.hpp"
#include "system.hpp"
#include "ui.hpp"
#include "visualizer.hpp"

#include <SDL2/SDL.h>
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
    };

    int run(const Options& options);

private:
    enum class Dialog { None, Settings, About, Pause, Message, PathEntry };

    Settings settings;
    std::string settings_file;

    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    SDL_Texture* game_tex = nullptr;
    SDL_Texture* ui_tex = nullptr;
    int ui_tex_w = 0, ui_tex_h = 0;
    bool game_tex_smooth = false;
    SDL_AudioDeviceID audio_dev = 0;
    std::vector<SDL_GameController*> pads;

    ui::Canvas canvas;
    ui::Context ctx{canvas, ui::themeAt(3)};

    System sys;
    bool in_game = false;
    bool user_paused = false;
    bool focused = true;
    bool running = true;
    bool new_frame = false;
    std::string trace_path;
    std::string dev_snapshot;

    std::vector<GameEntry> games;
    int selected = 0, scroll = 0;

    Dialog dialog = Dialog::None;
    Settings edit;
    int settings_tab = 0;
    int binding = -1;                 // key being rebound: 0-11 buttons, 100+ hotkeys
    std::string message_title, message_text;
    std::string path_text;
    int path_purpose = 0;             // 0 open ROM, 1 add folder

    Visualizer vis;
    Manipulator man;

    std::string toast;
    uint32_t toast_until = 0;
    uint64_t perf_last = 0;
    double frame_debt = 0.0;
    int fps_frames = 0;
    uint32_t fps_since = 0;
    double fps = 0.0;
    uint32_t last_save_check = 0;
    uint32_t last_tool_draw = 0;

    bool init(const Options& options);
    void shutdown();
    void applySettings();
    void openAudio();
    void closeAudio();
    void ensureTextures();
    void openPads();

    void pumpEvents();
    void handleKey(const SDL_KeyboardEvent& k);
    void emulate();
    uint16_t padState(int port);

    bool startGame(const std::string& path);
    void stopGame();
    void refreshLibrary();
    void takeScreenshot();
    void showMessage(const std::string& title, const std::string& text);
    void notify(const std::string& text);

    void render();
    ui::Rect gameRect(int out_w, int out_h, int menu_h) const;
    void drawLibrary();
    void drawGameOverlay();
    void drawDialog();
    void settingsDialog();
    void aboutDialog();
    void pauseDialog();
    void messageDialog();
    void pathDialog();
    std::vector<ui::Menu> menus() const;
    void onMenu(int id);

    bool nativeOpenFile(std::string& out);
    bool nativePickFolder(std::string& out);
    void askForPath(int purpose);

    static void audioCallback(void* user, Uint8* stream, int len);
};

// Base for the extra windows (Visualizer, Manipulator): owns an SDL window
// with its own canvas and widget context.

#pragma once

#include "ui.hpp"

#include <SDL2/SDL.h>
#include <string>

class ToolWindow {
public:
    virtual ~ToolWindow();
    bool open(const std::string& title, int w, int h, SDL_Window* beside);
    void close();
    bool isOpen() const { return window != nullptr; }
    uint32_t windowID() const { return window ? SDL_GetWindowID(window) : 0; }
    // returns false if the window asked to close
    bool handleEvent(const SDL_Event& e);
    void setTheme(const ui::Theme& t) { ctx.theme = &t; }
    void setScale(float s) { scale = s; }
#ifdef SF_DEV_HOOKS
    void dumpCanvas(const char* path) {
        if (!window || canvas.width() < 2) return;
        SDL_Surface* s = SDL_CreateRGBSurfaceWithFormatFrom(canvas.data(), canvas.pixelWidth(), canvas.pixelHeight(), 32,
                                                            canvas.pixelWidth() * 4, SDL_PIXELFORMAT_ARGB8888);
        if (s) { SDL_SaveBMP(s, path); SDL_FreeSurface(s); }
    }
#endif

protected:
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    SDL_Texture* texture = nullptr;
    ui::Canvas canvas;
    ui::Context ctx{canvas, ui::themeAt(3)};
    int tex_w = 0, tex_h = 0;
    float scale = 1.0f;

    void beginDraw();     // resizes the canvas to the window and starts a UI frame
    void present();
};

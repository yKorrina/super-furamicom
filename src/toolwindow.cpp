#include "toolwindow.hpp"

#include <algorithm>
#include <cstdint>

namespace {
#include "icon_data.inc"
}

ToolWindow::~ToolWindow() { close(); }

bool ToolWindow::open(const std::string& title, int w, int h, SDL_Window* beside) {
    if (window) {
        SDL_RaiseWindow(window);
        return true;
    }
    int x = SDL_WINDOWPOS_CENTERED, y = SDL_WINDOWPOS_CENTERED;
    if (beside) {
        int bx, by, bw, bh;
        SDL_GetWindowPosition(beside, &bx, &by);
        SDL_GetWindowSize(beside, &bw, &bh);
        x = bx + bw + 16;
        y = by;
        SDL_Rect usable;
        if (SDL_GetDisplayUsableBounds(SDL_GetWindowDisplayIndex(beside), &usable) == 0 && x + w > usable.x + usable.w)
            x = std::max(usable.x, usable.x + usable.w - w);
    }
    w = (int)(w * scale);
    h = (int)(h * scale);
    window = SDL_CreateWindow(title.c_str(), x, y, w, h, SDL_WINDOW_RESIZABLE);
    if (!window) return false;
    SDL_SetWindowMinimumSize(window, (int)(480 * scale), (int)(320 * scale));
    if (SDL_Surface* icon = SDL_CreateRGBSurfaceWithFormatFrom((void*)kIcon32, 32, 32, 32, 32 * 4, SDL_PIXELFORMAT_ARGB8888)) {
        SDL_SetWindowIcon(window, icon);
        SDL_FreeSurface(icon);
    }
    renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
    if (!renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer) {
        close();
        return false;
    }
    return true;
}

void ToolWindow::close() {
    if (texture) SDL_DestroyTexture(texture);
    if (renderer) SDL_DestroyRenderer(renderer);
    if (window) SDL_DestroyWindow(window);
    texture = nullptr;
    renderer = nullptr;
    window = nullptr;
    tex_w = tex_h = 0;
}

bool ToolWindow::handleEvent(const SDL_Event& e) {
    if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_CLOSE) return false;
    if (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_ESCAPE && !ctx.popupOpen()) return false;
    ctx.in.feed(e, scale);
    return true;
}

void ToolWindow::beginDraw() {
    int w = 0, h = 0;
    SDL_GetRendererOutputSize(renderer, &w, &h);
    if (scale != canvas.scale()) canvas.setScale(scale);
    if (w != canvas.pixelWidth() || h != canvas.pixelHeight()) canvas.resize(w, h);
    ctx.beginFrame();
}

void ToolWindow::present() {
    ctx.endFrame();
    ctx.in.beginFrame();
    if (!texture || tex_w != canvas.pixelWidth() || tex_h != canvas.pixelHeight()) {
        if (texture) SDL_DestroyTexture(texture);
        tex_w = canvas.pixelWidth();
        tex_h = canvas.pixelHeight();
        texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, tex_w, tex_h);
    }
    SDL_UpdateTexture(texture, nullptr, canvas.data(), tex_w * 4);
    SDL_RenderClear(renderer);
    SDL_RenderCopy(renderer, texture, nullptr, nullptr);
    SDL_RenderPresent(renderer);
}

// A small software-rendered widget kit in the style of classic desktop
// dialogs: beveled buttons, sunken list boxes, group boxes, menus.
//
// Everything is drawn into an ARGB pixel buffer each frame (immediate mode),
// so the same code runs on every platform and every window can be themed.

#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include <SDL2/SDL.h>

namespace ui {

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    bool contains(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    Rect inset(int d) const { return {x + d, y + d, w - 2 * d, h - 2 * d}; }
};

enum class FontId { Regular, Bold, Mono };

struct Theme {
    const char* name;
    uint32_t desktop;      // behind everything
    uint32_t face;         // dialogs and buttons
    uint32_t light;        // bevel highlight
    uint32_t shadow;       // bevel shadow
    uint32_t dark;         // outer bevel shadow
    uint32_t text;
    uint32_t disabled;
    uint32_t window;       // list boxes, edit fields
    uint32_t window_text;
    uint32_t select_bg;
    uint32_t select_text;
    uint32_t title_a;      // caption gradient
    uint32_t title_b;
    uint32_t title_text;
};

int themeCount();
const Theme& themeAt(int index);
int findTheme(const std::string& name);

uint32_t mix(uint32_t a, uint32_t b, int amount_of_b_256);

class Canvas {
public:
    void resize(int pixel_w, int pixel_h);
    void setScale(float s);
    float scale() const { return scale_; }
    int width() const { return lw_; }
    int height() const { return lh_; }
    int pixelWidth() const { return w_; }
    int pixelHeight() const { return h_; }
    uint32_t* data() { return px_.data(); }
    const uint32_t* data() const { return px_.data(); }

    void clear(uint32_t c);
    void clearRows(int top, int bottom);
    // the band of pixel rows touched since resetDirty()
    void resetDirty() { dirty_top_ = h_; dirty_bottom_ = 0; }
    int dirtyTop() const { return dirty_top_; }
    int dirtyBottom() const { return dirty_bottom_; }
    void fill(Rect r, uint32_t c);
    void gradient(Rect r, uint32_t left, uint32_t right);
    void frame(Rect r, uint32_t c);
    void hline(int x, int y, int len, uint32_t c);
    void vline(int x, int y, int len, uint32_t c);
    void pixel(int x, int y, uint32_t c);
    void dottedFrame(Rect r, uint32_t c);
    void line(int x0, int y0, int x1, int y1, uint32_t c);
    void stroke(float x0, float y0, float x1, float y1, float width, uint32_t c);
    void arrow(Rect r, int direction, uint32_t c);     // 0 up, 1 down, 2 left, 3 right
    void checkMark(Rect r, uint32_t c);
    void radioDot(Rect r, const Theme& t, bool enabled, bool selected);

    void bevel(Rect r, const Theme& t, bool sunken);
    void thinBevel(Rect r, const Theme& t, bool sunken);
    void groove(Rect r, const Theme& t);

    int text(int x, int y, const std::string& s, uint32_t c, FontId f = FontId::Regular);
    void textIn(Rect r, const std::string& s, uint32_t c, FontId f = FontId::Regular, int align = 0);  // -1 left 0 center 1 right
    static int textWidth(const std::string& s, FontId f = FontId::Regular);
    static int lineHeight(FontId f = FontId::Regular);
    static std::string fit(const std::string& s, int width, FontId f = FontId::Regular);

    void blit(const uint32_t* src, int sw, int sh, int stride, Rect dst);
    void pushClip(Rect r);
    void popClip();

private:
    int w_ = 0, h_ = 0, lw_ = 0, lh_ = 0;
    float scale_ = 1.0f;
    std::vector<uint32_t> px_;
    int dirty_top_ = 0, dirty_bottom_ = 0;
    void touch(int top, int bottom) {
        dirty_top_ = std::min(dirty_top_, top);
        dirty_bottom_ = std::max(dirty_bottom_, bottom);
    }
    std::vector<Rect> clips_;
    Rect clip_{};
    int P(int v) const { return (int)(v * scale_ + 0.5f); }
    Rect phys(Rect r) const;
    int thickness() const { return scale_ < 1.75f ? 1 : (int)(scale_ + 0.25f); }
    void fillPhys(Rect r, uint32_t c);
    void blend(int x, int y, uint32_t c, int alpha);
    int drawText(int px, int py, const std::string& s, uint32_t c, FontId f);
};

struct Input {
    int mx = -10000, my = -10000;
    bool down = false;
    bool pressed = false;       // went down this frame
    bool released = false;      // went up this frame
    bool double_click = false;
    bool right_pressed = false;
    int wheel = 0;
    std::vector<SDL_Keycode> keys;
    std::string typed;
    void beginFrame() { pressed = released = double_click = right_pressed = false; wheel = 0; keys.clear(); typed.clear(); }
    void feed(const SDL_Event& e, float scale);
    bool key(SDL_Keycode k) const { for (auto x : keys) if (x == k) return true; return false; }
};

// One menu entry; an empty label makes a separator.
struct MenuItem {
    std::string label;
    std::string shortcut;
    int id = 0;
    bool checked = false;
    bool enabled = true;
};

struct Menu {
    std::string title;
    std::vector<MenuItem> items;
};

struct Column {
    std::string title;
    int width;
};

class Context {
public:
    Canvas& canvas;
    const Theme* theme;
    Input in;

    Context(Canvas& c, const Theme& t) : canvas(c), theme(&t) {}

    void beginFrame();
    void endFrame();   // draws open popups on top
    bool popupOpen() const { return open_menu >= 0 || combo_open != 0; }
    bool mouseFree() const { return !popupOpen() && modal_depth == 0; }

    bool button(uint32_t id, Rect r, const std::string& label, bool enabled = true, bool is_default = false);
    bool checkbox(uint32_t id, Rect r, const std::string& label, bool& value, bool enabled = true);
    bool radio(uint32_t id, Rect r, const std::string& label, bool selected, bool enabled = true);
    bool slider(uint32_t id, Rect r, int& value, int lo, int hi);
    bool combo(uint32_t id, Rect r, int& index, const std::vector<std::string>& items);
    void label(Rect r, const std::string& text, int align = -1, FontId f = FontId::Regular, bool enabled = true);
    void groupBox(Rect r, const std::string& title);
    bool tabs(uint32_t id, Rect r, const std::vector<std::string>& names, int& current);
    void statusBar(Rect r, const std::vector<std::pair<std::string, int>>& parts);
    void caption(Rect r, const std::string& title, bool active = true);
    // returns the clicked item id, or 0
    int menuBar(Rect r, const std::vector<Menu>& menus);
    // list view; returns true when a row was activated (double click / Enter)
    bool listView(uint32_t id, Rect r, const std::vector<Column>& cols, const std::vector<std::vector<std::string>>& rows,
                  int& selected, int& scroll, bool keyboard_focus);
    void scrollbar(uint32_t id, Rect r, int& pos, int visible, int total);
    // single-line text entry; returns true when Enter is pressed
    bool textField(uint32_t id, Rect r, std::string& text, bool focused);

    // modal dialog frame (centered); content area is returned
    Rect beginDialog(const std::string& title, int w, int h, bool* close_clicked);
    void endDialog();

    bool hovered(Rect r) const {
        if (block_outside_dialog && !modal_rect.contains(in.mx, in.my)) return false;
        return r.contains(in.mx, in.my);
    }
    // set each frame by the owner while a dialog is showing
    bool block_outside_dialog = false;

private:
    uint32_t active = 0;
    int open_menu = -1;
    std::vector<Menu> menus_copy;
    std::vector<Rect> menu_title_rects;
    Rect menu_bar_rect{};
    int menu_clicked = 0;
    bool menu_just_opened = false;

    uint32_t combo_open = 0;
    Rect combo_rect{};
    std::vector<std::string> combo_items;
    int combo_choice = -1;
    uint32_t combo_result_id = 0;
    int combo_result = -1;

    int modal_depth = 0;
    Rect modal_rect{};
    bool inModal() const { return modal_rect.contains(in.mx, in.my); }
    bool blockedByPopup(Rect r) const;

    void drawMenuDropdown();
    void drawComboDropdown();
};

// simple string hashing for widget ids
constexpr uint32_t id(const char* s, uint32_t seed = 2166136261u) {
    return *s ? id(s + 1, (seed ^ (uint8_t)*s) * 16777619u) : seed;
}
inline uint32_t id(const char* s, int index) { return id(s) ^ ((uint32_t)index * 2654435761u); }

} // namespace ui

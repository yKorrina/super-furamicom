#include "ui.hpp"

#include <algorithm>
#include <cstring>

namespace ui {

namespace {

struct Glyph {
    uint8_t advance;
    uint8_t width;
    uint16_t rows[14];
};

struct FontFace {
    int height;
    int ascent;
    Glyph glyphs[95];
};

#include "font_data.inc"

const FontFace& faceFor(FontId f) {
    switch (f) {
    case FontId::Bold: return kBold;
    case FontId::Mono: return kMono;
    default: return kRegular;
    }
}

// Eight color schemes. Cloud is the plain grey desktop look; the others
// keep the same layout with darker, tinted faces.
const Theme kThemes[] = {
    {"Midnight", 0xFF081018, 0xFF2B3440, 0xFF4F5D6E, 0xFF161C24, 0xFF06090C, 0xFFE6EEF5, 0xFF6F7C8A,
     0xFF1C232C, 0xFFDDE6EE, 0xFF5E8395, 0xFFFFFFFF, 0xFF1B3550, 0xFF5E8395, 0xFFFFE7A0},
    {"Aurora", 0xFF091310, 0xFF2A3F37, 0xFF4E6E61, 0xFF16241E, 0xFF07100C, 0xFFE4F5EC, 0xFF6E877C,
     0xFF1A2A23, 0xFFDDF7EC, 0xFF3A6E5D, 0xFFFFFFFF, 0xFF183A31, 0xFF74A88E, 0xFFF5FFB9},
    {"Ember", 0xFF140B09, 0xFF3E2C24, 0xFF6A4C3E, 0xFF221610, 0xFF0F0806, 0xFFFFEEDD, 0xFF8A6E60,
     0xFF2A1D17, 0xFFFFECDC, 0xFF7A4A34, 0xFFFFFFFF, 0xFF5A2E1E, 0xFFCC8C5D, 0xFFFFE2A3},
    {"Cloud", 0xFF3A6EA5, 0xFFD4D0C8, 0xFFFFFFFF, 0xFF808080, 0xFF404040, 0xFF000000, 0xFF808080,
     0xFFFFFFFF, 0xFF000000, 0xFF0A246A, 0xFFFFFFFF, 0xFF0A246A, 0xFFA6CAF0, 0xFFFFFFFF},
    {"Harbor", 0xFF07131D, 0xFF23384E, 0xFF3F5F80, 0xFF11202E, 0xFF060C12, 0xFFE2F2FC, 0xFF6A8299,
     0xFF162738, 0xFFD7EFFA, 0xFF24557D, 0xFFFFFFFF, 0xFF14344D, 0xFF67A9D8, 0xFFFFF0B4},
    {"Grove", 0xFF0B1208, 0xFF2E3E28, 0xFF52694A, 0xFF182215, 0xFF080C06, 0xFFE8F6DC, 0xFF74866C,
     0xFF1D2A1B, 0xFFE5F6D7, 0xFF3B6A35, 0xFFFFFFFF, 0xFF23361D, 0xFF8EBB76, 0xFFFFF2B0},
    {"Rose", 0xFF170C14, 0xFF432838, 0xFF6E4A5F, 0xFF261521, 0xFF10080D, 0xFFFFEAF3, 0xFF957384,
     0xFF2C1A26, 0xFFFFE8F2, 0xFF7D4466, 0xFFFFFFFF, 0xFF45253A, 0xFFE59ABA, 0xFFFFF0C8},
    {"Sunset", 0xFF1A0C14, 0xFF48243A, 0xFF74405E, 0xFF2A1222, 0xFF12070D, 0xFFFFEBDD, 0xFF9A7080,
     0xFF321724, 0xFFFFE7D2, 0xFF94435C, 0xFFFFFFFF, 0xFF4F2742, 0xFFFFAE73, 0xFFFFF0BC},
};

} // namespace

int themeCount() { return (int)(sizeof(kThemes) / sizeof(kThemes[0])); }
const Theme& themeAt(int index) { return kThemes[(index % themeCount() + themeCount()) % themeCount()]; }

int findTheme(const std::string& name) {
    for (int i = 0; i < themeCount(); ++i) {
        std::string a = kThemes[i].name, b = name;
        std::transform(a.begin(), a.end(), a.begin(), ::tolower);
        std::transform(b.begin(), b.end(), b.begin(), ::tolower);
        if (a == b) return i;
    }
    return 3;   // Cloud
}

uint32_t mix(uint32_t a, uint32_t b, int t) {
    t = std::clamp(t, 0, 256);
    uint32_t out = 0xFF000000u;
    for (int s = 0; s < 24; s += 8) {
        const int ca = (a >> s) & 255, cb = (b >> s) & 255;
        out |= (uint32_t)((ca * (256 - t) + cb * t) >> 8) << s;
    }
    return out;
}

// ---------------------------------------------------------------- canvas

void Canvas::resize(int w, int h) {
    w_ = std::max(1, w);
    h_ = std::max(1, h);
    px_.assign((std::size_t)w_ * h_, 0xFF000000u);
    clips_.clear();
    clip_ = {0, 0, w_, h_};
}

void Canvas::pushClip(Rect r) {
    clips_.push_back(clip_);
    const int x0 = std::max(clip_.x, r.x), y0 = std::max(clip_.y, r.y);
    const int x1 = std::min(clip_.x + clip_.w, r.x + r.w), y1 = std::min(clip_.y + clip_.h, r.y + r.h);
    clip_ = {x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
}

void Canvas::popClip() {
    if (clips_.empty()) return;
    clip_ = clips_.back();
    clips_.pop_back();
}

void Canvas::clear(uint32_t c) { std::fill(px_.begin(), px_.end(), c); }

void Canvas::fill(Rect r, uint32_t c) {
    const int x0 = std::max(r.x, clip_.x), y0 = std::max(r.y, clip_.y);
    const int x1 = std::min(r.x + r.w, clip_.x + clip_.w), y1 = std::min(r.y + r.h, clip_.y + clip_.h);
    for (int y = y0; y < y1; ++y) std::fill(&px_[(std::size_t)y * w_ + x0], &px_[(std::size_t)y * w_ + x0] + std::max(0, x1 - x0), c);
}

void Canvas::gradient(Rect r, uint32_t left, uint32_t right) {
    for (int i = 0; i < r.w; ++i) vline(r.x + i, r.y, r.h, mix(left, right, r.w > 1 ? i * 256 / (r.w - 1) : 0));
}

void Canvas::pixel(int x, int y, uint32_t c) {
    if (x < clip_.x || y < clip_.y || x >= clip_.x + clip_.w || y >= clip_.y + clip_.h) return;
    px_[(std::size_t)y * w_ + x] = c;
}

void Canvas::hline(int x, int y, int len, uint32_t c) { fill({x, y, len, 1}, c); }
void Canvas::vline(int x, int y, int len, uint32_t c) { fill({x, y, 1, len}, c); }

void Canvas::frame(Rect r, uint32_t c) {
    hline(r.x, r.y, r.w, c);
    hline(r.x, r.y + r.h - 1, r.w, c);
    vline(r.x, r.y, r.h, c);
    vline(r.x + r.w - 1, r.y, r.h, c);
}

void Canvas::dottedFrame(Rect r, uint32_t c) {
    for (int i = 0; i < r.w; i += 2) { pixel(r.x + i, r.y, c); pixel(r.x + i, r.y + r.h - 1, c); }
    for (int i = 0; i < r.h; i += 2) { pixel(r.x, r.y + i, c); pixel(r.x + r.w - 1, r.y + i, c); }
}

void Canvas::line(int x0, int y0, int x1, int y1, uint32_t c) {
    const int dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0);
    const int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        pixel(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void Canvas::bevel(Rect r, const Theme& t, bool sunken) {
    const uint32_t outer_tl = sunken ? t.shadow : t.light;
    const uint32_t outer_br = sunken ? t.light : t.dark;
    const uint32_t inner_tl = sunken ? t.dark : mix(t.face, t.light, 96);
    const uint32_t inner_br = sunken ? mix(t.face, t.light, 64) : t.shadow;
    hline(r.x, r.y, r.w - 1, outer_tl);
    vline(r.x, r.y, r.h - 1, outer_tl);
    hline(r.x, r.y + r.h - 1, r.w, outer_br);
    vline(r.x + r.w - 1, r.y, r.h, outer_br);
    hline(r.x + 1, r.y + 1, r.w - 3, inner_tl);
    vline(r.x + 1, r.y + 1, r.h - 3, inner_tl);
    hline(r.x + 1, r.y + r.h - 2, r.w - 2, inner_br);
    vline(r.x + r.w - 2, r.y + 1, r.h - 2, inner_br);
}

void Canvas::thinBevel(Rect r, const Theme& t, bool sunken) {
    const uint32_t tl = sunken ? t.shadow : t.light;
    const uint32_t br = sunken ? t.light : t.shadow;
    hline(r.x, r.y, r.w - 1, tl);
    vline(r.x, r.y, r.h - 1, tl);
    hline(r.x, r.y + r.h - 1, r.w, br);
    vline(r.x + r.w - 1, r.y, r.h, br);
}

void Canvas::groove(Rect r, const Theme& t) {
    frame({r.x, r.y, r.w - 1, r.h - 1}, t.shadow);
    frame({r.x + 1, r.y + 1, r.w - 1, r.h - 1}, t.light);
}

void Canvas::glyph(int x, int y, char ch, uint32_t c, FontId f) {
    if (ch < 32 || ch > 126) ch = '?';
    const FontFace& face = faceFor(f);
    const Glyph& g = face.glyphs[ch - 32];
    for (int row = 0; row < face.height; ++row) {
        const uint16_t bits = g.rows[row];
        if (!bits) continue;
        for (int col = 0; col < g.width; ++col)
            if (bits & (1u << col)) pixel(x + col, y + row, c);
    }
}

int Canvas::text(int x, int y, const std::string& s, uint32_t c, FontId f) {
    const FontFace& face = faceFor(f);
    int cx = x;
    for (char ch : s) {
        glyph(cx, y, ch, c, f);
        const int code = (ch < 32 || ch > 126) ? '?' : ch;
        cx += face.glyphs[code - 32].advance;
    }
    return cx - x;
}

int Canvas::textWidth(const std::string& s, FontId f) {
    const FontFace& face = faceFor(f);
    int w = 0;
    for (char ch : s) {
        const int code = (ch < 32 || ch > 126) ? '?' : ch;
        w += face.glyphs[code - 32].advance;
    }
    return w;
}

int Canvas::lineHeight(FontId f) { return faceFor(f).height; }

std::string Canvas::fit(const std::string& s, int width, FontId f) {
    if (textWidth(s, f) <= width) return s;
    std::string out = s;
    while (!out.empty() && textWidth(out + "...", f) > width) out.pop_back();
    return out + "...";
}

void Canvas::textIn(Rect r, const std::string& s, uint32_t c, FontId f, int align) {
    const std::string shown = fit(s, r.w, f);
    const int tw = textWidth(shown, f);
    int x = r.x;
    if (align == 0) x = r.x + (r.w - tw) / 2;
    else if (align > 0) x = r.x + r.w - tw;
    const int y = r.y + (r.h - lineHeight(f)) / 2;
    text(x, y, shown, c, f);
}

void Canvas::blit(const uint32_t* src, int sw, int sh, int stride, Rect dst) {
    if (dst.w <= 0 || dst.h <= 0 || sw <= 0 || sh <= 0) return;
    const int x0 = std::max(dst.x, clip_.x), y0 = std::max(dst.y, clip_.y);
    const int x1 = std::min(dst.x + dst.w, clip_.x + clip_.w), y1 = std::min(dst.y + dst.h, clip_.y + clip_.h);
    for (int y = y0; y < y1; ++y) {
        const int sy = (y - dst.y) * sh / dst.h;
        const uint32_t* row = src + (std::size_t)sy * stride;
        uint32_t* out = &px_[(std::size_t)y * w_];
        for (int x = x0; x < x1; ++x) out[x] = row[(x - dst.x) * sw / dst.w];
    }
}

// ---------------------------------------------------------------- input

void Input::feed(const SDL_Event& e, int scale) {
    if (scale < 1) scale = 1;
    switch (e.type) {
    case SDL_MOUSEMOTION:
        mx = e.motion.x / scale;
        my = e.motion.y / scale;
        break;
    case SDL_MOUSEBUTTONDOWN:
        mx = e.button.x / scale;
        my = e.button.y / scale;
        if (e.button.button == SDL_BUTTON_LEFT) {
            down = true;
            pressed = true;
            if (e.button.clicks >= 2) double_click = true;
        } else if (e.button.button == SDL_BUTTON_RIGHT) {
            right_pressed = true;
        }
        break;
    case SDL_MOUSEBUTTONUP:
        mx = e.button.x / scale;
        my = e.button.y / scale;
        if (e.button.button == SDL_BUTTON_LEFT) {
            down = false;
            released = true;
        }
        break;
    case SDL_MOUSEWHEEL:
        wheel += e.wheel.y;
        break;
    case SDL_KEYDOWN:
        keys.push_back(e.key.keysym.sym);
        break;
    case SDL_TEXTINPUT:
        typed += e.text.text;
        break;
    case SDL_WINDOWEVENT:
        if (e.window.event == SDL_WINDOWEVENT_LEAVE) { mx = my = -10000; }
        break;
    default:
        break;
    }
}

// ---------------------------------------------------------------- context

void Context::beginFrame() {
    modal_depth = 0;
    menu_title_rects.clear();
}

void Context::endFrame() {
    if (open_menu >= 0) drawMenuDropdown();
    if (combo_open) drawComboDropdown();
    if (!in.down) active = 0;
    menu_just_opened = false;
}

bool Context::blockedByPopup(Rect) const { return popupOpen(); }

bool Context::button(uint32_t wid, Rect r, const std::string& text, bool enabled, bool is_default) {
    const Theme& t = *theme;
    const bool hot = enabled && !popupOpen() && hovered(r);
    if (hot && in.pressed) active = wid;
    const bool pushed = active == wid && hot && in.down;
    bool clicked = false;
    if (active == wid && in.released) {
        clicked = hot;
        active = 0;
    }

    canvas.fill(r, t.face);
    Rect b = r;
    if (is_default) {
        canvas.frame(r, t.dark);
        b = r.inset(1);
    }
    if (pushed) {
        canvas.frame(b, t.dark);
        canvas.frame(b.inset(1), t.shadow);
    } else {
        canvas.bevel(b, t, false);
    }
    Rect label_rect = r;
    if (pushed) { label_rect.x += 1; label_rect.y += 1; }
    if (enabled) {
        canvas.textIn(label_rect, text, t.text);
    } else {
        canvas.textIn({label_rect.x + 1, label_rect.y + 1, label_rect.w, label_rect.h}, text, t.light);
        canvas.textIn(label_rect, text, t.disabled);
    }
    return clicked;
}

bool Context::checkbox(uint32_t wid, Rect r, const std::string& text, bool& value, bool enabled) {
    const Theme& t = *theme;
    const bool hot = enabled && !popupOpen() && hovered(r);
    if (hot && in.pressed) active = wid;
    bool changed = false;
    if (active == wid && in.released) {
        if (hot) { value = !value; changed = true; }
        active = 0;
    }
    const Rect box{r.x, r.y + (r.h - 13) / 2, 13, 13};
    canvas.fill(box, (active == wid && hot) ? t.face : t.window);
    canvas.bevel(box, t, true);
    if (value) {
        const uint32_t c = enabled ? t.window_text : t.disabled;
        for (int i = 0; i < 7; ++i) {
            const int x = box.x + 3 + i;
            const int y = i < 3 ? box.y + 5 + i : box.y + 9 - (i - 2);
            canvas.vline(x, y, 3, c);
        }
    }
    const Rect lr{r.x + 18, r.y, r.w - 18, r.h};
    canvas.textIn(lr, text, enabled ? t.text : t.disabled, FontId::Regular, -1);
    return changed;
}

bool Context::radio(uint32_t wid, Rect r, const std::string& text, bool selected, bool enabled) {
    const Theme& t = *theme;
    const bool hot = enabled && !popupOpen() && hovered(r);
    if (hot && in.pressed) active = wid;
    bool clicked = false;
    if (active == wid && in.released) {
        clicked = hot;
        active = 0;
    }
    const int cx = r.x + 6, cy = r.y + r.h / 2;
    static const char* const shape[12] = {
        "....SSSS....", "..SSDDDDSS..", ".SDDWWWWDDL.", ".SDWWWWWWFL.", "SDWWWWWWWWFL", "SDWWWWWWWWFL",
        "SDWWWWWWWWFL", "SDWWWWWWWWFL", ".SDWWWWWWFL.", ".SFFWWWWFFL.", "..LLFFFFLL..", "....LLLL....",
    };
    for (int y = 0; y < 12; ++y)
        for (int x = 0; x < 12; ++x) {
            uint32_t c;
            switch (shape[y][x]) {
            case 'S': c = t.shadow; break;
            case 'D': c = t.dark; break;
            case 'W': c = enabled ? t.window : t.face; break;
            case 'F': c = t.face; break;
            case 'L': c = t.light; break;
            default: continue;
            }
            canvas.pixel(cx - 6 + x, cy - 6 + y, c);
        }
    if (selected) canvas.fill({cx - 2, cy - 2, 4, 4}, enabled ? t.window_text : t.disabled);
    canvas.textIn({r.x + 18, r.y, r.w - 18, r.h}, text, enabled ? t.text : t.disabled, FontId::Regular, -1);
    return clicked;
}

bool Context::slider(uint32_t wid, Rect r, int& value, int lo, int hi) {
    const Theme& t = *theme;
    const Rect track{r.x + 5, r.y + r.h / 2 - 2, r.w - 10, 4};
    canvas.bevel(track, t, true);
    const bool hot = !popupOpen() && hovered(r);
    if (hot && in.pressed) active = wid;
    const int before = value;
    if (active == wid && in.down && hi > lo) {
        const int pos = std::clamp(in.mx - track.x, 0, track.w);
        value = lo + (int)((int64_t)pos * (hi - lo) / std::max(1, track.w));
    }
    if (hot && in.wheel) value = std::clamp(value + in.wheel * std::max(1, (hi - lo) / 20), lo, hi);
    value = std::clamp(value, lo, hi);
    const int tx = track.x + (hi > lo ? (int)((int64_t)(value - lo) * track.w / (hi - lo)) : 0) - 5;
    const Rect thumb{tx, r.y + r.h / 2 - 10, 11, 20};
    canvas.fill(thumb, t.face);
    canvas.bevel(thumb, t, false);
    return value != before;
}

bool Context::combo(uint32_t wid, Rect r, int& index, const std::vector<std::string>& items) {
    const Theme& t = *theme;
    bool changed = false;
    if (combo_result_id == wid) {
        if (combo_result >= 0 && combo_result != index) { index = combo_result; changed = true; }
        combo_result_id = 0;
    }
    canvas.fill(r, t.window);
    canvas.bevel(r, t, true);
    const Rect arrow{r.x + r.w - 18, r.y + 2, 16, r.h - 4};
    canvas.fill(arrow, t.face);
    canvas.bevel(arrow, t, false);
    for (int i = 0; i < 4; ++i) canvas.hline(arrow.x + 4 + i, arrow.y + arrow.h / 2 - 1 + i, 7 - 2 * i, t.text);
    const std::string shown = (index >= 0 && index < (int)items.size()) ? items[index] : std::string();
    canvas.textIn({r.x + 4, r.y, r.w - 24, r.h}, shown, t.window_text, FontId::Regular, -1);

    if (!popupOpen() && hovered(r) && in.pressed) {
        combo_open = wid;
        combo_rect = r;
        combo_items = items;
        combo_choice = index;
        menu_just_opened = true;
    }
    return changed;
}

void Context::drawComboDropdown() {
    const Theme& t = *theme;
    const int row_h = 17;
    const int count = (int)combo_items.size();
    Rect list{combo_rect.x, combo_rect.y + combo_rect.h, combo_rect.w, count * row_h + 2};
    if (list.y + list.h > canvas.height()) list.y = combo_rect.y - list.h;
    canvas.fill(list, t.window);
    canvas.frame(list, t.dark);
    for (int i = 0; i < count; ++i) {
        const Rect row{list.x + 1, list.y + 1 + i * row_h, list.w - 2, row_h};
        const bool hot = row.contains(in.mx, in.my);
        if (hot) combo_choice = i;
        const bool sel = i == combo_choice;
        if (sel) canvas.fill(row, t.select_bg);
        canvas.textIn({row.x + 4, row.y, row.w - 8, row.h}, combo_items[i], sel ? t.select_text : t.window_text, FontId::Regular, -1);
    }
    if (in.released && !menu_just_opened) {
        if (list.contains(in.mx, in.my)) {
            combo_result_id = combo_open;
            combo_result = combo_choice;
            combo_open = 0;
        } else if (!combo_rect.contains(in.mx, in.my)) {
            combo_open = 0;
        }
    }
    if (in.pressed && !list.contains(in.mx, in.my) && !combo_rect.contains(in.mx, in.my) && !menu_just_opened) combo_open = 0;
    if (in.key(SDLK_ESCAPE)) combo_open = 0;
}

void Context::label(Rect r, const std::string& text, int align, FontId f, bool enabled) {
    canvas.textIn(r, text, enabled ? theme->text : theme->disabled, f, align);
}

void Context::groupBox(Rect r, const std::string& title) {
    const Theme& t = *theme;
    const int lh = Canvas::lineHeight();
    const Rect box{r.x, r.y + lh / 2, r.w, r.h - lh / 2};
    canvas.groove(box, t);
    if (!title.empty()) {
        const int tw = Canvas::textWidth(title);
        canvas.fill({r.x + 7, r.y, tw + 6, lh}, t.face);
        canvas.text(r.x + 10, r.y, title, t.text);
    }
}

bool Context::tabs(uint32_t wid, Rect r, const std::vector<std::string>& names, int& current) {
    const Theme& t = *theme;
    const int tab_h = 20;
    const Rect panel{r.x, r.y + tab_h - 2, r.w, r.h - tab_h + 2};
    canvas.fill(panel, t.face);
    canvas.bevel(panel, t, false);
    int x = r.x + 2;
    bool changed = false;
    for (int i = 0; i < (int)names.size(); ++i) {
        const int w = Canvas::textWidth(names[i]) + 16;
        const bool sel = i == current;
        Rect tab{x - (sel ? 2 : 0), r.y + (sel ? 0 : 2), w + (sel ? 4 : 0), tab_h - (sel ? 0 : 2)};
        canvas.fill(tab, t.face);
        canvas.hline(tab.x + 2, tab.y, tab.w - 4, t.light);
        canvas.vline(tab.x, tab.y + 2, tab.h - 2, t.light);
        canvas.pixel(tab.x + 1, tab.y + 1, t.light);
        canvas.vline(tab.x + tab.w - 1, tab.y + 2, tab.h - 2, t.dark);
        canvas.vline(tab.x + tab.w - 2, tab.y + 1, tab.h - 1, t.shadow);
        if (sel) canvas.hline(tab.x + 1, tab.y + tab.h - 1, tab.w - 2, t.face);
        canvas.textIn(tab, names[i], t.text);
        if (!popupOpen() && hovered(tab) && in.pressed && !sel) {
            current = i;
            changed = true;
            (void)wid;
        }
        x += w;
    }
    return changed;
}

void Context::statusBar(Rect r, const std::vector<std::pair<std::string, int>>& parts) {
    const Theme& t = *theme;
    canvas.fill(r, t.face);
    canvas.hline(r.x, r.y, r.w, t.light);
    int x = r.x + 2;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        int w = parts[i].second;
        if (w <= 0 || i + 1 == parts.size()) w = r.x + r.w - 2 - x;
        const Rect cell{x, r.y + 2, w, r.h - 4};
        canvas.thinBevel(cell, t, true);
        canvas.textIn({cell.x + 4, cell.y, cell.w - 8, cell.h}, parts[i].first, t.text, FontId::Regular, -1);
        x += w + 2;
    }
}

void Context::caption(Rect r, const std::string& title, bool active_caption) {
    const Theme& t = *theme;
    if (active_caption) canvas.gradient(r, t.title_a, t.title_b);
    else canvas.gradient(r, t.shadow, mix(t.shadow, t.face, 160));
    canvas.textIn({r.x + 5, r.y, r.w - 10, r.h}, title, t.title_text, FontId::Bold, -1);
}

int Context::menuBar(Rect r, const std::vector<Menu>& menus) {
    const Theme& t = *theme;
    menus_copy = menus;
    menu_bar_rect = r;
    canvas.fill(r, t.face);
    int x = r.x + 2;
    for (int i = 0; i < (int)menus.size(); ++i) {
        const int w = Canvas::textWidth(menus[i].title) + 14;
        const Rect tr{x, r.y + 1, w, r.h - 2};
        menu_title_rects.push_back(tr);
        const bool hot = tr.contains(in.mx, in.my) && modal_depth == 0;
        if (open_menu == i) canvas.thinBevel(tr, t, true);
        else if (hot && !popupOpen()) canvas.thinBevel(tr, t, false);
        canvas.textIn(tr, menus[i].title, t.text);
        if (hot && in.pressed) {
            open_menu = (open_menu == i) ? -1 : i;
            menu_just_opened = true;
            combo_open = 0;
        } else if (hot && open_menu >= 0 && open_menu != i) {
            open_menu = i;
        }
        x += w;
    }
    const int result = menu_clicked;
    menu_clicked = 0;
    return result;
}

void Context::drawMenuDropdown() {
    if (open_menu < 0 || open_menu >= (int)menus_copy.size() || open_menu >= (int)menu_title_rects.size()) {
        open_menu = -1;
        return;
    }
    const Theme& t = *theme;
    const Menu& m = menus_copy[open_menu];
    int label_w = 80, short_w = 0;
    for (const auto& it : m.items) {
        label_w = std::max(label_w, Canvas::textWidth(it.label));
        short_w = std::max(short_w, Canvas::textWidth(it.shortcut));
    }
    const int row_h = 18, sep_h = 8;
    int h = 6;
    for (const auto& it : m.items) h += it.label.empty() ? sep_h : row_h;
    const Rect title = menu_title_rects[open_menu];
    Rect box{title.x, title.y + title.h, label_w + short_w + 60, h};
    if (box.x + box.w > canvas.width()) box.x = canvas.width() - box.w;
    canvas.fill(box, t.face);
    canvas.bevel(box, t, false);
    int y = box.y + 3;
    int clicked = 0;
    for (const auto& it : m.items) {
        if (it.label.empty()) {
            canvas.hline(box.x + 3, y + 3, box.w - 6, t.shadow);
            canvas.hline(box.x + 3, y + 4, box.w - 6, t.light);
            y += sep_h;
            continue;
        }
        const Rect row{box.x + 3, y, box.w - 6, row_h};
        const bool hot = row.contains(in.mx, in.my);
        if (hot && it.enabled) canvas.fill(row, t.select_bg);
        const uint32_t fg = !it.enabled ? t.disabled : (hot ? t.select_text : t.text);
        if (it.checked) {
            for (int i = 0; i < 7; ++i) {
                const int cx = row.x + 5 + i;
                const int cy = i < 3 ? row.y + 7 + i : row.y + 11 - (i - 2);
                canvas.vline(cx, cy, 3, fg);
            }
        }
        canvas.textIn({row.x + 20, row.y, label_w + 10, row.h}, it.label, fg, FontId::Regular, -1);
        if (!it.shortcut.empty()) canvas.textIn({row.x + row.w - short_w - 10, row.y, short_w, row.h}, it.shortcut, fg, FontId::Regular, 1);
        if (hot && it.enabled && in.released && !menu_just_opened) clicked = it.id;
        y += row_h;
    }
    if (clicked) {
        menu_clicked = clicked;
        open_menu = -1;
        return;
    }
    const bool on_bar = menu_bar_rect.contains(in.mx, in.my);
    if (in.pressed && !box.contains(in.mx, in.my) && !on_bar && !menu_just_opened) open_menu = -1;
    if (in.key(SDLK_ESCAPE)) open_menu = -1;
}

void Context::scrollbar(uint32_t wid, Rect r, int& pos, int visible, int total) {
    const Theme& t = *theme;
    const int max_pos = std::max(0, total - visible);
    canvas.fill(r, mix(t.face, t.light, 128));
    const Rect up{r.x, r.y, r.w, r.w}, down{r.x, r.y + r.h - r.w, r.w, r.w};
    for (const Rect& b : {up, down}) {
        canvas.fill(b, t.face);
        canvas.bevel(b, t, false);
    }
    for (int i = 0; i < 4; ++i) {
        canvas.hline(up.x + up.w / 2 - i, up.y + 6 + i, 1 + 2 * i, max_pos ? t.text : t.disabled);
        canvas.hline(down.x + down.w / 2 - i, down.y + down.h - 7 - i, 1 + 2 * i, max_pos ? t.text : t.disabled);
    }
    if (max_pos <= 0) { pos = 0; return; }
    const int track = r.h - 2 * r.w;
    const int thumb_h = std::max(12, track * visible / std::max(1, total));
    const int thumb_y = r.y + r.w + (track - thumb_h) * pos / max_pos;
    const Rect thumb{r.x, thumb_y, r.w, thumb_h};
    canvas.fill(thumb, t.face);
    canvas.bevel(thumb, t, false);

    if (!popupOpen() && in.pressed) {
        if (hovered(up)) pos = std::max(0, pos - 1);
        else if (hovered(down)) pos = std::min(max_pos, pos + 1);
        else if (hovered(thumb)) active = wid;
        else if (hovered(r)) pos = std::clamp(pos + (in.my < thumb_y ? -visible : visible), 0, max_pos);
    }
    if (active == wid && in.down) {
        const int rel = in.my - (r.y + r.w) - thumb_h / 2;
        pos = std::clamp(rel * max_pos / std::max(1, track - thumb_h), 0, max_pos);
    }
}

bool Context::listView(uint32_t wid, Rect r, const std::vector<Column>& cols, const std::vector<std::vector<std::string>>& rows,
                       int& selected, int& scroll, bool keyboard_focus) {
    const Theme& t = *theme;
    const int header_h = 19, row_h = 17, sb_w = 16;
    canvas.fill(r, t.window);
    canvas.bevel(r, t, true);
    const Rect inner = r.inset(2);
    const int body_h = inner.h - header_h;
    const int visible = std::max(1, body_h / row_h);
    const int total = (int)rows.size();
    scroll = std::clamp(scroll, 0, std::max(0, total - visible));
    const int content_w = inner.w - sb_w;

    // header
    int x = inner.x;
    for (std::size_t c = 0; c < cols.size(); ++c) {
        int w = cols[c].width;
        if (c + 1 == cols.size()) w = std::max(w, inner.x + content_w - x);
        const Rect hr{x, inner.y, w, header_h};
        canvas.fill(hr, t.face);
        canvas.thinBevel(hr, t, false);
        canvas.textIn({hr.x + 5, hr.y, hr.w - 10, hr.h}, cols[c].title, t.text, FontId::Regular, -1);
        x += w;
    }

    bool activated = false;
    const Rect body{inner.x, inner.y + header_h, content_w, body_h};
    canvas.pushClip(body);
    for (int i = 0; i < visible + 1 && scroll + i < total; ++i) {
        const int row = scroll + i;
        const Rect rr{body.x, body.y + i * row_h, body.w, row_h};
        const bool sel = row == selected;
        if (sel) canvas.fill(rr, t.select_bg);
        int cx = body.x;
        for (std::size_t c = 0; c < cols.size() && c < rows[row].size(); ++c) {
            int w = cols[c].width;
            if (c + 1 == cols.size()) w = std::max(w, body.x + body.w - cx);
            canvas.textIn({cx + 5, rr.y, w - 10, rr.h}, rows[row][c], sel ? t.select_text : t.window_text, FontId::Regular, -1);
            cx += w;
        }
        if (sel && keyboard_focus) canvas.dottedFrame(rr, mix(t.select_bg, t.select_text, 160));
        if (!popupOpen() && hovered(rr) && hovered(body)) {
            if (in.pressed) selected = row;
            if (in.double_click) activated = true;
        }
    }
    canvas.popClip();
    if (total == 0) canvas.textIn(body, "No games found. Use File > Add ROM Folder, or drop a ROM here.", t.disabled);

    if (!popupOpen() && hovered(r) && in.wheel) scroll = std::clamp(scroll - in.wheel * 3, 0, std::max(0, total - visible));
    if (keyboard_focus && total > 0 && !popupOpen()) {
        const int before = selected;
        if (in.key(SDLK_DOWN)) selected = std::min(total - 1, selected + 1);
        if (in.key(SDLK_UP)) selected = std::max(0, selected - 1);
        if (in.key(SDLK_PAGEDOWN)) selected = std::min(total - 1, selected + visible);
        if (in.key(SDLK_PAGEUP)) selected = std::max(0, selected - visible);
        if (in.key(SDLK_HOME)) selected = 0;
        if (in.key(SDLK_END)) selected = total - 1;
        if (in.key(SDLK_RETURN) || in.key(SDLK_KP_ENTER)) activated = selected >= 0;
        if (selected != before) {
            if (selected < scroll) scroll = selected;
            if (selected >= scroll + visible) scroll = selected - visible + 1;
        }
    }
    scrollbar(wid ^ 0x5A5A, {inner.x + content_w, inner.y, sb_w, inner.h}, scroll, visible, total);
    return activated;
}

bool Context::textField(uint32_t wid, Rect r, std::string& text, bool focused) {
    (void)wid;
    const Theme& t = *theme;
    canvas.fill(r, t.window);
    canvas.bevel(r, t, true);
    if (focused) {
        for (char ch : in.typed)
            if (ch >= 32 && ch < 127) text += ch;
        if (in.key(SDLK_BACKSPACE) && !text.empty()) text.pop_back();
    }
    std::string shown = text;
    const int avail = r.w - 10;
    while (!shown.empty() && Canvas::textWidth(shown) > avail) shown.erase(shown.begin());
    const int tw = canvas.text(r.x + 4, r.y + (r.h - Canvas::lineHeight()) / 2, shown, t.window_text);
    if (focused && (SDL_GetTicks() / 500) % 2 == 0) canvas.vline(r.x + 5 + tw, r.y + 3, r.h - 6, t.window_text);
    return focused && (in.key(SDLK_RETURN) || in.key(SDLK_KP_ENTER));
}

Rect Context::beginDialog(const std::string& title, int w, int h, bool* close_clicked) {
    const Theme& t = *theme;
    const Rect box{(canvas.width() - w) / 2, (canvas.height() - h) / 2, w, h};
    canvas.fill({box.x + 4, box.y + 4, box.w, box.h}, t.dark);
    canvas.fill(box, t.face);
    canvas.bevel(box, t, false);
    const Rect cap{box.x + 3, box.y + 3, box.w - 6, 18};
    caption(cap, title);
    modal_depth = 1;
    modal_rect = box;
    const Rect close{cap.x + cap.w - 18, cap.y + 2, 16, 14};
    canvas.fill(close, t.face);
    canvas.bevel(close, t, false);
    for (int i = 0; i < 7; ++i) {
        canvas.pixel(close.x + 4 + i, close.y + 3 + i, t.text);
        canvas.pixel(close.x + 5 + i, close.y + 3 + i, t.text);
        canvas.pixel(close.x + 10 - i, close.y + 3 + i, t.text);
        canvas.pixel(close.x + 11 - i, close.y + 3 + i, t.text);
    }
    if (close_clicked) *close_clicked = !popupOpen() && close.contains(in.mx, in.my) && in.released;
    return {box.x + 8, box.y + 28, box.w - 16, box.h - 36};
}

void Context::endDialog() {}

} // namespace ui

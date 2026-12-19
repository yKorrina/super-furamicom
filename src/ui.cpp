#include "ui.hpp"

#include "font.hpp"

#include <algorithm>
#include <cmath>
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
        std::transform(a.begin(), a.end(), a.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        std::transform(b.begin(), b.end(), b.begin(), [](unsigned char c) { return (char)std::tolower(c); });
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

namespace {

float g_scale = 1.0f;
bool g_ttf = false;
bool g_ttf_checked = false;

float fontPx(FontId f) { return f == FontId::Mono ? 12.0f : 13.0f; }

font::Style styleOf(FontId f) {
    switch (f) {
    case FontId::Bold: return font::Bold;
    case FontId::Mono: return font::Mono;
    default: return font::Regular;
    }
}

bool useTTF() {
    if (!g_ttf_checked) {
        g_ttf_checked = true;
        g_ttf = font::library().init();
    }
    return g_ttf;
}

int bitmapZoom() { return std::max(1, (int)(g_scale + 0.5f)); }

int physTextWidth(const std::string& s, FontId f) {
    if (useTTF()) {
        float w = 0;
        const float px = fontPx(f) * g_scale;
        for (std::size_t i = 0; i < s.size();) w += font::library().advance(styleOf(f), px, font::nextCodepoint(s, i));
        return (int)std::ceil(w);
    }
    const FontFace& face = faceFor(f);
    int w = 0;
    for (char ch : s) {
        const int code = (ch < 32 || ch > 126) ? '?' : ch;
        w += face.glyphs[code - 32].advance;
    }
    return w * bitmapZoom();
}

int physLineHeight(FontId f) {
    if (useTTF()) return (int)std::ceil(font::library().lineHeight(styleOf(f), fontPx(f) * g_scale));
    return faceFor(f).height * bitmapZoom();
}

} // namespace

void Canvas::resize(int w, int h) {
    w_ = std::max(1, w);
    h_ = std::max(1, h);
    px_.assign((std::size_t)w_ * h_, 0xFF000000u);
    lw_ = std::max(1, (int)(w_ / scale_));
    lh_ = std::max(1, (int)(h_ / scale_));
    clips_.clear();
    clip_ = {0, 0, w_, h_};
}

void Canvas::setScale(float s) {
    scale_ = std::clamp(s, 0.5f, 4.0f);
    g_scale = scale_;
    lw_ = std::max(1, (int)(w_ / scale_));
    lh_ = std::max(1, (int)(h_ / scale_));
}

Rect Canvas::phys(Rect r) const {
    const int x0 = P(r.x), y0 = P(r.y);
    return {x0, y0, P(r.x + r.w) - x0, P(r.y + r.h) - y0};
}

void Canvas::pushClip(Rect r) {
    clips_.push_back(clip_);
    const Rect p = phys(r);
    const int x0 = std::max(clip_.x, p.x), y0 = std::max(clip_.y, p.y);
    const int x1 = std::min(clip_.x + clip_.w, p.x + p.w), y1 = std::min(clip_.y + clip_.h, p.y + p.h);
    clip_ = {x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
}

void Canvas::popClip() {
    if (clips_.empty()) return;
    clip_ = clips_.back();
    clips_.pop_back();
}

void Canvas::clear(uint32_t c) {
    std::fill(px_.begin(), px_.end(), c);
    touch(0, h_);
}

void Canvas::clearRows(int top, int bottom) {
    top = std::max(0, top);
    bottom = std::min(h_, bottom);
    if (bottom > top) std::fill(px_.begin() + (std::ptrdiff_t)top * w_, px_.begin() + (std::ptrdiff_t)bottom * w_, 0u);
}

void Canvas::fillPhys(Rect r, uint32_t c) {
    const int x0 = std::max(r.x, clip_.x), y0 = std::max(r.y, clip_.y);
    const int x1 = std::min(r.x + r.w, clip_.x + clip_.w), y1 = std::min(r.y + r.h, clip_.y + clip_.h);
    if (x1 <= x0 || y1 <= y0) return;
    touch(y0, y1);
    for (int y = y0; y < y1; ++y) std::fill(&px_[(std::size_t)y * w_ + x0], &px_[(std::size_t)y * w_ + x1], c);
}

void Canvas::fill(Rect r, uint32_t c) { fillPhys(phys(r), c); }

void Canvas::blend(int x, int y, uint32_t c, int a) {
    if (a <= 0 || x < clip_.x || y < clip_.y || x >= clip_.x + clip_.w || y >= clip_.y + clip_.h) return;
    touch(y, y + 1);
    uint32_t& d = px_[(std::size_t)y * w_ + x];
    d = a >= 255 ? (c | 0xFF000000u) : mix(d, c, a + (a >> 7));
}

void Canvas::gradient(Rect r, uint32_t left, uint32_t right) {
    const Rect p = phys(r);
    for (int i = 0; i < p.w; ++i) fillPhys({p.x + i, p.y, 1, p.h}, mix(left, right, p.w > 1 ? i * 256 / (p.w - 1) : 0));
}

void Canvas::pixel(int x, int y, uint32_t c) { fillPhys(phys({x, y, 1, 1}), c); }

void Canvas::hline(int x, int y, int len, uint32_t c) {
    const int x0 = P(x);
    fillPhys({x0, P(y), P(x + len) - x0, thickness()}, c);
}

void Canvas::vline(int x, int y, int len, uint32_t c) {
    const int y0 = P(y);
    fillPhys({P(x), y0, thickness(), P(y + len) - y0}, c);
}

void Canvas::frame(Rect r, uint32_t c) {
    const Rect p = phys(r);
    const int t = thickness();
    fillPhys({p.x, p.y, p.w, t}, c);
    fillPhys({p.x, p.y + p.h - t, p.w, t}, c);
    fillPhys({p.x, p.y, t, p.h}, c);
    fillPhys({p.x + p.w - t, p.y, t, p.h}, c);
}

void Canvas::dottedFrame(Rect r, uint32_t c) {
    const Rect p = phys(r);
    for (int i = 0; i < p.w; i += 2) { blend(p.x + i, p.y, c, 255); blend(p.x + i, p.y + p.h - 1, c, 255); }
    for (int i = 0; i < p.h; i += 2) { blend(p.x, p.y + i, c, 255); blend(p.x + p.w - 1, p.y + i, c, 255); }
}

void Canvas::stroke(float x0, float y0, float x1, float y1, float width, uint32_t c) {
    x0 *= scale_; y0 *= scale_; x1 *= scale_; y1 *= scale_;
    const float half = std::max(0.5f, width * scale_ * 0.5f);
    const int bx0 = (int)std::floor(std::min(x0, x1) - half - 1), bx1 = (int)std::ceil(std::max(x0, x1) + half + 1);
    const int by0 = (int)std::floor(std::min(y0, y1) - half - 1), by1 = (int)std::ceil(std::max(y0, y1) + half + 1);
    const float dx = x1 - x0, dy = y1 - y0;
    const float len2 = std::max(1e-6f, dx * dx + dy * dy);
    for (int y = by0; y <= by1; ++y)
        for (int x = bx0; x <= bx1; ++x) {
            const float px = x + 0.5f, py = y + 0.5f;
            const float t = std::clamp(((px - x0) * dx + (py - y0) * dy) / len2, 0.0f, 1.0f);
            const float ex = x0 + t * dx - px, ey = y0 + t * dy - py;
            const float d = std::sqrt(ex * ex + ey * ey);
            const float cov = std::clamp(half + 0.5f - d, 0.0f, 1.0f);
            if (cov > 0) blend(x, y, c, (int)(cov * 255));
        }
}

void Canvas::line(int x0, int y0, int x1, int y1, uint32_t c) {
    stroke(x0 + 0.5f, y0 + 0.5f, x1 + 0.5f, y1 + 0.5f, 1.0f, c);
}

void Canvas::arrow(Rect r, int dir, uint32_t c) {
    const Rect p = phys(r);
    const int size = std::max(2, std::min(p.w, p.h) / 3);
    const int cx = p.x + p.w / 2, cy = p.y + p.h / 2;
    for (int i = 0; i < size; ++i) {
        const int span = 2 * (size - i) - 1;
        switch (dir) {
        case 0: fillPhys({cx - (size - i) + 1, cy - size / 2 + (size - 1 - i), span, 1}, c); break;
        case 1: fillPhys({cx - (size - i) + 1, cy - size / 2 + i, span, 1}, c); break;
        case 2: fillPhys({cx - size / 2 + (size - 1 - i), cy - (size - i) + 1, 1, span}, c); break;
        default: fillPhys({cx - size / 2 + i, cy - (size - i) + 1, 1, span}, c); break;
        }
    }
}

void Canvas::checkMark(Rect r, uint32_t c) {
    const float x = (float)r.x, y = (float)r.y, w = (float)r.w, h = (float)r.h;
    stroke(x + w * 0.22f, y + h * 0.52f, x + w * 0.42f, y + h * 0.72f, 1.8f, c);
    stroke(x + w * 0.42f, y + h * 0.72f, x + w * 0.78f, y + h * 0.28f, 1.8f, c);
}

void Canvas::radioDot(Rect r, const Theme& t, bool enabled, bool selected) {
    const Rect p = phys(r);
    const float cx = p.x + p.w / 2.0f, cy = p.y + p.h / 2.0f;
    const float rad = std::min(p.w, p.h) / 2.0f;
    const float ring = std::max(1.0f, scale_);
    for (int y = p.y; y < p.y + p.h; ++y)
        for (int x = p.x; x < p.x + p.w; ++x) {
            const float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            const float d = std::sqrt(dx * dx + dy * dy);
            const float outer = std::clamp(rad - d, 0.0f, 1.0f);
            if (outer <= 0) continue;
            const bool upper_left = dx + dy < 0;
            uint32_t c;
            if (d > rad - ring) c = upper_left ? t.shadow : t.light;
            else if (d > rad - 2 * ring) c = upper_left ? t.dark : t.face;
            else c = enabled ? t.window : t.face;
            blend(x, y, c, (int)(outer * 255));
        }
    if (selected) {
        const float dot = rad * 0.36f;
        for (int y = p.y; y < p.y + p.h; ++y)
            for (int x = p.x; x < p.x + p.w; ++x) {
                const float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
                const float cov = std::clamp(dot - std::sqrt(dx * dx + dy * dy) + 0.5f, 0.0f, 1.0f);
                if (cov > 0) blend(x, y, enabled ? t.window_text : t.disabled, (int)(cov * 255));
            }
    }
}

void Canvas::bevel(Rect r, const Theme& t, bool sunken) {
    const Rect p = phys(r);
    const int k = thickness();
    const uint32_t outer_tl = sunken ? t.shadow : t.light;
    const uint32_t outer_br = sunken ? t.light : t.dark;
    const uint32_t inner_tl = sunken ? t.dark : mix(t.face, t.light, 96);
    const uint32_t inner_br = sunken ? mix(t.face, t.light, 64) : t.shadow;
    fillPhys({p.x, p.y, p.w - k, k}, outer_tl);
    fillPhys({p.x, p.y, k, p.h - k}, outer_tl);
    fillPhys({p.x, p.y + p.h - k, p.w, k}, outer_br);
    fillPhys({p.x + p.w - k, p.y, k, p.h}, outer_br);
    fillPhys({p.x + k, p.y + k, p.w - 3 * k, k}, inner_tl);
    fillPhys({p.x + k, p.y + k, k, p.h - 3 * k}, inner_tl);
    fillPhys({p.x + k, p.y + p.h - 2 * k, p.w - 2 * k, k}, inner_br);
    fillPhys({p.x + p.w - 2 * k, p.y + k, k, p.h - 2 * k}, inner_br);
}

void Canvas::thinBevel(Rect r, const Theme& t, bool sunken) {
    const Rect p = phys(r);
    const int k = thickness();
    const uint32_t tl = sunken ? t.shadow : t.light;
    const uint32_t br = sunken ? t.light : t.shadow;
    fillPhys({p.x, p.y, p.w - k, k}, tl);
    fillPhys({p.x, p.y, k, p.h - k}, tl);
    fillPhys({p.x, p.y + p.h - k, p.w, k}, br);
    fillPhys({p.x + p.w - k, p.y, k, p.h}, br);
}

void Canvas::groove(Rect r, const Theme& t) {
    const Rect p = phys(r);
    const int k = thickness();
    const auto box = [&](Rect b, uint32_t c) {
        fillPhys({b.x, b.y, b.w, k}, c);
        fillPhys({b.x, b.y + b.h - k, b.w, k}, c);
        fillPhys({b.x, b.y, k, b.h}, c);
        fillPhys({b.x + b.w - k, b.y, k, b.h}, c);
    };
    box({p.x + k, p.y + k, p.w - k, p.h - k}, t.light);
    box({p.x, p.y, p.w - k, p.h - k}, t.shadow);
}

int Canvas::drawText(int px, int py, const std::string& s, uint32_t c, FontId f) {
    if (useTTF()) {
        auto& lib = font::library();
        const font::Style st = styleOf(f);
        const float size = fontPx(f) * scale_;
        const int base = py + (int)std::lround(lib.ascent(st, size));
        float pen = (float)px;
        for (std::size_t i = 0; i < s.size();) {
            const uint32_t cp = font::nextCodepoint(s, i);
            const font::Bitmap& g = lib.glyph(st, size, cp);
            const int ox = (int)std::lround(pen) + g.left, oy = base + g.top;
            if (ox < clip_.x + clip_.w && oy < clip_.y + clip_.h && ox + g.width > clip_.x && oy + g.height > clip_.y)
                for (int y = 0; y < g.height; ++y)
                    for (int x = 0; x < g.width; ++x) blend(ox + x, oy + y, c, g.alpha[(std::size_t)y * g.width + x]);
            pen += g.advance;
        }
        return (int)std::ceil(pen) - px;
    }
    const int z = bitmapZoom();
    const FontFace& face = faceFor(f);
    int cx = px;
    for (char ch : s) {
        const int code = (ch < 32 || ch > 126) ? '?' : ch;
        const Glyph& g = face.glyphs[code - 32];
        for (int row = 0; row < face.height; ++row)
            for (int col = 0; col < g.width; ++col)
                if (g.rows[row] & (1u << col)) fillPhys({cx + col * z, py + row * z, z, z}, c);
        cx += g.advance * z;
    }
    return cx - px;
}

int Canvas::text(int x, int y, const std::string& s, uint32_t c, FontId f) {
    const int w = drawText(P(x), P(y), s, c, f);
    return (int)std::ceil(w / scale_);
}

int Canvas::textWidth(const std::string& s, FontId f) { return (int)std::ceil(physTextWidth(s, f) / g_scale); }

int Canvas::lineHeight(FontId f) { return (int)std::ceil(physLineHeight(f) / g_scale); }

std::string Canvas::fit(const std::string& s, int width, FontId f) {
    if (s.empty() || width <= 0) return {};
    if (textWidth(s, f) <= width) return s;
    std::string out = s;
    while (!out.empty()) {
        out.pop_back();
        while (!out.empty() && ((uint8_t)out.back() & 0xC0) == 0x80) out.pop_back();
        if (!out.empty() && (uint8_t)out.back() >= 0xC0) out.pop_back();
        if (textWidth(out + "...", f) <= width) break;
    }
    return out + "...";
}

void Canvas::textIn(Rect r, const std::string& s, uint32_t c, FontId f, int align) {
    if (s.empty() || r.w <= 0 || r.h <= 0) return;
    const std::string shown = fit(s, r.w, f);
    const Rect p = phys(r);
    const int tw = physTextWidth(shown, f);
    int x = p.x;
    if (align == 0) x = p.x + (p.w - tw) / 2;
    else if (align > 0) x = p.x + p.w - tw;
    const int y = p.y + (p.h - physLineHeight(f)) / 2;
    drawText(x, y, shown, c, f);
}

void Canvas::blit(const uint32_t* src, int sw, int sh, int stride, Rect dst) {
    const Rect d = phys(dst);
    if (d.w <= 0 || d.h <= 0 || sw <= 0 || sh <= 0) return;
    const int x0 = std::max(d.x, clip_.x), y0 = std::max(d.y, clip_.y);
    const int x1 = std::min(d.x + d.w, clip_.x + clip_.w), y1 = std::min(d.y + d.h, clip_.y + clip_.h);
    if (x1 > x0 && y1 > y0) touch(y0, y1);
    for (int y = y0; y < y1; ++y) {
        const int sy = (y - d.y) * sh / d.h;
        const uint32_t* row = src + (std::size_t)sy * stride;
        uint32_t* out = &px_[(std::size_t)y * w_];
        for (int x = x0; x < x1; ++x) out[x] = row[(x - d.x) * sw / d.w];
    }
}

void Input::feed(const SDL_Event& e, float scale) {
    if (scale <= 0) scale = 1;
    switch (e.type) {
    case SDL_MOUSEMOTION:
        mx = (int)(e.motion.x / scale);
        my = (int)(e.motion.y / scale);
        break;
    case SDL_MOUSEBUTTONDOWN:
        mx = (int)(e.button.x / scale);
        my = (int)(e.button.y / scale);
        if (e.button.button == SDL_BUTTON_LEFT) {
            down = true;
            pressed = true;
            if (e.button.clicks >= 2) double_click = true;
        } else if (e.button.button == SDL_BUTTON_RIGHT) {
            right_pressed = true;
        }
        break;
    case SDL_MOUSEBUTTONUP:
        mx = (int)(e.button.x / scale);
        my = (int)(e.button.y / scale);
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
    const Rect box{r.x, r.y + (r.h - 14) / 2, 14, 14};
    canvas.fill(box, (active == wid && hot) ? t.face : t.window);
    canvas.bevel(box, t, true);
    if (value) canvas.checkMark(box, enabled ? t.window_text : t.disabled);
    if (!text.empty() && r.w > 21) {
        const Rect lr{r.x + 21, r.y, r.w - 21, r.h};
        canvas.textIn(lr, text, enabled ? t.text : t.disabled, FontId::Regular, -1);
    }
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
    canvas.radioDot({r.x, r.y + (r.h - 14) / 2, 14, 14}, t, enabled, selected);
    if (!text.empty() && r.w > 21)
        canvas.textIn({r.x + 21, r.y, r.w - 21, r.h}, text, enabled ? t.text : t.disabled, FontId::Regular, -1);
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
    const Rect arrow{r.x + r.w - 19, r.y + 2, 17, r.h - 4};
    canvas.fill(arrow, t.face);
    canvas.bevel(arrow, t, false);
    canvas.arrow(arrow, 1, t.text);
    const std::string shown = (index >= 0 && index < (int)items.size()) ? items[index] : std::string();
    canvas.textIn({r.x + 5, r.y, r.w - 26, r.h}, shown, t.window_text, FontId::Regular, -1);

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
    const int row_h = 21;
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
        canvas.textIn({row.x + 5, row.y, row.w - 10, row.h}, combo_items[i], sel ? t.select_text : t.window_text, FontId::Regular, -1);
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
        const int tw = Canvas::textWidth(title, FontId::Bold);
        canvas.fill({r.x + 8, r.y, tw + 8, lh}, t.face);
        canvas.text(r.x + 12, r.y, title, t.text, FontId::Bold);
    }
}

bool Context::tabs(uint32_t wid, Rect r, const std::vector<std::string>& names, int& current) {
    const Theme& t = *theme;
    const int tab_h = 25;
    const Rect panel{r.x, r.y + tab_h - 2, r.w, r.h - tab_h + 2};
    canvas.fill(panel, t.face);
    canvas.bevel(panel, t, false);
    int x = r.x + 2;
    bool changed = false;
    for (int i = 0; i < (int)names.size(); ++i) {
        const int w = Canvas::textWidth(names[i]) + 22;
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
        canvas.textIn({cell.x + 6, cell.y, cell.w - 12, cell.h}, parts[i].first, t.text, FontId::Regular, -1);
        x += w + 2;
    }
}

void Context::caption(Rect r, const std::string& title, bool active_caption) {
    const Theme& t = *theme;
    if (active_caption) canvas.gradient(r, t.title_a, t.title_b);
    else canvas.gradient(r, t.shadow, mix(t.shadow, t.face, 160));
    canvas.textIn({r.x + 7, r.y, r.w - 14, r.h}, title, t.title_text, FontId::Bold, -1);
}

int Context::menuBar(Rect r, const std::vector<Menu>& menus) {
    const Theme& t = *theme;
    menus_copy = menus;
    menu_bar_rect = r;
    canvas.fill(r, t.face);
    int x = r.x + 2;
    for (int i = 0; i < (int)menus.size(); ++i) {
        const int w = Canvas::textWidth(menus[i].title) + 18;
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
    const int row_h = 23, sep_h = 9;
    int h = 6;
    for (const auto& it : m.items) h += it.label.empty() ? sep_h : row_h;
    const Rect title = menu_title_rects[open_menu];
    Rect box{title.x, title.y + title.h, label_w + short_w + 72, h};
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
        if (it.checked) canvas.checkMark({row.x + 4, row.y + (row.h - 14) / 2, 14, 14}, fg);
        canvas.textIn({row.x + 24, row.y, label_w + 10, row.h}, it.label, fg, FontId::Regular, -1);
        if (!it.shortcut.empty()) canvas.textIn({row.x + row.w - short_w - 12, row.y, short_w, row.h}, it.shortcut, fg, FontId::Regular, 1);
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
    canvas.arrow(up, 0, max_pos ? t.text : t.disabled);
    canvas.arrow(down, 1, max_pos ? t.text : t.disabled);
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
    const int header_h = 23, row_h = 21, sb_w = 17;
    canvas.fill(r, t.window);
    canvas.bevel(r, t, true);
    const Rect inner = r.inset(2);
    const int body_h = inner.h - header_h;
    const int visible = std::max(1, body_h / row_h);
    const int total = (int)rows.size();
    scroll = std::clamp(scroll, 0, std::max(0, total - visible));
    const int content_w = inner.w - sb_w;

    int x = inner.x;
    for (std::size_t c = 0; c < cols.size(); ++c) {
        int w = cols[c].width;
        if (c + 1 == cols.size()) w = std::max(w, inner.x + content_w - x);
        const Rect hr{x, inner.y, w, header_h};
        canvas.fill(hr, t.face);
        canvas.thinBevel(hr, t, false);
        canvas.textIn({hr.x + 6, hr.y, hr.w - 12, hr.h}, cols[c].title, t.text, FontId::Regular, -1);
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
            canvas.textIn({cx + 6, rr.y, w - 12, rr.h}, rows[row][c], sel ? t.select_text : t.window_text, FontId::Regular, -1);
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
            if ((uint8_t)ch >= 32 && ch != 127) text += ch;
        const bool ctrl = (SDL_GetModState() & KMOD_CTRL) != 0;
        if (ctrl && in.key(SDLK_v)) {
            if (char* clip = SDL_GetClipboardText()) {
                for (const char* q = clip; *q; ++q)
                    if ((uint8_t)*q >= 32 && *q != 127) text += *q;
                SDL_free(clip);
            }
        }
        if (in.key(SDLK_BACKSPACE) && !text.empty()) {
            if (ctrl) text.clear();
            else {
                // drop a whole UTF-8 character
                while (text.size() > 1 && ((uint8_t)text.back() & 0xC0) == 0x80) text.pop_back();
                text.pop_back();
            }
        }
    }
    std::string shown = text;
    const int avail = r.w - 10;
    while (!shown.empty() && Canvas::textWidth(shown) > avail) {
        shown.erase(shown.begin());
        while (!shown.empty() && ((uint8_t)shown.front() & 0xC0) == 0x80) shown.erase(shown.begin());
    }
    canvas.textIn({r.x + 5, r.y, avail, r.h}, shown, t.window_text, FontId::Regular, -1);
    const int tw = Canvas::textWidth(shown);
    if (focused && (SDL_GetTicks() / 500) % 2 == 0) canvas.vline(r.x + 6 + tw, r.y + 4, r.h - 8, t.window_text);
    return focused && (in.key(SDLK_RETURN) || in.key(SDLK_KP_ENTER));
}

Rect Context::beginDialog(const std::string& title, int w, int h, bool* close_clicked) {
    const Theme& t = *theme;
    const Rect box{(canvas.width() - w) / 2, (canvas.height() - h) / 2, w, h};
    canvas.fill(box, t.face);
    canvas.bevel(box, t, false);
    const Rect cap{box.x + 3, box.y + 3, box.w - 6, 22};
    caption(cap, title);
    modal_depth = 1;
    modal_rect = box;
    const Rect close{cap.x + cap.w - 21, cap.y + 3, 18, 16};
    canvas.fill(close, t.face);
    canvas.bevel(close, t, false);
    canvas.stroke(close.x + 5.5f, close.y + 4.5f, close.x + close.w - 6.5f, close.y + close.h - 5.0f, 1.6f, t.text);
    canvas.stroke(close.x + close.w - 6.5f, close.y + 4.5f, close.x + 5.5f, close.y + close.h - 5.0f, 1.6f, t.text);
    if (close_clicked) *close_clicked = !popupOpen() && close.contains(in.mx, in.my) && in.released;
    return {box.x + 10, box.y + 34, box.w - 20, box.h - 44};
}

void Context::endDialog() {}

} // namespace ui

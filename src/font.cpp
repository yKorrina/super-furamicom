#include "font.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>

namespace font {

namespace {

constexpr int kSubRows = 6;

struct Edge { float x0, y0, x1, y1; int dir; };

void quadratic(std::vector<Edge>& edges, float& px, float& py, float cx, float cy, float x, float y) {
    const float len = std::fabs(cx - px) + std::fabs(cy - py) + std::fabs(x - cx) + std::fabs(y - cy);
    const int steps = std::clamp((int)(len * 0.35f), 2, 24);
    for (int i = 1; i <= steps; ++i) {
        const float t = (float)i / steps, u = 1 - t;
        const float nx = u * u * px + 2 * u * t * cx + t * t * x;
        const float ny = u * u * py + 2 * u * t * cy + t * t * y;
        edges.push_back({px, py, nx, ny, 0});
        px = nx;
        py = ny;
    }
}

std::vector<uint8_t> readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return {};
    const std::streamoff size = f.tellg();
    if (size <= 12 || size > 64 * 1024 * 1024) return {};
    std::vector<uint8_t> bytes((std::size_t)size);
    f.seekg(0);
    f.read(reinterpret_cast<char*>(bytes.data()), size);
    return f ? bytes : std::vector<uint8_t>{};
}

} // namespace

bool Face::load(const std::string& path) { return loadMemory(readFile(path)); }

bool Face::loadMemory(std::vector<uint8_t> bytes) {
    data = std::move(bytes);
    if (data.size() < 12) { data.clear(); return false; }
    uint32_t directory = 0;
    if (std::memcmp(data.data(), "ttcf", 4) == 0) directory = u32(12);
    if (!parse(directory)) {
        data.clear();
        return false;
    }
    return true;
}

bool Face::parse(uint32_t dir) {
    if (dir + 12 > data.size()) return false;
    const int tables = u16(dir + 4);
    uint32_t head = 0, hhea = 0, maxp = 0, os2 = 0;
    for (int i = 0; i < tables; ++i) {
        const uint32_t rec = dir + 12 + (uint32_t)i * 16;
        if (rec + 16 > data.size()) break;
        const uint32_t off = u32(rec + 8);
        if (off >= data.size()) continue;
        const char* tag = reinterpret_cast<const char*>(&data[rec]);
        if (!std::memcmp(tag, "head", 4)) head = off;
        else if (!std::memcmp(tag, "hhea", 4)) hhea = off;
        else if (!std::memcmp(tag, "maxp", 4)) maxp = off;
        else if (!std::memcmp(tag, "cmap", 4)) cmap = off;
        else if (!std::memcmp(tag, "loca", 4)) loca = off;
        else if (!std::memcmp(tag, "glyf", 4)) glyf = off;
        else if (!std::memcmp(tag, "hmtx", 4)) hmtx = off;
        else if (!std::memcmp(tag, "kern", 4)) kern = off;
        else if (!std::memcmp(tag, "OS/2", 4)) os2 = off;
    }
    if (!head || !hhea || !maxp || !cmap || !loca || !glyf || !hmtx) return false;
    units_per_em = std::max(16, (int)u16(head + 18));
    long_loca = s16(head + 50);
    ascender = s16(hhea + 4);
    descender = s16(hhea + 6);
    line_gap = s16(hhea + 8);
    metric_count = std::max(1, (int)u16(hhea + 34));
    glyph_count = u16(maxp + 4);

    const int subtables = u16(cmap + 2);
    int best = 0;
    uint32_t chosen = 0;
    for (int i = 0; i < subtables; ++i) {
        const uint32_t rec = cmap + 4 + (uint32_t)i * 8;
        if (rec + 8 > data.size()) break;
        const int platform = u16(rec), encoding = u16(rec + 2);
        const uint32_t sub = cmap + u32(rec + 4);
        if (sub + 4 > data.size()) continue;
        const int format = u16(sub);
        int score = 0;
        if (format == 12 && (platform == 3 || platform == 0)) score = 3;
        else if (format == 4 && platform == 3 && encoding == 1) score = 2;
        else if (format == 4 && platform == 0) score = 1;
        if (score > best) { best = score; chosen = sub; }
    }
    if (!chosen) return false;
    cmap = chosen;
    cmap_format = u16(chosen);

    if (kern && kern + 18 <= data.size() && u16(kern) == 0 && u16(kern + 2) > 0) {
        const uint32_t sub = kern + 4;
        const uint16_t coverage = u16(sub + 4);
        if ((coverage >> 8) == 0 && (coverage & 1)) {
            const int pairs = u16(sub + 6);
            for (int i = 0; i < pairs; ++i) {
                const uint32_t p = sub + 14 + (uint32_t)i * 6;
                if (p + 6 > data.size()) break;
                kern_pairs[(uint32_t)u16(p) << 16 | u16(p + 2)] = s16(p + 4);
            }
        }
    }

    if (os2 && u16(os2) >= 2) x_height = s16(os2 + 86);
    if (x_height <= 0) {
        uint32_t start, end;
        const int g = glyphIndex('x');
        if (g && glyphRange(g, start, end)) x_height = s16(glyf + start + 8);
    }
    return true;
}

int Face::glyphIndex(uint32_t cp) const {
    if (cmap_format == 4) {
        if (cp > 0xFFFF) return 0;
        const int segs = u16(cmap + 6) / 2;
        const uint32_t ends = cmap + 14, starts = ends + segs * 2 + 2, deltas = starts + segs * 2, ranges = deltas + segs * 2;
        int lo = 0, hi = segs - 1;
        while (lo < hi) {
            const int mid = (lo + hi) / 2;
            if (u16(ends + mid * 2) < cp) lo = mid + 1;
            else hi = mid;
        }
        const uint32_t start = u16(starts + lo * 2);
        if (cp < start || cp > u16(ends + lo * 2)) return 0;
        const uint16_t delta = u16(deltas + lo * 2);
        const uint16_t range = u16(ranges + lo * 2);
        if (!range) return (uint16_t)(cp + delta);
        const uint16_t g = u16(ranges + lo * 2 + range + (cp - start) * 2);
        return g ? (uint16_t)(g + delta) : 0;
    }
    if (cmap_format == 12) {
        const uint32_t groups = u32(cmap + 12);
        uint32_t lo = 0, hi = groups;
        while (lo < hi) {
            const uint32_t mid = (lo + hi) / 2;
            const uint32_t g = cmap + 16 + mid * 12;
            if (cp < u32(g)) hi = mid;
            else if (cp > u32(g + 4)) lo = mid + 1;
            else return (int)(u32(g + 8) + (cp - u32(g)));
        }
    }
    return 0;
}

float Face::advance(int glyph, float px) const {
    const int i = std::min(glyph, metric_count - 1);
    return u16(hmtx + (uint32_t)i * 4) * px / units_per_em;
}

float Face::kerning(int left, int right, float px) const {
    if (kern_pairs.empty()) return 0;
    const auto it = kern_pairs.find((uint32_t)left << 16 | (uint32_t)right);
    return it == kern_pairs.end() ? 0 : it->second * px / units_per_em;
}

float Face::snappedSize(float px) const {
    if (x_height <= 0) return px;
    const float xh = x_height * px / units_per_em;
    const float target = std::round(xh);
    if (target < 1) return px;
    return std::clamp(px * target / xh, px * 0.92f, px * 1.08f);
}

bool Face::glyphRange(int glyph, uint32_t& start, uint32_t& end) const {
    if (glyph < 0 || glyph >= glyph_count) return false;
    if (long_loca) {
        start = u32(loca + (uint32_t)glyph * 4);
        end = u32(loca + (uint32_t)glyph * 4 + 4);
    } else {
        start = u16(loca + (uint32_t)glyph * 2) * 2u;
        end = u16(loca + (uint32_t)glyph * 2 + 2) * 2u;
    }
    return end > start && glyf + end <= data.size();
}

void Face::outline(int glyph, std::vector<std::vector<Point>>& contours, int depth) const {
    uint32_t start, end;
    if (depth > 8 || !glyphRange(glyph, start, end)) return;
    const uint32_t g = glyf + start;
    const int count = s16(g);
    if (count >= 0) {
        std::vector<int> ends(count);
        for (int i = 0; i < count; ++i) ends[i] = u16(g + 10 + i * 2);
        const int points = count ? ends.back() + 1 : 0;
        uint32_t p = g + 10 + count * 2;
        p += 2 + u16(p);
        std::vector<uint8_t> flags;
        flags.reserve(points);
        while ((int)flags.size() < points && p < data.size()) {
            const uint8_t f = u8(p++);
            flags.push_back(f);
            if (f & 8) {
                int repeat = u8(p++);
                while (repeat-- > 0 && (int)flags.size() < points) flags.push_back(f);
            }
        }
        if ((int)flags.size() < points) return;
        std::vector<Point> pts(points);
        int v = 0;
        for (int i = 0; i < points; ++i) {
            if (flags[i] & 2) { const int d = u8(p++); v += (flags[i] & 16) ? d : -d; }
            else if (!(flags[i] & 16)) { v += s16(p); p += 2; }
            pts[i].x = (float)v;
            pts[i].on = flags[i] & 1;
        }
        v = 0;
        for (int i = 0; i < points; ++i) {
            if (flags[i] & 4) { const int d = u8(p++); v += (flags[i] & 32) ? d : -d; }
            else if (!(flags[i] & 32)) { v += s16(p); p += 2; }
            pts[i].y = (float)v;
        }
        int first = 0;
        for (int c = 0; c < count; ++c) {
            if (ends[c] >= first) contours.emplace_back(pts.begin() + first, pts.begin() + ends[c] + 1);
            first = ends[c] + 1;
        }
        return;
    }
    uint32_t p = g + 10;
    for (;;) {
        const uint16_t f = u16(p), sub = u16(p + 2);
        p += 4;
        float dx = 0, dy = 0;
        if (f & 1) { dx = s16(p); dy = s16(p + 2); p += 4; }
        else { dx = (int8_t)u8(p); dy = (int8_t)u8(p + 1); p += 2; }
        if (!(f & 2)) dx = dy = 0;
        float a = 1, b = 0, c = 0, d = 1;
        if (f & 8) { a = d = s16(p) / 16384.0f; p += 2; }
        else if (f & 0x40) { a = s16(p) / 16384.0f; d = s16(p + 2) / 16384.0f; p += 4; }
        else if (f & 0x80) { a = s16(p) / 16384.0f; b = s16(p + 2) / 16384.0f; c = s16(p + 4) / 16384.0f; d = s16(p + 6) / 16384.0f; p += 8; }
        std::vector<std::vector<Point>> part;
        outline(sub, part, depth + 1);
        for (auto& contour : part) {
            for (auto& pt : contour) {
                const float x = pt.x, y = pt.y;
                pt.x = a * x + c * y + dx;
                pt.y = b * x + d * y + dy;
            }
            contours.push_back(std::move(contour));
        }
        if (!(f & 0x20)) break;
    }
}

void Face::render(int glyph, float px, Bitmap& out) const {
    out = Bitmap{};
    out.advance = advance(glyph, px);
    std::vector<std::vector<Point>> contours;
    outline(glyph, contours);
    if (contours.empty()) return;

    const float scale = px / units_per_em;
    std::vector<Edge> edges;
    for (const auto& contour : contours) {
        const int n = (int)contour.size();
        if (n < 2) continue;
        const auto at = [&](int i) {
            const Point& q = contour[((i % n) + n) % n];
            return Point{q.x * scale, -q.y * scale, q.on};
        };
        int first = 0;
        while (first < n && !contour[first].on) ++first;
        Point start;
        if (first == n) {
            const Point a = at(0), b = at(1);
            start = {(a.x + b.x) / 2, (a.y + b.y) / 2, true};
            first = 0;
        } else {
            start = at(first);
        }
        float x = start.x, y = start.y;
        bool have_ctrl = false;
        float cx = 0, cy = 0;
        for (int k = 1; k <= n; ++k) {
            const Point q = at(first + k);
            if (!q.on) {
                if (have_ctrl) quadratic(edges, x, y, cx, cy, (cx + q.x) / 2, (cy + q.y) / 2);
                cx = q.x;
                cy = q.y;
                have_ctrl = true;
            } else if (have_ctrl) {
                quadratic(edges, x, y, cx, cy, q.x, q.y);
                have_ctrl = false;
            } else {
                edges.push_back({x, y, q.x, q.y, 0});
                x = q.x;
                y = q.y;
            }
        }
        if (have_ctrl) quadratic(edges, x, y, cx, cy, start.x, start.y);
        else if (x != start.x || y != start.y) edges.push_back({x, y, start.x, start.y, 0});
    }
    if (edges.empty()) return;

    float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
    for (auto& e : edges) {
        minx = std::min({minx, e.x0, e.x1});
        maxx = std::max({maxx, e.x0, e.x1});
        miny = std::min({miny, e.y0, e.y1});
        maxy = std::max({maxy, e.y0, e.y1});
        e.dir = e.y1 > e.y0 ? 1 : -1;
    }
    out.left = (int)std::floor(minx);
    out.top = (int)std::floor(miny);
    out.width = (int)std::ceil(maxx) - out.left + 1;
    out.height = (int)std::ceil(maxy) - out.top + 1;
    if (out.width <= 0 || out.height <= 0 || out.width > 512 || out.height > 512) { out.width = out.height = 0; return; }

    std::vector<float> acc((std::size_t)out.width + 2);
    std::vector<std::pair<float, int>> hits;
    out.alpha.assign((std::size_t)out.width * out.height, 0);
    for (int row = 0; row < out.height; ++row) {
        std::fill(acc.begin(), acc.end(), 0.0f);
        for (int sub = 0; sub < kSubRows; ++sub) {
            const float sy = out.top + row + (sub + 0.5f) / kSubRows;
            hits.clear();
            for (const auto& e : edges) {
                const float y0 = std::min(e.y0, e.y1), y1 = std::max(e.y0, e.y1);
                if (sy < y0 || sy >= y1) continue;
                const float t = (sy - e.y0) / (e.y1 - e.y0);
                hits.push_back({e.x0 + t * (e.x1 - e.x0) - out.left, e.dir});
            }
            std::sort(hits.begin(), hits.end());
            int winding = 0;
            for (std::size_t i = 0; i < hits.size(); ++i) {
                winding += hits[i].second;
                if (winding == 0 || i + 1 >= hits.size()) continue;
                const float a = std::clamp(hits[i].first, 0.0f, (float)out.width);
                const float b = std::clamp(hits[i + 1].first, 0.0f, (float)out.width);
                if (b <= a) continue;
                const int ia = (int)a, ib = (int)b;
                if (ia == ib) {
                    acc[ia] += b - a;
                } else {
                    acc[ia] += (ia + 1) - a;
                    for (int k = ia + 1; k < ib; ++k) acc[k] += 1.0f;
                    acc[ib] += b - ib;
                }
            }
        }
        for (int x = 0; x < out.width; ++x) {
            float c = std::min(1.0f, acc[x] / kSubRows);
            c = std::pow(c, 0.8f);
            out.alpha[(std::size_t)row * out.width + x] = (uint8_t)std::lround(c * 255.0f);
        }
    }
}

namespace {

std::vector<std::string> candidates(Style s) {
    std::vector<std::string> dirs;
#ifdef _WIN32
    const char* windir = std::getenv("WINDIR");
    const std::string w = std::string(windir ? windir : "C:\\Windows") + "\\Fonts\\";
    switch (s) {
    case Regular: return {w + "segoeui.ttf", w + "tahoma.ttf", w + "arial.ttf", w + "verdana.ttf"};
    case Bold: return {w + "segoeuib.ttf", w + "tahomabd.ttf", w + "arialbd.ttf", w + "verdanab.ttf"};
    default: return {w + "consola.ttf", w + "lucon.ttf", w + "cour.ttf"};
    }
#elif defined(__APPLE__)
    const std::string a = "/System/Library/Fonts/Supplemental/", b = "/Library/Fonts/";
    switch (s) {
    case Regular: return {a + "Arial.ttf", b + "Arial.ttf", a + "Verdana.ttf"};
    case Bold: return {a + "Arial Bold.ttf", b + "Arial Bold.ttf", a + "Verdana Bold.ttf"};
    default: return {a + "Courier New.ttf", b + "Courier New.ttf", "/System/Library/Fonts/Monaco.ttf"};
    }
#else
    const char* roots[] = {"/usr/share/fonts/truetype/", "/usr/share/fonts/TTF/", "/usr/share/fonts/", "/usr/local/share/fonts/"};
    std::vector<std::string> out;
    for (const char* r : roots) {
        const std::string root = r;
        switch (s) {
        case Regular:
            for (const char* f : {"dejavu/DejaVuSans.ttf", "DejaVuSans.ttf", "liberation/LiberationSans-Regular.ttf",
                                  "noto/NotoSans-Regular.ttf", "ubuntu/Ubuntu-R.ttf", "dejavu-sans-fonts/DejaVuSans.ttf"})
                out.push_back(root + f);
            break;
        case Bold:
            for (const char* f : {"dejavu/DejaVuSans-Bold.ttf", "DejaVuSans-Bold.ttf", "liberation/LiberationSans-Bold.ttf",
                                  "noto/NotoSans-Bold.ttf", "ubuntu/Ubuntu-B.ttf", "dejavu-sans-fonts/DejaVuSans-Bold.ttf"})
                out.push_back(root + f);
            break;
        default:
            for (const char* f : {"dejavu/DejaVuSansMono.ttf", "DejaVuSansMono.ttf", "liberation/LiberationMono-Regular.ttf",
                                  "noto/NotoSansMono-Regular.ttf", "ubuntu/UbuntuMono-R.ttf", "dejavu-sans-mono-fonts/DejaVuSansMono.ttf"})
                out.push_back(root + f);
            break;
        }
    }
    return out;
#endif
}

std::vector<std::string> fallbackFiles() {
#ifdef _WIN32
    const char* windir = std::getenv("WINDIR");
    const std::string w = std::string(windir ? windir : "C:\\Windows") + "\\Fonts\\";
    return {w + "msgothic.ttc", w + "meiryo.ttc", w + "msyh.ttc", w + "malgun.ttf", w + "seguisym.ttf"};
#else
    return {"/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf", "/usr/share/fonts/truetype/unifont/unifont.ttf"};
#endif
}

} // namespace

bool Library::init() {
    for (int s = 0; s < StyleCount; ++s) {
        for (const auto& path : candidates((Style)s)) {
            auto face = std::make_unique<Face>();
            if (face->load(path)) {
                faces[s] = std::move(face);
                break;
            }
        }
    }
    if (!faces[Regular]) return false;
    if (!faces[Bold]) { faces[Bold] = std::make_unique<Face>(*faces[Regular]); }
    if (!faces[Mono]) { faces[Mono] = std::make_unique<Face>(*faces[Regular]); }
    for (const auto& path : fallbackFiles()) {
        auto face = std::make_unique<Face>();
        if (face->load(path)) fallbacks.push_back(std::move(face));
    }
    return true;
}

const Face* Library::faceFor(Style s, uint32_t cp, int& glyph) const {
    const Face* f = faces[s].get();
    glyph = f->glyphIndex(cp);
    if (glyph || cp < 0x80) return f;
    for (const auto& fb : fallbacks) {
        const int g = fb->glyphIndex(cp);
        if (g) { glyph = g; return fb.get(); }
    }
    return f;
}

const Bitmap& Library::glyph(Style s, float px, uint32_t cp) {
    const uint64_t key = (uint64_t)s << 56 | (uint64_t)(uint32_t)std::lround(px * 4) << 32 | cp;
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    if (cache.size() > 6000) cache.clear();
    int g = 0;
    const Face* f = faceFor(s, cp, g);
    Bitmap b;
    f->render(g, faces[s]->snappedSize(px), b);
    return cache.emplace(key, std::move(b)).first->second;
}

float Library::advance(Style s, float px, uint32_t cp) {
    return glyph(s, px, cp).advance;
}

float Library::ascent(Style s, float px) const { return faces[s]->ascent(faces[s]->snappedSize(px)); }

float Library::lineHeight(Style s, float px) const {
    const Face& f = *faces[s];
    const float size = f.snappedSize(px);
    return f.ascent(size) + f.descent(size);
}

Library& library() {
    static Library lib;
    return lib;
}

uint32_t nextCodepoint(const std::string& s, std::size_t& i) {
    const uint8_t c = (uint8_t)s[i++];
    if (c < 0x80) return c;
    int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    uint32_t cp = c & (0x3F >> extra);
    if (!extra) return 0xFFFD;
    while (extra-- > 0 && i < s.size()) {
        const uint8_t n = (uint8_t)s[i];
        if ((n & 0xC0) != 0x80) return 0xFFFD;
        cp = cp << 6 | (n & 0x3F);
        ++i;
    }
    return cp;
}

} // namespace font

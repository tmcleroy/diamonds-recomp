// SPDX-License-Identifier: GPL-3.0-only
// QuickDraw: black-and-white and 8-bit colour ports in guest memory, regions, shapes, text, CopyBits, pictures.
#include "toolbox.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace macrecomp {

const uint8_t kBlackPattern[8] = {255, 255, 255, 255, 255, 255, 255, 255}, kWhitePattern[8] = {},
              kGrayPattern[8] = {0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55};
uint32_t g_clut[256], g_clutSeed;
Region *g_clipOverride = nullptr;

constexpr uint32_t kScreenBase = 0x800000;
static int s_screenW, s_screenH, s_screenRow, s_depth;
static uint32_t s_device, s_screenPort, s_globals; // the main GDevice's handle; the Window Manager's port; the address of thePort
static std::map<uint32_t, int> s_nearest;

struct PortState { // what the port's own record has no plain place for
    uint8_t pen[8], back[8];
};
static std::map<uint32_t, PortState> s_ports;

struct Font {
    int family, size, ascent, descent, leading, first, last, kernMax, height, width, rowBytes;
    std::vector<uint8_t> bits;
    std::vector<int> loc, ow;
};
static std::vector<Font> s_fonts;
static std::map<std::string, int> s_fontNames;

// --- rectangles and regions ---

Rect Intersect(const Rect &a, const Rect &b) {
    Rect r{std::max(a.top, b.top), std::max(a.left, b.left), std::min(a.bottom, b.bottom), std::min(a.right, b.right)};
    return r.Empty() ? Rect{} : r;
}
Rect Union(const Rect &a, const Rect &b) {
    if (a.Empty()) return b;
    if (b.Empty()) return a;
    return {std::min(a.top, b.top), std::min(a.left, b.left), std::max(a.bottom, b.bottom), std::max(a.right, b.right)};
}
Rect rrect(uint32_t a) {
    return {rs16(a), rs16(a + 2), rs16(a + 4), rs16(a + 6)};
}
void wrect(uint32_t a, const Rect &r) {
    w16(a, r.top), w16(a + 2, r.left), w16(a + 4, r.bottom), w16(a + 6, r.right);
}
Region RectRegion(const Rect &r) {
    return {r.Empty() ? Rect{} : r, {}};
}
static Region Trim(Region r) { // the smallest box; no mask when it is all of it
    if (r.mask.empty()) return r;
    const int w = r.box.W();
    Rect b{1 << 20, 1 << 20, -(1 << 20), -(1 << 20)};
    size_t set = 0;
    for (int y = r.box.top; y < r.box.bottom; y++) {
        for (int x = r.box.left; x < r.box.right; x++) {
            if (r.mask[static_cast<size_t>(y - r.box.top) * w + (x - r.box.left)]) {
                b = {std::min(b.top, y), std::min(b.left, x), std::max(b.bottom, y + 1), std::max(b.right, x + 1)};
                set++;
            }
        }
    }
    if (!set) return {};
    if (set == static_cast<size_t>(b.W()) * b.H()) return {b, {}};
    Region out{b, std::vector<uint8_t>(static_cast<size_t>(b.W()) * b.H())};
    for (int y = b.top; y < b.bottom; y++) {
        memcpy(&out.mask[static_cast<size_t>(y - b.top) * b.W()], &r.mask[static_cast<size_t>(y - r.box.top) * w + (b.left - r.box.left)],
               static_cast<size_t>(b.W()));
    }
    return out;
}
Region RegionOp(const Region &a, const Region &b, int op) {
    if (op == 0 && a.mask.empty() && b.mask.empty()) {
        return RectRegion(Intersect(a.box, b.box));
    }
    const Rect box = op == 0 ? Intersect(a.box, b.box) : op == 2 ? a.box : Union(a.box, b.box);
    if (box.Empty()) return {};
    if (op == 2 && Intersect(a.box, b.box).Empty()) return a;
    Region r{box, std::vector<uint8_t>(static_cast<size_t>(box.W()) * box.H())};
    size_t i = 0;
    for (int y = box.top; y < box.bottom; y++) {
        for (int x = box.left; x < box.right; x++) {
            const bool p = a.Has(x, y), q = b.Has(x, y);
            r.mask[i++] = op == 0 ? p && q : op == 1 ? p || q : op == 2 ? p && !q : p != q;
        }
    }
    return Trim(std::move(r));
}
Region ReadRegion(uint32_t h) {
    if (!h) return {};
    const uint32_t p = deref(h);
    const int size = static_cast<int>(r16(p));
    Region r = RectRegion(rrect(p + 2));
    if (size <= 10 || r.box.Empty()) return r;
    const int w = r.box.W();
    r.mask.assign(static_cast<size_t>(w) * r.box.H(), 0);
    std::vector<uint8_t> flip(static_cast<size_t>(w) + 1); // (the inversions of the row being built)
    uint32_t at = p + 10;
    int y = rs16(at);
    at += 2;
    while (y != 0x7FFF && at < p + size) {
        for (int x = rs16(at); x != 0x7FFF; x = rs16(at)) {
            const int k = x - r.box.left;
            if (k >= 0 && k <= w) flip[static_cast<size_t>(k)] ^= 1;
            at += 2;
        }
        at += 2;
        const int next = rs16(at);
        at += 2;
        for (int row = std::max(y, r.box.top); row < std::min(next, r.box.bottom); row++) {
            uint8_t on = 0;
            for (int x = 0; x < w; x++) {
                on ^= flip[static_cast<size_t>(x)];
                r.mask[static_cast<size_t>(row - r.box.top) * w + x] = on;
            }
        }
        y = next;
    }
    return r;
}
void WriteRegion(uint32_t h, const Region &r) {
    std::vector<int> words;
    if (!r.mask.empty()) {
        const int w = r.box.W();
        std::vector<uint8_t> before(static_cast<size_t>(w), 0), now(static_cast<size_t>(w));
        for (int y = r.box.top; y <= r.box.bottom; y++) {
            for (int x = 0; x < w; x++) now[static_cast<size_t>(x)] = y < r.box.bottom && r.Has(x + r.box.left, y);
            std::vector<int> row;
            uint8_t last = 0;
            for (int x = 0; x <= w; x++) {
                const uint8_t d = x < w ? before[static_cast<size_t>(x)] ^ now[static_cast<size_t>(x)] : 0;
                if (d != last) row.push_back(x + r.box.left);
                last = d;
            }
            if (!row.empty()) {
                words.push_back(y);
                words.insert(words.end(), row.begin(), row.end());
                words.push_back(0x7FFF);
            }
            before = now;
        }
        words.push_back(0x7FFF);
    }
    const uint32_t size = 10 + static_cast<uint32_t>(words.size()) * 2;
    SetHandleSize(h, size);
    const uint32_t p = deref(h);
    w16(p, size);
    wrect(p + 2, r.box);
    for (size_t i = 0; i < words.size(); i++) w16(p + 10 + static_cast<uint32_t>(i) * 2, static_cast<uint32_t>(words[i]));
}
static uint32_t NewRgnHandle(const Rect &r) {
    const uint32_t h = NewHandle(10);
    WriteRegion(h, RectRegion(r));
    return h;
}

// --- colour ---

static int Nearest(uint32_t rgb) {
    auto it = s_nearest.find(rgb);
    if (it != s_nearest.end()) return it->second;
    int best = 0, distance = 1 << 30;
    for (int i = 0; i < 256; i++) {
        const int r = static_cast<int>((g_clut[i] >> 16) & 255) - static_cast<int>((rgb >> 16) & 255),
                  g = static_cast<int>((g_clut[i] >> 8) & 255) - static_cast<int>((rgb >> 8) & 255),
                  b = static_cast<int>(g_clut[i] & 255) - static_cast<int>(rgb & 255), d = r * r + g * g + b * b;
        if (d < distance) distance = d, best = i;
    }
    return s_nearest[rgb] = best;
}
static uint32_t ReadRGB(uint32_t a) {
    return (r8(a) << 16) | (r8(a + 2) << 8) | r8(a + 4);
}
static void WriteRGB(uint32_t a, uint32_t rgb) {
    w16(a, ((rgb >> 16) & 255) * 257), w16(a + 2, ((rgb >> 8) & 255) * 257), w16(a + 4, (rgb & 255) * 257);
}
static void SystemClut() {
    int n = 0;
    for (int r = 5; r >= 0; r--)
        for (int g = 5; g >= 0; g--)
            for (int b = 5; b >= 0; b--)
                if (r + g + b) g_clut[n++] = static_cast<uint32_t>((r * 51) << 16 | (g * 51) << 8 | b * 51);
    for (int ch = 0; ch < 4; ch++)
        for (int v : {238, 221, 187, 170, 136, 119, 85, 68, 34, 17})
            g_clut[n++] = static_cast<uint32_t>(ch == 0 ? v << 16 : ch == 1 ? v << 8 : ch == 2 ? v : v * 0x10101);
    g_clut[255] = 0;
}
static void PublishClut() { // to the device's colour table, which every port here shares
    s_nearest.clear();
    g_clutSeed++;
    if (!s_device) return;
    const uint32_t table = deref(r32(deref(r32(deref(s_device) + 22)) + 42));
    w32(table, g_clutSeed), w16(table + 4, 0x8000), w16(table + 6, 255);
    for (uint32_t i = 0; i < 256; i++) {
        w16(table + 8 + i * 8, i);
        WriteRGB(table + 10 + i * 8, g_clut[i]);
    }
}
void InstallPalette(uint32_t palette) {
    if (!palette || s_depth != 8) return;
    const uint32_t p = deref(palette);
    const int n = static_cast<int>(r16(p));
    uint32_t old[256];
    memcpy(old, g_clut, sizeof(old));
    SystemClut();
    bool taken[256] = {};
    taken[0] = taken[255] = true;
    std::vector<uint32_t> missing;
    for (int i = 0; i < n; i++) {
        const uint32_t rgb = ReadRGB(p + 16 + static_cast<uint32_t>(i) * 16);
        bool there = false;
        for (int k = 0; k < 256 && !there; k++) {
            if (g_clut[k] == rgb) there = taken[k] = true;
        }
        if (!there && std::find(missing.begin(), missing.end(), rgb) == missing.end()) missing.push_back(rgb);
    }
    int at = 1;
    for (uint32_t rgb : missing) {
        while (at < 255 && taken[at]) at++;
        if (at >= 255) break;
        g_clut[at] = rgb;
        taken[at] = true;
    }
    if (memcmp(old, g_clut, sizeof(old))) PublishClut();
}

// --- pixels ---

struct Bits {
    uint32_t base = 0;
    int row = 0, depth = 1;
    Rect bounds;
    uint32_t table = 0; // a pixmap's colour table (its handle)
};
static Bits PixMapBits(uint32_t pm) {
    Bits b;
    b.base = r32(pm) & 0xFFFFFF, b.row = static_cast<int>(r16(pm + 4) & 0x3FFF), b.bounds = rrect(pm + 6);
    b.depth = static_cast<int>(r16(pm + 32)), b.table = r32(pm + 42);
    return b;
}
// A BitMap, a PixMap, or the portBits place of a colour port (which holds a PixMapHandle)
static Bits BitsAt(uint32_t a) {
    const uint32_t row = r16(a + 4);
    if ((row & 0xC000) == 0xC000) return PixMapBits(deref(r32(a)));
    if (row & 0x8000) return PixMapBits(a);
    Bits b;
    b.base = r32(a) & 0xFFFFFF, b.row = static_cast<int>(row & 0x3FFF), b.bounds = rrect(a + 6);
    return b;
}
static bool IsColor(uint32_t port) {
    return (r16(port + 6) & 0xC000) == 0xC000;
}
static inline int GetPixel(const Bits &b, int x, int y) {
    const uint32_t row = b.base + static_cast<uint32_t>((y - b.bounds.top) * b.row);
    x -= b.bounds.left;
    switch (b.depth) {
    case 1: return (r8(row + static_cast<uint32_t>(x >> 3)) >> (7 - (x & 7))) & 1;
    case 2: return (r8(row + static_cast<uint32_t>(x >> 2)) >> (6 - 2 * (x & 3))) & 3;
    case 4: return (r8(row + static_cast<uint32_t>(x >> 1)) >> (x & 1 ? 0 : 4)) & 15;
    default: return static_cast<int>(r8(row + static_cast<uint32_t>(x)));
    }
}
static inline void PutPixel(const Bits &b, int x, int y, int v) {
    const uint32_t row = b.base + static_cast<uint32_t>((y - b.bounds.top) * b.row);
    x -= b.bounds.left;
    if (b.depth == 1) {
        const uint32_t a = row + static_cast<uint32_t>(x >> 3), bit = 0x80u >> (x & 7);
        w8(a, v & 1 ? r8(a) | bit : r8(a) & ~bit);
    } else if (b.depth == 8) {
        w8(row + static_cast<uint32_t>(x), static_cast<uint32_t>(v));
    }
}

struct Target { // where the current port draws
    uint32_t port;
    Bits bits;
    Region clip; // in the port's coordinates
    int fore, back;
};
uint32_t CurrentPort() {
    return r32(s_globals) & 0xFFFFFF;
}
void SetCurrentPort(uint32_t port) {
    w32(s_globals, port);
}
static int OldColor(uint32_t v, int depth) {
    if (depth == 1) return v != 30;
    static const std::map<uint32_t, uint32_t> kColors = {{33, 0}, {30, 0xFFFFFF}, {205, 0xDD0806}, {341, 0x008011}, {409, 0x0000D4},
                                                         {273, 0x02ABEA}, {137, 0xF20884}, {69, 0xFCF305}};
    auto it = kColors.find(v);
    return Nearest(it == kColors.end() ? 0 : it->second);
}
static Region PortClip(uint32_t port, const Bits &bits) {
    Region clip = RegionOp(ReadRegion(r32(port + 24)), ReadRegion(r32(port + 28)), 0);
    return RegionOp(clip, RectRegion(Intersect(rrect(port + 16), bits.bounds)), 0);
}
static Target Current() {
    Target t;
    t.port = CurrentPort();
    t.bits = BitsAt(t.port + 2);
    if (IsColor(t.port)) {
        t.fore = Nearest(ReadRGB(t.port + 36)), t.back = Nearest(ReadRGB(t.port + 42));
        if (t.bits.depth == 1) t.fore = 1, t.back = 0;
    } else {
        t.fore = OldColor(r32(t.port + 80), t.bits.depth), t.back = OldColor(r32(t.port + 84), t.bits.depth);
    }
    t.clip = g_clipOverride ? RegionOp(*g_clipOverride, RectRegion(t.bits.bounds), 0) : PortClip(t.port, t.bits);
    return t;
}
static inline void Mode(const Target &t, int x, int y, bool on, int mode) { // a one-bit source on the port
    const int white = 0, black = t.bits.depth == 1 ? 1 : 255;
    switch (mode & 7) {
    case 0: PutPixel(t.bits, x, y, on ? t.fore : t.back); break;
    case 1: if (on) PutPixel(t.bits, x, y, t.fore); break;
    case 2: if (on) PutPixel(t.bits, x, y, GetPixel(t.bits, x, y) ^ (black ^ white)); break;
    case 3: if (on) PutPixel(t.bits, x, y, t.back); break;
    case 4: PutPixel(t.bits, x, y, on ? t.back : t.fore); break;
    case 5: if (!on) PutPixel(t.bits, x, y, t.fore); break;
    case 6: if (!on) PutPixel(t.bits, x, y, GetPixel(t.bits, x, y) ^ (black ^ white)); break;
    case 7: if (!on) PutPixel(t.bits, x, y, t.back); break;
    }
}
static void FillRegion(const Target &t, const Region &shape, const uint8_t *pat, int mode) {
    const Region *a = &t.clip;
    const Rect r = Intersect(shape.box, a->box);
    for (int y = r.top; y < r.bottom; y++) {
        const uint8_t row = pat[(y - t.bits.bounds.top) & 7];
        for (int x = r.left; x < r.right; x++) {
            if ((a->mask.empty() || a->Has(x, y)) && (shape.mask.empty() || shape.Has(x, y))) {
                Mode(t, x, y, (row >> (7 - ((x - t.bits.bounds.left) & 7))) & 1, mode);
            }
        }
    }
}
static PortState &Port() {
    return s_ports[CurrentPort()];
}
static const uint8_t *Pen() {
    const uint32_t p = CurrentPort();
    static uint8_t pat[8];
    if (IsColor(p)) return Port().pen;
    memcpy(pat, g_mem + p + 58, 8);
    return pat;
}
static const uint8_t *Back() {
    const uint32_t p = CurrentPort();
    static uint8_t pat[8];
    if (IsColor(p)) return Port().back;
    memcpy(pat, g_mem + p + 32, 8);
    return pat;
}

// --- open regions: the outlines between OpenRgn and CloseRgn ---
static bool s_recording;
static Region s_recorded;
static std::vector<std::array<int, 4>> s_edges;

static Region Oval(const Rect &r, int ow, int oh) { // a rectangle with corners from an oval of that size
    if (r.Empty()) return {};
    ow = std::min(ow, r.W()), oh = std::min(oh, r.H());
    if (ow <= 0 || oh <= 0) return RectRegion(r);
    Region out{r, std::vector<uint8_t>(static_cast<size_t>(r.W()) * r.H(), 1)};
    const double a = ow / 2.0, b = oh / 2.0;
    for (int y = 0; y < r.H(); y++) {
        const double fy = y + 0.5, dy = fy < b ? b - fy : fy > r.H() - b ? fy - (r.H() - b) : 0;
        if (dy <= 0) continue;
        const double in = a - a * std::sqrt(std::max(0.0, 1 - (dy * dy) / (b * b)));
        for (int x = 0; x < r.W(); x++) {
            const double fx = x + 0.5;
            if (fx < in || fx > r.W() - in) out.mask[static_cast<size_t>(y) * r.W() + x] = 0;
        }
    }
    return Trim(std::move(out));
}
static void Record(const Region &r) {
    s_recorded = RegionOp(s_recorded, r, 3);
}

// --- shapes, in the current port ---

void DrawFill(const Rect &r, const uint8_t *pattern, int mode) {
    if (!r.Empty()) FillRegion(Current(), RectRegion(r), pattern, mode);
}
static Region Hollow(const Region &outer, const Region &inner) {
    return RegionOp(outer, inner, 2);
}
static int PenW() { return rs16(CurrentPort() + 54); }
static int PenH() { return rs16(CurrentPort() + 52); }
static int PenMode() { return static_cast<int>(r16(CurrentPort() + 56)) & 7; }
static bool PenShown() { return rs16(CurrentPort() + 66) >= 0; }

void DrawFrame(const Rect &r) {
    if (s_recording) return Record(RectRegion(r));
    if (r.Empty() || !PenShown()) return;
    const Target t = Current();
    const Rect in = r.Inset(PenW(), PenH());
    if (in.Empty()) return FillRegion(t, RectRegion(r), Pen(), PenMode());
    const Rect sides[4] = {{r.top, r.left, in.top, r.right}, {in.bottom, r.left, r.bottom, r.right}, {in.top, r.left, in.bottom, in.left},
                           {in.top, in.right, in.bottom, r.right}};
    for (const Rect &s : sides) FillRegion(t, RectRegion(s), Pen(), PenMode());
}
void DrawInvert(const Rect &r) {
    DrawFill(r, kBlackPattern, 2);
}
void DrawRound(const Rect &r, int ow, int oh, bool fill) {
    const Region outer = Oval(r, ow, oh);
    if (fill) return FillRegion(Current(), outer, Pen(), PenMode());
    FillRegion(Current(), Hollow(outer, Oval(r.Inset(PenW(), PenH()), ow - 2 * PenW(), oh - 2 * PenH())), Pen(), PenMode());
}
static void DrawLine(int x1, int y1) {
    const uint32_t p = CurrentPort();
    int y = rs16(p + 48), x = rs16(p + 50);
    w16(p + 48, static_cast<uint32_t>(y1)), w16(p + 50, static_cast<uint32_t>(x1));
    if (s_recording) {
        s_edges.push_back({x, y, x1, y1});
        return;
    }
    if (!PenShown()) return;
    const int w = PenW(), h = PenH();
    const Target t = Current();
    if (x == x1 || y == y1) {
        return FillRegion(t, RectRegion({std::min(y, y1), std::min(x, x1), std::max(y, y1) + h, std::max(x, x1) + w}), Pen(), PenMode());
    }
    const Rect box{std::min(y, y1), std::min(x, x1), std::max(y, y1) + h, std::max(x, x1) + w};
    Region shape{box, std::vector<uint8_t>(static_cast<size_t>(box.W()) * box.H())};
    const int n = std::max(std::abs(x1 - x), std::abs(y1 - y));
    for (int i = 0; i <= n; i++) {
        const int px = x + static_cast<int>(std::lround(static_cast<double>(x1 - x) * i / n)),
                  py = y + static_cast<int>(std::lround(static_cast<double>(y1 - y) * i / n));
        for (int j = 0; j < h; j++)
            for (int k = 0; k < w; k++) shape.mask[static_cast<size_t>(py + j - box.top) * box.W() + (px + k - box.left)] = 1;
    }
    FillRegion(t, shape, Pen(), PenMode());
}

// --- text ---

void AddFonts(const std::vector<Resource> &from) {
    std::map<int, std::pair<int, int>> strikes; // NFNT id -> family, size
    for (const Resource &r : from) {
        auto u16 = [&](size_t a) { return a + 1 < r.data.size() ? (r.data[a] << 8) | r.data[a + 1] : 0; };
        if (r.type == OSType("FOND")) {
            const int family = u16(2);
            s_fontNames[r.name] = family;
            for (int i = 0; i <= u16(52); i++) {
                const size_t e = 54 + static_cast<size_t>(i) * 6;
                if (u16(e) && !u16(e + 2)) strikes[static_cast<int16_t>(u16(e + 4))] = {family, u16(e)};
            }
        } else if (r.type == OSType("FONT") && !(r.id & 127)) {
            s_fontNames[r.name] = (r.id >> 7) & 0xFF;
        }
    }
    for (const Resource &r : from) {
        const bool nfnt = r.type == OSType("NFNT");
        if ((!nfnt && r.type != OSType("FONT")) || r.data.size() < 26) continue;
        auto u16 = [&](size_t a) { return a + 1 < r.data.size() ? (r.data[a] << 8) | r.data[a + 1] : 0; };
        Font f;
        f.family = (r.id >> 7) & 0xFF, f.size = r.id & 127;
        if (strikes.count(r.id)) f.family = strikes[r.id].first, f.size = strikes[r.id].second;
        else if (nfnt) continue;
        if (u16(0) & 0x000C) continue; // (not one bit a pixel)
        f.first = u16(2), f.last = u16(4), f.kernMax = static_cast<int16_t>(u16(8)), f.width = u16(12), f.height = u16(14);
        f.ascent = u16(18), f.descent = u16(20), f.leading = u16(22), f.rowBytes = u16(24) * 2;
        const size_t bits = 26, loc = bits + static_cast<size_t>(f.rowBytes) * f.height, ow = 16 + static_cast<size_t>(u16(16)) * 2;
        if (loc > r.data.size() || f.last < f.first) continue;
        f.bits.assign(r.data.begin() + 26, r.data.begin() + static_cast<long>(loc));
        for (int i = 0; i <= f.last - f.first + 2; i++) {
            f.loc.push_back(u16(loc + static_cast<size_t>(i) * 2));
            f.ow.push_back(u16(ow + static_cast<size_t>(i) * 2));
        }
        s_fonts.push_back(std::move(f));
    }
}
static const Font *FindFont(int family, int size) {
    if (family == 1) family = 3; // (the application font: Geneva)
    if (!size) size = 12;
    const Font *best = nullptr;
    int score = 1 << 30;
    for (const Font &f : s_fonts) {
        const int s = (f.family == family ? 0 : f.family == 3 ? 1000 : 2000) + std::abs(f.size - size) * 2 + (f.size > size);
        if (s < score) score = s, best = &f;
    }
    return best;
}
TextStyle GetTextStyle() {
    const uint32_t p = CurrentPort();
    return {static_cast<int>(r16(p + 68)), static_cast<int>(r16(p + 74)), static_cast<int>(r8(p + 70)), static_cast<int>(r16(p + 72))};
}
void SetTextStyle(int font, int size, int face, int mode) {
    const uint32_t p = CurrentPort();
    w16(p + 68, static_cast<uint32_t>(font)), w16(p + 74, static_cast<uint32_t>(size)), w8(p + 70, static_cast<uint32_t>(face)),
        w16(p + 72, static_cast<uint32_t>(mode));
}
// Lays text out; draws when `t` is given. Returns its width
static int Text(const std::string &s, int x, int y, const Target *t) {
    const TextStyle style = GetTextStyle();
    const Font *f = FindFont(style.font, style.size);
    if (!f) return static_cast<int>(s.size()) * 6;
    const int size = style.size ? style.size : 12, num = size, den = f->size ? f->size : size;
    const bool bold = style.face & 1;
    int pen = 0;
    Region shape;
    if (t) {
        shape.box = {y - f->ascent * num / den - 1, x - 8, y + f->descent * num / den + 2, x + static_cast<int>(s.size()) * (f->height * 2 * num / den + 4) + 8};
        shape.box = Intersect(shape.box, Rect{t->clip.box.top, t->clip.box.left - 64, t->clip.box.bottom, t->clip.box.right + 64});
        shape.mask.assign(static_cast<size_t>(std::max(0, shape.box.W())) * std::max(0, shape.box.H()), 0);
    }
    auto set = [&](int px, int py) {
        if (shape.box.Has(px, py)) shape.mask[static_cast<size_t>(py - shape.box.top) * shape.box.W() + (px - shape.box.left)] = 1;
    };
    for (const char ch : s) {
        int i = static_cast<uint8_t>(ch) - f->first;
        const int missing = f->last - f->first + 1;
        if (i < 0 || i > missing || f->ow[static_cast<size_t>(i)] == 0xFFFF) i = missing;
        const int ow = f->ow[static_cast<size_t>(i)];
        if (ow == 0xFFFF) continue;
        const int from = f->loc[static_cast<size_t>(i)], to = f->loc[static_cast<size_t>(i) + 1 < f->loc.size() ? i + 1 : i];
        if (t) {
            const int gx = pen + ((ow >> 8) + f->kernMax) * num / den, gw = (to - from) * num / den;
            for (int py = 0; py < f->height * num / den; py++) {
                const int sy = py * den / num;
                for (int px = 0; px < gw; px++) {
                    const int sx = from + px * den / num;
                    const size_t at = static_cast<size_t>(sy) * f->rowBytes + (sx >> 3);
                    if (at < f->bits.size() && (f->bits[at] >> (7 - (sx & 7))) & 1) {
                        const int slant = style.face & 2 ? (f->ascent * num / den - py) / 2 : 0;
                        set(x + gx + px + slant, y - f->ascent * num / den + py);
                        if (bold) set(x + gx + px + 1 + slant, y - f->ascent * num / den + py);
                    }
                }
            }
        }
        pen += (ow & 255) * num / den + (bold ? 1 : 0);
    }
    if (t && style.face & 4) {
        for (int px = 0; px < pen; px++) set(x + px, y + 1);
    }
    if (t && !shape.mask.empty()) {
        const int mode = style.mode & 7;
        if (mode == 0) {
            FillRegion(*t, RectRegion({y - f->ascent * num / den, x, y + f->descent * num / den, x + pen}), kBlackPattern, 3);
        }
        FillRegion(*t, shape, kBlackPattern, mode == 0 ? 1 : mode);
    }
    return pen;
}
int TextWidthOf(const std::string &s) {
    return Text(s, 0, 0, nullptr);
}
void DrawTextAt(const std::string &s, int x, int y) {
    const Target t = Current();
    Text(s, x, y, &t);
}
void FontMetricsOf(int &ascent, int &descent, int &leading) {
    const TextStyle style = GetTextStyle();
    const Font *f = FindFont(style.font, style.size);
    const int size = style.size ? style.size : 12, den = f && f->size ? f->size : size;
    ascent = f ? f->ascent * size / den : size, descent = f ? f->descent * size / den : size / 4, leading = f ? f->leading * size / den : 0;
}
void DrawTextBox(const std::string &s, const Rect &box, int just, bool erase) {
    if (erase) DrawFill(box, kWhitePattern, 0);
    int ascent, descent, leading;
    FontMetricsOf(ascent, descent, leading);
    int y = box.top + ascent;
    size_t at = 0;
    while (at < s.size() && y - ascent < box.bottom) {
        size_t end = at, lastSpace = std::string::npos;
        while (end < s.size() && s[end] != '\r' && TextWidthOf(s.substr(at, end + 1 - at)) <= box.W() - 2) {
            if (s[end] == ' ') lastSpace = end;
            end++;
        }
        size_t next = end;
        if (end < s.size() && s[end] == '\r') next = end + 1;
        else if (end < s.size() && s[end] == ' ') next = end + 1;
        else if (end < s.size() && lastSpace != std::string::npos) end = lastSpace, next = lastSpace + 1;
        else if (end == at) next = end = at + 1;
        const std::string line = s.substr(at, end - at);
        const int w = TextWidthOf(line);
        DrawTextAt(line, just == 1 ? box.left + (box.W() - w) / 2 : just == -1 ? box.right - w - 1 : box.left + 1, y);
        y += ascent + descent + leading;
        at = next;
    }
}

// --- CopyBits ---

static void Blit(const Bits &src, const Bits &dst, const Rect &from, const Rect &to, int mode, const Region &clip, int fore, int back) {
    if (from.Empty() || to.Empty()) return;
    const Rect r = Intersect(Intersect(to, clip.box), dst.bounds);
    const bool same = from.W() == to.W() && from.H() == to.H();
    // a source with colours of its own: they are looked up in the screen's
    int map[256];
    bool mapped = false;
    if (src.depth > 1 && dst.depth == 8 && src.table) {
        const uint32_t table = deref(src.table);
        if (r32(table) != g_clutSeed) {
            mapped = true;
            for (int i = 0; i < 256; i++) map[i] = i;
            const bool byPlace = r16(table + 4) & 0x8000;
            for (uint32_t i = 0; i <= r16(table + 6) && i < 256; i++) {
                map[byPlace ? i : r16(table + 8 + i * 8) & 255] = Nearest(ReadRGB(table + 10 + i * 8));
            }
        }
    }
    const bool direct = src.depth == dst.depth && !mapped;
    if (direct && same && src.depth == 8 && mode == 0 && clip.mask.empty()) {
        const int dy = from.top - to.top, dx = from.left - to.left;
        const Rect q = Intersect(r, src.bounds.Offset(-dx, -dy));
        const bool up = dst.base == src.base && dy < 0;
        for (int i = 0; i < q.H(); i++) {
            const int y = up ? q.bottom - 1 - i : q.top + i;
            memmove(g_mem + dst.base + (y - dst.bounds.top) * dst.row + (q.left - dst.bounds.left),
                    g_mem + src.base + (y + dy - src.bounds.top) * src.row + (q.left + dx - src.bounds.left), static_cast<size_t>(q.W()));
        }
        return;
    }
    // (through a copy of the source when it could be written over while it is read)
    std::vector<int> row(static_cast<size_t>(std::max(0, r.W())));
    const bool up = dst.base == src.base && from.top < to.top;
    for (int i = 0; i < r.H(); i++) {
        const int y = up ? r.bottom - 1 - i : r.top + i;
        const int sy = same ? y - to.top + from.top : from.top + (y - to.top) * from.H() / to.H();
        for (int x = r.left; x < r.right; x++) {
            const int sx = same ? x - to.left + from.left : from.left + (x - to.left) * from.W() / to.W();
            row[static_cast<size_t>(x - r.left)] = src.bounds.Has(sx, sy) ? GetPixel(src, sx, sy) : -1;
        }
        for (int x = r.left; x < r.right; x++) {
            int s = row[static_cast<size_t>(x - r.left)];
            if (s < 0 || (!clip.mask.empty() && !clip.Has(x, y))) continue;
            if (src.depth == 1 && dst.depth != 1) {
                const Target t{0, dst, {}, fore, back};
                Mode(t, x, y, s, mode);
                continue;
            }
            if (mapped) s = map[s];
            if (src.depth != 1 && dst.depth == 1) { // dark is black
                const uint32_t rgb = src.table ? ReadRGB(deref(src.table) + 10 + static_cast<uint32_t>(s) * 8) : g_clut[s];
                s = ((rgb >> 16) & 255) * 3 + ((rgb >> 8) & 255) * 6 + (rgb & 255) < 1280;
            }
            const int all = dst.depth == 1 ? 1 : 255;
            int d = 0;
            if (mode == 36) { // transparent
                if (s == back) continue;
                d = s;
            } else {
                if (mode & 4) s ^= all;
                d = GetPixel(dst, x, y);
                switch (mode & 3) {
                case 0: d = s; break;
                case 1: d |= s; break;
                case 2: d ^= s; break;
                case 3: d &= ~s & all; break;
                }
            }
            PutPixel(dst, x, y, d);
        }
    }
}

// --- pictures ---

namespace {
    struct PictureReader {
        const std::vector<uint8_t> &d;
        size_t at = 10;
        uint32_t u8() { return at < d.size() ? d[at++] : (at++, 0); }
        uint32_t u16() { const uint32_t h = u8(); return (h << 8) | u8(); }
        int s16() { return static_cast<int16_t>(u16()); }
        uint32_t u32() { const uint32_t h = u16(); return (h << 16) | u16(); }
        Rect rect() { Rect r; r.top = s16(), r.left = s16(), r.bottom = s16(), r.right = s16(); return r; }
    };
} // namespace

void DrawPicture(uint32_t handle, const Rect &to) {
    if (!handle) return;
    const std::vector<uint8_t> data = HandleData(handle);
    if (data.size() < 12) return;
    PictureReader p{data, 2};
    const Rect frame = p.rect();
    if (frame.Empty() || to.Empty()) return;
    const uint32_t port = CurrentPort();
    const std::vector<uint8_t> kept(g_mem + port + 36, g_mem + port + 104); // (the pen, text and colours: put back)
    const PortState keptState = s_ports[port];
    const bool color = IsColor(port);
    auto mx = [&](int x) { return to.left + static_cast<int>(static_cast<int64_t>(x - frame.left) * to.W() / frame.W()); };
    auto my = [&](int y) { return to.top + static_cast<int>(static_cast<int64_t>(y - frame.top) * to.H() / frame.H()); };
    auto map = [&](const Rect &r) { return Rect{my(r.top), mx(r.left), my(r.bottom), mx(r.right)}; };
    bool v2 = false;
    Region clip = RectRegion({-32767, -32767, 32767, 32767});
    Rect last, lastOval;
    int tx = 0, ty = 0, ow = 0, oh = 0;
    uint8_t fillPat[8] = {255, 255, 255, 255, 255, 255, 255, 255};
    auto target = [&] {
        Target t = Current();
        t.clip = RegionOp(t.clip, clip, 0);
        return t;
    };
    auto pen = [&](const uint8_t *pat) {
        if (color) memcpy(s_ports[port].pen, pat, 8);
        else memcpy(g_mem + port + 58, pat, 8);
    };
    if (color) SetForeBack(0, 0xFFFFFF);
    else w32(port + 80, 33), w32(port + 84, 30);
    w16(port + 52, 1), w16(port + 54, 1), w16(port + 56, 8);
    pen(kBlackPattern);
    auto readRegion = [&]() {
        const size_t start = p.at;
        const uint32_t size = p.u16();
        const uint32_t h = NewHandle(std::max(10u, size));
        for (uint32_t i = 0; i < size && start + i < data.size(); i++) w8(deref(h) + i, data[start + i]);
        Region r = ReadRegion(h);
        DisposeHandle(h);
        p.at = start + size;
        return r;
    };
    auto mapRegion = [&](const Region &r) {
        if (r.mask.empty() || (to.W() != frame.W() || to.H() != frame.H())) return RectRegion(map(r.box));
        Region q = r;
        q.box = map(r.box);
        return q;
    };
    auto shape = [&](int verb, const Region &whole, const std::function<Region(int, int)> &inner) {
        const Target t = target();
        uint8_t back[8];
        memcpy(back, Back(), 8);
        switch (verb) {
        case 0: FillRegion(t, Hollow(whole, inner(PenW(), PenH())), Pen(), PenMode()); break;
        case 1: FillRegion(t, whole, Pen(), PenMode()); break;
        case 2: FillRegion(t, whole, back, 0); break;
        case 3: FillRegion(t, whole, kBlackPattern, 2); break;
        case 4: FillRegion(t, whole, fillPat, 0); break;
        }
    };
    auto drawText = [&](int n) {
        std::string s;
        for (int i = 0; i < n; i++) s += static_cast<char>(p.u8());
        const Target t = target();
        Text(s, mx(tx), my(ty), &t);
    };
    for (int guard = 0; guard < 100000 && p.at < data.size(); guard++) {
        if (v2 && (p.at & 1)) p.at++;
        const uint32_t op = v2 ? p.u16() : p.u8();
        const uint32_t kind = op & 0xF8;
        if (op == 0x00) continue;
        if (op == 0xFF) break;
        if (op == 0x01) { clip = mapRegion(readRegion()); continue; }
        if (op == 0x11) { v2 = p.u8() == 2; if (v2 && p.at < data.size() && data[p.at] == 0xFF) p.at++; continue; }
        if (op == 0x0C00) { p.at += 24; continue; }
        if (op == 0x02 || op == 0x09 || op == 0x0A) {
            uint8_t pat[8];
            for (uint8_t &b : pat) b = static_cast<uint8_t>(p.u8());
            if (op == 0x09) pen(pat);
            if (op == 0x0A) memcpy(fillPat, pat, 8);
            continue;
        }
        if (op == 0x03) { w16(port + 68, p.u16()); continue; }
        if (op == 0x04) { w8(port + 70, p.u8()); continue; }
        if (op == 0x05) { w16(port + 72, p.u16()); continue; }
        if (op == 0x06) { p.u32(); continue; }
        if (op == 0x07) { w16(port + 52, p.u16()); w16(port + 54, p.u16()); continue; }
        if (op == 0x08) { w16(port + 56, p.u16()); continue; }
        if (op == 0x0B) { oh = p.s16(), ow = p.s16(); continue; }
        if (op == 0x0C) { p.u32(); continue; } // (an origin)
        if (op == 0x0D) { w16(port + 74, p.u16()); continue; }
        if (op == 0x0E || op == 0x0F) {
            const uint32_t v = p.u32();
            static const std::map<uint32_t, uint32_t> kColors = {{33, 0}, {30, 0xFFFFFF}, {205, 0xDD0806}, {341, 0x008011}, {409, 0x0000D4},
                                                                 {273, 0x02ABEA}, {137, 0xF20884}, {69, 0xFCF305}};
            if (color) WriteRGB(port + (op == 0x0E ? 36 : 42), kColors.count(v) ? kColors.at(v) : 0);
            else w32(port + (op == 0x0E ? 80 : 84), v);
            continue;
        }
        if (op == 0x10) { p.at += 8; continue; }
        if (op == 0x15 || op == 0x16) { p.u16(); continue; }
        if (op == 0x1A || op == 0x1B || op == 0x1D || op == 0x1F) {
            const uint32_t r = p.u16() >> 8, g = p.u16() >> 8, b = p.u16() >> 8;
            if (color && op < 0x1C) WriteRGB(port + (op == 0x1A ? 36 : 42), (r << 16) | (g << 8) | b);
            continue;
        }
        if (op == 0x1C || op == 0x1E) continue;
        if (op >= 0x20 && op <= 0x23) {
            int y = op & 1 ? 0 : p.s16(), x = op & 1 ? 0 : p.s16();
            static int ly, lx;
            if (op & 1) y = ly, x = lx;
            int x2, y2;
            if (op < 0x22) y2 = p.s16(), x2 = p.s16();
            else x2 = x + static_cast<int8_t>(p.u8()), y2 = y + static_cast<int8_t>(p.u8());
            ly = y2, lx = x2;
            w16(port + 48, static_cast<uint32_t>(my(y))), w16(port + 50, static_cast<uint32_t>(mx(x)));
            Region now = target().clip, *before = g_clipOverride;
            g_clipOverride = &now;
            DrawLine(mx(x2), my(y2));
            g_clipOverride = before;
            continue;
        }
        if (op == 0x28) { ty = p.s16(), tx = p.s16(); drawText(static_cast<int>(p.u8())); continue; }
        if (op == 0x29) { tx += static_cast<int>(p.u8()); drawText(static_cast<int>(p.u8())); continue; }
        if (op == 0x2A) { ty += static_cast<int>(p.u8()); drawText(static_cast<int>(p.u8())); continue; }
        if (op == 0x2B) { tx += static_cast<int>(p.u8()), ty += static_cast<int>(p.u8()); drawText(static_cast<int>(p.u8())); continue; }
        if (op >= 0x2C && op <= 0x2F) { const uint32_t n = p.u16(); p.at += n; continue; }
        if (kind == 0x30 || kind == 0x38) {
            if (kind == 0x30) last = p.rect();
            const Rect r = map(last);
            shape(static_cast<int>(op & 7), RectRegion(r), [&](int w, int h) { return RectRegion(r.Inset(w, h)); });
            continue;
        }
        if (kind == 0x40 || kind == 0x48) {
            if (kind == 0x40) last = p.rect();
            const Rect r = map(last);
            shape(static_cast<int>(op & 7), Oval(r, ow, oh), [&](int w, int h) { return Oval(r.Inset(w, h), ow - 2 * w, oh - 2 * h); });
            continue;
        }
        if (kind == 0x50 || kind == 0x58) {
            if (kind == 0x50) lastOval = p.rect();
            const Rect r = map(lastOval);
            shape(static_cast<int>(op & 7), Oval(r, r.W(), r.H()), [&](int w, int h) { const Rect i = r.Inset(w, h); return Oval(i, i.W(), i.H()); });
            continue;
        }
        if (kind == 0x60) { p.at += 12; continue; }
        if (kind == 0x68) { p.at += 4; continue; }
        if (kind == 0x70) { const uint32_t n = p.u16(); p.at += n - 2; continue; }
        if (kind == 0x80) {
            const Region r = mapRegion(readRegion());
            shape(static_cast<int>(op & 7), r, [&](int w, int h) { return RectRegion(r.box.Inset(w, h)); });
            continue;
        }
        if (op == 0x90 || op == 0x91 || op == 0x98 || op == 0x99) {
            const uint32_t row = p.u16();
            Bits src;
            src.row = static_cast<int>(row & 0x3FFF);
            src.bounds = p.rect();
            uint32_t table = 0;
            if (row & 0x8000) {
                p.at += 2 + 2 + 4 + 4 + 4 + 2; // version, pack type and size, resolutions, pixel type
                src.depth = static_cast<int>(p.u16());
                p.at += 2 + 2 + 4 + 4 + 4; // component count and size, plane bytes, table, reserved
                const uint32_t seed = p.u32(), flags = p.u16(), n = p.u16();
                (void)seed;
                table = NewHandle(8 + (n + 1) * 8);
                const uint32_t q = deref(table);
                w32(q, 0), w16(q + 4, flags), w16(q + 6, n);
                for (uint32_t i = 0; i < (n + 1) * 8; i++) w8(q + 8 + i, p.u8());
                src.table = table;
            }
            const Rect from = p.rect(), dest = map(p.rect());
            const int mode = static_cast<int>(p.u16());
            Region inside = clip;
            if (op & 1) inside = RegionOp(inside, mapRegion(readRegion()), 0);
            const uint32_t pixels = NewPtr(static_cast<uint32_t>(std::max(1, src.row * src.bounds.H())));
            for (int y = 0; pixels && y < src.bounds.H(); y++) {
                const uint32_t out = pixels + static_cast<uint32_t>(y * src.row);
                int n = 0;
                if (src.row < 8 || op < 0x98) {
                    while (n < src.row) w8(out + static_cast<uint32_t>(n++), p.u8());
                    continue;
                }
                const size_t end = (src.row > 250 ? p.u16() : p.u8()) + p.at;
                while (p.at < end && p.at < data.size()) {
                    const int8_t c = static_cast<int8_t>(p.u8());
                    if (c >= 0) {
                        for (int i = 0; i <= c; i++) { const uint32_t b = p.u8(); if (n < src.row) w8(out + static_cast<uint32_t>(n++), b); }
                    } else if (c != -128) {
                        const uint32_t b = p.u8();
                        for (int i = 0; i < 1 - c; i++) if (n < src.row) w8(out + static_cast<uint32_t>(n++), b);
                    }
                }
                p.at = end;
            }
            if (pixels) {
                src.base = pixels;
                const Target t = Current();
                Blit(src, t.bits, from, dest, mode, RegionOp(t.clip, inside, 0), t.fore, t.back);
                DisposePtr(pixels);
            }
            if (table) DisposeHandle(table);
            continue;
        }
        if (op == 0xA0) { p.u16(); continue; }
        if (op == 0xA1) { p.u16(); const uint32_t n = p.u16(); p.at += n; continue; }
        if (op >= 0x100 && op < 0x8000) { p.at += (op >> 8) * 2; continue; }
        if (op >= 0x8000 && op < 0x8100) continue;
        fprintf(stderr, "macrecomp: picture opcode %04X at %zu is not drawn\n", op, p.at);
        break;
    }
    memcpy(g_mem + port + 36, kept.data(), kept.size());
    s_ports[port] = keptState;
}

// --- ports and the screen ---

void SetForeBack(uint32_t fore, uint32_t back) {
    const uint32_t p = CurrentPort();
    if (IsColor(p)) {
        WriteRGB(p + 36, fore), WriteRGB(p + 42, back);
        w32(p + 80, static_cast<uint32_t>(Nearest(fore))), w32(p + 84, static_cast<uint32_t>(Nearest(back)));
    } else {
        w32(p + 80, fore == 0xFFFFFF ? 30 : 33), w32(p + 84, back == 0xFFFFFF ? 30 : 33);
    }
}
void OpenPortAt(uint32_t port, bool color) {
    memset(g_mem + port, 0, 108);
    PortState &s = s_ports[port];
    memcpy(s.pen, kBlackPattern, 8), memcpy(s.back, kWhitePattern, 8);
    const Rect screen = ScreenRect();
    if (color) {
        const uint32_t pm = NewHandle(50);
        memcpy(g_mem + deref(pm), g_mem + deref(r32(deref(s_device) + 22)), 50);
        w32(port + 2, pm), w16(port + 6, 0xC000);
        WriteRGB(port + 36, 0), WriteRGB(port + 42, 0xFFFFFF);
        w32(port + 80, 255), w32(port + 84, 0);
    } else {
        w32(port + 2, kScreenBase), w16(port + 6, static_cast<uint32_t>(s_screenRow)), wrect(port + 8, screen);
        memcpy(g_mem + port + 32, kWhitePattern, 8), memcpy(g_mem + port + 40, kBlackPattern, 8), memcpy(g_mem + port + 58, kBlackPattern, 8);
        w32(port + 80, 33), w32(port + 84, 30);
    }
    wrect(port + 16, screen);
    w32(port + 24, NewRgnHandle(screen)), w32(port + 28, NewRgnHandle({-32767, -32767, 32767, 32767}));
    w16(port + 52, 1), w16(port + 54, 1), w16(port + 56, 8), w16(port + 72, 1);
}
void LocalToGlobal(uint32_t port, int &x, int &y) {
    const Rect b = BitsAt(port + 2).bounds;
    x -= b.left, y -= b.top;
}
Rect ScreenRect() {
    return {0, 0, s_screenH, s_screenW};
}
uint32_t ScreenPort() {
    return s_screenPort;
}
ScreenView Screen() {
    return {g_mem + kScreenBase, s_screenW, s_screenH, s_screenRow, s_depth};
}
static Bits ScreenBits() {
    Bits b;
    b.base = kScreenBase, b.row = s_screenRow, b.depth = s_depth, b.bounds = ScreenRect();
    return b;
}
std::vector<uint8_t> SaveScreen(const Rect &r) {
    std::vector<uint8_t> out;
    const Bits b = ScreenBits();
    for (int y = r.top; y < r.bottom; y++)
        for (int x = r.left; x < r.right; x++) out.push_back(b.bounds.Has(x, y) ? static_cast<uint8_t>(GetPixel(b, x, y)) : 0);
    return out;
}
void RestoreScreen(const Rect &r, const std::vector<uint8_t> &data) {
    const Bits b = ScreenBits();
    size_t i = 0;
    for (int y = r.top; y < r.bottom; y++)
        for (int x = r.left; x < r.right; x++, i++)
            if (b.bounds.Has(x, y)) PutPixel(b, x, y, data[i]);
}
void InitQuickDraw() {
    s_ports.clear(), s_fonts.clear(), s_fontNames.clear(), s_nearest.clear();
    s_recording = false;
    g_clipOverride = nullptr;
    s_device = 0;
    s_depth = g_config.color ? 8 : 1;
    s_screenW = g_config.color ? 640 : 512, s_screenH = g_config.color ? 480 : 342;
    s_screenRow = s_screenW * s_depth / 8;
    memset(g_mem + kScreenBase, s_depth == 1 ? 0xAA : 0xFF, static_cast<size_t>(s_screenRow) * s_screenH);
    SystemClut();
    g_clutSeed = 1024;
    if (g_config.color) {
        const uint32_t table = NewHandle(8 + 256 * 8), pm = NewHandle(50), dev = NewHandle(62);
        const uint32_t p = deref(pm), d = deref(dev);
        w32(p, kScreenBase), w16(p + 4, static_cast<uint32_t>(s_screenRow) | 0x8000), wrect(p + 6, ScreenRect());
        w32(p + 22, 0x480000), w32(p + 26, 0x480000), w16(p + 32, 8), w16(p + 34, 1), w16(p + 36, 8), w32(p + 42, table);
        w16(d, 0xFFFF), w16(d + 20, 0xA801), w32(d + 22, pm), wrect(d + 34, ScreenRect());
        s_device = dev;
        PublishClut();
    }
    const uint32_t scratch = NewPtr(4);
    s_globals = scratch;
    s_screenPort = NewPtr(108);
    OpenPortAt(s_screenPort, g_config.color);
    w32(0x824, kScreenBase); // ScrnBase
    w16(0x106, static_cast<uint32_t>(s_screenRow));
}


bool QuickDrawTrap(M68K &c, uint16_t t) {
    const uint32_t port = CurrentPort();
    switch (t) {
    case 0xA86E: { // InitGraf: its argument is thePort's place, the other globals below it
        const uint32_t g = Pop32();
        const uint32_t was = CurrentPort();
        s_globals = g;
        w32(g, was);
        memcpy(g_mem + g - 8, kWhitePattern, 8), memcpy(g_mem + g - 16, kBlackPattern, 8);
        static const uint8_t lt[8] = {0x88, 0x22, 0x88, 0x22, 0x88, 0x22, 0x88, 0x22}, dk[8] = {0x77, 0xDD, 0x77, 0xDD, 0x77, 0xDD, 0x77, 0xDD};
        memcpy(g_mem + g - 24, kGrayPattern, 8), memcpy(g_mem + g - 32, lt, 8), memcpy(g_mem + g - 40, dk, 8);
        memset(g_mem + g - 108, 0, 68); // arrow
        w32(g - 122, kScreenBase), w16(g - 118, static_cast<uint32_t>(s_screenRow)), wrect(g - 116, ScreenRect()); // screenBits
        w32(g - 126, 1);                // randSeed
        SetCurrentPort(s_screenPort);
        return true;
    }
    case 0xA86F: case 0xAA00: { // OpenPort, OpenCPort
        const uint32_t p = Pop32() & 0xFFFFFF;
        OpenPortAt(p, t == 0xAA00);
        SetCurrentPort(p);
        return true;
    }
    case 0xA87D: s_ports.erase(Pop32() & 0xFFFFFF); return true; // ClosePort
    case 0xA873: SetCurrentPort(Pop32()); return true;
    case 0xA874: w32(Pop32(), port); return true;
    case 0xA861: { // Random
        const uint32_t seed = static_cast<uint32_t>((static_cast<uint64_t>(r32(s_globals - 126)) * 16807) % 0x7FFFFFFF);
        w32(s_globals - 126, seed);
        w16(c.a[7], (seed & 0xFFFF) == 0x8000 ? 0 : seed);
        return true;
    }
    case 0xA85D: { // BitTst
        const uint32_t bit = Pop32(), p = Pop32();
        w8(c.a[7], (r8(p + bit / 8) >> (7 - (bit & 7))) & 1);
        return true;
    }
    case 0xA850: case 0xA852: case 0xA853: case 0xA856: return true; // cursors: the host's own
    case 0xA851: Pop32(); return true;
    case 0xA862: case 0xA863: { // ForeColor, BackColor
        const uint32_t v = Pop32();
        if (IsColor(port)) {
            WriteRGB(port + (t == 0xA862 ? 36 : 42), g_clut[OldColor(v, 8)]);
            w32(port + (t == 0xA862 ? 80 : 84), static_cast<uint32_t>(OldColor(v, 8)));
        } else {
            w32(port + (t == 0xA862 ? 80 : 84), v);
        }
        return true;
    }
    case 0xAA14: case 0xAA15: { // RGBForeColor, RGBBackColor
        const uint32_t rgb = ReadRGB(Pop32());
        if (IsColor(port)) {
            WriteRGB(port + (t == 0xAA14 ? 36 : 42), rgb);
            w32(port + (t == 0xAA14 ? 80 : 84), static_cast<uint32_t>(Nearest(rgb)));
        }
        return true;
    }
    case 0xAA2A: w32(c.a[7], s_device); return true;
    case 0xA870: case 0xA871: { // LocalToGlobal, GlobalToLocal
        const uint32_t p = Pop32();
        const Rect b = BitsAt(port + 2).bounds;
        const int s = t == 0xA870 ? -1 : 1;
        w16(p, static_cast<uint32_t>(rs16(p) + s * b.top)), w16(p + 2, static_cast<uint32_t>(rs16(p + 2) + s * b.left));
        return true;
    }
    case 0xA879: WriteRegion(r32(port + 28), ReadRegion(Pop32())); return true; // SetClip
    case 0xA87A: WriteRegion(Pop32(), ReadRegion(r32(port + 28))); return true; // GetClip
    case 0xA87B: WriteRegion(r32(port + 28), RectRegion(rrect(Pop32()))); return true;
    case 0xA87C: { // BackPat
        const uint32_t p = Pop32() & 0xFFFFFF;
        memcpy(s_ports[port].back, g_mem + p, 8);
        if (!IsColor(port)) memcpy(g_mem + port + 32, g_mem + p, 8);
        return true;
    }
    case 0xA880: { // SetPt
        const uint32_t v = Pop16(), h = Pop16(), p = Pop32();
        w16(p, v), w16(p + 2, h);
        return true;
    }
    case 0xA887: w16(port + 68, Pop16()); return true;
    case 0xA888: w8(port + 70, Pop16() & 0xFF); return true;
    case 0xA889: w16(port + 72, Pop16()); return true;
    case 0xA88A: w16(port + 74, Pop16()); return true;
    case 0xA88B: { // GetFontInfo
        const uint32_t p = Pop32();
        int a, d, l;
        FontMetricsOf(a, d, l);
        w16(p, static_cast<uint32_t>(a)), w16(p + 2, static_cast<uint32_t>(d)), w16(p + 4, static_cast<uint32_t>(TextWidthOf("W"))), w16(p + 6, static_cast<uint32_t>(l));
        return true;
    }
    case 0xA884: { // DrawString
        const std::string s = rstr(Pop32());
        const int x = rs16(port + 50), y = rs16(port + 48);
        DrawTextAt(s, x, y);
        w16(port + 50, static_cast<uint32_t>(x + TextWidthOf(s)));
        return true;
    }
    case 0xA88C: { const std::string s = rstr(Pop32()); w16(c.a[7], static_cast<uint32_t>(TextWidthOf(s))); return true; }
    case 0xA88D: { const std::string s(1, static_cast<char>(Pop16() & 0xFF)); w16(c.a[7], static_cast<uint32_t>(TextWidthOf(s))); return true; }
    case 0xA900: { // GetFNum
        const uint32_t out = Pop32();
        const std::string name = rstr(Pop32());
        w16(out, s_fontNames.count(name) ? static_cast<uint32_t>(s_fontNames[name]) : 0);
        return true;
    }
    case 0xA8FE: return true;
    case 0xA891: { int x, y; y = static_cast<int16_t>(Pop16()), x = static_cast<int16_t>(Pop16()); DrawLine(x, y); return true; }
    case 0xA892: { const int dy = static_cast<int16_t>(Pop16()), dx = static_cast<int16_t>(Pop16()); DrawLine(rs16(port + 50) + dx, rs16(port + 48) + dy); return true; }
    case 0xA893: { const uint32_t v = Pop16(), h = Pop16(); w16(port + 48, v), w16(port + 50, h); return true; }
    case 0xA898: { // GetPenState
        const uint32_t p = Pop32() & 0xFFFFFF;
        memcpy(g_mem + p, g_mem + port + 48, 10);
        memcpy(g_mem + p + 10, Pen(), 8);
        return true;
    }
    case 0xA899: { // SetPenState
        const uint32_t p = Pop32() & 0xFFFFFF;
        memcpy(g_mem + port + 48, g_mem + p, 10);
        if (IsColor(port)) memcpy(s_ports[port].pen, g_mem + p + 10, 8);
        else memcpy(g_mem + port + 58, g_mem + p + 10, 8);
        return true;
    }
    case 0xA89B: { const uint32_t h = Pop16(), w = Pop16(); w16(port + 52, h), w16(port + 54, w); return true; }
    case 0xA89C: w16(port + 56, Pop16()); return true;
    case 0xA89D: { // PenPat
        const uint32_t p = Pop32() & 0xFFFFFF;
        if (IsColor(port)) memcpy(s_ports[port].pen, g_mem + p, 8);
        else memcpy(g_mem + port + 58, g_mem + p, 8);
        return true;
    }
    case 0xA89E:
        w16(port + 52, 1), w16(port + 54, 1), w16(port + 56, 8);
        if (IsColor(port)) memcpy(s_ports[port].pen, kBlackPattern, 8);
        else memcpy(g_mem + port + 58, kBlackPattern, 8);
        return true;
    case 0xA8A1: DrawFrame(rrect(Pop32())); return true;
    case 0xA8A2: DrawFill(rrect(Pop32()), Pen(), PenMode()); return true;
    case 0xA8A3: DrawFill(rrect(Pop32()), Back(), 0); return true;
    case 0xA8A4: DrawInvert(rrect(Pop32())); return true;
    case 0xA8A7: { // SetRect
        const uint32_t b = Pop16(), r = Pop16(), tp = Pop16(), l = Pop16(), p = Pop32();
        w16(p, tp), w16(p + 2, l), w16(p + 4, b), w16(p + 6, r);
        return true;
    }
    case 0xA8A8: case 0xA8A9: { // OffsetRect, InsetRect
        const int dy = static_cast<int16_t>(Pop16()), dx = static_cast<int16_t>(Pop16());
        const uint32_t p = Pop32();
        Rect r = rrect(p);
        r = t == 0xA8A8 ? r.Offset(dx, dy) : r.Inset(dx, dy);
        wrect(p, t == 0xA8A9 && r.Empty() ? Rect{} : r);
        return true;
    }
    case 0xA8AD: { // PtInRect
        const Rect r = rrect(Pop32());
        const uint32_t pt = Pop32();
        w8(c.a[7], r.Has(static_cast<int16_t>(pt), static_cast<int16_t>(pt >> 16)));
        return true;
    }
    case 0xA8B0: { // FrameRoundRect
        const int oh = static_cast<int16_t>(Pop16()), ow = static_cast<int16_t>(Pop16());
        const Rect r = rrect(Pop32());
        if (s_recording) Record(Oval(r, ow, oh));
        else DrawRound(r, ow, oh, false);
        return true;
    }
    case 0xA8B7: { // FrameOval
        const Rect r = rrect(Pop32());
        if (s_recording) Record(Oval(r, r.W(), r.H()));
        else DrawRound(r, r.W(), r.H(), false);
        return true;
    }
    case 0xA8D8: w32(c.a[7], NewRgnHandle({})); return true;
    case 0xA8D9: DisposeHandle(Pop32()); return true;
    case 0xA8DA:
        s_recording = true, s_recorded = {}, s_edges.clear();
        return true;
    case 0xA8DB: { // CloseRgn
        const uint32_t h = Pop32();
        s_recording = false;
        if (!s_edges.empty()) {
            Rect b{1 << 20, 1 << 20, -(1 << 20), -(1 << 20)};
            for (auto &e : s_edges) {
                b = {std::min({b.top, e[1], e[3]}), std::min({b.left, e[0], e[2]}), std::max({b.bottom, e[1], e[3]}), std::max({b.right, e[0], e[2]})};
            }
            if (!b.Empty()) {
                Region poly{b, std::vector<uint8_t>(static_cast<size_t>(b.W()) * b.H())};
                for (int y = b.top; y < b.bottom; y++) {
                    std::vector<double> xs;
                    for (auto &e : s_edges) {
                        const double fy = y + 0.5;
                        if ((e[1] <= fy) != (e[3] <= fy)) xs.push_back(e[0] + (fy - e[1]) * (e[2] - e[0]) / (e[3] - e[1]));
                    }
                    std::sort(xs.begin(), xs.end());
                    for (size_t i = 0; i + 1 < xs.size(); i += 2)
                        for (int x = static_cast<int>(std::lround(xs[i])); x < std::lround(xs[i + 1]); x++)
                            if (b.Has(x, y)) poly.mask[static_cast<size_t>(y - b.top) * b.W() + (x - b.left)] = 1;
                }
                Record(Trim(poly));
            }
        }
        WriteRegion(h, s_recorded);
        return true;
    }
    case 0xA8DC: { const uint32_t to = Pop32(), from = Pop32(); WriteRegion(to, ReadRegion(from)); return true; }
    case 0xA8E0: { // OffsetRgn
        const int dy = static_cast<int16_t>(Pop16()), dx = static_cast<int16_t>(Pop16());
        const uint32_t h = Pop32();
        Region r = ReadRegion(h);
        r.box = r.box.Offset(dx, dy);
        WriteRegion(h, r);
        return true;
    }
    case 0xA8E4: case 0xA8E5: case 0xA8E6: case 0xA8E7: { // SectRgn, UnionRgn, DiffRgn, XorRgn
        const uint32_t out = Pop32(), b = Pop32(), a = Pop32();
        WriteRegion(out, RegionOp(ReadRegion(a), ReadRegion(b), t - 0xA8E4));
        return true;
    }
    case 0xA8E9: { // RectInRgn
        const uint32_t h = Pop32();
        const Rect r = rrect(Pop32());
        w8(c.a[7], !RegionOp(ReadRegion(h), RectRegion(r), 0).box.Empty());
        return true;
    }
    case 0xA8D2: { // FrameRgn
        const Region r = ReadRegion(Pop32());
        if (s_recording) { Record(r); return true; }
        Region in = r; // (what is inside by the pen's size on every side)
        for (int dx : {-1, 1}) { Region q = r; q.box = q.box.Offset(dx * PenW(), 0); in = RegionOp(in, q, 0); }
        for (int dy : {-1, 1}) { Region q = r; q.box = q.box.Offset(0, dy * PenH()); in = RegionOp(in, q, 0); }
        FillRegion(Current(), Hollow(r, in), Pen(), PenMode());
        return true;
    }
    case 0xA8EC: { // CopyBits
        const uint32_t mask = Pop32();
        const int mode = static_cast<int>(Pop16());
        const Rect to = rrect(Pop32()), from = rrect(Pop32());
        const uint32_t dstAt = Pop32() & 0xFFFFFF, srcAt = Pop32() & 0xFFFFFF;
        const Bits src = BitsAt(srcAt), dst = BitsAt(dstAt);
        const Target here = Current();
        // (the current port's clip counts only when it is what is drawn on: not for another window of the same screen)
        Region clip = dstAt == port + 2 ? here.clip : RectRegion(dst.bounds);
        if (mask) clip = RegionOp(clip, ReadRegion(mask), 0);
        Blit(src, dst, from, to, mode, clip, here.fore, here.back);
        c.cycles += static_cast<uint64_t>(std::max(0, to.W() * to.H())) / 8;
        return true;
    }
    case 0xA8F6: { const Rect r = rrect(Pop32()); DrawPicture(Pop32(), r); return true; }
    case 0xA8EA: case 0xAA4E: Pop32(); return true; // SetStdProcs, SetStdCProcs
    default: return false;
    }
}

} // namespace macrecomp

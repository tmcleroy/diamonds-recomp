// SPDX-License-Identifier: GPL-3.0-only
// Events, windows, menus, controls and dialogs.
#include "toolbox.h"

#include <algorithm>
#include <cstring>
#include <deque>

namespace macrecomp {

int g_mouseX, g_mouseY;
bool g_mouseDown;
uint16_t g_modifiers;

namespace {
    struct Event {
        int what;
        uint32_t message, when;
        int x, y;
        uint16_t modifiers;
    };
    std::deque<Event> s_events;
    std::vector<uint32_t> s_windows; // front first
    uint32_t s_active;               // the window told it is active
    struct Menu {
        int id;
        uint32_t handle;
        int left = 0, right = 0;
    };
    std::vector<Menu> s_menus;
    std::map<int, uint32_t> s_menuHandles;
    int s_hilited;
    std::map<uint32_t, uint32_t> s_palettes;
    std::string s_param[4];
    constexpr int kBar = 20;

    // window record fields
    constexpr uint32_t kKind = 108, kVisible = 110, kHilited = 111, kGoAway = 112, kStruc = 114, kCont = 118, kUpdate = 122, kProc = 126,
                       kTitle = 134, kControls = 140, kNext = 144, kRef = 152, kItems = 156, kEditItem = 164, kDefault = 168;
} // namespace

struct PortKeeper { // the current port and its text style put back
    uint32_t port = CurrentPort();
    ~PortKeeper() { SetCurrentPort(port); }
};
struct ClipKeeper {
    Region *was = g_clipOverride;
    explicit ClipKeeper(Region *r) { g_clipOverride = r; }
    ~ClipKeeper() { g_clipOverride = was; }
};
static void PlainPort(int font = 0, int size = 12) {
    const uint32_t p = CurrentPort();
    SetForeBack(0, 0xFFFFFF);
    w16(p + 52, 1), w16(p + 54, 1), w16(p + 56, 8);
    SetTextStyle(font, size, 0, 1);
}

// --- windows ---

static Region ScreenRegion() {
    return RectRegion({kBar, 0, ScreenRect().bottom, ScreenRect().right});
}
static bool Visible(uint32_t w) { return r8(w + kVisible); }
static int ProcOf(uint32_t w) { return static_cast<int>(r32(w + kProc)); }
static Rect ContentRect(uint32_t w) { // on the screen
    const Rect r = rrect(w + 16);
    int x = r.left, y = r.top;
    LocalToGlobal(w, x, y);
    return {y, x, y + r.H(), x + r.W()};
}
static Rect StructureRect(uint32_t w) {
    const Rect c = ContentRect(w);
    switch (ProcOf(w)) {
    case 1: return c.Inset(-8, -8);
    case 2: return c.Inset(-1, -1);
    case 3: return {c.top - 1, c.left - 1, c.bottom + 3, c.right + 3};
    default: return {c.top - 19, c.left - 1, c.bottom + 2, c.right + 2};
    }
}
static void LinkWindows() {
    for (size_t i = 0; i < s_windows.size(); i++) {
        w32(s_windows[i] + kNext, i + 1 < s_windows.size() ? s_windows[i + 1] : 0);
    }
    w32(0x9D6, s_windows.empty() ? 0 : s_windows[0]);
}
static void AddUpdate(uint32_t w, const Region &global) {
    Region r = RegionOp(global, RectRegion(ContentRect(w)), 0);
    WriteRegion(r32(w + kUpdate), RegionOp(ReadRegion(r32(w + kUpdate)), r, 1));
}
static void DrawFrameOf(uint32_t w) {
    if (!Visible(w)) return;
    PortKeeper port;
    SetCurrentPort(ScreenPort());
    PlainPort();
    Region clip = ScreenRegion();
    for (uint32_t other : s_windows) {
        if (other == w) break;
        if (Visible(other)) clip = RegionOp(clip, RectRegion(StructureRect(other)), 2);
    }
    clip = RegionOp(clip, RectRegion(ContentRect(w)), 2);
    ClipKeeper keep(&clip);
    const Rect s = StructureRect(w), c = ContentRect(w);
    DrawFill(s, kWhitePattern, 0);
    switch (ProcOf(w)) {
    case 1:
        DrawFrame(s);
        w16(ScreenPort() + 52, 2), w16(ScreenPort() + 54, 2);
        DrawFrame(s.Inset(3, 3));
        break;
    case 2: DrawFrame(s); break;
    case 3:
        DrawFrame({s.top, s.left, s.bottom - 2, s.right - 2});
        DrawFill({s.bottom - 2, s.left + 2, s.bottom, s.right}, kBlackPattern, 0);
        DrawFill({s.top + 2, s.right - 2, s.bottom, s.right}, kBlackPattern, 0);
        break;
    default: {
        const Rect f{s.top, s.left, s.bottom - 1, s.right - 1};
        DrawFrame(f);
        DrawFill({c.top - 1, f.left, c.top, f.right}, kBlackPattern, 0);
        DrawFill({s.bottom - 1, s.left + 1, s.bottom, s.right}, kBlackPattern, 0);
        DrawFill({s.top + 1, s.right - 1, s.bottom, s.right}, kBlackPattern, 0);
        const bool front = r8(w + kHilited);
        if (front) {
            for (int y = f.top + 4; y < f.top + 16; y += 2) DrawFill({y, f.left + 2, y + 1, f.right - 2}, kBlackPattern, 0);
            if (r8(w + kGoAway)) {
                const Rect box{f.top + 4, f.left + 9, f.top + 15, f.left + 20};
                DrawFill(box.Inset(-1, 0), kWhitePattern, 0);
                DrawFrame(box);
            }
        }
        const std::string title = r32(w + kTitle) ? rstr(deref(r32(w + kTitle))) : "";
        const int tw = TextWidthOf(title), x = (f.left + f.right - tw) / 2;
        if (tw) DrawFill({f.top + 1, x - 6, f.top + 18, x + tw + 6}, kWhitePattern, 0);
        DrawTextAt(title, x, f.top + 14);
    }
    }
}
// After any change of the windows: what each one shows, what has come into view. `dirty`: the part of the screen that changed
static void Rearrange(const Region &dirty) {
    Region left = ScreenRegion();
    LinkWindows();
    const uint32_t front = [] { for (uint32_t w : s_windows) if (Visible(w)) return w; return 0u; }();
    for (uint32_t w : s_windows) {
        w8(w + kHilited, w == front);
        const Rect content = ContentRect(w), structure = StructureRect(w);
        WriteRegion(r32(w + kCont), RectRegion(content));
        WriteRegion(r32(w + kStruc), RectRegion(structure));
        Region vis;
        if (Visible(w)) {
            vis = RegionOp(left, RectRegion(content), 0);
            left = RegionOp(left, RectRegion(structure), 2);
            const Region fresh = RegionOp(vis, dirty, 0);
            if (!fresh.box.Empty()) {
                PortKeeper port; // (erased with the window's own background; then it is told)
                SetCurrentPort(w);
                Region clip = fresh;
                const Rect p = rrect(w + 16);
                clip.box = clip.box.Offset(p.left - content.left, p.top - content.top);
                ClipKeeper keep(&clip);
                DrawFill(p, kWhitePattern, 0);
                AddUpdate(w, fresh);
            }
        }
        Region local = vis;
        const Rect p = rrect(w + 16);
        local.box = local.box.Offset(p.left - content.left, p.top - content.top);
        if (vis.box.Empty()) local = {};
        WriteRegion(r32(w + 24), local);
    }
    Region bare = RegionOp(left, dirty, 0);
    if (!bare.box.Empty()) {
        PortKeeper port;
        SetCurrentPort(ScreenPort());
        PlainPort();
        ClipKeeper keep(&bare);
        DrawFill(bare.box, kGrayPattern, 0);
    }
    for (auto it = s_windows.rbegin(); it != s_windows.rend(); ++it) DrawFrameOf(*it);
    if (front && s_active != front) { // (its colours come with it)
        InstallPalette(s_palettes[front]);
    }
}
static uint32_t MakeWindow(uint32_t storage, const Rect &bounds, const std::string &title, bool visible, int proc, uint32_t behind, bool goAway,
                           uint32_t ref, bool color, uint32_t size = 156) {
    const uint32_t w = storage ? storage & 0xFFFFFF : NewPtr(size);
    PortKeeper port;
    OpenPortAt(w, color);
    memset(g_mem + w + 108, 0, size - 108);
    const Rect local = {0, 0, bounds.H(), bounds.W()};
    wrect(w + 16, local);
    const Rect screen = ScreenRect().Offset(-bounds.left, -bounds.top);
    if (color) wrect(deref(r32(w + 2)) + 6, screen);
    else wrect(w + 8, screen);
    w16(w + kKind, 8), w8(w + kGoAway, goAway), w32(w + kProc, static_cast<uint32_t>(proc)), w32(w + kRef, ref);
    for (uint32_t f : {kStruc, kCont, kUpdate}) {
        const uint32_t h = NewHandle(10);
        w32(w + f, h);
        WriteRegion(h, {});
    }
    std::vector<uint8_t> text(title.size() + 1);
    text[0] = static_cast<uint8_t>(title.size());
    memcpy(text.data() + 1, title.data(), title.size());
    w32(w + kTitle, HandleOf(text.data(), text.size()));
    w8(w + kVisible, visible);
    if (behind == 0xFFFFFFFF) s_windows.insert(s_windows.begin(), w);
    else s_windows.push_back(w);
    Rearrange(visible ? RectRegion(StructureRect(w)) : Region{});
    return w;
}
static void ShowWindow(uint32_t w, bool show) {
    if (Visible(w) == show) return;
    const Region area = RectRegion(StructureRect(w));
    w8(w + kVisible, show);
    if (!show) WriteRegion(r32(w + kUpdate), {});
    Rearrange(area);
}
static void DisposeWindow(uint32_t w) {
    auto it = std::find(s_windows.begin(), s_windows.end(), w);
    if (it == s_windows.end()) return;
    const Region area = Visible(w) ? RectRegion(StructureRect(w)) : Region{};
    s_windows.erase(it);
    if (s_active == w) s_active = 0;
    Rearrange(area);
    if (CurrentPort() == w) SetCurrentPort(ScreenPort());
    DisposePtr(w);
}
static void SelectWindow(uint32_t w) {
    auto it = std::find(s_windows.begin(), s_windows.end(), w);
    if (it == s_windows.end() || it == s_windows.begin()) return;
    // (only what the others covered of it is new)
    Region covered;
    for (auto o = s_windows.begin(); o != it; ++o) {
        if (Visible(*o)) covered = RegionOp(covered, RectRegion(StructureRect(*o)), 1);
    }
    s_windows.erase(it);
    s_windows.insert(s_windows.begin(), w);
    Rearrange(RegionOp(covered, RectRegion(StructureRect(w)), 0));
}
static uint32_t FrontWindow() {
    for (uint32_t w : s_windows) if (Visible(w)) return w;
    return 0;
}

// --- events ---

void PostEvent(int what, uint32_t message) {
    if (s_events.size() > 64) s_events.pop_front();
    s_events.push_back({what, message, g_ticks, g_mouseX, g_mouseY, static_cast<uint16_t>(g_modifiers | (g_mouseDown ? 0 : 0x80))});
}
void KeyEvent(uint8_t code, uint8_t ascii, bool down) {
    uint8_t &bits = g_mem[0x174 + (code >> 3)]; // KeyMap
    const uint8_t bit = static_cast<uint8_t>(1 << (code & 7));
    const bool was = bits & bit;
    bits = static_cast<uint8_t>(down ? bits | bit : bits & ~bit);
    PostEvent(down ? (was ? 5 : 3) : 4, static_cast<uint32_t>((code << 8) | ascii));
}
void MouseEvent(int x, int y, int button) {
    g_mouseX = x, g_mouseY = y;
    w16(0x828, static_cast<uint32_t>(y)), w16(0x82A, static_cast<uint32_t>(x));
    w16(0x82C, static_cast<uint32_t>(y)), w16(0x82E, static_cast<uint32_t>(x));
    if (button >= 0) {
        g_mouseDown = button;
        w8(0x172, button ? 0 : 0x80);
        PostEvent(button ? 1 : 2, 0);
    }
}
static bool TakeEvent(uint32_t mask, Event &out, bool windows, bool remove = true, uint32_t only = 0) { // `only`: updates of that window alone
    if (windows && (mask & 0x100)) {
        const uint32_t front = FrontWindow();
        if (front != s_active) {
            const bool off = s_active != 0;
            out = {8, off ? s_active : front, g_ticks, g_mouseX, g_mouseY, static_cast<uint16_t>(g_modifiers | (off ? 0 : 1))};
            s_active = off ? 0 : front;
            return true;
        }
    }
    const uint32_t system = r16(0x144);
    for (size_t i = 0; i < s_events.size(); i++) {
        if (s_events[i].what == 4 && !(system & 0x10)) { // (key-ups are not kept unless asked for)
            s_events.erase(s_events.begin() + static_cast<long>(i--));
            continue;
        }
        if (mask & (1u << s_events[i].what)) {
            out = s_events[i];
            if (remove) s_events.erase(s_events.begin() + static_cast<long>(i));
            return true;
        }
    }
    if (windows && (mask & 0x40)) {
        for (uint32_t w : s_windows) {
            if (Visible(w) && (!only || w == only) && !ReadRegion(r32(w + kUpdate)).box.Empty()) {
                out = {6, w, g_ticks, g_mouseX, g_mouseY, g_modifiers};
                return true;
            }
        }
    }
    out = {0, 0, g_ticks, g_mouseX, g_mouseY, static_cast<uint16_t>(g_modifiers | (g_mouseDown ? 0 : 0x80))};
    return false;
}
static void WriteEvent(uint32_t p, const Event &e) {
    w16(p, static_cast<uint32_t>(e.what)), w32(p + 2, e.message), w32(p + 6, e.when);
    w16(p + 10, static_cast<uint32_t>(e.y)), w16(p + 12, static_cast<uint32_t>(e.x)), w16(p + 14, e.modifiers);
}

// For the port: what the player is looking at
Front FrontKind() {
    const uint32_t w = FrontWindow();
    if (!w) return Front::Other;
    if (rs16(w + kKind) == 2) return r16(w + kEditItem) != 0xFFFF ? Front::TextDialog : Front::Dialog;
    return r32(w + kControls) ? Front::Buttons : Front::Other;
}

// --- menus ---

struct Item {
    std::string text;
    uint8_t icon = 0, key = 0, mark = 0, style = 0;
};
static std::pair<std::string, std::vector<Item>> ReadMenu(uint32_t h) {
    std::vector<Item> items;
    uint32_t p = deref(h) + 14;
    const std::string title = rstr(p);
    p += 1 + static_cast<uint32_t>(title.size());
    while (r8(p) && items.size() < 64) {
        Item i;
        i.text = rstr(p);
        p += 1 + static_cast<uint32_t>(i.text.size());
        i.icon = static_cast<uint8_t>(r8(p)), i.key = static_cast<uint8_t>(r8(p + 1)), i.mark = static_cast<uint8_t>(r8(p + 2)),
        i.style = static_cast<uint8_t>(r8(p + 3));
        p += 4;
        items.push_back(i);
    }
    return {title, items};
}
static void WriteMenu(uint32_t h, const std::string &title, const std::vector<Item> &items) {
    uint32_t size = 14 + 1 + static_cast<uint32_t>(title.size()) + 1;
    for (const Item &i : items) size += 5 + static_cast<uint32_t>(i.text.size());
    SetHandleSize(h, size);
    uint32_t p = deref(h) + 14;
    wstr(p, title);
    p += 1 + static_cast<uint32_t>(title.size());
    for (const Item &i : items) {
        wstr(p, i.text);
        p += 1 + static_cast<uint32_t>(i.text.size());
        w8(p, i.icon), w8(p + 1, i.key), w8(p + 2, i.mark), w8(p + 3, i.style);
        p += 4;
    }
    w8(p, 0);
}
static bool Enabled(uint32_t h, int item) { // 0: the menu
    const uint32_t flags = r32(deref(h) + 10);
    return (flags & 1) && (item == 0 || item > 31 || (flags >> item) & 1);
}
static std::vector<Item> ParseItems(const std::string &s, std::vector<bool> &enabled) {
    std::vector<Item> items(1);
    enabled.assign(1, true);
    for (size_t i = 0; i < s.size(); i++) {
        const char c = s[i];
        if (c == ';' || c == '\r') items.emplace_back(), enabled.push_back(true);
        else if (c == '(') enabled.back() = false;
        else if (c == '/' && i + 1 < s.size()) items.back().key = static_cast<uint8_t>(s[++i]);
        else if (c == '!' && i + 1 < s.size()) items.back().mark = static_cast<uint8_t>(s[++i]);
        else if (c == '^' && i + 1 < s.size()) items.back().icon = static_cast<uint8_t>(s[++i] - '0');
        else if (c == '<' && i + 1 < s.size()) i++;
        else items.back().text += c;
    }
    return items;
}
static void DrawMenuBar() {
    PortKeeper port;
    SetCurrentPort(ScreenPort());
    PlainPort();
    Region clip = RectRegion({0, 0, kBar, ScreenRect().right});
    ClipKeeper keep(&clip);
    DrawFill(clip.box, kWhitePattern, 0);
    DrawFill({kBar - 1, 0, kBar, clip.box.right}, kBlackPattern, 0);
    int x = 10;
    for (Menu &m : s_menus) {
        std::string title = ReadMenu(m.handle).first;
        const bool apple = title == "\x14";
        if (apple) title = TextWidthOf("\x14") > 4 ? "\x14" : "*";
        const int w = TextWidthOf(title);
        m.left = x - 4, m.right = x + w + 9;
        DrawTextAt(title, x + 3, 14);
        if (!Enabled(m.handle, 0)) DrawFill({1, m.left, kBar - 1, m.right}, kGrayPattern, 7);
        if (m.id == s_hilited) DrawInvert({0, m.left, kBar - 1, m.right});
        x = m.right + 4;
    }
}
struct Drop { // an open menu
    Rect box;
    std::vector<uint8_t> under;
    std::vector<Item> items;
    uint32_t handle;
};
constexpr int kItemH = 16;
static Drop OpenDrop(uint32_t handle, int x, int y) {
    Drop d;
    d.handle = handle;
    d.items = ReadMenu(handle).second;
    PortKeeper port;
    SetCurrentPort(ScreenPort());
    PlainPort();
    int w = 60;
    for (const Item &i : d.items) w = std::max(w, TextWidthOf(i.text) + 28 + (i.key > 32 ? 32 : 0));
    x = std::max(1, std::min(x, ScreenRect().right - w - 3));
    y = std::max(kBar - 1, std::min(y, ScreenRect().bottom - static_cast<int>(d.items.size()) * kItemH - 4));
    d.box = {y, x, y + static_cast<int>(d.items.size()) * kItemH + 3, x + w + 2};
    d.under = SaveScreen(d.box);
    return d;
}
static void DrawDrop(const Drop &d, int hot) {
    PortKeeper port;
    SetCurrentPort(ScreenPort());
    PlainPort();
    Region clip = RectRegion(ScreenRect());
    ClipKeeper keep(&clip);
    DrawFill(d.box, kWhitePattern, 0);
    DrawFrame({d.box.top, d.box.left, d.box.bottom - 1, d.box.right - 1});
    DrawFill({d.box.bottom - 1, d.box.left + 2, d.box.bottom, d.box.right}, kBlackPattern, 0);
    DrawFill({d.box.top + 2, d.box.right - 1, d.box.bottom, d.box.right}, kBlackPattern, 0);
    for (size_t n = 0; n < d.items.size(); n++) {
        const Item &i = d.items[n];
        const Rect r{d.box.top + 1 + static_cast<int>(n) * kItemH, d.box.left + 1, d.box.top + 1 + static_cast<int>(n + 1) * kItemH, d.box.right - 1};
        if (!i.text.empty() && i.text[0] == '-') {
            DrawFill({r.top + 8, r.left, r.top + 9, r.right}, kGrayPattern, 0);
            continue;
        }
        SetTextStyle(0, 12, i.style, 1);
        DrawTextAt(i.text, r.left + 14, r.top + 12);
        SetTextStyle(0, 12, 0, 1);
        if (i.key == 0x1B) { // (it has a menu of its own, whose id is in the mark's place)
            for (int k = 0; k < 6; k++) DrawFill({r.top + 3 + k, r.right - 14 + k, r.top + 14 - k, r.right - 13 + k}, kBlackPattern, 0);
        } else if (i.mark) DrawTextAt(std::string(1, static_cast<char>(i.mark)), r.left + 2, r.top + 12);
        if (i.key > 32) DrawTextAt(std::string("\x11") + static_cast<char>(i.key), r.right - 28, r.top + 12);
        if (!Enabled(d.handle, static_cast<int>(n) + 1)) DrawFill(r, kGrayPattern, 7);
        else if (static_cast<int>(n) + 1 == hot) DrawInvert(r);
    }
}
static int DropItemAt(const Drop &d, int x, int y) {
    if (!d.box.Has(x, y)) return 0;
    const int n = (y - d.box.top - 1) / kItemH + 1;
    return n >= 1 && n <= static_cast<int>(d.items.size()) && Enabled(d.handle, n) && d.items[static_cast<size_t>(n) - 1].text.substr(0, 1) != "-" ? n : 0;
}
// Follows the mouse through the menu bar's menus, or one pop-up. Held down and let go on an item, as the Mac had it, or
// a click to open and another to choose (easier on a touch screen).
// `parent`: the menu this one belongs to; back on it, kBackToParent
constexpr uint32_t kBackToParent = 0xFFFFFFFF;
static uint32_t TrackMenus(uint32_t popup, int px, int py, int startItem, const Drop *parent = nullptr, int parentItem = 0) {
    int open = -1, hot = 0;
    Drop drop;
    uint32_t handle = popup;
    int id = popup ? static_cast<int16_t>(r16(deref(popup))) : 0;
    if (popup) {
        drop = OpenDrop(popup, px, py - (startItem > 0 ? (startItem - 1) * kItemH : 0));
        DrawDrop(drop, 0);
        open = 0;
    }
    bool sticky = !g_mouseDown, wasDown = g_mouseDown;
    int waited = 0;
    const uint32_t start = g_ticks;
    uint32_t result = 0;
    for (;;) {
        if (!popup && g_mouseY < kBar) {
            int over = -1;
            for (size_t i = 0; i < s_menus.size(); i++) if (g_mouseX >= s_menus[i].left && g_mouseX < s_menus[i].right) over = static_cast<int>(i);
            if (over >= 0 && over != open) {
                waited = 0;
                if (open >= 0) RestoreScreen(drop.box, drop.under);
                open = over, hot = 0;
                handle = s_menus[static_cast<size_t>(over)].handle, id = s_menus[static_cast<size_t>(over)].id;
                s_hilited = id;
                DrawMenuBar();
                drop = OpenDrop(handle, s_menus[static_cast<size_t>(over)].left, kBar - 1);
                DrawDrop(drop, 0);
            }
        }
        const int now = open >= 0 ? DropItemAt(drop, g_mouseX, g_mouseY) : 0;
        if (now != hot) DrawDrop(drop, hot = now), waited = 0;
        if (parent && !now && parent->box.Has(g_mouseX, g_mouseY) && DropItemAt(*parent, g_mouseX, g_mouseY) != parentItem) {
            result = kBackToParent;
            break;
        }
        const Item *item = hot ? &drop.items[static_cast<size_t>(hot) - 1] : nullptr;
        if (item && item->key == 0x1B && (++waited == 10 || (wasDown && !g_mouseDown))) {
            const uint32_t sub = s_menuHandles.count(item->mark) ? s_menuHandles[item->mark] : 0;
            waited = 10;
            const uint32_t chosen = sub ? TrackMenus(sub, drop.box.right - 4, drop.box.top + (hot - 1) * kItemH, 0, &drop, hot) : kBackToParent;
            if (chosen != kBackToParent) {
                result = chosen, hot = 0;
                break;
            }
            sticky = !g_mouseDown, wasDown = g_mouseDown;
            continue;
        }
        if (wasDown && !g_mouseDown) {
            if (!hot && !sticky && g_ticks - start < 25) sticky = true;
            else break;
        }
        if (sticky && !wasDown && g_mouseDown && !hot && !(g_mouseY < kBar && !popup) && !drop.box.Has(g_mouseX, g_mouseY)) break;
        wasDown = g_mouseDown;
        WaitTick();
    }
    if (hot && !result) result = (static_cast<uint32_t>(id & 0xFFFF) << 16) | static_cast<uint32_t>(hot);
    if (open >= 0) RestoreScreen(drop.box, drop.under);
    if (!result && !parent) s_hilited = 0;
    if (!popup) DrawMenuBar();
    std::erase_if(s_events, [](const Event &e) { return e.what == 1 || e.what == 2; });
    return result;
}

// --- controls ---

// record: nextControl 0, owner 4, rect 8, visible 16, hilite 17, value 18, min 20, max 22, refCon 36, title 40; the kind in defProc 24
static void DrawControl(uint32_t h) {
    const uint32_t p = deref(h);
    if (!r8(p + 16)) return;
    PortKeeper port;
    const uint32_t w = r32(p + 4);
    SetCurrentPort(w);
    const std::vector<uint8_t> was(g_mem + w + 36, g_mem + w + 104);
    PlainPort();
    const Rect r = rrect(p + 8);
    const std::string title = rstr(p + 40);
    const int kind = static_cast<int>(r32(p + 24)) & 7, hilite = static_cast<int>(r8(p + 17));
    int a, d, l;
    FontMetricsOf(a, d, l);
    const int base = r.top + (r.H() + a - d) / 2;
    uint8_t pen[8];
    memcpy(pen, kBlackPattern, 8);
    const uint32_t state = NewPtr(18); // (the pen's pattern is the port's: made black)
    memcpy(g_mem + state, g_mem + w + 48, 10), memcpy(g_mem + state + 10, pen, 8);
    Push32(state);
    QuickDrawTrap(g_cpu, 0xA899);
    DisposePtr(state);
    if (kind == 0) {
        for (int i = 0; i < 4; i++) { // (the corners show what is behind)
            const int in = i == 0 ? 3 : i == 1 ? 2 : 1;
            if (i < 3) DrawFill({r.top + i, r.left + in, r.top + i + 1, r.right - in}, kWhitePattern, 0), DrawFill({r.bottom - 1 - i, r.left + in, r.bottom - i, r.right - in}, kWhitePattern, 0);
        }
        DrawFill({r.top + 3, r.left, r.bottom - 3, r.right}, kWhitePattern, 0);
        DrawRound(r, 10, 10, false);
        DrawTextAt(title, r.left + (r.W() - TextWidthOf(title)) / 2, base);
        if (hilite == 255) DrawFill(r.Inset(1, 1), kGrayPattern, 7);
        else if (hilite) DrawFill(r.Inset(1, 1), kBlackPattern, 2);
    } else {
        const Rect box{r.top + (r.H() - 12) / 2, r.left + 2, r.top + (r.H() - 12) / 2 + 12, r.left + 14};
        DrawFill(r, kWhitePattern, 0);
        if (kind == 1) {
            DrawFrame(box);
            if (hilite == 1) DrawFrame(box.Inset(1, 1));
            if (r16(p + 18)) {
                for (int i = 1; i < 11; i++) DrawFill({box.top + i, box.left + i, box.top + i + 1, box.left + i + 1}, kBlackPattern, 0),
                                             DrawFill({box.top + i, box.right - 1 - i, box.top + i + 1, box.right - i}, kBlackPattern, 0);
            }
        } else {
            DrawRound(box, 12, 12, false);
            if (hilite == 1) DrawRound(box.Inset(1, 1), 10, 10, false);
            if (r16(p + 18)) DrawRound(box.Inset(3, 3), 6, 6, true);
        }
        DrawTextAt(title, r.left + 18, base);
        if (hilite == 255) DrawFill(r, kGrayPattern, 7);
    }
    memcpy(g_mem + w + 36, was.data(), was.size());
}
static uint32_t NewControl(uint32_t window, const Rect &r, const std::string &title, bool visible, int value, int min, int max, int proc, uint32_t ref) {
    const uint32_t h = NewHandle(296), p = deref(h);
    w32(p, r32(window + kControls)), w32(p + 4, window), wrect(p + 8, r), w8(p + 16, visible ? 255 : 0);
    w16(p + 18, static_cast<uint32_t>(value)), w16(p + 20, static_cast<uint32_t>(min)), w16(p + 22, static_cast<uint32_t>(max));
    w32(p + 24, static_cast<uint32_t>(proc)), w32(p + 36, ref);
    wstr(p + 40, title);
    w32(window + kControls, h);
    if (visible) DrawControl(h);
    return h;
}
static uint32_t ControlAt(uint32_t window, int x, int y) {
    for (uint32_t h = r32(window + kControls); h; h = r32(deref(h))) {
        const uint32_t p = deref(h);
        if (r8(p + 16) && r8(p + 17) < 254 && rrect(p + 8).Has(x, y)) return h;
    }
    return 0;
}
static void ToLocal(uint32_t w, int &x, int &y) {
    int ox = 0, oy = 0;
    LocalToGlobal(w, ox, oy);
    x -= ox, y -= oy;
}
static bool TrackControl(uint32_t h) {
    bool in = false;
    for (;;) {
        int x = g_mouseX, y = g_mouseY;
        ToLocal(r32(deref(h) + 4), x, y);
        const bool now = rrect(deref(h) + 8).Has(x, y);
        if (now != in) {
            in = now;
            w8(deref(h) + 17, in);
            DrawControl(h);
        }
        if (!g_mouseDown) break; // (after the look at the place: a quick tap is over before this starts)
        WaitTick();
    }
    if (in) w8(deref(h) + 17, 0), DrawControl(h);
    std::erase_if(s_events, [](const Event &e) { return e.what == 2; });
    return in;
}

// --- dialogs ---

struct DItem {
    uint32_t at; // of the item in the list: handle 0, rect 4, type 12, length 13, data 14
    int type;
    Rect rect;
};
static std::vector<DItem> Items(uint32_t dialog) {
    std::vector<DItem> out;
    uint32_t p = deref(r32(dialog + kItems));
    const int n = rs16(p) + 1;
    p += 2;
    for (int i = 0; i < n; i++) {
        out.push_back({p, static_cast<int>(r8(p + 12)), rrect(p + 4)});
        p += 14 + ((r8(p + 13) + 1) & ~1u);
    }
    return out;
}
static std::string Substitute(const std::string &s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '^' && i + 1 < s.size() && s[i + 1] >= '0' && s[i + 1] <= '3') out += s_param[s[++i] - '0'];
        else out += s[i];
    }
    return out;
}
static std::string HandleText(uint32_t h) {
    const auto d = HandleData(h);
    return std::string(d.begin(), d.end());
}
static void DrawItem(uint32_t dialog, const DItem &i, int number) {
    const int type = i.type & 0x7F;
    const uint32_t h = r32(i.at);
    PortKeeper port;
    SetCurrentPort(dialog);
    if (type == 0) { // the program's own
        if (h) {
            Push32(dialog), Push16(static_cast<uint32_t>(number));
            CallGuest(h);
        }
    } else if (type == 8 || type == 16) {
        const TextStyle was = GetTextStyle();
        PlainPort();
        if (type == 16) DrawFill(i.rect.Inset(-3, -3), kWhitePattern, 0), DrawFrame(i.rect.Inset(-3, -3));
        std::string s = type == 8 ? Substitute(HandleText(h)) : HandleText(h);
        const bool caret = type == 16 && static_cast<int>(r16(dialog + kEditItem)) + 1 == number;
        DrawTextBox(s + (caret ? "|" : ""), i.rect, 0, true);
        SetTextStyle(was.font, was.size, was.face, was.mode);
    } else if (type == 64) {
        DrawPicture(h, i.rect);
    } else if (type == 32) {
        if (const Resource *r = nullptr; h && !r) {
            const uint32_t p = deref(h);
            for (int y = 0; y < 32; y++)
                for (int x = 0; x < 32; x++)
                    if ((r8(p + static_cast<uint32_t>(y * 4 + x / 8)) >> (7 - x % 8)) & 1)
                        DrawFill({i.rect.top + y, i.rect.left + x, i.rect.top + y + 1, i.rect.left + x + 1}, kBlackPattern, 0);
        }
    }
}
static void DrawDialog(uint32_t d) {
    for (uint32_t h = r32(d + kControls); h; h = r32(deref(h))) DrawControl(h);
    const auto items = Items(d);
    for (size_t i = 0; i < items.size(); i++) DrawItem(d, items[i], static_cast<int>(i) + 1);
}
static uint32_t NewDialog(uint32_t storage, const Rect &bounds, const std::string &title, bool visible, int proc, uint32_t behind, bool goAway,
                          uint32_t ref, uint32_t items, bool color) {
    const uint32_t d = MakeWindow(storage, bounds, title, false, proc, behind, goAway, ref, color, 170);
    w16(d + kKind, 2);
    w32(d + kItems, items);
    w16(d + kEditItem, 0xFFFF), w16(d + kDefault, 1);
    const auto list = Items(d);
    for (size_t n = 0; n < list.size(); n++) {
        const DItem &i = list[n];
        const int type = i.type & 0x7F;
        const std::string text(reinterpret_cast<const char *>(g_mem + i.at + 14), r8(i.at + 13));
        if (type >= 4 && type <= 6) {
            w32(i.at, NewControl(d, i.rect, text, true, 0, 0, 1, type - 4, 0));
        } else if (type == 7) {
            const Resource *c = FindResource(OSType("CNTL"), static_cast<int16_t>(r16(i.at + 14)));
            w32(i.at, NewControl(d, i.rect, c && c->data.size() > 22 ? std::string(c->data.begin() + 23, c->data.end()) : "", true, 0, 0, 1, 0, 0));
        } else if (type == 8 || type == 16) {
            w32(i.at, HandleOf(text.data(), text.size()));
            if (type == 16 && r16(d + kEditItem) == 0xFFFF) w16(d + kEditItem, static_cast<uint32_t>(n));
        } else if (type == 64) {
            w32(i.at, LoadResource(OSType("PICT"), static_cast<int16_t>(r16(i.at + 14))));
        } else if (type == 32) {
            w32(i.at, LoadResource(OSType("ICON"), static_cast<int16_t>(r16(i.at + 14))));
        } else {
            w32(i.at, 0);
        }
    }
    g_resError = 0;
    if (visible) ShowWindow(d, true);
    return d;
}
static uint32_t GetNewDialog(int id, uint32_t storage, uint32_t behind) {
    const uint32_t h = LoadResource(OSType("DLOG"), id);
    if (!h) return 0;
    const uint32_t p = deref(h);
    const uint32_t items = LoadResource(OSType("DITL"), static_cast<int16_t>(r16(p + 18)));
    if (!items) return 0;
    const auto copy = HandleData(items);
    return NewDialog(storage, rrect(p), rstr(p + 20), r8(p + 10), rs16(p + 8), behind, r8(p + 12), r32(p + 14), HandleOf(copy.data(), copy.size()),
                     g_config.color);
}
static uint32_t DefaultButton(uint32_t d) {
    const auto items = Items(d);
    const size_t n = r16(d + kDefault);
    return n >= 1 && n <= items.size() && (items[n - 1].type & 0x7F) == 4 ? r32(items[n - 1].at) : 0;
}
static void SetItemText(uint32_t d, size_t n, const std::string &s) {
    const auto items = Items(d);
    if (n >= items.size()) return;
    const uint32_t h = r32(items[n].at);
    SetHandleSize(h, static_cast<uint32_t>(s.size()));
    memcpy(g_mem + deref(h), s.data(), s.size());
    if (Visible(d)) DrawItem(d, items[n], static_cast<int>(n) + 1);
}
// What an event does in a dialog: the item hit, or 0
static int DialogEvent(uint32_t d, const Event &e) {
    const auto items = Items(d);
    if (e.what == 6 && e.message == d) {
        WriteRegion(r32(d + kUpdate), {});
        DrawDialog(d);
    } else if (e.what == 1) {
        int x = e.x, y = e.y;
        ToLocal(d, x, y);
        for (size_t n = 0; n < items.size(); n++) {
            const int type = items[n].type & 0x7F;
            if (!items[n].rect.Has(x, y)) continue;
            if (type >= 4 && type <= 7) {
                if (r8(deref(r32(items[n].at)) + 17) == 255 || !TrackControl(r32(items[n].at))) return 0;
            } else if (type == 16) {
                w16(d + kEditItem, static_cast<uint32_t>(n));
            }
            if (!(items[n].type & 0x80)) return static_cast<int>(n) + 1;
            if (type != 0) return 0;
        }
    } else if (e.what == 3 || e.what == 5) {
        const size_t n = r16(d + kEditItem);
        const uint8_t ch = static_cast<uint8_t>(e.message);
        if (n < items.size() && (ch >= 32 || ch == 8) && !(e.modifiers & 0x100)) {
            std::string s = HandleText(r32(items[n].at));
            if (r16(d + 166)) s.clear(), w16(d + 166, 0); // (it was all selected)
            else if (ch == 8 && !s.empty()) s.pop_back();
            if (ch >= 32) s += static_cast<char>(ch);
            SetItemText(d, n, s);
            return items[n].type & 0x80 ? 0 : static_cast<int>(n) + 1;
        }
    }
    return 0;
}
static int ModalDialog(uint32_t filter) {
    const uint32_t d = FrontWindow();
    if (!d || rs16(d + kKind) != 2) return 1;
    const uint32_t scratch = NewPtr(24);
    PortKeeper port;
    SetCurrentPort(d);
    int hit = 0;
    while (!hit) {
        Event e;
        TakeEvent(0xFFFF, e, true, true, d); // (the other windows' updates wait until it is gone)
        if (filter) {
            WriteEvent(scratch, e);
            w16(scratch + 16, 0);
            Push16(0);
            Push32(d), Push32(scratch), Push32(scratch + 16);
            CallGuest(filter);
            if (Pop16() >> 8) {
                hit = rs16(scratch + 16);
                break;
            }
            e.what = static_cast<int>(r16(scratch)), e.message = r32(scratch + 2); // (it may have changed it)
        }
        if ((e.what == 3) && ((e.message & 0xFF) == 13 || (e.message & 0xFF) == 3)) {
            if (!filter || DefaultButton(d)) {
                if (const uint32_t b = DefaultButton(d)) {
                    w8(deref(b) + 17, 1), DrawControl(b);
                    for (int i = 0; i < 6; i++) WaitTick();
                    w8(deref(b) + 17, 0), DrawControl(b);
                }
                hit = static_cast<int>(r16(d + kDefault));
                break;
            }
        }
        hit = DialogEvent(d, e);
        if (!e.what) WaitTick();
    }
    DisposePtr(scratch);
    return hit;
}
static int Alert(int id, uint32_t filter) {
    const uint32_t h = LoadResource(OSType("ALRT"), id);
    if (!h) return -1;
    const uint32_t p = deref(h), items = LoadResource(OSType("DITL"), static_cast<int16_t>(r16(p + 8)));
    if (!items) return -1;
    const auto copy = HandleData(items);
    const uint32_t d = NewDialog(0, rrect(p), "", true, 1, 0xFFFFFFFF, false, 0, HandleOf(copy.data(), copy.size()), g_config.color);
    if (r16(p + 10) & 8) w16(d + kDefault, 2);
    int hit = 0;
    while (!hit) {
        hit = ModalDialog(filter);
        const auto list = Items(d);
        if (hit >= 1 && hit <= static_cast<int>(list.size()) && (list[static_cast<size_t>(hit) - 1].type & 0x7F) != 4) hit = 0;
    }
    DisposeWindow(d);
    return hit;
}

void ToolboxInit() {
    s_events.clear(), s_windows.clear(), s_palettes.clear(), s_menus.clear(), s_menuHandles.clear();
    s_active = 0, s_hilited = 0;
    for (std::string &s : s_param) s.clear();
}

bool WindowTrap(M68K &c, uint16_t t) {
    switch (t) {
    // --- events ---
    case 0xA970: case 0xA971: { // GetNextEvent, EventAvail
        const uint32_t p = Pop32(), mask = Pop16();
        Event e;
        const bool got = TakeEvent(mask, e, true, t == 0xA970);
        WriteEvent(p, e);
        w8(c.a[7], got), w8(c.a[7] + 1, 0);
        return true;
    }
    case 0xA972: { const uint32_t p = Pop32(); w16(p, static_cast<uint32_t>(g_mouseY)), w16(p + 2, static_cast<uint32_t>(g_mouseX)); return true; }
    case 0xA973: case 0xA974: w8(c.a[7], g_mouseDown); return true;
    case 0xA975: w32(c.a[7], g_ticks); c.cycles += 200; return true;
    case 0xA976: memcpy(g_mem + (Pop32() & 0xFFFFFF), g_mem + 0x174, 16); return true;
    case 0xA9B4: return true;                                                   // SystemTask
    case 0xA9B3: Pop32(), Pop32(); return true;                                 // SystemClick
    case 0xA9B6: Pop32(); w16(c.a[7], 0); return true;                          // OpenDeskAcc
    case 0xA9C2: Pop16(); w8(c.a[7], 0); return true;                           // SystemEdit
    // --- windows ---
    case 0xA912: ToolboxInit(); Rearrange(ScreenRegion()); DrawMenuBar(); return true;
    case 0xA913: case 0xAA45: { // NewWindow, NewCWindow
        const uint32_t ref = Pop32();
        const bool goAway = Pop16() >> 8;
        const uint32_t behind = Pop32();
        const int proc = static_cast<int16_t>(Pop16());
        const bool visible = Pop16() >> 8;
        const std::string title = rstr(Pop32());
        const Rect r = rrect(Pop32());
        const uint32_t w = MakeWindow(Pop32(), r, title, visible, proc, behind, goAway, ref, t == 0xAA45);
        w32(c.a[7], w);
        return true;
    }
    case 0xA914: case 0xA983: DisposeWindow(Pop32() & 0xFFFFFF); return true;
    case 0xA915: ShowWindow(Pop32() & 0xFFFFFF, true); return true;
    case 0xA916: ShowWindow(Pop32() & 0xFFFFFF, false); return true;
    case 0xA917: { const uint32_t w = Pop32(); w32(c.a[7], r32(w + kRef)); return true; }
    case 0xA918: { const uint32_t v = Pop32(), w = Pop32(); w32(w + kRef, v); return true; }
    case 0xA91F: SelectWindow(Pop32() & 0xFFFFFF); return true;
    case 0xA924: w32(c.a[7], FrontWindow()); return true;
    case 0xA922: { // BeginUpdate: drawing is kept to what needs it
        const uint32_t w = Pop32() & 0xFFFFFF;
        const Rect g = ContentRect(w), p = rrect(w + 16);
        Region u = ReadRegion(r32(w + kUpdate));
        u.box = u.box.Offset(p.left - g.left, p.top - g.top);
        WriteRegion(r32(w + 24), RegionOp(ReadRegion(r32(w + 24)), u, 0));
        WriteRegion(r32(w + kUpdate), {});
        return true;
    }
    case 0xA923: Pop32(); Rearrange({}); return true; // EndUpdate: all that shows again
    case 0xA928: { // InvalRect
        const uint32_t w = CurrentPort();
        const Rect r = rrect(Pop32()), p = rrect(w + 16), g = ContentRect(w);
        AddUpdate(w, RectRegion(r.Offset(g.left - p.left, g.top - p.top)));
        return true;
    }
    case 0xA92C: { // FindWindow
        const uint32_t out = Pop32(), pt = Pop32();
        const int x = static_cast<int16_t>(pt), y = static_cast<int16_t>(pt >> 16);
        int part = 0;
        w32(out, 0);
        if (y < kBar) part = 1;
        else {
            for (uint32_t w : s_windows) {
                if (Visible(w) && StructureRect(w).Has(x, y)) {
                    w32(out, w);
                    const Rect g = ContentRect(w);
                    part = g.Has(x, y) ? 3 : r8(w + kGoAway) && x < g.left + 22 && y < g.top ? 6 : 4;
                    break;
                }
            }
        }
        w16(c.a[7], static_cast<uint32_t>(part));
        return true;
    }
    case 0xA91E: { // TrackGoAway
        Pop32();
        const Rect g = ContentRect(Pop32() & 0xFFFFFF);
        while (g_mouseDown) WaitTick();
        w8(c.a[7], g_mouseY < g.top && g_mouseX < g.left + 22);
        return true;
    }
    case 0xA925: { // DragWindow
        Pop32();
        const uint32_t start = Pop32(), w = Pop32() & 0xFFFFFF;
        while (g_mouseDown) WaitTick();
        const int dx = g_mouseX - static_cast<int16_t>(start), dy = g_mouseY - static_cast<int16_t>(start >> 16);
        const Region was = RectRegion(StructureRect(w));
        const uint32_t b = r16(w + 6) & 0xC000 ? deref(r32(w + 2)) + 6 : w + 8;
        wrect(b, rrect(b).Offset(-dx, -dy));
        Rearrange(RegionOp(was, RectRegion(StructureRect(w)), 1));
        SelectWindow(w);
        return true;
    }
    // --- palettes: a port's is kept here (the game gives them to bare offscreen ports too) ---
    case 0xAA92: { const int id = static_cast<int16_t>(Pop16()); w32(c.a[7], LoadResource(OSType("pltt"), id)); return true; }
    case 0xAA95: { Pop16(); const uint32_t p = Pop32(), w = Pop32() & 0xFFFFFF; s_palettes[w] = p; return true; }
    case 0xAA94: { const uint32_t w = Pop32() & 0xFFFFFF; if (w == FrontWindow() || !FrontWindow()) InstallPalette(s_palettes[w]); return true; }
    // --- menus ---
    case 0xA930: case 0xA9CC: return true;
    case 0xA97B: Pop32(); return true;
    case 0xA9BF: { // GetRMenu
        const int id = static_cast<int16_t>(Pop16());
        const uint32_t h = LoadResource(OSType("MENU"), id);
        if (h) s_menuHandles[id] = h;
        w32(c.a[7], h);
        return true;
    }
    case 0xA931: { // NewMenu
        const std::string title = rstr(Pop32());
        const uint32_t id = Pop16(), h = NewHandle(20);
        w16(deref(h), id), w32(deref(h) + 10, 0xFFFFFFFF);
        WriteMenu(h, title, {});
        w32(c.a[7], h);
        return true;
    }
    case 0xA932: DisposeHandle(Pop32()); return true;
    case 0xA933: { // AppendMenu
        const std::string s = rstr(Pop32());
        const uint32_t h = Pop32();
        auto [title, items] = ReadMenu(h);
        std::vector<bool> enabled;
        const auto more = ParseItems(s, enabled);
        for (size_t i = 0; i < more.size(); i++) {
            items.push_back(more[i]);
            if (!enabled[i] && items.size() < 32) w32(deref(h) + 10, r32(deref(h) + 10) & ~(1u << items.size()));
        }
        WriteMenu(h, title, items);
        return true;
    }
    case 0xA94D: Pop32(), Pop32(); return true; // AddResMenu: no desk accessories
    case 0xA935: { // InsertMenu
        const int before = static_cast<int16_t>(Pop16());
        const uint32_t h = Pop32();
        const Menu m{static_cast<int16_t>(r16(deref(h))), h};
        if (before == -1) return true; // (a pop-up)
        auto it = std::find_if(s_menus.begin(), s_menus.end(), [&](const Menu &o) { return o.id == before; });
        s_menus.insert(it, m);
        return true;
    }
    case 0xA936: { const int id = static_cast<int16_t>(Pop16()); std::erase_if(s_menus, [&](const Menu &m) { return m.id == id; }); return true; }
    case 0xA937: DrawMenuBar(); return true;
    case 0xA938: s_hilited = static_cast<int16_t>(Pop16()); DrawMenuBar(); return true;
    case 0xA939: case 0xA93A: { // EnableItem, DisableItem
        const uint32_t item = Pop16(), h = Pop32();
        if (item < 32 && h) {
            const uint32_t p = deref(h) + 10, bit = 1u << item;
            w32(p, t == 0xA939 ? r32(p) | bit : r32(p) & ~bit);
        }
        return true;
    }
    case 0xA945: case 0xA947: case 0xA946: case 0xA84E: { // CheckItem, SetItem, GetItem, GetItemCmd
        const uint32_t v = t == 0xA945 ? Pop16() : Pop32();
        const uint32_t item = Pop16(), h = Pop32();
        if (!h) return true;
        auto [title, items] = ReadMenu(h);
        if (item < 1 || item > items.size()) return true;
        Item &i = items[item - 1];
        if (t == 0xA946) wstr(v, i.text);
        else if (t == 0xA84E) w16(v, i.key);
        else {
            if (t == 0xA945) i.mark = v >> 8 ? 0x12 : 0;
            else i.text = rstr(v);
            WriteMenu(h, title, items);
        }
        return true;
    }
    case 0xA93D: Pop32(); w32(c.a[7], TrackMenus(0, 0, 0, 0)); return true; // MenuSelect
    case 0xA80B: { // PopUpMenuSelect
        const int item = static_cast<int16_t>(Pop16()), left = static_cast<int16_t>(Pop16()), top = static_cast<int16_t>(Pop16());
        const uint32_t h = Pop32();
        const uint32_t result = TrackMenus(h, left, top, item);
        w32(c.a[7], result);
        return true;
    }
    case 0xA93E: { // MenuKey
        const int ch = toupper(static_cast<int>(Pop16() & 0xFF));
        uint32_t result = 0;
        for (const Menu &m : s_menus) {
            const auto items = ReadMenu(m.handle).second;
            for (size_t i = 0; i < items.size() && !result; i++) {
                if (items[i].key > 32 && toupper(items[i].key) == ch && Enabled(m.handle, static_cast<int>(i) + 1)) {
                    result = (static_cast<uint32_t>(m.id & 0xFFFF) << 16) | static_cast<uint32_t>(i + 1);
                    s_hilited = m.id;
                }
            }
        }
        if (result) DrawMenuBar();
        w32(c.a[7], result);
        return true;
    }
    // --- controls ---
    case 0xA9BE: { // GetNewControl
        const uint32_t w = Pop32() & 0xFFFFFF;
        const uint32_t h = LoadResource(OSType("CNTL"), static_cast<int16_t>(Pop16()));
        const uint32_t p = deref(h);
        w32(c.a[7], h ? NewControl(w, rrect(p), rstr(p + 22), r16(p + 10), rs16(p + 8), rs16(p + 14), rs16(p + 12), rs16(p + 16), r32(p + 18)) : 0);
        return true;
    }
    case 0xA957: case 0xA958: { // ShowControl, HideControl
        const uint32_t h = Pop32();
        const bool show = t == 0xA957, was = r8(deref(h) + 16);
        w8(deref(h) + 16, show ? 255 : 0);
        if (show) DrawControl(h);
        else if (was) { PortKeeper port; SetCurrentPort(r32(deref(h) + 4)); DrawFill(rrect(deref(h) + 8), kWhitePattern, 0); }
        return true;
    }
    case 0xA95B: { const uint32_t v = Pop32(), h = Pop32(); w32(deref(h) + 36, v); return true; }                   // SetCRefCon
    case 0xA95A: { const uint32_t h = Pop32(); w32(c.a[7], r32(deref(h) + 36)); return true; }                      // GetCRefCon
    case 0xA95D: { const uint32_t v = Pop16(), h = Pop32(); w8(deref(h) + 17, v), DrawControl(h); return true; }    // HiliteControl
    case 0xA963: { const uint32_t v = Pop16(), h = Pop32(); w16(deref(h) + 18, v), DrawControl(h); return true; }   // SetCtlValue
    case 0xA960: { const uint32_t h = Pop32(); w16(c.a[7], r16(deref(h) + 18)); return true; }                      // GetCtlValue
    case 0xA965: { const uint32_t v = Pop16(), h = Pop32(); w16(deref(h) + 22, v); return true; }                   // SetCtlMax
    case 0xA968: { Pop32(), Pop32(); const uint32_t h = Pop32(); w16(c.a[7], TrackControl(h) ? 10 : 0); return true; }
    case 0xA969: { const uint32_t w = Pop32(); for (uint32_t h = r32(w + kControls); h; h = r32(deref(h))) DrawControl(h); return true; }
    case 0xA96C: { // FindControl
        const uint32_t out = Pop32(), w = Pop32() & 0xFFFFFF, pt = Pop32();
        const uint32_t h = ControlAt(w, static_cast<int16_t>(pt), static_cast<int16_t>(pt >> 16));
        w32(out, h);
        w16(c.a[7], h ? 10 : 0);
        return true;
    }
    // --- dialogs ---
    case 0xA97C: { // GetNewDialog
        const uint32_t behind = Pop32(), storage = Pop32();
        const int id = static_cast<int16_t>(Pop16());
        w32(c.a[7], GetNewDialog(id, storage, behind));
        return true;
    }
    case 0xA981: DrawDialog(Pop32() & 0xFFFFFF); return true;
    case 0xA98B: for (int i = 3; i >= 0; i--) { const uint32_t p = Pop32(); s_param[i] = p ? rstr(p) : ""; } return true;
    case 0xA98D: { // GetDItem
        const uint32_t box = Pop32(), item = Pop32(), type = Pop32(), n = Pop16(), d = Pop32() & 0xFFFFFF;
        const auto items = Items(d);
        if (n >= 1 && n <= items.size()) {
            w32(item, r32(items[n - 1].at)), w16(type, static_cast<uint32_t>(items[n - 1].type)), wrect(box, items[n - 1].rect);
        }
        return true;
    }
    case 0xA98E: { // SetDItem
        const uint32_t box = Pop32(), item = Pop32(), type = Pop16(), n = Pop16(), d = Pop32() & 0xFFFFFF;
        const auto items = Items(d);
        if (n >= 1 && n <= items.size()) {
            const uint32_t at = items[n - 1].at;
            w32(at, item), w8(at + 12, type), wrect(at + 4, rrect(box));
        }
        return true;
    }
    case 0xA98F: { // SetIText
        const std::string s = rstr(Pop32());
        const uint32_t h = Pop32() & 0xFFFFFF;
        SetHandleSize(h, static_cast<uint32_t>(s.size()));
        memcpy(g_mem + deref(h), s.data(), s.size());
        for (uint32_t w : s_windows) {
            if (rs16(w + kKind) != 2 || !Visible(w)) continue;
            const auto items = Items(w);
            for (size_t i = 0; i < items.size(); i++) if (r32(items[i].at) == h) DrawItem(w, items[i], static_cast<int>(i) + 1);
        }
        return true;
    }
    case 0xA990: { const uint32_t p = Pop32(); wstr(p, HandleText(Pop32() & 0xFFFFFF)); return true; } // GetIText
    case 0xA97E: { // SelIText
        const uint32_t end = Pop16(), start = Pop16(), n = Pop16(), d = Pop32() & 0xFFFFFF;
        w16(d + kEditItem, n - 1);
        w16(d + 166, end > start);
        return true;
    }
    case 0xA991: { // ModalDialog
        const uint32_t hit = Pop32(), filter = Pop32();
        w16(hit, static_cast<uint32_t>(ModalDialog(filter)));
        return true;
    }
    case 0xA980: { // DialogSelect
        const uint32_t hit = Pop32(), which = Pop32(), p = Pop32();
        Event e{static_cast<int>(r16(p)), r32(p + 2), r32(p + 6), rs16(p + 12), rs16(p + 10), static_cast<uint16_t>(r16(p + 14))};
        const uint32_t d = e.what == 6 || e.what == 8 ? e.message & 0xFFFFFF : FrontWindow();
        const int n = d && rs16(d + kKind) == 2 ? DialogEvent(d, e) : 0;
        if (n) w32(which, d), w16(hit, static_cast<uint32_t>(n));
        w8(c.a[7], n != 0);
        return true;
    }
    case 0xA985: case 0xA986: case 0xA987: case 0xA988: { // Alert and its kinds
        const uint32_t filter = Pop32();
        const int id = static_cast<int16_t>(Pop16());
        w16(c.a[7], static_cast<uint32_t>(Alert(id, filter)));
        return true;
    }
    case 0xA9CE: { // TextBox
        const int just = static_cast<int16_t>(Pop16());
        const Rect r = rrect(Pop32());
        const uint32_t n = Pop32(), p = Pop32() & 0xFFFFFF;
        DrawTextBox(std::string(reinterpret_cast<const char *>(g_mem + p), n), r, just, true);
        return true;
    }
    case 0xA9FC: w32(c.a[7], 0); return true;
    case 0xA9FD: { const uint32_t off = Pop32(); Pop32(), Pop32(); w32(off, 0); w32(c.a[7], static_cast<uint32_t>(-102)); return true; }
    case 0xA9FE: Pop32(), Pop32(), Pop32(); w32(c.a[7], 0); return true;
    default: return false;
    }
}

} // namespace macrecomp

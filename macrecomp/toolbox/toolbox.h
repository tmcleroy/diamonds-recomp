// SPDX-License-Identifier: GPL-3.0-only
// The Mac Toolbox as native code: what the game's A-line traps do. One application at a time, one screen.
#pragma once

#include "../cpu/cpu.h"

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace macrecomp {

// --- guest memory ---
inline uint32_t r8(uint32_t a) { return g_mem[a & 0xFFFFFF]; }
inline uint32_t r16(uint32_t a) { return (r8(a) << 8) | r8(a + 1); }
inline int16_t rs16(uint32_t a) { return static_cast<int16_t>(r16(a)); }
inline uint32_t r32(uint32_t a) { return (r16(a) << 16) | r16(a + 2); }
inline void w8(uint32_t a, uint32_t v) { g_mem[a & 0xFFFFFF] = static_cast<uint8_t>(v); }
inline void w16(uint32_t a, uint32_t v) { w8(a, v >> 8), w8(a + 1, v); }
inline void w32(uint32_t a, uint32_t v) { w16(a, v >> 16), w16(a + 2, v); }
std::string rstr(uint32_t a);                                  // a Pascal string
void wstr(uint32_t a, const std::string &s, size_t limit = 255);

struct Rect {
    int top = 0, left = 0, bottom = 0, right = 0;
    bool Empty() const { return bottom <= top || right <= left; }
    int W() const { return right - left; }
    int H() const { return bottom - top; }
    bool Has(int x, int y) const { return x >= left && x < right && y >= top && y < bottom; }
    Rect Offset(int dx, int dy) const { return {top + dy, left + dx, bottom + dy, right + dx}; }
    Rect Inset(int dx, int dy) const { return {top + dy, left + dx, bottom - dy, right - dx}; }
};
Rect Intersect(const Rect &a, const Rect &b);
Rect Union(const Rect &a, const Rect &b);
Rect rrect(uint32_t a);
void wrect(uint32_t a, const Rect &r);

// --- the machine ---
struct Config {
    const std::vector<uint8_t> *image = nullptr; // the player's disk image (HFS), only read
    std::string app;       // the application's file name in it
    std::string saveDir;   // where its changed resources go
    bool color = true;     // a colour Mac, 640x480 at 256 colours; else a black-and-white one, 512x342
};
struct HostEvent {
    int what;              // mouseDown 1, mouseUp 2, keyDown 3, keyUp 4, autoKey 5
    uint32_t message;
};
struct Host {              // (the port's side)
    virtual ~Host() = default;
    virtual void Frame() = 0;                 // 1/60.15 s of the machine has gone by: show it, wait, read input
};
struct Quit {};

extern M68K g_cpu;
extern Host *g_host;
extern Config g_config;
extern uint32_t g_ticks;
extern bool g_trace;
extern bool g_quit;                // (the window was closed: the next tick throws Quit)

void Boot(const Config &config);   // throws std::string on an unusable image
void RunApplication();             // until it quits
void Tick();                       // (by the CPU loop) the next 1/60 s
void WaitTick();                   // lets the rest of this one go by
// The program's own routine called from the Toolbox: Pascal parameters already pushed
void CallGuest(uint32_t proc);
void Push16(uint32_t v);
void Push32(uint32_t v);
uint32_t Pop32();
uint32_t Pop16();

// input
void PostEvent(int what, uint32_t message);
extern int g_mouseX, g_mouseY;
extern bool g_mouseDown;
extern uint16_t g_modifiers;
void KeyEvent(uint8_t code, uint8_t ascii, bool down); // Mac key codes
void MouseEvent(int x, int y, int button);             // button: 1 down, 0 up, -1 moved

// screen
struct ScreenView {
    const uint8_t *pixels;
    int width, height, rowBytes, depth;
};
ScreenView Screen();
extern uint32_t g_clut[256];       // 0xRRGGBB
extern uint32_t g_clutSeed;

// sound: mixes into 16-bit mono samples (called with the audio lock held by the port, or from its thread)
void MixAudio(int16_t *out, int frames, int rate);

// --- memory manager ---
void InitMemory(uint32_t from, uint32_t to);
uint32_t NewPtr(uint32_t size);
void DisposePtr(uint32_t p);
uint32_t NewHandle(uint32_t size);
uint32_t HandleOf(const void *data, size_t size);
void DisposeHandle(uint32_t h);
uint32_t HandleSize(uint32_t h);
bool SetHandleSize(uint32_t h, uint32_t size);
inline uint32_t deref(uint32_t h) { return r32(h) & 0xFFFFFF; }
std::vector<uint8_t> HandleData(uint32_t h);

// --- resources and files ---
struct Resource {
    uint32_t type = 0;
    int id = 0;
    std::string name;
    uint8_t attrs = 0;
    std::vector<uint8_t> data;
    uint32_t handle = 0;
    bool changed = false, removed = false;
};
constexpr uint32_t OSType(const char (&s)[5]) {
    return (static_cast<uint32_t>(static_cast<uint8_t>(s[0])) << 24) | (static_cast<uint8_t>(s[1]) << 16) |
           (static_cast<uint8_t>(s[2]) << 8) | static_cast<uint8_t>(s[3]);
}
struct HfsFile {
    std::string path;
    uint32_t type = 0, creator = 0;
    std::vector<uint8_t> resourceFork;
};
// The files of an HFS volume (a bare image, or one behind an Apple partition map) whose path `want` accepts
std::vector<HfsFile> ReadHfs(const std::vector<uint8_t> &image, const std::function<bool(const std::string &)> &want);
std::vector<Resource> ParseResources(const std::vector<uint8_t> &fork);
std::vector<uint8_t> ReadFile(const std::string &path);
bool WriteFile(const std::string &path, const std::vector<uint8_t> &data);
extern std::vector<Resource> g_app;    // the application's resources (with the saved changes)
void LoadResources();
Resource *FindResource(uint32_t type, int id);
uint32_t LoadResource(uint32_t type, int id); // its handle; 0 if there is none
extern int16_t g_resError;

// --- fonts ---
void AddFonts(const std::vector<Resource> &from);

// --- QuickDraw, for the other managers ---
enum class Front { Other, Buttons, Dialog, TextDialog }; // the front window: with buttons of its own, a dialog, one to type in
Front FrontKind();
uint32_t FrontWindow();

struct Region {
    Rect box;                       // empty: nothing
    std::vector<uint8_t> mask;      // empty: all of the box; else a byte per pixel
    bool Has(int x, int y) const {
        return box.Has(x, y) && (mask.empty() || mask[static_cast<size_t>(y - box.top) * box.W() + (x - box.left)]);
    }
};
Region ReadRegion(uint32_t handle);
void WriteRegion(uint32_t handle, const Region &r);
Region RegionOp(const Region &a, const Region &b, int op); // 0 sect, 1 union, 2 diff, 3 xor
Region RectRegion(const Rect &r);
void InitQuickDraw();
uint32_t CurrentPort();
void SetCurrentPort(uint32_t port);
void OpenPortAt(uint32_t port, bool color);
Rect ScreenRect();
extern Region *g_clipOverride;      // (drawing the window frames, the menus: this instead of the port's clip)
void LocalToGlobal(uint32_t port, int &x, int &y);
void DrawFill(const Rect &r, const uint8_t *pattern, int mode);  // in the current port, its fore and back colours
void DrawFrame(const Rect &r);
void DrawInvert(const Rect &r);
void DrawRound(const Rect &r, int ow, int oh, bool fill);
void DrawTextAt(const std::string &s, int x, int y);             // moves no pen
int TextWidthOf(const std::string &s);
void FontMetricsOf(int &ascent, int &descent, int &leading);
void DrawTextBox(const std::string &s, const Rect &box, int just, bool erase);
void SetTextStyle(int font, int size, int face, int mode);
struct TextStyle { int font, size, face, mode; };
TextStyle GetTextStyle();
void DrawPicture(uint32_t handle, const Rect &to);
void SetForeBack(uint32_t fore, uint32_t back);                  // 0xRRGGBB
std::vector<uint8_t> SaveScreen(const Rect &r);
void RestoreScreen(const Rect &r, const std::vector<uint8_t> &data);
void InstallPalette(uint32_t palette);
extern const uint8_t kBlackPattern[8], kWhitePattern[8], kGrayPattern[8];
uint32_t ScreenPort();              // the whole screen's port (Window Manager's)

// --- the traps, by manager: true if it was theirs ---
bool MemoryTrap(M68K &c, uint16_t t);
bool ResourceTrap(M68K &c, uint16_t t);
bool QuickDrawTrap(M68K &c, uint16_t t);
bool WindowTrap(M68K &c, uint16_t t);
bool SoundTrap(M68K &c, uint16_t t);
void SaneTrap(M68K &c);
void SoundTick();                   // callbacks due
void ToolboxInit();

} // namespace macrecomp

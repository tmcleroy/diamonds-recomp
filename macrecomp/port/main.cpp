// SPDX-License-Identifier: GPL-3.0-only
// The port: a window, input, sound, a screen to choose the game, and a run with no window for tests.
#include "../toolbox/toolbox.h"
#include "games.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>

using namespace macrecomp;

namespace {

SDL_Window *s_window;
SDL_Renderer *s_renderer;
SDL_Texture *s_texture;
SDL_AudioStream *s_audio;
SDL_Gamepad *s_pad;
std::string s_home;
std::vector<uint8_t> s_image;
std::vector<GameInfo> s_available;
bool s_color = true, s_quitProgram, s_muted;
int s_game;
std::mutex s_pickLock;
std::vector<uint8_t> s_picked;
std::string s_message;

// --- settings: a few lines of name=value ---
std::map<std::string, std::string> s_settings;
void LoadSettings() {
    const auto d = ReadFile(s_home + "/settings.ini");
    std::string line;
    for (size_t i = 0; i <= d.size(); i++) {
        if (i == d.size() || d[i] == '\n') {
            const size_t eq = line.find('=');
            if (eq != std::string::npos) s_settings[line.substr(0, eq)] = line.substr(eq + 1);
            line.clear();
        } else if (d[i] != '\r') {
            line += static_cast<char>(d[i]);
        }
    }
    s_color = s_settings["color"] != "0", s_game = atoi(s_settings["game"].c_str()), s_muted = s_settings["mute"] == "1";
}
void SaveSettings() {
    s_settings["color"] = s_color ? "1" : "0", s_settings["game"] = std::to_string(s_game), s_settings["mute"] = s_muted ? "1" : "0";
    std::string out;
    for (auto &[k, v] : s_settings) out += k + "=" + v + "\n";
    WriteFile(s_home + "/settings.ini", {out.begin(), out.end()});
}

std::vector<uint8_t> LoadAny(const char *path) { // (also what Android's file picker gives, and its assets)
    std::vector<uint8_t> out;
    size_t size = 0;
    if (void *p = SDL_LoadFile(path, &size)) {
        out.assign(static_cast<uint8_t *>(p), static_cast<uint8_t *>(p) + size);
        SDL_free(p);
    }
    return out;
}
// Which of the games are in the image, as the translated code knows them
bool UseImage(std::vector<uint8_t> data) {
    std::vector<GameInfo> found;
    for (const GameInfo &g : Games()) {
        const auto files = ReadHfs(data, [&](const std::string &p) { return p.substr(p.rfind('/') + 1) == g.app; });
        for (const HfsFile &f : files) {
            uint64_t hash = 14695981039346656037ull; // (FNV-1a over the program)
            for (const Resource &r : ParseResources(f.resourceFork)) {
                if (r.type == OSType("CODE")) for (uint8_t b : r.data) hash = (hash ^ b) * 1099511628211ull;
            }
            if (hash == g.hash) { found.push_back(g); break; }
            fprintf(stderr, "%s: another version (%016llx)\n", g.app, static_cast<unsigned long long>(hash));
        }
    }
    if (found.empty()) return false;
    s_available = found, s_image = std::move(data);
    if (s_game >= static_cast<int>(found.size())) s_game = 0;
    return true;
}
void FindImage(const std::string &given) {
    for (const std::string &p : {given, s_settings["image"], s_home + "/diamonds.img", std::string("diamonds.img")}) {
        if (!p.empty() && UseImage(LoadAny(p.c_str()))) return;
    }
}

// --- input ---

struct Key { SDL_Scancode s; uint8_t code, ascii, shifted; };
const Key kKeys[] = {
    {SDL_SCANCODE_LEFT, 0x7B, 28, 28}, {SDL_SCANCODE_RIGHT, 0x7C, 29, 29}, {SDL_SCANCODE_DOWN, 0x7D, 31, 31}, {SDL_SCANCODE_UP, 0x7E, 30, 30},
    {SDL_SCANCODE_RETURN, 0x24, 13, 13}, {SDL_SCANCODE_KP_ENTER, 0x4C, 3, 3}, {SDL_SCANCODE_SPACE, 0x31, ' ', ' '}, {SDL_SCANCODE_BACKSPACE, 0x33, 8, 8},
    {SDL_SCANCODE_TAB, 0x30, 9, 9}, {SDL_SCANCODE_A, 0x00, 'a', 'A'}, {SDL_SCANCODE_S, 0x01, 's', 'S'}, {SDL_SCANCODE_D, 0x02, 'd', 'D'},
    {SDL_SCANCODE_F, 0x03, 'f', 'F'}, {SDL_SCANCODE_H, 0x04, 'h', 'H'}, {SDL_SCANCODE_G, 0x05, 'g', 'G'}, {SDL_SCANCODE_Z, 0x06, 'z', 'Z'},
    {SDL_SCANCODE_X, 0x07, 'x', 'X'}, {SDL_SCANCODE_C, 0x08, 'c', 'C'}, {SDL_SCANCODE_V, 0x09, 'v', 'V'}, {SDL_SCANCODE_B, 0x0B, 'b', 'B'},
    {SDL_SCANCODE_Q, 0x0C, 'q', 'Q'}, {SDL_SCANCODE_W, 0x0D, 'w', 'W'}, {SDL_SCANCODE_E, 0x0E, 'e', 'E'}, {SDL_SCANCODE_R, 0x0F, 'r', 'R'},
    {SDL_SCANCODE_Y, 0x10, 'y', 'Y'}, {SDL_SCANCODE_T, 0x11, 't', 'T'}, {SDL_SCANCODE_1, 0x12, '1', '!'}, {SDL_SCANCODE_2, 0x13, '2', '@'},
    {SDL_SCANCODE_3, 0x14, '3', '#'}, {SDL_SCANCODE_4, 0x15, '4', '$'}, {SDL_SCANCODE_6, 0x16, '6', '^'}, {SDL_SCANCODE_5, 0x17, '5', '%'},
    {SDL_SCANCODE_9, 0x19, '9', '('}, {SDL_SCANCODE_7, 0x1A, '7', '&'}, {SDL_SCANCODE_MINUS, 0x1B, '-', '_'}, {SDL_SCANCODE_8, 0x1C, '8', '*'},
    {SDL_SCANCODE_0, 0x1D, '0', ')'}, {SDL_SCANCODE_O, 0x1F, 'o', 'O'}, {SDL_SCANCODE_U, 0x20, 'u', 'U'}, {SDL_SCANCODE_I, 0x22, 'i', 'I'},
    {SDL_SCANCODE_P, 0x23, 'p', 'P'}, {SDL_SCANCODE_L, 0x25, 'l', 'L'}, {SDL_SCANCODE_J, 0x26, 'j', 'J'}, {SDL_SCANCODE_APOSTROPHE, 0x27, '\'', '"'},
    {SDL_SCANCODE_K, 0x28, 'k', 'K'}, {SDL_SCANCODE_SEMICOLON, 0x29, ';', ':'}, {SDL_SCANCODE_COMMA, 0x2B, ',', '<'},
    {SDL_SCANCODE_SLASH, 0x2C, '/', '?'}, {SDL_SCANCODE_N, 0x2D, 'n', 'N'}, {SDL_SCANCODE_M, 0x2E, 'm', 'M'}, {SDL_SCANCODE_PERIOD, 0x2F, '.', '>'},
};
void Modifiers(SDL_Keymod m) {
    g_modifiers = static_cast<uint16_t>((m & (SDL_KMOD_GUI | SDL_KMOD_CTRL) ? 0x100 : 0) | (m & SDL_KMOD_SHIFT ? 0x200 : 0) |
                                        (m & SDL_KMOD_CAPS ? 0x400 : 0) | (m & SDL_KMOD_ALT ? 0x800 : 0));
}
// Left and right come from several places at once: the key, the pad, fingers
int s_steerPad, s_steerTouch, s_steerShown;
void Steer() {
    const int now = s_steerTouch ? s_steerTouch : s_steerPad;
    if (now == s_steerShown) return;
    if (s_steerShown) KeyEvent(s_steerShown < 0 ? 0x7B : 0x7C, s_steerShown < 0 ? 28 : 29, false);
    if (now) KeyEvent(now < 0 ? 0x7B : 0x7C, now < 0 ? 28 : 29, true);
    s_steerShown = now;
}

// --- the picture's place in the window ---
SDL_FRect s_place;
int s_outW, s_outH;
bool s_touchSeen;
void Layout(int w, int h) {
    SDL_GetRenderOutputSize(s_renderer, &s_outW, &s_outH);
    const float scale = std::min(static_cast<float>(s_outW) / w, static_cast<float>(s_outH) / h);
    s_place = {std::floor((s_outW - w * scale) / 2), std::floor((s_outH - h * scale) / 2), w * scale, h * scale};
#ifdef __ANDROID__
    if (SDL_TextInputActive(s_window)) s_place.y -= std::floor(s_outH * 0.27f); // (the dialog above the keyboard)
#endif
}
void Text(float x, float y, float size, const std::string &s, SDL_Color c, bool centre = true) {
    SDL_SetRenderScale(s_renderer, size, size);
    SDL_SetRenderDrawColor(s_renderer, c.r, c.g, c.b, c.a);
    if (centre) x -= static_cast<float>(s.size()) * 8 * size / 2;
    SDL_RenderDebugText(s_renderer, x / size, y / size, s.c_str());
    SDL_SetRenderScale(s_renderer, 1, 1);
}
SDL_FRect SteerZone(int side) { // the space beside the picture; or its lower corners when there is little of it
    const float side_w = std::max(s_place.x, s_outW * 0.14f);
    return {side < 0 ? 0 : s_outW - side_w, s_place.x < s_outW * 0.08f ? s_outH * 0.6f : s_outH * 0.2f, side_w,
            s_place.x < s_outW * 0.08f ? s_outH * 0.4f : s_outH * 0.8f};
}
SDL_FRect MenuZone() {
    const float u = static_cast<float>(s_outH) * 0.11f;
    return {s_outW - u * 1.3f, u * 0.2f, u * 1.1f, u};
}
bool In(const SDL_FRect &r, float x, float y) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}
void DrawTouch() {
    SDL_SetRenderDrawBlendMode(s_renderer, SDL_BLENDMODE_BLEND);
    for (int side : {-1, 1}) {
        const SDL_FRect z = SteerZone(side);
        const float cx = z.x + z.w / 2, cy = z.y + z.h * 0.65f, r = std::min(z.w * 0.32f, s_outH * 0.12f);
        const SDL_FColor c = s_steerTouch == side ? SDL_FColor{1, 1, 1, 0.8f} : SDL_FColor{1, 1, 1, 0.35f};
        const SDL_Vertex v[3] = {{{cx + side * r, cy}, c, {}}, {{cx - side * r * 0.6f, cy - r}, c, {}}, {{cx - side * r * 0.6f, cy + r}, c, {}}};
        SDL_RenderGeometry(s_renderer, nullptr, v, 3, nullptr, 0);
    }
    const SDL_FRect m = MenuZone();
    SDL_SetRenderDrawColor(s_renderer, 255, 255, 255, 110);
    for (int i = 0; i < 3; i++) {
        const SDL_FRect bar{m.x + m.w * 0.2f, m.y + m.h * (0.25f + 0.2f * static_cast<float>(i)), m.w * 0.6f, m.h * 0.08f};
        SDL_RenderFillRect(s_renderer, &bar);
    }
}

// --- lists of choices: the start screen and the pause menu ---
struct Row { std::string text; int id; };
struct List {
    std::string title, foot;
    std::vector<Row> rows;
    int at = 0;
    SDL_FRect Place(size_t i) const {
        const float h = static_cast<float>(s_outH) * 0.085f, w = std::min(static_cast<float>(s_outW) * 0.8f, h * 12);
        return {(s_outW - w) / 2, s_outH * 0.3f + static_cast<float>(i) * h * 1.25f, w, h};
    }
    void Draw() const {
        const float unit = static_cast<float>(s_outH) / 300;
        Text(s_outW / 2.f, s_outH * 0.12f, std::floor(std::max(2.f, unit * 3)), title, {255, 255, 255, 255});
        for (size_t i = 0; i < rows.size(); i++) {
            const SDL_FRect r = Place(i);
            const bool on = static_cast<int>(i) == at;
            SDL_SetRenderDrawColor(s_renderer, on ? 40 : 28, on ? 110 : 30, on ? 190 : 44, 255);
            SDL_RenderFillRect(s_renderer, &r);
            const float size = std::max(1.f, std::floor(std::min(unit * 1.4f, r.w * 0.94f / (8 * static_cast<float>(rows[i].text.size())))));
            Text(r.x + r.w / 2, r.y + r.h / 2 - 4 * size, size, rows[i].text, {255, 255, 255, 255});
        }
        const float size = std::max(1.f, std::floor(unit));
        Text(s_outW / 2.f, s_outH * 0.93f, size, foot, {150, 160, 180, 255});
    }
    // The id chosen, 0 for none, -1 for back
    int Event(const SDL_Event &e) {
        const int n = static_cast<int>(rows.size());
        auto pointer = [&](float x, float y) {
            for (int i = 0; i < n; i++) if (In(Place(static_cast<size_t>(i)), x, y)) return i;
            return -1;
        };
        float wx, wy;
        SDL_GetWindowSizeInPixels(s_window, &s_outW, &s_outH);
        const float density = SDL_GetWindowPixelDensity(s_window);
        switch (e.type) {
        case SDL_EVENT_KEY_DOWN:
            if (e.key.scancode == SDL_SCANCODE_UP) at = (at + n - 1) % n;
            if (e.key.scancode == SDL_SCANCODE_DOWN) at = (at + 1) % n;
            if (e.key.scancode == SDL_SCANCODE_RETURN || e.key.scancode == SDL_SCANCODE_SPACE) return rows[static_cast<size_t>(at)].id;
            if (e.key.scancode == SDL_SCANCODE_ESCAPE || e.key.scancode == SDL_SCANCODE_AC_BACK || e.key.scancode == SDL_SCANCODE_F1) return -1;
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            if (e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_UP) at = (at + n - 1) % n;
            if (e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_DOWN) at = (at + 1) % n;
            if (e.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH) return rows[static_cast<size_t>(at)].id;
            if (e.gbutton.button == SDL_GAMEPAD_BUTTON_EAST || e.gbutton.button == SDL_GAMEPAD_BUTTON_START) return -1;
            break;
        case SDL_EVENT_MOUSE_MOTION:
            if (const int i = pointer(e.motion.x * density, e.motion.y * density); i >= 0) at = i;
            break;
        case SDL_EVENT_MOUSE_BUTTON_UP:
            wx = e.button.x * density, wy = e.button.y * density;
            if (const int i = pointer(wx, wy); i >= 0) return at = i, rows[static_cast<size_t>(i)].id;
            break;
        default: break;
        }
        return 0;
    }
};
void Pads(const SDL_Event &e) {
    if (e.type == SDL_EVENT_GAMEPAD_ADDED && !s_pad) s_pad = SDL_OpenGamepad(e.gdevice.which);
    if (e.type == SDL_EVENT_GAMEPAD_REMOVED && s_pad && SDL_GetGamepadID(s_pad) == e.gdevice.which) SDL_CloseGamepad(s_pad), s_pad = nullptr;
}

// The game saves only when quit from its own menu; the port does it whenever the player leaves. Called from Host::Frame.
void SaveGame() {
    if (g_ticks < 120) return; // (it may not have read them yet)
    M68K &c = g_cpu;
    const M68K was = c;
    const uint32_t memErr = r16(0x220), resErr = r16(0xA60);
    c.a[7] = (c.a[7] - 256) & ~1u;
    for (uint32_t routine : s_available[static_cast<size_t>(s_game)].save) CallGuest(routine);
    c = was;
    w16(0x220, memErr), w16(0xA60, resErr);
}

// A level is being played. The game turns its menu bar off then, and takes keys only.
bool InLevel() {
    const uint32_t w = FrontWindow();
    return w && w == r32(r32(0x904) + static_cast<uint32_t>(s_available[static_cast<size_t>(s_game)].gameWindow));
}

bool s_inGame;
bool SDLCALL Leaving(void *, SDL_Event *e) { // (told at once, from within Frame's SDL_PollEvent: Android may never bring the app back)
    if (e->type == SDL_EVENT_WILL_ENTER_BACKGROUND && s_inGame) SaveGame();
    return true;
}

struct WindowHost : Host {
    Front front = Front::Other;
    std::vector<uint32_t> pixels;
    Uint64 next = 0;
    bool paused = false, padPointer = false, padClick = false;
    float pointerX = 0, pointerY = 0;
    SDL_FingerID steering = 0, pointing = 0;

    void Upload() {
        const ScreenView v = Screen();
        pixels.resize(static_cast<size_t>(v.width) * v.height);
        for (int y = 0; y < v.height; y++) {
            const uint8_t *row = v.pixels + y * v.rowBytes;
            uint32_t *out = &pixels[static_cast<size_t>(y) * v.width];
            if (v.depth == 1) for (int x = 0; x < v.width; x++) out[x] = (row[x >> 3] >> (7 - (x & 7))) & 1 ? 0xFF000000 : 0xFFFFFFFF;
            else for (int x = 0; x < v.width; x++) out[x] = 0xFF000000 | g_clut[row[x]];
        }
        if (!s_texture || s_texture->w != v.width || s_texture->h != v.height) {
            if (s_texture) SDL_DestroyTexture(s_texture);
            s_texture = SDL_CreateTexture(s_renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, v.width, v.height);
            SDL_SetTextureScaleMode(s_texture, SDL_SCALEMODE_PIXELART);
        }
        SDL_UpdateTexture(s_texture, nullptr, pixels.data(), v.width * 4);
    }
    void Show(const List *menu = nullptr) {
        const ScreenView v = Screen();
        Layout(v.width, v.height);
        SDL_SetRenderDrawColor(s_renderer, 0, 0, 0, 255);
        SDL_RenderClear(s_renderer);
        SDL_RenderTexture(s_renderer, s_texture, nullptr, &s_place);
        if (padPointer && !menu) { // (the system draws no pointer for the pad's)
            const float k = s_place.w / v.width, x = s_place.x + g_mouseX * k, y = s_place.y + g_mouseY * k;
            for (const auto &[grow, c] : {std::pair{1.f, 1.f}, std::pair{0.f, 0.f}}) {
                const SDL_FColor f{c, c, c, 1};
                const SDL_Vertex t[3] = {{{x - grow * k, y - 2 * grow * k}, f, {}}, {{x - grow * k, y + (14 + grow * 2) * k}, f, {}}, {{x + (10 + grow * 2) * k, y + (10 + grow) * k}, f, {}}};
                SDL_RenderGeometry(s_renderer, nullptr, t, 3, nullptr, 0);
            }
        }
        if (s_touchSeen && !menu) DrawTouch();
        if (menu) {
            SDL_SetRenderDrawBlendMode(s_renderer, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(s_renderer, 0, 0, 0, 170);
            SDL_RenderFillRect(s_renderer, nullptr);
            menu->Draw();
        }
        SDL_RenderPresent(s_renderer);
    }
    // The game looks at the button once a tick, so a tap shorter than that would go unseen: a press lasts two at least
    uint32_t pressed = 0;
    bool release = false;
    void Release(bool now) {
        if (release && (now || g_ticks >= pressed + 2)) release = false, MouseEvent(g_mouseX, g_mouseY, 0);
    }
    void Point(float x, float y, int button) {
        const ScreenView v = Screen();
        const int px = std::clamp(static_cast<int>((x - s_place.x) * v.width / s_place.w), 0, v.width - 1);
        const int py = std::clamp(static_cast<int>((y - s_place.y) * v.height / s_place.h), 0, v.height - 1);
        if (button == 1) Release(true), pressed = g_ticks;
        MouseEvent(px, py, button == 0 ? -1 : button);
        if (button == 0) release = true, Release(false);
    }
    void Pause() {
        List m{"Paused", "", {{"Resume", 1}}};
        if (InLevel()) m.rows.push_back({"Restart level", 4});
        const size_t sound = m.rows.size();
        m.rows.push_back({s_muted ? "Sound: off" : "Sound: on", 2});
        m.rows.push_back({"Quit to the start screen", 3});
        SDL_PauseAudioStreamDevice(s_audio);
        s_steerPad = s_steerTouch = 0;
        Steer();
        if (pointing) release = true, Release(true); // (fingers let go while the menu is open go unseen)
        steering = pointing = 0;
        for (bool open = true; open;) {
            Show(&m);
            SDL_Event e;
            if (!SDL_WaitEventTimeout(&e, 100)) continue;
            do {
                Pads(e);
                if (e.type == SDL_EVENT_QUIT) g_quit = s_quitProgram = true, open = false;
                const int id = m.Event(e);
                if (id == -1 || id == 1) open = false;
                if (id == 2) s_muted = !s_muted, m.rows[sound].text = s_muted ? "Sound: off" : "Sound: on", SaveSettings();
                if (id == 3) g_quit = true, open = false;
                if (id == 4) KeyEvent(0x0F, 'r', true), KeyEvent(0x0F, 'r', false), open = false; // (the game's own key for it)
            } while (open && SDL_PollEvent(&e));
        }
        SDL_ResumeAudioStreamDevice(s_audio);
        next = SDL_GetTicksNS();
    }
    void Handle(const SDL_Event &e) {
        Pads(e);
        switch (e.type) {
        case SDL_EVENT_QUIT: g_quit = s_quitProgram = true; break;
        case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP:
            Modifiers(e.key.mod);
            if (e.key.scancode == SDL_SCANCODE_ESCAPE || e.key.scancode == SDL_SCANCODE_F1 || e.key.scancode == SDL_SCANCODE_AC_BACK) {
                if (e.key.down && !e.key.repeat) paused = true;
                break;
            }
            if (e.key.scancode == SDL_SCANCODE_F11 && e.key.down && !e.key.repeat) {
                SDL_SetWindowFullscreen(s_window, !(SDL_GetWindowFlags(s_window) & SDL_WINDOW_FULLSCREEN));
                break;
            }
            for (const Key &k : kKeys) if (k.s == e.key.scancode) KeyEvent(k.code, e.key.mod & (SDL_KMOD_SHIFT | SDL_KMOD_CAPS) ? k.shifted : k.ascii, e.key.down);
            break;
        case SDL_EVENT_MOUSE_MOTION: case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP: {
            if (e.type == SDL_EVENT_MOUSE_MOTION ? e.motion.which == SDL_TOUCH_MOUSEID : e.button.which == SDL_TOUCH_MOUSEID) break;
            const float d = SDL_GetWindowPixelDensity(s_window);
            padPointer = false;
            if (e.type == SDL_EVENT_MOUSE_MOTION) Point(e.motion.x * d, e.motion.y * d, -1);
            else if (e.button.button == SDL_BUTTON_LEFT) Point(e.button.x * d, e.button.y * d, e.button.down);
            break;
        }
        case SDL_EVENT_FINGER_DOWN: case SDL_EVENT_FINGER_MOTION: case SDL_EVENT_FINGER_UP: case SDL_EVENT_FINGER_CANCELED: {
            s_touchSeen = true;
            const float x = e.tfinger.x * s_outW, y = e.tfinger.y * s_outH;
            const bool down = e.type == SDL_EVENT_FINGER_DOWN, up = e.type == SDL_EVENT_FINGER_UP || e.type == SDL_EVENT_FINGER_CANCELED;
            if (down && In(MenuZone(), x, y) && x > s_place.x + s_place.w) { paused = true; break; }
            // The menu bar is off during a level: a tap there (or just below, it is thin) opens the port's menu
            if (down && InLevel() && x >= s_place.x && x < s_place.x + s_place.w && y < s_place.y + s_place.h * 0.08f) { paused = true; break; }
            if (down) {
                if (In(SteerZone(-1), x, y) || In(SteerZone(1), x, y)) steering = e.tfinger.fingerID, s_steerTouch = x < s_outW / 2.f ? -1 : 1;
                else if (!pointing) pointing = e.tfinger.fingerID, Point(x, y, -1), Point(x, y, 1);
            } else if (e.tfinger.fingerID == steering) {
                if (up) steering = 0, s_steerTouch = 0;
                else s_steerTouch = x < s_outW / 2.f ? -1 : 1;
            } else if (e.tfinger.fingerID == pointing) {
                Point(x, y, up ? 0 : -1);
                if (up) pointing = 0;
            }
            break;
        }
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_UP:
            switch (e.gbutton.button) {
            case SDL_GAMEPAD_BUTTON_START: if (e.gbutton.down) paused = true; break;
            case SDL_GAMEPAD_BUTTON_SOUTH: // the default button, Play on the title, or on after a pause
            case SDL_GAMEPAD_BUTTON_NORTH: // Practice on the title; pause in the game
                if (!e.gbutton.down) break;
                if (FrontKind() == Front::Buttons) {
                    const bool play = e.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH;
                    g_modifiers |= 0x100;
                    KeyEvent(play ? 0x23 : 0x11, play ? 'p' : 't', true);
                    KeyEvent(play ? 0x23 : 0x11, play ? 'p' : 't', false);
                    g_modifiers &= static_cast<uint16_t>(~0x100);
                } else if (FrontKind() == Front::Other) {
                    if (e.gbutton.button == SDL_GAMEPAD_BUTTON_NORTH) KeyEvent(0x23, 'p', true), KeyEvent(0x23, 'p', false);
                } else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH) {
                    KeyEvent(0x24, 13, true), KeyEvent(0x24, 13, false);
                }
                break;
            default: break;
            }
            break;
        default: break;
        }
    }
    void Frame() override {
        Upload();
        Show();
        constexpr Uint64 kTick = 16625103; // (60.15 a second, the Mac's)
        const Uint64 now = SDL_GetTicksNS();
        next += kTick;
        if (next + 100000000 < now || next > now + 2 * kTick) next = now;
        if (next > now) SDL_DelayPrecise(next - now);
        Release(false);
        SDL_Event e;
        while (SDL_PollEvent(&e)) Handle(e);
        if (s_pad) {
            const int axis = SDL_GetGamepadAxis(s_pad, SDL_GAMEPAD_AXIS_LEFTX);
            const float px = SDL_GetGamepadAxis(s_pad, SDL_GAMEPAD_AXIS_RIGHTX) / 32768.f, py = SDL_GetGamepadAxis(s_pad, SDL_GAMEPAD_AXIS_RIGHTY) / 32768.f;
            const bool click = SDL_GetGamepadButton(s_pad, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) || SDL_GetGamepadAxis(s_pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 12000;
            if (std::hypot(px, py) > 0.2f) { // the right stick is the mouse, the right shoulder its button
                const ScreenView v = Screen();
                pointerX = std::clamp((padPointer ? pointerX : static_cast<float>(g_mouseX)) + px * 6, 0.f, v.width - 1.f);
                pointerY = std::clamp((padPointer ? pointerY : static_cast<float>(g_mouseY)) + py * 6, 0.f, v.height - 1.f);
                padPointer = true;
                MouseEvent(static_cast<int>(pointerX), static_cast<int>(pointerY), -1);
            }
            if (click != padClick) padClick = click, MouseEvent(g_mouseX, g_mouseY, click);
            s_steerPad = SDL_GetGamepadButton(s_pad, SDL_GAMEPAD_BUTTON_DPAD_LEFT) || axis < -12000 ? -1
                         : SDL_GetGamepadButton(s_pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT) || axis > 12000 ? 1 : 0;
        }
        Steer();
#ifdef __ANDROID__
        if (const bool typing = FrontKind() == Front::TextDialog; typing != SDL_TextInputActive(s_window)) {
            if (typing) SDL_StartTextInput(s_window);
            else SDL_StopTextInput(s_window);
        }
#endif
        if (paused) paused = false, Pause();
        const Front shown = FrontKind();
        if (g_quit || (front == Front::TextDialog && shown != front)) SaveGame(); // (a name was put in the scores)
        front = shown;
    }
};

// --- with no window: --headless TICKS, --do "tick:what;..." with what one of
//   m X Y (move), c X Y (click), p X Y / r X Y (press / let go), d CODE ASCII / u CODE ASCII (a key), s FILE (a picture)
struct TestHost : Host {
    uint32_t end = 600;
    std::vector<std::pair<uint32_t, std::string>> script;
    void Shot(const char *path) {
        const ScreenView v = Screen();
        SDL_Surface *s = SDL_CreateSurface(v.width, v.height, SDL_PIXELFORMAT_ARGB8888);
        for (int y = 0; y < v.height; y++) {
            uint32_t *out = reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(s->pixels) + y * s->pitch);
            for (int x = 0; x < v.width; x++) {
                const uint8_t *row = v.pixels + y * v.rowBytes;
                out[x] = v.depth == 1 ? ((row[x >> 3] >> (7 - (x & 7))) & 1 ? 0xFF000000 : 0xFFFFFFFF) : 0xFF000000 | g_clut[row[x]];
            }
        }
        SDL_SavePNG(s, path);
        SDL_DestroySurface(s);
    }
    void Frame() override {
        for (auto &[tick, what] : script) {
            char file[512];
            int a = 0, b = 0;
            if (tick == g_ticks + 1 && what[0] == 'c') { sscanf(what.c_str(), "c %d %d", &a, &b); MouseEvent(a, b, 0); }
            if (tick + 8 == g_ticks && what[0] == 'c') { sscanf(what.c_str(), "c %d %d", &a, &b); MouseEvent(a, b, 0); }
            if (tick != g_ticks) continue;
            switch (what[0]) {
            case 'm': sscanf(what.c_str(), "m %d %d", &a, &b); MouseEvent(a, b, -1); break;
            case 'c': case 'p': sscanf(what.c_str() + 1, "%d %d", &a, &b); MouseEvent(a, b, 1); break;
            case 'r': sscanf(what.c_str(), "r %d %d", &a, &b); MouseEvent(a, b, 0); break;
            case 'd': case 'u': sscanf(what.c_str() + 1, "%x %d", &a, &b); KeyEvent(static_cast<uint8_t>(a), static_cast<uint8_t>(b), what[0] == 'd'); break;
            case 'a': fprintf(stderr, "%06x:", static_cast<unsigned>(strtoul(what.c_str() + 2, nullptr, 16))); // a dump of memory: a ADDRESS LENGTH, from a5 when negative
                {
                    long at = strtol(what.c_str() + 2, nullptr, 16);
                    if (at < 0) at += r32(0x904);
                    for (int i = 0; i < 64; i++) fprintf(stderr, " %02x", r8(static_cast<uint32_t>(at + i)));
                    fprintf(stderr, "\n");
                }
                break;
            case 's': if (sscanf(what.c_str(), "s %511s", file) == 1) Shot(file); break;
            }
        }
        int16_t audio[735];
        MixAudio(audio, 735, 44100);
        if (sound) fwrite(audio, 2, 735, sound);
        if (g_ticks >= end) g_quit = true, SaveGame();
    }
    FILE *sound = nullptr;
};

void SDLCALL AudioWanted(void *, SDL_AudioStream *stream, int more, int) {
    int16_t buffer[512];
    while (more > 0) {
        MixAudio(buffer, 512, 44100);
        if (s_muted) memset(buffer, 0, sizeof(buffer));
        SDL_PutAudioStreamData(stream, buffer, sizeof(buffer));
        more -= static_cast<int>(sizeof(buffer));
    }
}
void SDLCALL Picked(void *, const char *const *files, int) {
    if (!files || !*files) return;
    auto data = LoadAny(*files);
    std::lock_guard lock(s_pickLock);
    s_picked = std::move(data);
    s_settings["image"] = *files;
}

bool Play(Host &host) {
    const GameInfo &g = s_available[static_cast<size_t>(s_game)];
    SetNativeCode(*g.code);
    g_host = &host;
    Config c;
    c.image = &s_image, c.app = g.app, c.saveDir = s_home, c.color = s_color;
    try {
        Boot(c);
        RunApplication();
        return true;
    } catch (const std::string &why) {
        s_message = why;
        fprintf(stderr, "%s\n", why.c_str());
        return false;
    }
}

} // namespace

int main(int argc, char **argv) {
    std::string image, game, script;
    int headless = 0;
    const char *sound = nullptr;
    bool colorSet = false, color = true;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        auto value = [&] { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--image") image = value();
        else if (a == "--game") game = value();
        else if (a == "--bw") colorSet = true, color = false;
        else if (a == "--color") colorSet = true, color = true;
        else if (a == "--headless") headless = atoi(value());
        else if (a == "--do") script = value();
        else if (a == "--sound") sound = value();
        else if (a == "--trace") g_trace = true;
        else if (a == "--home") s_home = value();
    }
    if (s_home.empty()) {
        if (char *p = SDL_GetPrefPath(nullptr, "Diamonds Recomp")) {
            s_home = p;
            s_home.pop_back();
            SDL_free(p);
        }
    }
    LoadSettings();
    if (colorSet) s_color = color;
    FindImage(image);
    for (size_t i = 0; i < s_available.size(); i++) if (game == s_available[i].id) s_game = static_cast<int>(i);

    if (headless) {
        if (s_available.empty()) return fprintf(stderr, "no usable disk image (--image FILE)\n"), 1;
        TestHost host;
        host.end = static_cast<uint32_t>(headless);
        if (sound) host.sound = fopen(sound, "wb");
        for (size_t at = 0; at < script.size();) {
            const size_t semi = std::min(script.find(';', at), script.size());
            const std::string one = script.substr(at, semi - at);
            const size_t colon = one.find(':');
            if (colon != std::string::npos) host.script.push_back({static_cast<uint32_t>(atoi(one.c_str())), one.substr(colon + 1)});
            at = semi + 1;
        }
        const Uint64 start = SDL_GetTicksNS();
        const bool good = Play(host);
        fprintf(stderr, "%u ticks in %.2f s\n", g_ticks, static_cast<double>(SDL_GetTicksNS() - start) / 1e9);
        return good ? 0 : 1;
    }

    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD) ||
        !SDL_CreateWindowAndRenderer("Diamonds", 1280, 960, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY, &s_window, &s_renderer)) {
        fprintf(stderr, "%s\n", SDL_GetError());
        return 1;
    }
#ifdef __ANDROID__
    SDL_SetWindowFullscreen(s_window, true);
    s_touchSeen = true;
#endif
    const SDL_AudioSpec spec{SDL_AUDIO_S16, 1, 44100};
    s_audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, AudioWanted, nullptr);
    if (s_audio) SDL_ResumeAudioStreamDevice(s_audio);

    SDL_AddEventWatch(Leaving, nullptr);

    bool playNow = !game.empty() && !s_available.empty();
    int at = 0;
    while (!s_quitProgram) {
        if (playNow) {
            playNow = false;
            WindowHost host;
            host.next = SDL_GetTicksNS();
            s_inGame = true;
            Play(host);
            s_inGame = false;
            s_steerPad = s_steerTouch = s_steerShown = 0;
            continue;
        }
        List l;
        l.title = "DIAMONDS";
        l.at = at;
        for (size_t i = 0; i < s_available.size(); i++) l.rows.push_back({std::string("Play ") + s_available[i].title, 10 + static_cast<int>(i)});
        if (!s_available.empty()) l.rows.push_back({s_color ? "Screen: Color (640x480)" : "Screen: Black and white (512x342)", 1});
        l.rows.push_back({s_available.empty() ? "Choose your disk image..." : "Choose another disk image...", 2});
        l.rows.push_back({"Quit", 3});
        l.foot = !s_message.empty() ? s_message : s_available.empty() ? "Needs your own copy: a Mac disk image with Diamonds 2.0.4 on it" : s_touchSeen ? "Hold the arrows to steer the ball. Back: menu" : "Left and right steer the ball. Esc: menu";
        SDL_GetRenderOutputSize(s_renderer, &s_outW, &s_outH);
        SDL_SetRenderDrawColor(s_renderer, 12, 14, 24, 255);
        SDL_RenderClear(s_renderer);
        l.Draw();
        SDL_RenderPresent(s_renderer);
        SDL_Event e;
        if (SDL_WaitEventTimeout(&e, 100)) {
            do {
                Pads(e);
                if (e.type == SDL_EVENT_QUIT) s_quitProgram = true;
                const int id = l.Event(e);
                at = l.at;
                if (id >= 10) s_game = id - 10, s_message.clear(), SaveSettings(), playNow = true;
                if (id == 1) s_color = !s_color, SaveSettings();
                if (id == 2) SDL_ShowOpenFileDialog(Picked, nullptr, s_window, nullptr, 0, nullptr, false);
                if (id == 3) s_quitProgram = true;
                if (id) break;
            } while (SDL_PollEvent(&e));
        }
        std::lock_guard lock(s_pickLock);
        if (!s_picked.empty()) {
            const auto data = std::move(s_picked);
            s_picked.clear();
            if (UseImage(data)) {
                s_message.clear();
#ifdef __ANDROID__ // (a picked file may not be readable next time: a copy of the app's own)
                WriteFile(s_home + "/diamonds.img", s_image);
                s_settings.erase("image");
#endif
                SaveSettings();
            } else {
                s_message = "That file has no Diamonds 2.0.4 or More Diamonds 2.0.4 in it";
            }
        }
    }
    SaveSettings();
    SDL_Quit();
    return 0;
}

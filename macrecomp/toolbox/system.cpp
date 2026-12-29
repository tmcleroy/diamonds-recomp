// SPDX-License-Identifier: GPL-3.0-only
// The machine around the program: starting it, time, the operating system's calls, SANE, and which manager has which trap.
#include "toolbox.h"

#include <algorithm>
#include <cfenv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>

namespace macrecomp {

M68K g_cpu;
Host *g_host;
Config g_config;
uint32_t g_ticks;
bool g_trace, g_quit;
static bool s_inTick;
static std::vector<uint32_t> s_vbl;
constexpr uint64_t kCyclesPerTick = 25000000 / 60; // (a 25 MHz Mac)
void ResetSound();
void SetVolume(int level);

std::string rstr(uint32_t a) {
    a &= 0xFFFFFF;
    return std::string(reinterpret_cast<const char *>(g_mem + a + 1), g_mem[a]);
}
void wstr(uint32_t a, const std::string &s, size_t limit) {
    const size_t n = std::min(s.size(), limit);
    w8(a, static_cast<uint32_t>(n));
    memcpy(g_mem + (a & 0xFFFFFF) + 1, s.data(), n);
}
void Push16(uint32_t v) { g_cpu.a[7] -= 2, w16(g_cpu.a[7], v); }
void Push32(uint32_t v) { g_cpu.a[7] -= 4, w32(g_cpu.a[7], v); }
uint32_t Pop16() { const uint32_t v = r16(g_cpu.a[7]); g_cpu.a[7] += 2; return v; }
uint32_t Pop32() { const uint32_t v = r32(g_cpu.a[7]); g_cpu.a[7] += 4; return v; }

void CallGuest(uint32_t proc) { // the parameters are taken off by the routine; a result stays on the stack
    M68K &c = g_cpu;
    const M68K was = c;
    c.a[5] = r32(0x904);
    Push32(kReturn);
    c.pc = proc & 0xFFFFFF;
    RunUntilReturn(c);
    const uint32_t sp = c.a[7];
    const uint64_t cycles = c.cycles, budget = c.budget;
    c = was;
    c.a[7] = sp, c.cycles = cycles, c.budget = budget;
}

void Tick() {
    M68K &c = g_cpu;
    c.budget = c.cycles + kCyclesPerTick;
    if (s_inTick) return;
    s_inTick = true;
    g_ticks++;
    w32(0x16A, g_ticks);
    g_host->Frame();
    if (g_quit) {
        s_inTick = false;
        throw Quit{};
    }
    const M68K was = c;
    for (uint32_t task : std::vector<uint32_t>(s_vbl)) {
        const int count = rs16(task + 10);
        if (count > 0) {
            w16(task + 10, static_cast<uint32_t>(count - 1));
            if (count == 1) {
                const uint32_t sp = c.a[7];
                c.a[7] = (c.a[7] - 64) & ~1u;
                c.a[0] = task;
                CallGuest(r32(task + 6));
                c.a[7] = sp;
            }
        }
    }
    const uint32_t sp = c.a[7];
    c.a[7] = (c.a[7] - 64) & ~1u;
    SoundTick();
    c.a[7] = sp;
    const uint64_t cycles = c.cycles;
    c = was;
    c.cycles = cycles;
    c.budget = c.cycles + kCyclesPerTick;
    s_inTick = false;
}
void WaitTick() {
    g_cpu.cycles = g_cpu.budget;
    Tick();
}

// --- SANE ---

static uint16_t s_environment;
static double ReadNumber(uint32_t a, int format) {
    switch (format) {
    case 0: {
        const uint32_t e = r16(a);
        const uint64_t m = (static_cast<uint64_t>(r32(a + 2)) << 32) | r32(a + 6);
        const int x = static_cast<int>(e & 0x7FFF);
        double v = x == 0x7FFF ? (m << 1 ? NAN : INFINITY) : std::ldexp(static_cast<double>(m), x - 16383 - 63);
        return e & 0x8000 ? -v : v;
    }
    case 1: return std::bit_cast<double>((static_cast<uint64_t>(r32(a)) << 32) | r32(a + 4));
    case 2: return static_cast<double>(std::bit_cast<float>(r32(a)));
    case 4: return rs16(a);
    case 5: return static_cast<int32_t>(r32(a));
    case 6: return static_cast<double>(static_cast<int64_t>((static_cast<uint64_t>(r32(a)) << 32) | r32(a + 4)));
    default: return 0;
    }
}
static double RoundBy(double v) {
    switch ((s_environment >> 13) & 3) {
    case 1: return std::ceil(v);
    case 2: return std::floor(v);
    case 3: return std::trunc(v);
    default: return std::nearbyint(v);
    }
}
static void WriteNumber(uint32_t a, int format, double v) {
    switch (format) {
    case 0: {
        int x = 0;
        const double m = std::frexp(std::fabs(v), &x);
        const uint32_t sign = std::signbit(v) ? 0x8000 : 0;
        if (std::isnan(v)) w16(a, 0x7FFF), w32(a + 2, 0x40000000), w32(a + 6, 0);
        else if (std::isinf(v)) w16(a, sign | 0x7FFF), w32(a + 2, 0), w32(a + 6, 0);
        else if (v == 0) w16(a, sign), w32(a + 2, 0), w32(a + 6, 0);
        else {
            const uint64_t bits = static_cast<uint64_t>(std::ldexp(m, 64 - 11)) << 11; // (53 bits, the top one set)
            w16(a, sign | static_cast<uint32_t>(x + 16382)), w32(a + 2, static_cast<uint32_t>(bits >> 32)), w32(a + 6, static_cast<uint32_t>(bits));
        }
        break;
    }
    case 1: { const uint64_t b = std::bit_cast<uint64_t>(v); w32(a, static_cast<uint32_t>(b >> 32)), w32(a + 4, static_cast<uint32_t>(b)); break; }
    case 2: w32(a, std::bit_cast<uint32_t>(static_cast<float>(v))); break;
    default: {
        const double r = RoundBy(v), limit = format == 4 ? 32768.0 : format == 5 ? 2147483648.0 : 9223372036854775808.0;
        if (r != v) s_environment |= 0x1000;
        const int64_t i = r >= limit || r < -limit || std::isnan(r) ? static_cast<int64_t>(-limit) : static_cast<int64_t>(r);
        if (format == 4) w16(a, static_cast<uint32_t>(i));
        else if (format == 5) w32(a, static_cast<uint32_t>(i));
        else w32(a, static_cast<uint32_t>(static_cast<uint64_t>(i) >> 32)), w32(a + 4, static_cast<uint32_t>(i));
    }
    }
}
void SaneTrap(M68K &c) {
    const uint32_t op = Pop16(), kind = op & 0x1F;
    const int format = static_cast<int>((op >> 11) & 7);
    const uint32_t dst = Pop32();
    auto two = [&](auto f) { const uint32_t src = Pop32(); WriteNumber(dst, 0, f(ReadNumber(dst, 0), ReadNumber(src, format))); };
    auto one = [&](auto f) { WriteNumber(dst, 0, f(ReadNumber(dst, 0))); };
    switch (kind) {
    case 0x00: two([](double a, double b) { return a + b; }); break;
    case 0x02: two([](double a, double b) { return a - b; }); break;
    case 0x04: two([](double a, double b) { return a * b; }); break;
    case 0x06: two([](double a, double b) { return a / b; }); break;
    case 0x0C: two([](double a, double b) { return std::remainder(a, b); }); break;
    case 0x0E: { const uint32_t src = Pop32(); WriteNumber(dst, 0, ReadNumber(src, format)); break; }
    case 0x10: { const uint32_t src = Pop32(); WriteNumber(dst, format, ReadNumber(src, 0)); break; }
    case 0x08: case 0x0A: {
        const double b = ReadNumber(Pop32(), format), a = ReadNumber(dst, 0);
        c.flagX = c.flagN = c.flagC = a < b, c.flagZ = a == b, c.flagV = std::isnan(a) || std::isnan(b);
        break;
    }
    case 0x0D: one([](double a) { return -a; }); break;
    case 0x0F: one([](double a) { return std::fabs(a); }); break;
    case 0x12: one([](double a) { return std::sqrt(a); }); break;
    case 0x14: one([](double a) { const double r = RoundBy(a); if (r != a) s_environment |= 0x1000; return r; }); break;
    case 0x16: one([](double a) { return std::trunc(a); }); break;
    case 0x18: { const int n = rs16(Pop32()); one([&](double a) { return std::ldexp(a, n); }); break; }
    case 0x1A: one([](double a) { return std::logb(a); }); break;
    case 0x01: s_environment = static_cast<uint16_t>(r16(dst)); break;
    case 0x03: w16(dst, s_environment); break;
    case 0x05: case 0x07: break;
    case 0x15: s_environment |= static_cast<uint16_t>(0x100 << (r16(dst) & 7)); break;
    case 0x17: w16(dst, s_environment); s_environment = 0; break;
    case 0x19: s_environment = static_cast<uint16_t>(r16(dst) | (s_environment & 0x1F00)); break;
    case 0x1B: w16(dst, (s_environment >> 8) & (1u << (r16(dst) & 7)) ? 0x0100 : 0); break;
    default: fprintf(stderr, "macrecomp: SANE operation %04X is not done\n", op); break;
    }
}

// --- the operating system ---

static const std::set<uint16_t> &ColorTraps() {
    static const std::set<uint16_t> s = {0xAA00, 0xAA14, 0xAA15, 0xAA2A, 0xAA45, 0xAA4E, 0xAA92, 0xAA94, 0xAA95};
    return s;
}
static uint32_t TrapAddress(uint16_t trap) {
    const uint16_t t = static_cast<uint16_t>(0xA000 | (trap & 0xFFF));
    const bool missing = t == 0xA89F || (t >= 0xAA00 && !(g_config.color && (ColorTraps().count(t) || (t < 0xAAA0 && t != 0xAA6E)))) || t == 0xA06F ||
                         t == 0xA860;
    return 0x2000 + 4 * (missing ? 0x89Fu : (t & 0xFFFu));
}
static bool OsTrap(M68K &c, uint16_t t) {
    int err = 0;
    const uint32_t a0 = c.a[0] & 0xFFFFFF;
    switch (t & 0xF0FF) {
    case 0xA046: // GetTrapAddress: of the operating system's (A346) or the Toolbox's (A746)
        c.a[0] = TrapAddress(static_cast<uint16_t>(t & 0x400 ? 0x800 | (c.d[0] & 0x3FF) : c.d[0] & 0xFF));
        return true;
    case 0xA090: // SysEnvirons
        w16(a0, 1), w16(a0 + 2, g_config.color ? 11 : 3), w16(a0 + 4, 0x0607), w16(a0 + 6, g_config.color ? 4 : 1), w8(a0 + 8, 0);
        w8(a0 + 9, g_config.color), w16(a0 + 10, 5), w16(a0 + 12, 0), w16(a0 + 14, static_cast<uint32_t>(-1));
        break;
    case 0xA03B: // Delay
        for (uint32_t end = g_ticks + std::min(a0, 600u); g_ticks < end;) WaitTick();
        c.d[0] = g_ticks;
        return true;
    case 0xA03C: { // CmpString: equal is 0
        const uint32_t n = c.d[0] >> 16, m = c.d[0] & 0xFFFF;
        const bool exact = t & 0x400;
        bool same = n == m;
        for (uint32_t i = 0; same && i < n; i++) {
            const int x = static_cast<int>(r8(a0 + i)), y = static_cast<int>(r8(c.a[1] + i));
            same = exact && !(t & 0x200) ? x == y : (x < 128 ? toupper(x) : x) == (y < 128 ? toupper(y) : y);
        }
        c.d[0] = !same;
        c.Logic(c.d[0], 1);
        return true;
    }
    case 0xA031: { // GetOSEvent
        const uint32_t sp = c.a[7];
        Push16(0);
        Push16(c.d[0] & ~0x140u), Push32(c.a[0]);
        WindowTrap(c, 0xA970);
        c.d[0] = Pop16() ? 0 : 0xFFFFFFFF;
        c.a[7] = sp;
        return true;
    }
    case 0xA032: { // FlushEvents
        const uint32_t sp = c.a[7], scratch = NewPtr(16), mask = c.d[0] & 0xFEBF;
        for (int i = 0; i < 64; i++) {
            Push16(0), Push16(mask), Push32(scratch);
            WindowTrap(c, 0xA970);
            if (!Pop16()) break;
        }
        DisposePtr(scratch);
        c.a[7] = sp;
        break;
    }
    case 0xA033: std::erase(s_vbl, a0); s_vbl.push_back(a0); break;
    case 0xA034: std::erase(s_vbl, a0); break;
    case 0xA004: // Control: of the sound driver, the volume
        if (r16(a0 + 24) == 0xFFFC && r16(a0 + 26) == 2) {
            SetVolume(static_cast<int>(r16(a0 + 28)));
            w8(0x260, r16(a0 + 28));
        }
        break;
    case 0xA007: case 0xA060: case 0xA001: w16(a0 + 16, 0); break;
    case 0xA000: case 0xA00C: case 0xA002: case 0xA003: case 0xA008: case 0xA009: case 0xA00D: case 0xA044:
        err = -43; // (no files but the program's own)
        w16(a0 + 16, static_cast<uint32_t>(err));
        break;
    default: return false;
    }
    c.d[0] = static_cast<uint32_t>(err);
    c.Logic(c.d[0], 1);
    return true;
}

static bool Packages(M68K &c, uint16_t t) {
    switch (t) {
    case 0xA9EB: SaneTrap(c); return true;
    case 0xA9EE: { // NumToString, StringToNum
        const uint32_t kind = Pop16();
        if (kind == 0) wstr(c.a[0], std::to_string(static_cast<int32_t>(c.d[0])));
        else c.d[0] = static_cast<uint32_t>(atoi(rstr(c.a[0]).c_str()));
        return true;
    }
    case 0xA9EA: { // the file dialogs: cancelled
        const uint32_t kind = Pop16();
        if (kind > 2) Pop32(), Pop16();
        const uint32_t reply = Pop32();
        w8(reply, 0);
        Pop32();
        if (kind == 2 || kind == 4) Pop32(), Pop16(), Pop32(), Pop32();
        else Pop32(), Pop32();
        Pop32();
        return true;
    }
    case 0xA82E: { // Color Picker: cancelled
        const uint32_t kind = Pop16();
        if (kind == 9) Pop32(), Pop32(), Pop32(), Pop32(), w8(c.a[7], 0);
        else if (kind == 7) { // HSV2RGB
            const uint32_t to = Pop32(), from = Pop32();
            const double h = r16(from) / 65536.0 * 6, sat = r16(from + 2) / 65535.0, v = r16(from + 4) / 65535.0;
            for (int i = 0; i < 3; i++) { // red is full within 1 of 0, green of 2, blue of 4
                double d = std::fabs(h - 2 * i);
                d = std::min(d, 6 - d);
                w16(to + static_cast<uint32_t>(i) * 2, static_cast<uint32_t>(std::lround(v * (1 - sat * std::clamp(d - 1, 0.0, 1.0)) * 65535)));
            }
        } else if (kind == 8) { // RGB2HSV
            const uint32_t to = Pop32(), from = Pop32();
            const double r = r16(from), g = r16(from + 2), b = r16(from + 4), top = std::max({r, g, b}), range = top - std::min({r, g, b});
            double h = !range ? 0 : top == r ? (g - b) / range : top == g ? 2 + (b - r) / range : 4 + (r - g) / range;
            if (h < 0) h += 6;
            w16(to, static_cast<uint32_t>(h / 6 * 65535)), w16(to + 2, top ? static_cast<uint32_t>(range / top * 65535) : 0), w16(to + 4, static_cast<uint32_t>(top));
        } else fprintf(stderr, "macrecomp: Color Picker call %u is not done\n", kind);
        return true;
    }
    default: return false;
    }
}

void Trap(M68K &c, uint16_t t) {
    c.cycles += 400;
    const uint32_t sp = c.a[7], pc = c.pc;
    if (t == 0xA9F4) throw Quit{};
    const bool done = t & 0x800 ? QuickDrawTrap(c, t) || WindowTrap(c, t) || ResourceTrap(c, t) || SoundTrap(c, t) || Packages(c, t)
                                : MemoryTrap(c, t) || OsTrap(c, t);
    if (g_trace) {
        fprintf(stderr, "%u %06X %04X sp %06X:%d top %08X a0 %08X d0 %08X\n", g_ticks, pc, t, sp, static_cast<int>(c.a[7] - sp), r32(c.a[7]), c.a[0], c.d[0]);
    }
    if (!done) {
        fprintf(stderr, "macrecomp: trap %04X at %06X is not done (d0 %08X a0 %08X)\n", t, pc, c.d[0], c.a[0]);
        throw std::string("This part of the game needs a Mac Toolbox call that is not done yet (") + std::to_string(t) + ").";
    }
}

// --- starting ---

void Boot(const Config &config) {
    g_config = config;
    if (!g_mem) g_mem = static_cast<uint8_t *>(malloc(kMemorySize + 16));
    memset(g_mem, 0, kMemorySize + 16);
    g_cpu = {};
    g_ticks = 0;
    g_quit = s_inTick = false;
    s_vbl.clear();
    s_environment = 0;
    g_mouseDown = false, g_modifiers = 0;
    ResetSound();
    InitMemory(0x100000, 0x7F0000);

    static const std::vector<uint8_t> kNone;
    const auto &image = config.image ? *config.image : kNone;
    if (image.empty()) throw std::string("The disk image could not be read.");
    const auto files = ReadHfs(image, [&](const std::string &p) {
        const size_t slash = p.rfind('/');
        return p.substr(slash == std::string::npos ? 0 : slash + 1) == config.app || p.find("System Folder/Fonts/") != std::string::npos ||
               p == "System Folder/System";
    });
    g_app.clear();
    std::vector<std::vector<Resource>> fonts;
    for (const HfsFile &f : files) {
        const std::string name = f.path.substr(f.path.rfind('/') == std::string::npos ? 0 : f.path.rfind('/') + 1);
        if (name == config.app && f.type == OSType("APPL")) g_app = ParseResources(f.resourceFork);
        else fonts.push_back(ParseResources(f.resourceFork));
    }
    if (g_app.empty()) throw "The disk image has no application called \"" + config.app + "\".";

    // the program, where the translator had it (tools/layout.py)
    uint32_t at = 0x20000;
    std::map<int, uint32_t> base;
    std::map<int, const Resource *> code;
    for (const Resource &r : g_app) if (r.type == OSType("CODE")) code[r.id] = &r;
    if (!code.count(0) || code[0]->data.size() < 16) throw std::string("The application has no program in it.");
    for (auto &[id, r] : code) {
        if (id == 0) continue;
        base[id] = at;
        memcpy(g_mem + at, r->data.data(), r->data.size());
        at = (at + static_cast<uint32_t>(r->data.size()) + 0xFF) & ~0xFFu;
    }
    LoadResources();
    const auto &jump = code[0] ? FindResource(OSType("CODE"), 0)->data : g_app[0].data;
    auto j32 = [&](size_t a) { return (static_cast<uint32_t>(jump[a]) << 24) | (jump[a + 1] << 16) | (jump[a + 2] << 8) | jump[a + 3]; };
    const uint32_t below = j32(4), a5 = 0x50000 + below;
    uint32_t first = 0;
    for (size_t e = 16, n = 0; e + 8 <= jump.size(); e += 8, n++) {
        const int segment = (jump[e + 4] << 8) | jump[e + 5];
        const uint32_t to = base[segment] + 4 + static_cast<uint32_t>((jump[e] << 8) | jump[e + 1]), place = a5 + 32 + static_cast<uint32_t>(n) * 8;
        w16(place, static_cast<uint32_t>(segment)), w16(place + 2, 0x4EF9), w32(place + 4, to);
        if (!n) first = to;
    }
    w32(0x904, a5), w32(0x908, 0x50000), w16(0x900, 2), w16(0x28E, config.color ? 0x3FFF : 0x7FFF), w32(0x2AE, 0x3000);
    w16(0xBAA, 20), w32(0x2F0, 32), w32(0x2F4, 32), w8(0x260, 7), w16(0x144, 0xFFEF), w8(0x172, 0x80);
    w16(0x3F6, 94), w32(0x34E, 0x3100), w16(0x3100, 2); // (no open files)
    w8(0x3008, 1), w8(0x3009, 0x75);
    wstr(0x910, config.app, 31);
    InitQuickDraw();
    for (const auto &f : fonts) AddFonts(f);
    AddFonts(g_app);
    ToolboxInit();
    g_cpu.a[5] = a5;
    g_cpu.a[7] = 0x90000;
    g_cpu.budget = kCyclesPerTick;
    g_cpu.pc = first;
}
void RunApplication() {
    try {
        RunUntilReturn(g_cpu);
    } catch (const Quit &) {
    }
}

} // namespace macrecomp

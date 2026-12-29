// SPDX-License-Identifier: GPL-3.0-only
// The Sound Manager: channels that play sampled sounds from their queues of commands.
#include "toolbox.h"

#include <cstdio>

#include <algorithm>
#include <cmath>
#include <deque>
#include <mutex>

namespace macrecomp {

void ExpandMace3(const uint8_t *in, uint8_t *out, size_t packets);

namespace {
    struct Command {
        int cmd;
        uint32_t p1, p2;
    };
    struct Playing {
        std::vector<uint8_t> data;
        double at = 0, step = 0; // (samples of it a sample at 1 Hz of output: divided by the rate)
        bool on = false;
    };
    struct Channel {
        uint32_t address = 0, callback = 0;
        std::deque<Command> queue;
        Playing now;
        double volume = 1;
    };
    std::mutex s_lock;
    std::map<uint32_t, Channel> s_channels;
    struct Due {
        uint32_t channel, callback;
        Command command;
    };
    std::vector<Due> s_due;
    int s_level = 7;
} // namespace

static void Start(Channel &ch, uint32_t header) {
    header &= 0xFFFFFF;
    const uint32_t at = r32(header) ? r32(header) & 0xFFFFFF : header + 22, encode = r8(header + 20);
    uint32_t n = r32(header + 4);
    ch.now = {};
    if (encode == 0xFE) { // compressed: 3:1 packets
        const uint32_t frames = std::min(r32(header + 22), (kMemorySize - header) / 2);
        ch.now.data.resize(static_cast<size_t>(frames) * 6);
        ExpandMace3(g_mem + header + 64, ch.now.data.data(), frames);
    } else {
        n = std::min(n, kMemorySize - at);
        ch.now.data.assign(g_mem + at, g_mem + at + n);
    }
    ch.now.step = r32(header + 8) / 65536.0;
    ch.now.on = !ch.now.data.empty();
}
static void Do(Channel &ch, const Command &c) {
    switch (c.cmd) {
    case 3: ch.now.on = false; break;       // quiet
    case 4: ch.queue.clear(); break;        // flush
    case 13: s_due.push_back({ch.address, ch.callback, c}); break;
    case 43: ch.volume = (c.p1 & 0xFF) / 255.0; break; // ampCmd
    case 46: ch.volume = (c.p2 & 0xFFFF) / 256.0; break;
    case 80: case 81: Start(ch, c.p2); break;
    default: break;
    }
}
static void Advance(Channel &ch) {
    while (!ch.now.on && !ch.queue.empty()) {
        const Command c = ch.queue.front();
        ch.queue.pop_front();
        Do(ch, c);
    }
}

void MixAudio(int16_t *out, int frames, int rate) {
    std::lock_guard lock(s_lock);
    for (int i = 0; i < frames; i++) {
        double sum = 0;
        for (auto &[address, ch] : s_channels) {
            if (!ch.now.on) Advance(ch);
            Playing &p = ch.now;
            if (!p.on) continue;
            sum += (p.data[static_cast<size_t>(p.at)] - 128) * ch.volume;
            p.at += p.step / rate;
            if (p.at >= static_cast<double>(p.data.size())) p.on = false;
        }
        out[i] = static_cast<int16_t>(std::clamp(sum * 160 * std::sqrt(s_level / 7.0), -32768.0, 32767.0));
    }
}

void SoundTick() {
    std::vector<Due> due;
    {
        std::lock_guard lock(s_lock);
        due.swap(s_due);
    }
    for (const Due &d : due) {
        if (!d.callback) continue;
        const uint32_t p = NewPtr(8);
        w16(p, static_cast<uint32_t>(d.command.cmd)), w16(p + 2, d.command.p1), w32(p + 4, d.command.p2);
        Push32(d.channel);
        Push32(p); // (the command, by address: longer than four bytes)
        CallGuest(d.callback);
        DisposePtr(p);
    }
}

static Command ReadCommand(uint32_t p) {
    return {static_cast<int>(r16(p) & 0x7FFF), r16(p + 2), r32(p + 4)};
}

void ResetSound() {
    std::lock_guard lock(s_lock);
    s_channels.clear(), s_due.clear();
    s_level = 7;
}
void SetVolume(int level) {
    std::lock_guard lock(s_lock);
    s_level = std::clamp(level, 0, 7);
}

bool SoundTrap(M68K &c, uint16_t t) {
    switch (t) {
    case 0xA807: { // SndNewChannel
        const uint32_t callback = Pop32();
        Pop32(), Pop16();
        const uint32_t out = Pop32();
        if (!r32(out)) w32(out, NewPtr(1060));
        const uint32_t at = r32(out) & 0xFFFFFF;
        w32(at + 8, callback);
        std::lock_guard lock(s_lock);
        s_channels[at] = {};
        s_channels[at].address = at, s_channels[at].callback = callback;
        w16(c.a[7], 0);
        return true;
    }
    case 0xA801: { // SndDisposeChannel
        Pop16();
        const uint32_t at = Pop32() & 0xFFFFFF;
        std::lock_guard lock(s_lock);
        s_channels.erase(at);
        w16(c.a[7], 0);
        return true;
    }
    case 0xA803: case 0xA804: { // SndDoCommand, SndDoImmediate
        if (t == 0xA803) Pop16();
        const Command cmd = ReadCommand(Pop32());
        const uint32_t at = Pop32() & 0xFFFFFF;
        std::lock_guard lock(s_lock);
        auto it = s_channels.find(at);
        if (it != s_channels.end()) {
            if (t == 0xA804) Do(it->second, cmd);
            else it->second.queue.push_back(cmd);
        }
        w16(c.a[7], it == s_channels.end() ? static_cast<uint32_t>(-205) : 0);
        return true;
    }
    case 0xA806: { // SndControl
        const uint32_t cmd = Pop32();
        Pop16();
        if (r16(cmd) == 25) w32(cmd + 4, 0x00020000); // versionCmd
        if (r16(cmd) == 24) w16(cmd + 2, 1), w32(cmd + 4, 0x00000F00);
        w16(c.a[7], 0);
        return true;
    }
    case 0xA800: { // SoundDispatch, selector in d0
        if (c.d[0] == 0x00080010) { // Exp1to3
            Pop32(), Pop32(), Pop32(), Pop32();
            const uint32_t n = Pop32(), out = Pop32() & 0xFFFFFF, in = Pop32() & 0xFFFFFF;
            if (static_cast<uint64_t>(out) + static_cast<uint64_t>(n) * 6 < kMemorySize) ExpandMace3(g_mem + in, g_mem + out, n);
            return true;
        }
        if (c.d[0] == 0x00000010) { w32(c.a[7], 0x01000000); return true; } // MACEVersion
        fprintf(stderr, "macrecomp: SoundDispatch %08X is not done\n", c.d[0]);
        return true;
    }
    case 0xA9C8: Pop16(); return true; // SysBeep
    default: return false;
    }
}

} // namespace macrecomp

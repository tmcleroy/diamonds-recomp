// SPDX-License-Identifier: GPL-3.0-only
// The Memory Manager. Blocks never move unless they grow, so locking has nothing to do.
#include "toolbox.h"

#include <cstring>

namespace macrecomp {

static std::map<uint32_t, uint32_t> s_free, s_used; // address -> size (rounded)
static std::map<uint32_t, uint32_t> s_size;         // handle -> its data's size; pointer -> the same
static std::map<uint32_t, uint8_t> s_state;
static uint32_t s_freeBytes;

void InitMemory(uint32_t from, uint32_t to) {
    s_free.clear(), s_used.clear(), s_size.clear(), s_state.clear();
    s_free[from] = to - from;
    s_freeBytes = to - from;
}

static uint32_t Take(uint32_t size) {
    size = (size + 31) & ~15u;
    for (auto it = s_free.begin(); it != s_free.end(); ++it) {
        if (it->second >= size) {
            const uint32_t at = it->first, left = it->second - size;
            s_free.erase(it);
            if (left) {
                s_free[at + size] = left;
            }
            s_used[at] = size;
            s_freeBytes -= size;
            memset(g_mem + at, 0, size);
            return at;
        }
    }
    return 0;
}
static void Give(uint32_t at) {
    auto u = s_used.find(at);
    if (u == s_used.end()) {
        return;
    }
    uint32_t size = u->second;
    s_used.erase(u);
    s_freeBytes += size;
    auto next = s_free.lower_bound(at);
    if (next != s_free.end() && at + size == next->first) {
        size += next->second;
        next = s_free.erase(next);
    }
    if (next != s_free.begin()) {
        auto before = std::prev(next);
        if (before->first + before->second == at) {
            before->second += size;
            return;
        }
    }
    s_free[at] = size;
}

uint32_t NewPtr(uint32_t size) {
    const uint32_t p = Take(size);
    if (p) {
        s_size[p] = size;
    }
    return p;
}
void DisposePtr(uint32_t p) {
    s_size.erase(p & 0xFFFFFF);
    Give(p & 0xFFFFFF);
}
uint32_t NewHandle(uint32_t size) {
    const uint32_t p = Take(size);
    if (!p) {
        return 0;
    }
    const uint32_t h = Take(4);
    w32(h, p);
    s_size[h] = size;
    s_state[h] = 0;
    return h;
}
uint32_t HandleOf(const void *data, size_t size) {
    const uint32_t h = NewHandle(static_cast<uint32_t>(size));
    if (h && size) {
        memcpy(g_mem + deref(h), data, size);
    }
    return h;
}
void DisposeHandle(uint32_t h) {
    h &= 0xFFFFFF;
    if (!s_state.count(h)) {
        return;
    }
    Give(deref(h));
    Give(h);
    s_size.erase(h), s_state.erase(h);
}
uint32_t HandleSize(uint32_t h) {
    auto it = s_size.find(h & 0xFFFFFF);
    return it == s_size.end() ? 0 : it->second;
}
bool SetHandleSize(uint32_t h, uint32_t size) {
    h &= 0xFFFFFF;
    if (!s_state.count(h)) {
        return false;
    }
    const uint32_t old = deref(h), had = s_size[h];
    if (size + 16 > s_used[old]) {
        const uint32_t now = Take(size);
        if (!now) {
            return false;
        }
        memcpy(g_mem + now, g_mem + old, std::min(had, size));
        Give(old);
        w32(h, now);
    }
    s_size[h] = size;
    return true;
}
std::vector<uint8_t> HandleData(uint32_t h) {
    const uint8_t *p = g_mem + deref(h);
    return h ? std::vector<uint8_t>(p, p + HandleSize(h)) : std::vector<uint8_t>();
}

bool MemoryTrap(M68K &c, uint16_t t) {
    int err = 0;
    const uint32_t a0 = c.a[0] & 0xFFFFFF;
    switch (t & 0xF0FF) { // (the flag bits: clear, system heap)
    case 0xA01C: // FreeMem
    case 0xA061: // MaxBlock
        c.d[0] = std::min(s_freeBytes, 0x600000u);
        w16(0x220, 0);
        return true;
    case 0xA01D: // MaxMem
        c.d[0] = std::min(s_freeBytes, 0x600000u);
        c.a[0] = 0;
        w16(0x220, 0);
        return true;
    case 0xA01E: // NewPtr
        c.a[0] = NewPtr(c.d[0]);
        err = c.a[0] ? 0 : -108;
        break;
    case 0xA022: // NewHandle
        c.a[0] = NewHandle(c.d[0]);
        err = c.a[0] ? 0 : -108;
        break;
    case 0xA01F: DisposePtr(a0); break;
    case 0xA023: DisposeHandle(a0); break;
    case 0xA024: err = SetHandleSize(a0, c.d[0]) ? 0 : -108; break;
    case 0xA021: // GetPtrSize
    case 0xA025: // GetHandleSize
        c.d[0] = HandleSize(a0);
        w16(0x220, 0);
        c.Logic(c.d[0], 1);
        return true;
    case 0xA029: s_state[a0] |= 0x80; break;
    case 0xA02A: s_state[a0] &= 0x7F; break;
    case 0xA049: s_state[a0] |= 0x40; break;
    case 0xA04A: s_state[a0] &= 0xBF; break;
    case 0xA069:
        c.d[0] = s_state[a0];
        w16(0x220, 0);
        return true;
    case 0xA06A: s_state[a0] = static_cast<uint8_t>(c.d[0]); break;
    case 0xA02E: memmove(g_mem + (c.a[1] & 0xFFFFFF), g_mem + a0, c.d[0]); break;
    case 0xA02D: case 0xA036: case 0xA063: case 0xA064: break;
    default: return false;
    }
    w16(0x220, static_cast<uint16_t>(err));
    c.d[0] = static_cast<uint32_t>(err);
    c.Logic(c.d[0], 1);
    return true;
}

} // namespace macrecomp

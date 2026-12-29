// SPDX-License-Identifier: GPL-3.0-only
// The 68000's state and memory, as translated code uses them (tools/recomp.py writes that code). There is no
// interpreter: all of a program is translated ahead of time. The arithmetic helpers come from cps2recomp's m68k.h.
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace macrecomp {

constexpr uint32_t kMemorySize = 0x1000000; // (24-bit addresses: every address is inside)
extern uint8_t *g_mem;

struct M68K {
    uint32_t d[8] = {}, a[8] = {};
    uint32_t pc = 0;
    bool flagC = false, flagV = false, flagZ = false, flagN = false, flagX = false;
    uint64_t cycles = 0, budget = 0;
    unsigned depth = 0;
    static constexpr unsigned busWait = 0;
    void BusWait(uint32_t) {}
    static uint32_t PointerLoad(uint32_t, uint32_t value) {
        return value;
    }
    static constexpr uint32_t kMask[3] = {0xFF, 0xFFFF, 0xFFFFFFFF}, kSign[3] = {0x80, 0x8000, 0x80000000};
    static constexpr unsigned kBytes[3] = {1, 2, 4};

    uint16_t SR() const {
        return static_cast<uint16_t>(flagC | (flagV << 1) | (flagZ << 2) | (flagN << 3) | (flagX << 4));
    }
    void SetSR(uint16_t v) {
        flagC = v & 1, flagV = v & 2, flagZ = v & 4, flagN = v & 8, flagX = v & 16;
    }
    uint32_t Add(uint32_t x, uint32_t y, unsigned size, bool withX, bool keepZ) {
        const uint64_t sum = static_cast<uint64_t>(x & kMask[size]) + (y & kMask[size]) + (withX && flagX);
        const uint32_t result = static_cast<uint32_t>(sum) & kMask[size];
        flagC = flagX = (sum >> (kBytes[size] * 8)) & 1;
        flagV = (~(x ^ y) & (x ^ result) & kSign[size]) != 0;
        flagN = result & kSign[size];
        flagZ = keepZ ? (flagZ && result == 0) : result == 0;
        return result;
    }
    uint32_t Sub(uint32_t x, uint32_t y, unsigned size, bool withX, bool keepZ, bool setX = true) {
        const uint64_t difference = static_cast<uint64_t>(x & kMask[size]) - (y & kMask[size]) - (withX && flagX);
        const uint32_t result = static_cast<uint32_t>(difference) & kMask[size];
        flagC = (difference >> (kBytes[size] * 8)) & 1;
        if (setX) {
            flagX = flagC;
        }
        flagV = ((x ^ y) & (x ^ result) & kSign[size]) != 0;
        flagN = result & kSign[size];
        flagZ = keepZ ? (flagZ && result == 0) : result == 0;
        return result;
    }
    void Logic(uint32_t result, unsigned size) {
        flagN = result & kSign[size];
        flagZ = (result & kMask[size]) == 0;
        flagV = flagC = false;
    }
    // kind: 0 arithmetic shift, 1 logical shift, 2 rotate through X, 3 rotate
    uint32_t Shift(unsigned kind, bool left, uint32_t value, unsigned count, unsigned size) {
        const uint32_t sign = kSign[size];
        value &= kMask[size];
        flagV = false;
        flagC = kind == 2 ? flagX : false;
        for (unsigned i = 0; i < count; i++) {
            const bool out = left ? (value & sign) : (value & 1);
            uint32_t in = 0;
            switch (kind) {
            case 0: in = left ? 0 : (value & sign); break;
            case 1: break;
            case 2: in = flagX ? (left ? 1 : sign) : 0; break;
            default: in = out ? (left ? 1 : sign) : 0; break;
            }
            const uint32_t before = value;
            value = (left ? (value << 1) | in : (value >> 1) | in) & kMask[size];
            if (kind == 0 && ((before ^ value) & sign)) {
                flagV = true;
            }
            flagC = out;
            if (kind != 3) {
                flagX = out;
            }
        }
        flagN = value & sign;
        flagZ = value == 0;
        return value;
    }
    void Divide(int reg, uint32_t source, bool isSigned);
};

// Runs from pc until control comes back to kReturn (a ProcPtr called from the Toolbox) or the program quits
constexpr uint32_t kReturn = 0x1F00;
void RunUntilReturn(M68K &c);
void Trap(M68K &c, uint16_t trap);

using NativeFn = void (*)(M68K &);
struct NativeEntry {
    uint32_t address;
    NativeFn fn;
};
struct NativeCode {
    const NativeEntry *entries;
    size_t entryCount;
};
void SetNativeCode(const NativeCode &code);

namespace native {
    constexpr unsigned kMaxDepth = 64;
    [[noreturn]] void NotHere(M68K &c, uint32_t routine);

    inline uint32_t R8(M68K &, uint32_t a) {
        return g_mem[a & 0xFFFFFF];
    }
    inline uint32_t R16(M68K &, uint32_t a) {
        const uint8_t *p = g_mem + (a & 0xFFFFFF);
        return static_cast<uint32_t>((p[0] << 8) | p[1]);
    }
    inline uint32_t R32(M68K &, uint32_t a) {
        const uint8_t *p = g_mem + (a & 0xFFFFFF);
        return (static_cast<uint32_t>(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
    }
    inline void W8(M68K &, uint32_t a, uint32_t v) {
        g_mem[a & 0xFFFFFF] = static_cast<uint8_t>(v);
    }
    inline void W16(M68K &, uint32_t a, uint32_t v) {
        uint8_t *p = g_mem + (a & 0xFFFFFF);
        p[0] = static_cast<uint8_t>(v >> 8), p[1] = static_cast<uint8_t>(v);
    }
    inline void W32(M68K &, uint32_t a, uint32_t v) {
        uint8_t *p = g_mem + (a & 0xFFFFFF);
        p[0] = static_cast<uint8_t>(v >> 24), p[1] = static_cast<uint8_t>(v >> 16);
        p[2] = static_cast<uint8_t>(v >> 8), p[3] = static_cast<uint8_t>(v);
    }
    inline uint32_t P8(M68K &c, uint32_t a) {
        return R8(c, a);
    }
    inline uint32_t P16(M68K &c, uint32_t a) {
        return R16(c, a);
    }
    inline uint32_t P32(M68K &c, uint32_t a) {
        return R32(c, a);
    }
    inline uint32_t S8(uint32_t v) {
        return static_cast<uint32_t>(static_cast<int8_t>(v));
    }
    inline uint32_t S16(uint32_t v) {
        return static_cast<uint32_t>(static_cast<int16_t>(v));
    }
    inline void Set8(uint32_t &reg, uint32_t v) {
        reg = (reg & 0xFFFFFF00) | (v & 0xFF);
    }
    inline void Set16(uint32_t &reg, uint32_t v) {
        reg = (reg & 0xFFFF0000) | (v & 0xFFFF);
    }
} // namespace native
} // namespace macrecomp

// How a translated routine's control flow is written (as cps2recomp's native.h)
#define BLOCK(label, address)                                                                                          \
    label:                                                                                                             \
    if (c.cycles >= c.budget) {                                                                                        \
        c.pc = address;                                                                                                \
        return;                                                                                                        \
    }
#define LEAVE(address)                                                                                                 \
    do {                                                                                                               \
        c.pc = address;                                                                                                \
        return;                                                                                                        \
    } while (0)
#define GOTO(label, address) goto label
#define FALL(address)
#define CALL(fn, address, label, back)                                                                                 \
    do {                                                                                                               \
        c.pc = address;                                                                                                \
        if (c.depth >= macrecomp::native::kMaxDepth) {                                                                 \
            return;                                                                                                    \
        }                                                                                                              \
        c.depth++;                                                                                                     \
        fn(c);                                                                                                         \
        c.depth--;                                                                                                     \
        if (c.pc != back) {                                                                                            \
            return;                                                                                                    \
        }                                                                                                              \
        goto label;                                                                                                    \
    } while (0)
#define CALL_AWAY(fn, address) LEAVE(address)

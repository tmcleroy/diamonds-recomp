// SPDX-License-Identifier: GPL-3.0-only
#include "../toolbox/toolbox.h"

#include <cstdio>
#include <unordered_map>

namespace macrecomp {

uint8_t *g_mem = nullptr;
static std::unordered_map<uint32_t, NativeFn> s_blocks;

void SetNativeCode(const NativeCode &code) {
    s_blocks.clear();
    for (size_t i = 0; i < code.entryCount; i++) {
        s_blocks[code.entries[i].address] = code.entries[i].fn;
    }
}

void M68K::Divide(int reg, uint32_t source, bool isSigned) {
    flagC = false;
    source &= 0xFFFF;
    if (!source) { // (the real one takes the zero-divide exception; the game has no handler)
        fprintf(stderr, "macrecomp: divide by zero near %06X\n", pc);
        flagN = flagZ = flagV = false;
        return;
    }
    if (isSigned) {
        const int64_t x = static_cast<int32_t>(d[reg]), y = static_cast<int16_t>(source), q = x / y, r = x % y;
        flagV = q != static_cast<int16_t>(q);
        flagN = flagV || q < 0;
        flagZ = !flagV && q == 0;
        if (!flagV) {
            d[reg] = static_cast<uint16_t>(q) | (static_cast<uint32_t>(static_cast<uint16_t>(r)) << 16);
        }
    } else {
        const uint32_t q = d[reg] / source, r = d[reg] % source;
        flagV = q > 0xFFFF;
        flagN = flagV || (q & 0x8000);
        flagZ = !flagV && q == 0;
        if (!flagV) {
            d[reg] = q | (r << 16);
        }
    }
}

void native::NotHere(M68K &c, uint32_t routine) {
    fprintf(stderr, "macrecomp: %06X is not in routine %06X\n", c.pc, routine);
    abort();
}

void RunUntilReturn(M68K &c) {
    const unsigned depth = c.depth;
    c.depth = 0;
    while ((c.pc & 0xFFFFFF) != kReturn) {
        if (c.cycles >= c.budget) {
            Tick();
        }
        auto it = s_blocks.find(c.pc & 0xFFFFFF);
        if (it == s_blocks.end()) {
            if (native::R16(c, c.pc) == 0x4EF9) { // (the jump table's jmp)
                c.pc = native::R32(c, c.pc + 2);
                continue;
            }
            if (c.pc >= 0x2000 && c.pc < 0x3000 * 4) { // (a trap's address, from GetTrapAddress, called)
                const uint16_t trap = static_cast<uint16_t>(0xA000 | ((c.pc - 0x2000) / 4));
                c.pc = native::R32(c, c.a[7]);
                c.a[7] += 4;
                Trap(c, trap);
                continue;
            }
            fprintf(stderr, "macrecomp: no translated code at %06X (add it to games/<id>/entries.txt)\n", c.pc);
            abort();
        }
        c.pc &= 0xFFFFFF;
        it->second(c);
    }
    c.depth = depth;
}

} // namespace macrecomp

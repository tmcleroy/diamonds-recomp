// SPDX-License-Identifier: GPL-3.0-only
// The programs this port has the translated code of. `hash`: FNV-1a of the CODE resources, in the file's order.
#pragma once
#include "../../macrecomp/cpu/cpu.h"
#include <vector>

struct GameInfo {
    const char *id, *title, *app;
    uint64_t hash;
    const macrecomp::NativeCode *code;
    std::vector<uint32_t> save; // the game's own routines that write its settings and scores, which it runs only when it quits
};
const std::vector<GameInfo> &Games();

// SPDX-License-Identifier: GPL-3.0-only
#include "games.h"

namespace diamonds { extern const macrecomp::NativeCode kCode; }
namespace more_diamonds { extern const macrecomp::NativeCode kCode; }

const std::vector<GameInfo> &Games() {
    static const std::vector<GameInfo> games = {
        {"diamonds", "Diamonds", "Diamonds", 0x3f95ed3a9010b9eb, &diamonds::kCode, {0x226EC, 0x23368}, -0x5A6},
        {"more_diamonds", "More Diamonds", "More Diamonds", 0x36ca48a4d8e983e9, &more_diamonds::kCode, {0x226EC, 0x23368}, -0x5A6},
    };
    return games;
}

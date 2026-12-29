#!/bin/zsh
# SPDX-License-Identifier: GPL-3.0-only
# check.sh IMAGE: both games, in colour and in black and white, headless, with made-up play to the game over. Fails when a
# run stops, meets something the Toolbox lacks, isn't the same twice, or shows a picture that is all one colour.
cd "$(dirname "$0")/.." || exit 1
play() { # game mode seed out
    mkdir -p "$4"
    python3 -c '
import random, sys
random.seed(int(sys.argv[1])); t = 440
print("200:c " + sys.argv[2], end="")
while t < 15000:
    k, n = random.choice(["7B 28", "7C 29"]), random.randint(10, 120)
    print(";%d:d %s;%d:u %s" % (t, k, t + n, k), end=""); t += n + random.randint(1, 20)
for i in range(1, 8): print(";%d:s %s/%d.png" % (i * 2000, sys.argv[3], i), end="")
' $3 "$([ $2 = color ] && echo 512 287 || echo 462 233)" "$4" > "$4/script"
    perl -e 'alarm 60; exec @ARGV' build/mac/diamonds --image "$IMAGE" --home "$4" --game $1 --$2 --headless 15000 --sound "$4/sound" --do "$(cat "$4/script")" > "$4/log" 2>&1
}
one() { # game mode seed
    a="$OUT/$1-$2-$3-a"; b="$OUT/$1-$2-$3-b"; bad=0
    play $1 $2 $3 "$a" && play $1 $2 $3 "$b" || { echo "FAIL $1 $2 $3: it stopped: $(tail -1 "$a/log")"; return 1; }
    if grep -q "not done\|divide\|could not" "$a/log"; then echo "FAIL $1 $2 $3: $(grep -m1 "not done\|divide\|could not" "$a/log")"; bad=1; fi
    for f in 1.png 2.png 3.png 4.png 5.png 6.png 7.png sound "$([ $1 = diamonds ] && echo Diamonds || echo More Diamonds).save"; do
        cmp -s "$a/$f" "$b/$f" || { echo "FAIL $1 $2 $3: $f differs between two runs"; bad=1; }
        [ $(stat -f %z "$a/$f" 2>/dev/null || stat -c %s "$a/$f") -gt $([[ $f = *.save ]] && echo 400 || echo 600) ] || { echo "FAIL $1 $2 $3: $f is all but empty"; bad=1; }
    done
    return $bad
}
if [ "$1" = --one ]; then IMAGE=$2 OUT=$3; one $4 $5 $6; exit; fi
IMAGE=${1:?usage: tools/check.sh IMAGE}
OUT=$(mktemp -d); trap 'rm -rf "$OUT"' EXIT
for game in diamonds more_diamonds; do for mode in color bw; do for seed in 1 2 3; do echo $game $mode $seed; done; done; done |
    xargs -P 4 -L 1 tools/check.sh --one "$IMAGE" "$OUT" && echo "ok: 2 games, 2 screens, 3 plays each, twice"

#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Lays an application's CODE resources out at the fixed addresses the runtime uses (toolbox/system.cpp has the
same rules), for the translator: layout.py app.rsrc out_dir"""
import struct, sys, os
CODE_BASE = 0x20000

def resources(d):
    do, mo, dl, ml = struct.unpack('>4I', d[:16]); m = d[mo:mo+ml]
    tl = struct.unpack('>H', m[24:26])[0]; n = struct.unpack('>H', m[tl:tl+2])[0] + 1
    for i in range(n):
        t, c, ro = struct.unpack('>4sHH', m[tl+2+8*i:tl+10+8*i])
        for j in range(c+1):
            rid, no, ao = struct.unpack('>hHI', m[tl+ro+12*j:tl+ro+12*j+8]); ao &= 0xFFFFFF
            l = struct.unpack('>I', d[do+ao:do+ao+4])[0]
            yield t, rid, d[do+ao+4:do+ao+4+l]

def main():
    d = open(sys.argv[1], 'rb').read(); out = sys.argv[2]; os.makedirs(out, exist_ok=True)
    code = {i: b for t, i, b in resources(d) if t == b'CODE'}
    mem = bytearray(0x40000); at = CODE_BASE; base = {}
    for i in sorted(k for k in code if k):
        base[i] = at; mem[at:at+len(code[i])] = code[i]; at = (at + len(code[i]) + 0xFF) & ~0xFF
    above, below, jts, jto = struct.unpack('>4I', code[0][:16]); entries = []
    for j in range(jts // 8):
        off, op, seg, trap = struct.unpack('>4H', code[0][16+8*j:24+8*j])
        if trap == 0xA9F0: entries.append(base[seg] + 4 + off)
        else: print('odd jump table entry', j, hex(off), hex(op), hex(seg), hex(trap))
    struct.pack_into('>I', mem, 4, entries[0])
    open(out + '/program.bin', 'wb').write(mem[:at])
    open(out + '/entries.txt', 'w').write(''.join('%06X\n' % e for e in entries))
    print('A5 above %x below %x, %d entries' % (above, below, len(entries)), {k: hex(v) for k, v in base.items()}, 'end', hex(at))
main()

#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""From the player's disk image to C++: translate.py IMAGE id=Application ...
Takes each application's resource fork out of the image (an HFS disk), lays its program out (layout.py) and translates
it (recomp.py) into work/<id>/gen. Nothing it writes may be committed or shared."""
import os, struct, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__))


def hfs_files(d):
    """(name, resource fork) of the files in an HFS volume"""
    mdb = d[1024:1186]
    if mdb[:2] != b'BD':
        sys.exit('not an HFS disk image')
    block = struct.unpack('>I', mdb[20:24])[0]
    first = struct.unpack('>H', mdb[28:30])[0] * 512

    def extents(e, size):
        out = b''
        for i in range(0, len(e), 4):
            at, n = struct.unpack('>HH', e[i:i + 4])
            out += d[first + at * block:first + (at + n) * block]
        return out[:size] if len(out) >= size else None

    over = extents(mdb[134:146], struct.unpack('>I', mdb[130:134])[0])
    cat = extents(mdb[150:162], struct.unpack('>I', mdb[146:150])[0])

    def leaves(t):
        node = struct.unpack('>I', t[24:28])[0]
        while node:
            n = t[node * 512:(node + 1) * 512]
            for i in range(struct.unpack('>H', n[10:12])[0]):
                a, b = struct.unpack('>H', n[510 - 2 * i:512 - 2 * i])[0], struct.unpack('>H', n[508 - 2 * i:510 - 2 * i])[0]
                yield n[a:b]
            node = struct.unpack('>I', n[:4])[0]

    more = {}
    for r in leaves(over):
        kind, number, start = r[1], struct.unpack('>I', r[2:6])[0], struct.unpack('>H', r[6:8])[0]
        if kind == 0xFF:
            more.setdefault(number, []).append((start, r[8:20]))
    for r in leaves(cat):
        name, data = r[7:7 + r[6]].decode('mac_roman'), r[(r[0] + 2) & ~1:]
        if data[0] == 2:
            number, size = struct.unpack('>I', data[20:24])[0], struct.unpack('>I', data[36:40])[0]
            yield name, extents(data[86:98] + b''.join(e for _, e in sorted(more.get(number, []))), size)


def main():
    files = {}
    for name, fork in hfs_files(open(sys.argv[1], 'rb').read()):
        if fork:
            files[name] = fork
    for arg in sys.argv[2:]:
        name, app = arg.split('=')
        if app not in files:
            sys.exit('the image has no "%s"' % app)
        work = os.path.join('work', name)
        os.makedirs(work, exist_ok=True)
        if os.path.exists(work + '/guess.txt'):
            os.remove(work + '/guess.txt')  # (recomp.py adds to it: every run is to give the same code)
        with open(work + '/app.rsrc', 'wb') as f:
            f.write(files[app])
        subprocess.check_call([sys.executable, HERE + '/layout.py', work + '/app.rsrc', work])
        subprocess.check_call([sys.executable, HERE + '/recomp.py', '--namespace', name, '--program', work + '/program.bin', '--entries',
                               work + '/entries.txt', '--out', work + '/gen', '--guess', work + '/guess.txt', '--list', work + '/list.txt'])


main()

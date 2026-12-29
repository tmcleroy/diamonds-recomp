# SPDX-License-Identifier: GPL-3.0-only
"""Program bytes no instruction covers: coverage.py work/<id>"""
import sys; import m68k
d=sys.argv[1]; mem=open(d+'/program.bin','rb').read(); end=0x20004; tot=0
for l in open(d+'/list.txt'):
    a=int(l[1:7],16)
    if a>end:
        tot+=a-end
        if a-end>6: print('gap %X-%X %d %s'%(end,a,a-end,bytes(b if 31<b<127 else 46 for b in mem[end:end+60]).decode()), mem[end:end+12].hex())
    end=max(end,a+m68k.decode(mem,a).length)
print(tot,'bytes of', len(mem)-0x20004)

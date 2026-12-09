# Names guest addresses with the function names (tools/regions.py: names.txt, else dtk symbols): "addr  function+offset".
# usage: python tools/addr2sym.py ADDR...   (hex, e.g. 802C3FA8)
import bisect
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from regions import REFERENCE      # noqa: E402

syms = []
if REFERENCE.names():      # "ADDR SIZE NAME"
    for ln in open(REFERENCE.names(), encoding='utf-8'):
        p = ln.split()
        if len(p) >= 3 and re.fullmatch(r'[0-9A-Fa-f]{8}', p[0]) and int(p[1], 16):
            syms.append((int(p[0], 16), int(p[1], 16), p[2]))
else:                      # dtk symbols.txt
    pat = re.compile(r'(\S+) = \.\w+:0x([0-9A-Fa-f]{8}); // type:\w+ size:0x([0-9A-Fa-f]+)')
    for ln in open(REFERENCE.symbols(), encoding='utf-8'):
        m = pat.match(ln)
        if m and int(m.group(3), 16):
            syms.append((int(m.group(2), 16), int(m.group(3), 16), m.group(1)))
syms.sort()
starts = [s[0] for s in syms]
for arg in sys.argv[1:]:
    a = int(arg, 16)
    i = bisect.bisect_right(starts, a) - 1
    while i >= 0 and not (syms[i][0] <= a < syms[i][0] + syms[i][1]):
        i -= 1
        if i >= 0 and a - syms[i][0] > 0x100000:
            i = -1
    print(f'{a:08x}  ' + (f'{syms[i][2]}+{a - syms[i][0]:#x}' if i >= 0 else '?'))

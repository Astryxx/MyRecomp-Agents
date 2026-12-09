"""Prints an Attrib refspec string ("0x<class>0x<collection>") for the debug Lua tools:
    python -I tools/refspec.py <class name> <collection name>
Class names hash lowercased, collection names as written (FNV-1)."""
import sys


def fnv1(s):
    h = 0x811C9DC5
    for c in s.encode():
        h = (h * 0x01000193) & 0xFFFFFFFF
        h ^= c
    return h


print('0x%08X0x%08X' % (fnv1(sys.argv[1].lower()), fnv1(sys.argv[2])))

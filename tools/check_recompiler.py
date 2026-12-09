"""Checks that the exe's recompiler (runtime/module/recompiler.cpp) writes the same code as
tools/recomp.py.

  python tools/build_generated.py          (tools/recomp.py's output in generated/<ns>/)
  python tools/check_recompiler.py [GAMEID]

Runs out/MyRecompAgents.exe --dump-recomp into out/<id>/recomp_check/ and compares every
file with generated/<ns>/. recomp.py puts a "// name" comment before each named function;
the exe has no names, so those lines are left out of the comparison. Nothing else may
differ.
"""
import os
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from regions import ROOT, by_id, REFERENCE   # noqa: E402


def strip_names(text):
    lines = text.split('\n')
    out = [ln for k, ln in enumerate(lines)
           if not (ln.startswith('// ') and k + 1 < len(lines) and lines[k + 1].startswith('PPC_GEN_FUNC('))]
    return '\n'.join(out)


def main():
    region = by_id(sys.argv[1]) if len(sys.argv) > 1 else REFERENCE
    dump = region.out('recomp_check')
    shutil.rmtree(dump, ignore_errors=True)
    exe = os.path.join(ROOT, 'out', 'MyRecompAgents.exe')
    subprocess.check_call([exe, '--nobox', '--data', region.data_dir(), '--dump-recomp', dump], cwd=os.path.join(ROOT, 'out'))
    ref_dir = os.path.join(ROOT, 'generated', region.ns)
    bad = 0
    names = sorted(f for f in os.listdir(dump))
    for f in names:
        mine = open(os.path.join(dump, f), newline='\n').read()
        ref_path = os.path.join(ref_dir, f)
        if not os.path.exists(ref_path):
            print(f'{f}: only the exe writes it ({len(mine)} bytes)')
            continue
        ref = strip_names(open(ref_path, newline='\n').read())
        if mine != ref:
            bad += 1
            a, b = mine.split('\n'), ref.split('\n')
            k = next((k for k in range(min(len(a), len(b))) if a[k] != b[k]), min(len(a), len(b)))
            print(f'{f}: DIFFERS at line {k + 1}\n  exe:     {a[k] if k < len(a) else "<end>"}\n  recomp.py: {b[k] if k < len(b) else "<end>"}')
    missing = [f for f in os.listdir(ref_dir) if f.startswith('ppc_recomp') and f not in names]
    for f in missing:
        bad += 1
        print(f'{f}: missing from the exe output')
    print(f'{len(names)} files compared, {bad} differ')
    shutil.rmtree(dump, ignore_errors=True)
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()

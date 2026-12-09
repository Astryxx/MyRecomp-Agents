"""Client for the runtime's live control port (--control <port>, runtime/input/control.cpp).

    python -I tools/rctl.py
    "<cmd>; <cmd>; ..." [--port 26800] [--out out]

Commands are input-script lines without the frame number ("press A", "point 0.1 -0.2",
"stick 0 100"), sent one after another. Extra client-side commands:
    wait <fields>        wait that many video fields (60 per second)
    until <field>        wait until the game reaches that field
    tap <button> [n]     press, hold n fields (default 6), release
    shot <name>          screenshot; waits for the file and writes <out>/<name>.png
    frame                print the current field
    peek <addr> [n]      print n big-endian words of guest memory from addr (hex)
    screens              print the Flash screens loaded now (popups, dialogs, menus)
    lua <code>           compile with tools/luamini.py ('|' separates statements) and run it
                         in the game's Lua state at the next frame
    luafile <path>       the same with a file (tools/scripts/lua/*.lua)
"""
import argparse
import os
import socket
import time


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('cmds')
    ap.add_argument('--port', type=int, default=26800)
    ap.add_argument('--out', default=os.path.join(os.path.dirname(__file__), '..', 'out'))
    a = ap.parse_args()
    s = socket.create_connection(('127.0.0.1', a.port))
    rf = s.makefile('r')

    def send(line):
        s.sendall((line + '\n').encode())
        return rf.readline().strip()

    def field():
        return int(send('frame'))

    def wait_fields(n):
        end = field() + n
        while field() < end:
            time.sleep(0.01)

    for cmd in a.cmds.split(';'):
        w = cmd.split()
        if not w:
            continue
        op = w[0]
        if op == 'wait':
            wait_fields(int(w[1]))
        elif op == 'until':
            while field() < int(w[1]):
                time.sleep(0.05)
        elif op == 'tap':
            hold = int(w[2]) if len(w) > 2 else 6
            send(f'press {w[1]}')
            send(f'+{hold} release {w[1]}')
            wait_fields(hold + 2)
        elif op in ('lua', 'luafile'):
            import importlib.util
            spec = importlib.util.spec_from_file_location('luamini', os.path.join(os.path.dirname(__file__), 'luamini.py'))
            lm = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(lm)
            code = cmd.strip()[4:].replace('|', chr(10)) if op == 'lua' else open(w[1], encoding='utf-8').read()
            print(send('luab ' + lm.compile_hex(code)))
        elif op == 'frame':
            print(field())
        elif op in ('peek', 'screens'):
            print(cmd.strip(), '->', send(cmd.strip()))
        elif op == 'shot':
            bmp = os.path.join(a.out, w[1] + '.bmp')
            if os.path.exists(bmp):
                os.remove(bmp)
            send(f'shot {w[1]}')
            for _ in range(500):
                if os.path.exists(bmp) and os.path.getsize(bmp) > 0:
                    break
                time.sleep(0.02)
            time.sleep(0.1)
            try:
                from PIL import Image
                Image.open(bmp).save(os.path.join(a.out, w[1] + '.png'))
                print('shot', os.path.abspath(os.path.join(a.out, w[1] + '.png')))
            except Exception as e:  # noqa: BLE001
                print('shot failed', e)
        else:
            send(cmd.strip())


if __name__ == '__main__':
    main()

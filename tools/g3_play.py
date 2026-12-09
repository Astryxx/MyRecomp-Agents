"""Scripted story playthrough (g3): drives a running game through the control port to the end.

Each step completes the most advanced open lead, as the casebook's LeadSkipMode does
(scripts/lua/g3_skip.lua), or opens the next case. Cutscenes play out: dialogue and clue
moments get A after a few seconds to read, reward dialogs get their DONE button. When the
story continues in another world, the player is sent there (scripts/lua/worldchange.lua).
The game is saved at the start of each phase. Screenshots are taken whenever the Flash
screens change and during long cutscenes. Stops when the story is finished (phase 16: after
the ending, the credits and the reward, with a post-game save), when nothing is left to do,
when a skip fails inside the game, after --steps lead steps, or after --max-min minutes.
The leads still open after the ending are post-game extras: completing them by force leaves
a cutscene lock behind, so they are never stepped.

Start the game first with a control port and a NAND you can lose, for example
    MyRecompAgents.exe --skip-launcher --data <installed game> --nand nand_g3 --control 26800
and load a save (or start a new game). Then:
    python -I tools/g3_play.py --tag p2 [--steps 200] [--max-min 30] [--saved-phase 2]

Output, under out/: g3shots/<tag>_NNN.png, g3_journal.txt (what was done, with times) and,
for each phase save, a copy in saves/g3_phase<N>.
Nothing here contains game data; the shots and saves are game data and are not shared.
"""
import argparse
import importlib.util
import os
import re
import shutil
import socket
import time

HERE = os.path.dirname(os.path.abspath(__file__))
RECOMP = os.path.dirname(HERE)
LUA_DIR = os.path.join(HERE, 'scripts', 'lua')
TITLE_DATA = os.path.join('title', '00010000', '52365145', 'data')  # R6QE69's save folder

_spec = importlib.util.spec_from_file_location('luamini', os.path.join(HERE, 'luamini.py'))
luamini = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(luamini)


def fnv1(text):
    h = 0x811C9DC5
    for c in text.encode():
        h = (h * 0x01000193) & 0xFFFFFFFF
        h ^= c
    return h


def refspec(cls, name):
    return '0x%08X0x%08X' % (fnv1(cls), fnv1(name))


# The level each phase's story continues in (Phases.PhaseData: the level with bAdvance), and
# the exterior location to send the player to. Level refspecs are as the game reports them.
LEVELS = {'ms': '0xA5DCD4850x96F7CC1D', 'hq': '0xA5DCD4850x69772224', 'ski': '0xA5DCD4850x247071D4',
          'ind': '0xA5DCD4850x9C2F261C', 'zoe': '0xA5DCD4850x405DC1D5', 'bdwlk': '0xA5DCD4850x87D12F18',
          'temple': '0xA5DCD4850x8A791CDA'}
LOCATIONS = {'ms': 'mainstreet', 'hq': 'hq_exterior', 'ski': 'ski_lodge_exterior', 'ind': 'industrial_exterior',
             'zoe': 'zoe_exterior', 'bdwlk': 'boardwalk_exterior', 'temple': 'temple_exterior'}
PHASE_LEVEL = {1: 'ms', 2: 'ms', 3: 'hq', 4: 'ms', 5: 'ski', 6: 'hq', 7: 'ind', 8: 'ind', 9: 'ind', 10: 'hq',
               11: 'ms', 12: 'zoe', 13: 'bdwlk', 14: 'bdwlk', 15: 'temple'}

TALK_READ_S = 6      # seconds to leave a dialogue line up before A
POPUP_READ_S = 4     # the same for clue moments, info cards and reward dialogs
CUTSCENE_STUCK_S = 150  # then A every STUCK_TAP_S, in case a line waits for it
STUCK_TAP_S = 15
SKIP_JOB_S = 60         # a skip job still "running" after this failed inside the game
SAVE_RETRY_S = 120
FINAL_PHASE = 16        # Phases.PhaseData: phase 16 starts with the ending; the story is done


class Game:
    """The control port (runtime/input/control.cpp) plus the game log, where Lua errors land."""

    def __init__(self, port, out):
        self.sock = socket.create_connection(('127.0.0.1', port))
        self.rf = self.sock.makefile('r')
        self.out = out
        self.log = os.path.join(out, 'MyRecompAgents.log')

    def send(self, line):
        self.sock.sendall((line + '\n').encode())
        return self.rf.readline().strip()

    def wait(self, fields):
        end = int(self.send('frame')) + fields
        while int(self.send('frame')) < end:
            time.sleep(0.02)

    def tap(self, button):
        self.send('nopoint')
        self.send(f'press {button}')
        self.send(f'+6 release {button}')
        self.wait(10)

    def click(self, x, y):
        # settle the pointer over the spot (two nearby positions, so the UI sees it move), then A
        self.send(f'point {x} {y}')
        self.wait(20)
        self.send(f'point {x + 0.01} {y + 0.01}')
        self.wait(20)
        self.send('press A')
        self.send('+6 release A')
        self.wait(30)
        self.send('nopoint')

    def screens(self):
        r = self.send('screens')
        return [] if r == 'none' else [x.split('=')[0] for x in r.split(', ')]

    def lua(self, code, fields=20):
        """Runs code at the next frame; returns the log lines it produced (errors land there)."""
        pos = os.path.getsize(self.log)
        self.send('luab ' + luamini.compile_hex(code))
        self.wait(fields)
        time.sleep(0.2)
        with open(self.log, 'rb') as f:
            f.seek(pos)
            text = f.read().decode('utf-8', 'replace')
        return [ln for ln in text.splitlines() if 'lua' in ln.lower()]

    def shot(self, path):
        name = 'g3_tmp_shot'
        bmp = os.path.join(self.out, name + '.bmp')
        if os.path.exists(bmp):
            os.remove(bmp)
        self.send('shot ' + name)
        for _ in range(300):
            if os.path.exists(bmp) and os.path.getsize(bmp) > 0:
                break
            time.sleep(0.02)
        time.sleep(0.15)
        from PIL import Image
        Image.open(bmp).convert('RGB').save(path)
        os.remove(bmp)


def read_lua(name):
    with open(os.path.join(LUA_DIR, name), encoding='utf-8') as f:
        return f.read()


def parse_status(lines):
    for ln in lines:
        m = re.search(r'STATUS (.*)', ln)
        if not m:
            continue
        s = m.group(1)
        st = dict(re.findall(r'(\w+)=(\S+)', s.split(' ev=')[0]))
        st['open'] = s.split(' open=[', 1)[1].rstrip(']') if ' open=[' in s else ''
        ev = re.search(r' ev=\[([^\]]*)\]', s)
        events = ev.group(1).split(',') if ev and ev.group(1) else []
        st['pending'] = [e for e in events if e.startswith('case:') and not e.endswith('!')]
        st['raw'] = s
        return st
    return None


def phase_number(st):
    try:
        return int(float(st['phase']))
    except ValueError:  # 'nil' before the first phase starts
        return 0


class Player:
    def __init__(self, game, args):
        self.g = game
        self.a = args
        self.status_lua = read_lua('g3_status.lua')
        self.skip_lua = read_lua('g3_skip.lua')
        self.world_lua = read_lua('worldchange.lua')
        self.shots = os.path.join(game.out, 'g3shots')
        os.makedirs(self.shots, exist_ok=True)
        self.journal = os.path.join(game.out, 'g3_journal.txt')
        self.save_dir = os.path.join(game.out, args.nand, TITLE_DATA)
        self.n_shot = 0

    def note(self, msg):
        line = time.strftime('%H:%M:%S ') + msg
        print(line, flush=True)
        with open(self.journal, 'a', encoding='utf-8') as f:
            f.write(line + '\n')

    def shot(self):
        self.n_shot += 1
        path = os.path.join(self.shots, f'{self.a.tag}_{self.n_shot:03d}.png')
        try:
            self.g.shot(path)
        except Exception as e:  # noqa: BLE001 (a missed shot must not stop the run)
            self.note(f'shot {path} failed: {e}')

    def status(self):
        return parse_status(self.g.lua(self.status_lua, fields=4))

    def save_mtime(self):
        try:
            return max(os.path.getmtime(os.path.join(self.save_dir, f)) for f in os.listdir(self.save_dir))
        except (OSError, ValueError):
            return 0

    def save(self, phase):
        """Pause -> Save Game -> slot 1. Returns False when the save file did not change
        (the pause menu is closed in some states, for example during the credits)."""
        before = self.save_mtime()
        g = self.g
        g.tap('MINUS')
        g.wait(80)
        g.click(0, 0.1)
        g.wait(200)
        g.tap('A')
        g.wait(60)
        g.send('nopoint')
        g.tap('MINUS')
        g.wait(60)
        if self.save_mtime() <= before:
            self.note(f'save at phase {phase} did not happen (pause menu closed?)')
            return False
        dst = os.path.join(g.out, 'saves', f'g3_phase{phase}')
        os.makedirs(dst, exist_ok=True)
        for f in os.listdir(self.save_dir):
            shutil.copy2(os.path.join(self.save_dir, f), dst)
        self.note(f'saved at phase {phase} (copy in out/saves/g3_phase{phase})')
        return True

    def travel(self, key):
        loc = refspec('location', LOCATIONS[key])
        self.note(f'travel to {LOCATIONS[key]} ({loc})')
        self.g.lua(f'DBG_LOC = "{loc}"\n' + self.world_lua, fields=10)

    def run(self):
        a, g = self.a, self.g
        t_end = time.time() + a.max_min * 60
        busy_since = None
        last_scr, last_phase = None, None
        steps, idle_checks = 0, 0
        talk_tag, talk_since = None, 0.0
        travelled_to, travel_time = None, 0.0
        saved_phase, save_tried = a.saved_phase, 0.0
        last_tap = 0.0
        while time.time() < t_end and steps < a.steps:
            st = self.status()
            scr = g.screens()
            if st is None:
                self.note('no status (loading?)')
                time.sleep(2)
                continue
            if st['phase'] != last_phase:
                self.note(f'PHASE {st["phase"]} level={st["level"]}')
                last_phase = st['phase']
            if scr != last_scr:
                if not any(x.startswith('UITalkDialog') for x in scr):
                    self.note(f'screens: {", ".join(scr) or "none"}')
                last_scr = scr
                self.shot()
            # dialogue lines, clue moments, info cards and reward dialogs wait for the player
            waiting = [x for x in scr if not x.startswith(('HUD', 'UITutorialPopup', 'UILetterbox'))]
            if waiting:
                busy_since = None
                if waiting[0] != talk_tag:
                    talk_tag, talk_since = waiting[0], time.time()
                elif time.time() - talk_since > (TALK_READ_S if waiting[0].startswith('UITalkDialog') else POPUP_READ_S):
                    if waiting[0].startswith('UIRewardDialog'):
                        g.click(0.48, 0.51)  # DONE / NEXT (A alone does not press it)
                        self.note(f'pressed DONE on {waiting[0]}')
                    else:
                        g.tap('A')
                    talk_since = time.time()
                time.sleep(1)
                continue
            running = st['done'].startswith('running')
            busy = st['cs'] != '0' or running or st['lock'] not in ('0', '-0')
            if busy:
                busy_since = busy_since or time.time()
                held = time.time() - busy_since
                if running and held > SKIP_JOB_S:
                    # Lead:Complete raised inside the job: the lead needs a look, not more A
                    self.note(f'the skip job failed ({st["done"]}); stopping: {st["raw"][:200]}')
                    self.shot()
                    break
                if held > 25 and int(held) % 25 < 3:
                    self.shot()
                if held > CUTSCENE_STUCK_S and time.time() - last_tap > STUCK_TAP_S:
                    self.note(f'cutscene busy {int(held)} s ({st["raw"][:120]}); tapping A')
                    g.tap('A')
                    last_tap = time.time()
                time.sleep(2)
                continue
            busy_since = None
            if phase_number(st) >= FINAL_PHASE:
                # after the ending, credits and reward: keep a post-game save, then stop. Never
                # step the leads still open here (post-game extras; see the docstring)
                if st['phase'] == saved_phase:
                    self.note(f'story finished (phase {st["phase"]})')
                    self.shot()
                    break
                if time.time() - save_tried > SAVE_RETRY_S:
                    save_tried = time.time()
                    if self.save(st['phase']):
                        saved_phase = st['phase']
                else:
                    time.sleep(3)
                continue
            if st['phase'] != saved_phase and time.time() - save_tried > SAVE_RETRY_S:
                save_tried = time.time()
                if self.save(st['phase']):
                    saved_phase = st['phase']
                continue
            if st['open'] or st['pending']:
                idle_checks = 0
                g.lua(self.skip_lua, fields=10)
                steps += 1
                if st['open']:
                    self.note(f'step {steps} (open: {len(st["open"].split(" ; "))}) {st["open"][:160]}')
                else:
                    self.note(f'step {steps}: open a case ({st["pending"]})')
                time.sleep(3)
                continue
            idle_checks += 1
            want = PHASE_LEVEL.get(phase_number(st))
            if idle_checks >= 2 and want and st['level'] != LEVELS[want]:
                if travelled_to == want:
                    if time.time() - travel_time < 120:
                        time.sleep(3)
                        continue
                    self.note(f'travel to {want} did not arrive')
                    break
                self.travel(want)
                travelled_to, travel_time = want, time.time()
                idle_checks = 0
                time.sleep(10)
                continue
            if idle_checks >= 3:
                self.note(f'nothing left to do: {st["raw"]}')
                self.shot()
                break
            time.sleep(3)
        self.note(f'loop end ({steps} steps)')


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--tag', required=True, help='screenshot name prefix for this run')
    ap.add_argument('--steps', type=int, default=200, help='stop after this many lead steps')
    ap.add_argument('--max-min', type=float, default=30, help='stop after this many minutes')
    ap.add_argument('--saved-phase', default='', help='phase already saved (no save until the next one)')
    ap.add_argument('--nand', default='nand_g3', help='the NAND folder under out/ the game runs on')
    ap.add_argument('--port', type=int, default=26800)
    ap.add_argument('--out', default=os.path.join(RECOMP, 'out'))
    a = ap.parse_args()
    Player(Game(a.port, os.path.abspath(a.out)), a).run()


if __name__ == '__main__':
    main()

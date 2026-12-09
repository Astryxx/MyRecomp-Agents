"""The game's releases the recompiler supports, and where their build inputs are.

Build inputs of a release (game ID G):
  game/G/sys/main.dol
      an extracted disc (DolphinTool "extract -g" output); game/extracted/DATA or an
      extracted/ folder next to the repository is used instead when it holds that release.
  game/G/symbols.txt, else (R6QE69 only) dtk/symbols.txt next to the repository
      decomp-toolkit's symbol list for main.dol (MySims Agents shipped no ELF or MAP): seeds
      the function starts and gives the names that are known.
  game/G/names.txt, else (R6QE69 only) ghidra/names.txt next to the repository
      optional, better function names, "ADDR SIZE NAME" per line.
Per-release intermediate files go to out/G/, the generated code to generated/<ns>/.
"""
import os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


class Region:
    def __init__(self, game_id, name, ns):
        self.game_id = game_id   # disc game ID, e.g. R42E69
        self.name = name         # USA, Europe
        self.ns = ns             # C++ namespace and generated/ subdirectory
        self.title_id = 0x00010000_00000000 | int.from_bytes(game_id[:4].encode(), 'big')

    def data_dir(self):
        """Extracted disc of this release, or None if it is not there."""
        own = os.path.join(ROOT, 'game', self.game_id)
        if os.path.exists(os.path.join(own, 'sys', 'main.dol')):
            return own
        # game/extracted/DATA, or the project's own extraction next to this checkout
        for ext in (os.path.join(ROOT, 'game', 'extracted', 'DATA'),
                    os.path.join(os.path.dirname(ROOT), 'extracted')):
            boot = os.path.join(ext, 'sys', 'boot.bin')
            if os.path.exists(boot) and open(boot, 'rb').read(6).decode('ascii', 'replace') == self.game_id:
                return ext
        return None

    def dol(self):
        return os.path.join(self.data_dir(), 'sys', 'main.dol')

    def symbols(self):
        """dtk symbols.txt of this release, or None. Only the reference release falls back to
        a dtk/ folder next to the repository."""
        paths = [os.path.join(ROOT, 'game', self.game_id, 'symbols.txt')]
        if self is REFERENCE:
            paths.append(os.path.join(os.path.dirname(ROOT), 'dtk', 'symbols.txt'))
        for p in paths:
            if os.path.exists(p):
                return p
        return None

    def names(self):
        """Function names file ("ADDR SIZE NAME" per line), or None. Names only: comments and
        symbols in the generated code."""
        paths = [os.path.join(ROOT, 'game', self.game_id, 'names.txt')]
        if self is REFERENCE:
            paths.append(os.path.join(os.path.dirname(ROOT), 'ghidra', 'names.txt'))
        for p in paths:
            if os.path.exists(p):
                return p
        return None

    def out(self, *name):
        return os.path.join(ROOT, 'out', self.game_id, *name)

    def __repr__(self):
        return self.game_id


# R6QE69 first: it is the reference, the release the addresses were first found in.
# The other releases' symbols.txt and names.txt are made from their own main.dol:
# dtk "dol split" as for R6QE69, names mapped from R6QE69.
REGIONS = [
    Region('R6QE69', 'USA', 'r6qe69'),
    Region('R5XP69', 'Europe', 'r5xp69'),
    Region('R5XJ13', 'Japan', 'r5xj13'),
]
REFERENCE = REGIONS[0]


def by_id(game_id):
    for r in REGIONS:
        if r.game_id == game_id:
            return r
    raise KeyError(game_id)

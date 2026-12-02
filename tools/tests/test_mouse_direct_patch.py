"""[UIT 0510] tools/lifter/patches.py's direct mouse camera sites (src/host/mouse_direct_sites.h) on a made-up text:
with every 1.4.3 word in place each site calls its mouse_direct.c function (a hook before its instruction, a load's
call after it, numbered as the runtime numbers them); one wrong word anywhere keeps the game's own code at every site.
    python3 tools/tests/test_mouse_direct_patch.py"""
import os, re, sys
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, '..', 'lifter'))
import patches as P


class Ins:
    def __init__(s, w): s.kind, s.code = 'op', f'/* {w:#x} */'


class Gen:
    def __init__(s, words): s.w, s.lo, s.hi = words, P.MAIN, P.MAIN + 0x3000000
    def word(s, a): return s.w.get(a, 0xd503201f)
    def lift(s, a): return Ins(s.word(a))


def run(words):
    P._mouse_state.clear(); P.APPLIED.clear()
    g = Gen(words)
    return {a: f(g, a) for a, f in P.MOUSE}, P._mouse_state[0]


base = {P.MAIN + o: w for o, w, _ in P._MOUSE_HOOKS}
base.update({P.MAIN + o: w for o, w in P._MOUSE_LOADS})
assert len(P._MOUSE_HOOKS) == 6 and len(P._MOUSE_LOADS) == 53, (len(P._MOUSE_HOOKS), len(P._MOUSE_LOADS))
assert len(base) == 59, 'a site is listed twice'
assert all(a in P.PATCHES and a in P.OPTIONAL for a in base)

out, ok = run(dict(base))
assert ok
for o, w, fn in P._MOUSE_HOOKS:
    c = out[P.MAIN + o]
    assert c.index(f'{fn}(c);') < c.index(f'/* {w:#x} */'), c   # the hook, then the game's instruction
for n, (o, w) in enumerate(P._MOUSE_LOADS):
    c = out[P.MAIN + o]
    assert c.index(f'/* {w:#x} */') < c.index(f'uit_md_load(c, {n});'), c   # the load, then the call

# the runtime numbers the loads the same way: its table is the same lines of the same file, in order
hdr = open(os.path.join(here, '..', '..', 'src', 'host', 'mouse_direct_sites.h'), encoding='utf-8').read()
offs = [int(m, 16) for m in re.findall(r'^MD_SITE\((0x[0-9a-f]+),', hdr, re.M)]
assert offs == [o for o, _ in P._MOUSE_LOADS]
src = open(os.path.join(here, '..', '..', 'src', 'host', 'mouse_direct.c'), encoding='utf-8').read()
assert '#include "mouse_direct_sites.h"' in src and 'uit_md_load(Cpu *c, int n)' in src

for bad in (P.MAIN + 0x874cb4, P.MAIN + 0x23d7594, P.MAIN + 0x1d59460):
    w = dict(base); w[bad] = 0xd503201f
    out, ok = run(w)
    assert not ok and not any('uit_md_' in c for c in out.values()), bad
    assert all(f'/* {base[a]:#x} */' in c for a, c in out.items() if a != bad)   # the game's own instruction
print(f'ok: direct mouse sites ({len(base)} places: hooked with the 1.4.3 words, the game\'s own code otherwise)')

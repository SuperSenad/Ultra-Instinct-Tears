"""[UIT 0491] tools/lifter/patches.py's camera jitter sites on a made-up text: both calls to one import stub take the
hook (the copy still runs first), and a different word at either site keeps the game's own code.
    python3 tools/tests/test_camjit_patch.py"""
import os, sys
sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..', 'lifter'))
import patches as P


class Ins:
    def __init__(s, w): s.kind, s.code = 'op', f'/* {w:#x} */'


class Gen:
    def __init__(s, words): s.w, s.lo, s.hi = words, P.MAIN, P.MAIN + 0x200000
    def in_text(s, a): return s.lo <= a < s.hi and a % 4 == 0
    def word(s, a): return s.w.get(a, 0xd503201f)
    def lift(s, a): return Ins(s.word(a))


stub = P.MAIN + 0x100000
def bl(a, t): return 0x94000000 | (((t - a) >> 2) & 0x03FFFFFF)
base = {stub: 0x90000010 | (1 << 29), stub + 4: 0xf9400211, stub + 8: 0x91000210, stub + 12: 0xd61f0220}
for off in P._CAMJIT_SITES: base[P.MAIN + off] = bl(P.MAIN + off, stub)

def run(words):
    P._camjit_state.clear(); P.APPLIED.clear()
    g = Gen(words)
    return [f(g, a) for a, f in P.CAMJIT], P._camjit_state[0]

out, ok = run(dict(base))
assert ok and all('uit_camjit_copied' in o and o.index('rt_dispatch') < o.index('uit_camjit_copied') for o in out), out
assert 'uit_camjit_copied(0,' in out[0] and 'uit_camjit_copied(1,' in out[1]
assert 'c->x[30] = 0x8000e3688ull' in out[0] and 'c->x[30] = 0x8000e36f4ull' in out[1]
w = dict(base); w[P.MAIN + 0xe36f0] = 0xd503201f            # not a call
out, ok = run(w); assert not ok and not any('uit_camjit' in o for o in out) and 'rt_dispatch' in out[0], out
w = dict(base); w[P.MAIN + 0xe36f0] = bl(P.MAIN + 0xe36f0, stub + 16)   # another function
out, ok = run(w); assert not ok and not any('uit_camjit' in o for o in out)
w = dict(base); w[stub + 12] = 0xd65f03c0                   # not an import stub
out, ok = run(w); assert not ok
print('ok: camera jitter sites (hooked on the expected calls, the game\'s own code otherwise)')

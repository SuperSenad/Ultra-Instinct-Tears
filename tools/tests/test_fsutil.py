#!/usr/bin/env python3
"""[UIT 0496] tools/fsutil.py replace_retry (busy files on Windows) and the lifter's flags hand-over between modules
(tools/lifter/abi_flags.py exchange): an old run's file in the way, a replace refused for a while, a write that cannot be
done at all (a warning, not a failure), a reader that polls; tools/gen_game.py stops the other modules when one fails.
No clang and no game needed:  python3 tools/tests/test_fsutil.py"""
import os, pathlib, sys, tempfile, threading, time, json, io, contextlib
ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools')); sys.path.insert(0, str(ROOT / 'tools' / 'lifter'))
import fsutil, gen_game
import abi_flags

fails = 0
def check(ok, what):
    global fails
    print(('ok    ' if ok else 'FAIL  ') + what)
    fails += not ok

real = os.replace
class Busy(PermissionError):
    pass
def busy_replace(n, calls, winerror=5):
    def f(a, b):
        calls.append(1)
        if len(calls) <= n:
            e = PermissionError(13, 'Access is denied'); e.winerror = winerror; raise e
        return real(a, b)
    return f

d = pathlib.Path(tempfile.mkdtemp())
# 1. retries with a growing pause, then the replace goes through
src, dst = d / 'a.part', d / 'a.json'
src.write_text('new'); dst.write_text('old')
calls, sleeps = [], []
os.replace = busy_replace(4, calls)
try:
    t = [0.0]
    fsutil.replace_retry(src, dst, sleep=lambda s: (sleeps.append(s), t.__setitem__(0, t[0] + s)), clock=lambda: t[0])
finally:
    os.replace = real
check(dst.read_text() == 'new' and not src.exists() and len(calls) == 5, f'replace refused 4 times, then done ({len(calls)} tries)')
check(sleeps == sorted(sleeps) and sleeps[0] < sleeps[-1] and max(sleeps) <= 1.0, f'pauses grow, at most 1 s ({sleeps})')
# 2. sharing violation (32) is retried too; other errors at once
src.write_text('n2'); calls = []
os.replace = busy_replace(2, calls, 32)
try:
    fsutil.replace_retry(src, dst, sleep=lambda s: None)
finally:
    os.replace = real
check(dst.read_text() == 'n2' and len(calls) == 3, 'WinError 32 retried')
src.write_text('n3')
def other(a, b): raise FileNotFoundError(2, 'gone')
os.replace = other
try:
    try: fsutil.replace_retry(src, d / 'nodir' / 'x'); ok = False
    except FileNotFoundError: ok = True
finally:
    os.replace = real
check(ok, 'an error that is not "busy" is raised at once')
# 3. never goes through for ten seconds: copy over the old file, remove the part file
src.write_text('n4'); calls, t = [], [0.0]
os.replace = busy_replace(10**9, calls)
try:
    fsutil.replace_retry(src, dst, sleep=lambda s: t.__setitem__(0, t[0] + s), clock=lambda: t[0])
finally:
    os.replace = real
check(dst.read_text() == 'n4' and not src.exists() and 9.5 <= t[0] <= 12, f'gives up after about 10 s ({t[0]:.1f}) and copies over')
# 4. nothing works: the error is raised
src.write_text('n5')
os.replace = busy_replace(10**9, [])
orig_copy = fsutil.shutil.copyfile
fsutil.shutil.copyfile = lambda a, b: (_ for _ in ()).throw(PermissionError(13, 'denied'))
try:
    try: fsutil.replace_retry(src, dst, timeout=0.05); ok = False
    except PermissionError: ok = True
finally:
    os.replace = real; fsutil.shutil.copyfile = orig_copy
check(ok, 'replace and copy both refused: the error is raised')
fsutil.write_text_atomic(d / 'w.txt', 'hello')
check((d / 'w.txt').read_text() == 'hello' and not list(d.glob('w.txt.*.part')), 'write_text_atomic leaves no part file')

# 5. the three modules swap facts (facts and resolve replaced by stand-ins)
def fake_facts(m, entries, hle, aliases): return {'lo': 0, 'hi': 1, 'n_ent': 0, 'n_cont': 0, 'ent': {0x10: [('x', 0)]}, 'cont': {}, 'who': m}
abi_flags.facts = fake_facts
abi_flags.resolve = lambda own, peers=(), complete=True: {'complete': complete, 'n': len(peers)}
MODS = ['main', 'subsdk0', 'sdk']
def run_modules(gen_dir, token, replace=None, wait='20'):
    env = dict(TOTK_LIFT_ABI_PEERS=','.join(MODS), TOTK_LIFT_ABI_RUN=token, TOTK_LIFT_ABI_WAIT=wait)
    os.environ.update(env)
    res, errs = {}, io.StringIO()
    def go(n):
        res[n] = abi_flags.exchange(n, {}, {}, {}, n, str(gen_dir / n))
    if replace: os.replace = replace
    try:
        with contextlib.redirect_stderr(errs):
            th = [threading.Thread(target=go, args=(n,)) for n in MODS]
            [x.start() for x in th]; [x.join() for x in th]
    finally:
        os.replace = real
    return res, errs.getvalue()
g = d / 'gen'; g.mkdir()
for n in MODS: (g / n).mkdir()
(g / 'abi-flags-main.json').write_text(json.dumps({'token': 'OLD', 'lo': 0, 'hi': 1, 'n_ent': 0, 'n_cont': 0, 'ent': {}, 'cont': {}}))
t0 = time.time()
res, err = run_modules(g, 'T1')
check(all(r['complete'] and r['n'] == 2 for r in res.values()) and time.time() - t0 < 10, f'three modules, an old run\'s file in the way: all complete ({res})')
check(not list(g.glob('*.part')), 'no part file left')
# 6. the replace refused for a few tries
g2 = d / 'gen2'; g2.mkdir()
for n in MODS: (g2 / n).mkdir()
calls = []
res, err = run_modules(g2, 'T2', busy_replace(6, calls))
check(all(r['complete'] for r in res.values()) and len(calls) >= 9, f'replace refused 6 times in all: still complete ({len(calls)} replace calls)')
# 7. the replace never works: the in-place write is the way, a warning, no exception
g3 = d / 'gen3'; g3.mkdir()
for n in MODS: (g3 / n).mkdir()
fsutil_replace = fsutil.replace_retry
fsutil.replace_retry = lambda a, b, timeout=10.0: (_ for _ in ()).throw(PermissionError(13, 'Access is denied'))
try:
    res, err = run_modules(g3, 'T3')
finally:
    fsutil.replace_retry = fsutil_replace
check(all(r['complete'] for r in res.values()) and 'WARNING: the flags file could not be swapped in' in err, 'swap refused: written in place, a warning, the lift goes on')
# 8. nothing can be written for one module: the others take the safe side (shortened wait), nobody raises
g4 = d / 'gen4'; g4.mkdir()
for n in MODS: (g4 / n).mkdir()
real_open = open
import builtins
def no_main(p, *a, **k):
    if 'abi-flags-main' in str(p) and ('w' in (a[0] if a else k.get('mode', 'r'))): raise PermissionError(13, 'Access is denied')
    return real_open(p, *a, **k)
builtins.open = no_main
try:
    res, err = run_modules(g4, 'T4', wait='3')
finally:
    builtins.open = real_open
check(res['main']['complete'] and not res['sdk']['complete'] and 'could not be written' in err, 'main cannot write: warning, the others take the safe side')

# 9. one module failing stops the others
class P:
    def __init__(s, rc): s.rc, s.stopped = rc, False
    def poll(s): return s.rc
    def terminate(s): s.stopped, s.rc = True, -15
ps = [('main', None, P(1)), ('subsdk0', None, P(None)), ('sdk', None, P(None))]
out = io.StringIO()
with contextlib.redirect_stdout(out):
    gen_game.stop_if_failed(ps)
check(ps[1][2].stopped and ps[2][2].stopped and not ps[0][2].stopped and 'main failed' in out.getvalue(), 'gen_game: a failed module stops the others')
ps = [('main', None, P(0)), ('subsdk0', None, P(None))]
gen_game.stop_if_failed(ps)
check(not ps[1][2].stopped, 'gen_game: a finished module (exit 0) stops nobody')

print('all fsutil checks passed' if not fails else f'{fails} fsutil check(s) failed')
sys.exit(1 if fails else 0)

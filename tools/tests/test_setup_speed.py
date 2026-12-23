"""Box test for the speed options of tools/setup.py (ThinLTO default, one-time migration, chosen options, the
ThinLTO-failed fallback, --pgo-guide) and tools/build_game.py's compile-then-link with its LTO retry."""
import os, pathlib, sys, time, tempfile, types
HERE = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(HERE / 'tools'))
import setup, build_game  # noqa: E402

ok = True
def check(c, what):
    global ok
    print(('ok   ' if c else 'FAIL ') + what); ok &= bool(c)

R = setup.resolve_speed
def flags(**kw):
    a = types.SimpleNamespace(pgo_profile=False, pgo=False, pgo_shared=False, no_pgo=False, lto=False, no_lto=False, O3=False, O2=False)
    for k, v in kw.items(): setattr(a, k, v)
    return setup.speed_flags(a)

# new folder: the new default
st = {}; sp, notes = R(st, {})
check(sp == {'pgo': 'off', 'lto': 'on', 'opt': 'O2'} and not notes, 'new folder: ThinLTO on, O2, no PGO, no note')
check(st['speed-v'] == 3 and st['speed-chosen'] == [], 'new folder: state marked migrated, nothing chosen')
sp, notes = R(st, {}); check(sp['lto'] == 'on' and not notes, 'new folder, second run: same, no note')

# old folder that never chose anything (old setup saved the old default every run): migrated once, with a note
st = {'speed': {'pgo': 'off', 'lto': 'off', 'opt': 'O2'}}
sp, notes = R(st, {})
check(sp['lto'] == 'on' and len(notes) == 1 and 'now on by default' in notes[0], 'old folder: ThinLTO turned on once, note says so')
sp, notes = R(st, {}); check(sp['lto'] == 'on' and not notes, 'old folder: migration only once')

# old folder with choices that differ from the old default: kept
st = {'speed': {'pgo': 'use', 'lto': 'on', 'opt': 'O3'}}
sp, notes = R(st, {})
check(sp == {'pgo': 'use', 'lto': 'on', 'opt': 'O3'} and not notes, 'old folder with O3/PGO/LTO: all kept, no note')
check(st['speed-chosen'] == ['lto', 'opt', 'pgo'], 'old folder: those count as chosen')

# explicit --no-lto: kept forever, also against the migration on the same run
st = {'speed': {'pgo': 'off', 'lto': 'off', 'opt': 'O2'}}
sp, notes = R(st, flags(no_lto=True))
check(sp['lto'] == 'off' and not notes, 'old folder + --no-lto on the migrating run: stays off, no note')
sp, notes = R(st, {}); check(sp['lto'] == 'off', '--no-lto remembered on later runs')
check(len(notes) == 1 and 'earlier run' in notes[0] and '--lto' in notes[0], '[0142] later runs with LTO off by choice: a note says so and how to turn it on')
sp, notes = R(st, flags(no_lto=True)); check(sp['lto'] == 'off' and not notes, '[0142] --no-lto given again on this run: no note')
sp, _ = R(st, flags(lto=True)); check(sp['lto'] == 'on', '--lto turns it on again')
st = {}; R(st, flags(no_lto=True)); sp, _ = R(st, {}); check(sp['lto'] == 'off', 'new folder + --no-lto remembered')
st = {}; R(st, flags(O2=True)); sp, _ = R(st, {}); check(st['speed-chosen'] == ['opt'] and sp['opt'] == 'O2', '--O2 counts as a choice')

# [UIT 0148] speed-v 2 folder with a remembered --no-lto: reset once, with a note; a new --no-lto then sticks
st = {'speed': {'pgo': 'off', 'lto': 'off', 'opt': 'O2'}, 'speed-chosen': ['lto'], 'speed-v': 2}
sp, notes = R(st, {})
check(sp['lto'] == 'on' and len(notes) == 1 and 'reset once' in notes[0] and st['speed-v'] == 3, '[0148] v2 --no-lto: reset once to on, note')
sp, notes = R(st, {}); check(sp['lto'] == 'on' and not notes, '[0148] reset only once')
R(st, flags(no_lto=True)); sp, _ = R(st, {}); check(sp['lto'] == 'off', '[0148] --no-lto after the reset is remembered')
st = {'speed': {'pgo': 'off', 'lto': 'off', 'opt': 'O2'}, 'speed-chosen': ['lto'], 'speed-v': 2}
sp, notes = R(st, flags(no_lto=True)); check(sp['lto'] == 'off' and not notes, '[0148] v2 + --no-lto on this run: stays off')
st = {'speed': {'pgo': 'off', 'lto': 'off', 'opt': 'O2'}, 'speed-chosen': ['lto'], 'speed-v': 2, 'lto-failed': 'x',
      'lto-failed-checked': True}
sp, _ = R(st, {}); check(sp['lto'] == 'off', '[0148] v2 after a failed ThinLTO link: stays off')
st = {'speed': {'pgo': 'use', 'lto': 'on', 'opt': 'O3'}, 'speed-chosen': ['lto', 'opt', 'pgo'], 'speed-v': 2}
sp, notes = R(st, {}); check(sp == {'pgo': 'use', 'lto': 'on', 'opt': 'O3'} and not notes, '[0148] v2 other choices kept')

# the ThinLTO link failed on this PC (set by step_compile): off until --lto/--no-lto
st = {}; R(st, {}); st['lto-failed'] = '2026-10-30 17:00'; st['lto-failed-checked'] = True
sp, notes = R(st, {})
check(sp['lto'] == 'off' and any('failed' in n for n in notes), 'after a failed ThinLTO link: off, note says why')
st['speed-chosen'] = ['lto']; st['speed']['lto'] = 'on'
sp, _ = R(st, {}); check(sp['lto'] == 'off', 'failed link wins over an earlier --lto choice')
sp, notes = R(st, flags(lto=True)); check(sp['lto'] == 'on' and 'lto-failed' not in st and not notes, '--lto clears the failure and tries again')
st['lto-failed'] = 'x'; sp, _ = R(st, flags(no_lto=True)); check(sp['lto'] == 'off' and 'lto-failed' not in st, '--no-lto clears it too')

# [UIT 0419] a failure recorded before the object check (no 'lto-failed-checked'): ThinLTO is tried once more
user = {'speed': {'pgo': 'use', 'lto': 'off', 'opt': 'O2'}, 'speed-chosen': ['pgo'], 'speed-v': 3,
        'lto-failed': '2026-11-14 13:43'}   # the data/setup.json of 2026-11-14 14:41 (after the power cuts)
sp, notes = R(user, {})
check(sp == {'pgo': 'use', 'lto': 'on', 'opt': 'O2'} and 'lto-failed' not in user, '[0419] unchecked failure: ThinLTO on again, PGO kept')
check(len(notes) == 1 and 'tried once more' in notes[0] and '2026-11-14 13:43' in notes[0], '[0419] a note says why and when')
sp, notes = R(user, {}); check(sp['lto'] == 'on' and not notes, '[0419] only once: the next run has no note')
st = {'speed': {'pgo': 'off', 'lto': 'off', 'opt': 'O2'}, 'speed-chosen': ['lto'], 'speed-v': 3, 'lto-failed': 'x'}
sp, notes = R(st, {}); check(sp['lto'] == 'off' and 'lto-failed' not in st and not any('on again' in n for n in notes),
                         '[0419] an earlier --no-lto choice still holds (no "on again" note)')
st = {'speed': {'pgo': 'off', 'lto': 'on', 'opt': 'O2'}, 'speed-v': 3, 'lto-failed': 'x'}
sp, notes = R(st, flags(no_lto=True)); check(sp['lto'] == 'off' and not notes, '[0419] --no-lto on this run: off, no retry note')
st = {'speed': {'pgo': 'off', 'lto': 'on', 'opt': 'O2'}, 'speed-v': 3, 'lto-failed': 'x', 'lto-failed-checked': True}
sp, notes = R(st, {}); check(sp['lto'] == 'off' and st.get('lto-failed') == 'x', '[0419] a checked failure stays: off')

# PGO flags
st = {}; sp, _ = R(st, flags(pgo_profile=True)); check(sp['pgo'] == 'gen' and sp['lto'] == 'on', '--pgo-profile: gen, LTO default kept')
sp, _ = R(st, {}); check(sp['pgo'] == 'gen', 'gen remembered')
sp, _ = R(st, flags(pgo=True)); check(sp['pgo'] == 'use', '--pgo: use')
sp, _ = R(st, flags(no_pgo=True)); check(sp['pgo'] == 'off', '--no-pgo: off')

# [UIT 0149] pgo_state (the launcher's About > Faster game code (PGO))
with tempfile.TemporaryDirectory() as td:
    d = pathlib.Path(td)
    check(setup.pgo_state({}, d) == ('normal', 0), '[0149] pgo_state: new folder normal')
    (d / 'build/pgo').mkdir(parents=True); (d / 'build/pgo/a.profraw').write_text('x'); (d / 'build/pgo/uit.profdata').write_text('x')
    keyed = {'build-key': 'K', 'pgo-gen-key': 'K', 'pgo-gen-at': 1}   # [UIT 0466] sessions of the build that is there
    check(setup.pgo_state({'speed': {'pgo': 'gen'}, **keyed}, d) == ('profiling', 1), '[0149] pgo_state: profiling with 1 session')
    check(setup.pgo_state({'speed': {'pgo': 'use'}, 'pgo-profile': 'build/pgo/uit.profdata', **keyed}, d) == ('fast', 1), '[0149] pgo_state: fast')
    check(setup.pgo_state({'speed': {'pgo': 'use'}, 'pgo-profile': 'gone'}, d)[0] == 'normal', '[0149] pgo_state: profile missing = normal')

# build_game: compile first, then link, retry the ThinLTO link once with fewer jobs, then exit code 3
def sim(results, lto):
    calls, retried = [], []
    it = iter(results)
    rc = build_game.compile_then_link(lambda t: (calls.append(t), next(it))[1], lto, lambda: retried.append(1))
    return rc, calls, len(retried)
check(sim([0, 0], True) == (0, ['objs', None], 0), 'build: compile then link, no retry')
check(sim([1], True) == (1, ['objs'], 0), 'compile failure: exit 1, no link, no LTO fallback')
check(sim([0, 1], False) == (1, ['objs', None], 0), 'normal link failure: exit 1, no retry')
check(sim([0, 1, 0], True) == (0, ['objs', None, None], 1), 'ThinLTO link failed, retry with fewer jobs worked: 0')
check(sim([0, 1, 1], True) == (build_game.LTO_LINK_FAILED, ['objs', None, None], 1), 'ThinLTO link failed twice: exit code 3')
check(build_game.LTO_LINK_FAILED == setup.LTO_LINK_FAILED, 'setup and build_game agree on the exit code')
check([build_game.lto_retry_jobs(n) for n in (1, 4, 24)] == [1, 1, 6], 'retry jobs: a quarter, at least 1')

# setup.step_compile: falls back to the normal link by itself when build_game says 3
cmds = []
def fake_rc(cmd):
    cmds.append([str(c) for c in cmd]); return setup.LTO_LINK_FAILED if len(cmds) == 1 else 0
saved = (setup.run_rc, setup.save_state, setup.subprocess.run, setup.DLSS_MODE)
class P: returncode = 0
setup.run_rc, setup.save_state = fake_rc, lambda s: None
setup.subprocess.run = lambda *a, **k: P()
setup.DLSS_MODE = 'off'
setup.SPEED.update({'pgo': 'off', 'lto': 'on', 'opt': 'O2'})
st = {'speed': {'pgo': 'off', 'lto': 'on', 'opt': 'O2'}}
res = setup.step_compile(None, st, 8)
setup.run_rc, setup.save_state, setup.subprocess.run, setup.DLSS_MODE = saved
lto_of = lambda c: c[c.index('--lto') + 1]
check(len(cmds) == 2 and lto_of(cmds[0]) == 'thin' and lto_of(cmds[1]) == 'off', 'step_compile: ThinLTO build, then the normal link')
check('lto-failed' in st and st.get('lto-failed-checked') and st['speed']['lto'] == 'off' and setup.SPEED['lto'] == 'off',
      'step_compile: the failure remembered, marked as after the object check')
check('ThinLTO link failed' in res, 'step_compile: the result line says so plainly')
sp, notes = R(st, {}); check(sp['lto'] == 'off' and notes, 'next run: stays on the normal link, with a note')

# [UIT 0551] a profile recorded with other code is said to be so
with tempfile.TemporaryDirectory() as d:
    h = pathlib.Path(d); (h / 'src').mkdir(); (h / 'src/a.c').write_text('a'); (h / 'src/b.c').write_text('b')
    (h / 'build/pgo').mkdir(parents=True); (h / 'build/pgo/uit.profdata').write_text('x')
    st = {'lift': 'L', 'speed': {'pgo': 'use'}, 'pgo-profile': 'build/pgo/uit.profdata'}
    check(setup.pgo_outdated({}, h) == '', '[0551] no profile: nothing to say')
    check('older version' in setup.pgo_outdated(st, h), '[0551] a profile from before 0551, other code')
    check(setup.pgo_outdated({**st, 'pgo-gen-key': setup.pgo_code_key(st, h)}, h) == '', '[0551] ... and the same code')
    st['pgo-src'] = {'lift': 'L', 'files': setup.pgo_file_hashes(h)}
    check(setup.pgo_outdated(st, h) == '' and 'Nothing to do' in setup.pgo_guide(st, h), '[0551] same code: nothing to do')
    (h / 'src/b.c').write_text('B')
    check(setup.pgo_outdated(st, h).startswith('1 source file changed'), '[0551] one file changed')
    check('but 1 source file changed' in setup.pgo_guide(st, h) and 'Nothing to do' not in setup.pgo_guide(st, h), '[0551] the guide says so')
    (h / 'src/c.h').write_text('c'); (h / 'src/a.c').unlink()
    check(setup.pgo_outdated(st, h).startswith('3 source files changed'), '[0551] changed, new and removed files count')
    check('converted again' in setup.pgo_outdated({**st, 'lift': 'M'}, h), '[0551] the game code converted again')

# --pgo-guide
with tempfile.TemporaryDirectory() as d:
    h = pathlib.Path(d)
    g = setup.pgo_guide({}, h); check('Next: step 1' in g and '--pgo-profile' in g, 'guide: normal build -> step 1 (the terminal gets the commands)')
    g = setup.pgo_guide({}, h, commands=False)
    check('py -3' not in g and '--pgo' not in g and 'setup.py' not in g, '[0466] guide for the launcher: no commands')
    check(not any(c.isdigit() and 'minute' in g for c in g) and 'minutes' not in g and '30 s' not in g, '[0466] guide: no time estimates')
    check('\\)' not in g and '(s)' not in g, '[0466] guide: no stray escape, no (s)')
    paras = [l for l in g.split('\n') if l]
    check(all(l[-1] in '.:' for l in paras), '[0466] guide: every line ends a sentence (no hard breaks mid-sentence)')
    check(all(f'{n}. ' in g for n in (1, 2, 3)) and 'Build the profiling version' in g and 'Build the fast version' in g,
          '[0466] guide: the three steps in the buttons\' words')
    (h / 'build/pgo').mkdir(parents=True); (h / 'build/pgo/a.profraw').write_bytes(b'x' * 10)
    st = {'speed': {'pgo': 'gen'}, 'build-key': 'K', 'pgo-gen-key': 'K', 'pgo-gen-at': time.time() - 60}
    g = setup.pgo_guide(st, h); check('profiling version is installed' in g and '1 saved play session.' in g and 'step 3' in g, 'guide: profiling build with counts -> step 3')
    (h / 'build/pgo/b.profraw').write_bytes(b'x' * 10)
    g = setup.pgo_guide(st, h, commands=False); check('2 saved play sessions.' in g, '[0466] guide: plural')
    (h / 'build/pgo/uit-1.profdata').write_bytes(b'x')
    st7 = {'speed': {'pgo': 'off'}, 'pgo-built': 'use'}
    g = setup.pgo_guide(st7, h, commands=False)
    check('did not finish, so the fast version is still installed' in g and 'the normal version you asked for' in g, '[0577] a build that was cut off')
    st7['pgo-built'] = 'off'; check('did not finish' not in setup.pgo_guide(st7, h), '[0577] ... and one that finished')
    g = setup.pgo_guide({'speed': {'pgo': 'use'}, 'pgo-profile': 'build/pgo/uit-1.profdata'}, h); check('fast version is in use' in g, 'guide: PGO in use')

# [UIT 0466] play sessions of an older build: told apart, reported plainly, not counted, set aside at step 1 / step 3
with tempfile.TemporaryDirectory() as d:
    h = pathlib.Path(d)
    pg = h / 'build/pgo'; pg.mkdir(parents=True)
    old = pg / 'uit-11.profraw'; old.write_bytes(b'x'); os.utime(old, (time.time() - 7200,) * 2)
    (h / setup.GAME_EXE).write_bytes(b'x')   # the normal build made after that session (0462/0463)
    legacy = {'speed': {'pgo': 'off'}}   # no record from before this check
    check(setup.pgo_sessions(legacy, h) == ([], [old]), '[0466] legacy session with a normal build installed: stale')
    check(setup.pgo_state(legacy, h) == ('normal', 0), '[0466] stale sessions do not offer step 3')
    g = setup.pgo_guide(legacy, h, commands=False)
    check('Your saved play session is from an older build, so it will not be used. Start again with step 1.' in g, '[0466] said plainly')
    check(setup.pgo_sessions({'speed': {'pgo': 'gen'}}, h)[1] == [old], '[0466] legacy profiling build: a session older than its exe is stale')
    new = pg / 'uit-12.profraw'; new.write_bytes(b'x')
    check(setup.pgo_sessions({'speed': {'pgo': 'gen'}}, h) == ([new], [old]), '[0466] legacy profiling build: a session after its exe counts')
    st = {'speed': {'pgo': 'off'}, 'build-key': 'B', 'pgo-gen-key': 'A', 'pgo-gen-at': time.time() - 9000}
    check(setup.pgo_sessions(st, h) == ([], [old, new]), '[0466] code changed since the profiling build: all stale')
    st = {'speed': {'pgo': 'off'}, 'build-key': 'A', 'pgo-gen-key': 'A', 'pgo-gen-at': time.time() - 3600}
    check(setup.pgo_sessions(st, h) == ([new], [old]), '[0466] back on the normal build of the same code: its sessions still count')
    check(setup.pgo_state(st, h) == ('normal', 1) and 'straight to step 3' in setup.pgo_guide(st, h), '[0466] ... and step 3 is offered')
    g = setup.pgo_guide({'speed': {'pgo': 'off'}, 'build-key': 'B', 'pgo-gen-key': 'A'}, h, commands=False)
    check('Your 2 saved play sessions are from an older build, so they will not be used.' in g, '[0466] plural of the stale note')
    # pgo_note_build: a new profiling build of new code starts a new set; the same code keeps its time
    setup.SPEED['pgo'] = 'gen'
    st = {}; setup.pgo_note_build(st, 'K1'); t1 = st['pgo-gen-at']
    check(st['build-key'] == st['pgo-gen-key'] == 'K1', '[0466] profiling build noted')
    setup.pgo_note_build(st, 'K1'); check(st['pgo-gen-at'] == t1, '[0466] the same code again: sessions kept')
    setup.SPEED['pgo'] = 'off'; setup.pgo_note_build(st, 'K2'); check(st['build-key'] == 'K2' and st['pgo-gen-key'] == 'K1', '[0466] a normal build of new code')
    # pgo_merge (step 3) with only stale sessions: set aside, a plain error, nothing merged
    saved_root = setup.ROOT; setup.ROOT = h
    try:
        setup.pgo_merge({'speed': {'pgo': 'use'}, 'build-key': 'B', 'pgo-gen-key': 'A'})
        check(False, '[0466] pgo_merge with only stale sessions must stop')
    except setup.Fail as e:
        check('older build' in str(e), '[0466] pgo_merge: says the saved sessions are from an older build')
    finally:
        setup.ROOT = saved_root
    check(not list(pg.glob('*.profraw')) and len(list((pg / 'older').glob('*.profraw'))) == 2, '[0466] stale sessions moved to build/pgo/older')
    check(setup.pgo_set_aside([pg / 'missing.profraw'], h) == 0, '[0466] a session that cannot be moved is left out quietly')
    # the code key follows the translated code and the sources
    (h / 'src').mkdir(); (h / 'src/a.c').write_text('int a;')
    k1 = setup.pgo_code_key({'lift': 'L1'}, h); k2 = setup.pgo_code_key({'lift': 'L2'}, h)
    (h / 'src/a.c').write_text('int b;'); k3 = setup.pgo_code_key({'lift': 'L1'}, h)
    check(len({k1, k2, k3}) == 3 and setup.pgo_code_key({'lift': 'L1'}, h) == k3, '[0466] code key: lift stamp and sources')
check(setup.plural(1, 'play session') == '1 play session' and setup.plural(3, 'file') == '3 files', '[0466] plural')

# [UIT 0571] the ready-made recording
sp, _ = R({}, flags(pgo_shared=True)); check(sp['pgo'] == 'use', '[0571] --pgo-shared: use')
with tempfile.TemporaryDirectory() as h:
    import hashlib, lzma
    h = pathlib.Path(h); blob = lzma.compress(b'profile' * 1000); real = setup.SHARED_PROFILE; saved_root = setup.ROOT; setup.ROOT = h
    (h / 'src.xz').write_bytes(blob); (h / 'build/pgo').mkdir(parents=True); (h / 'build/pgo/shared-old.profdata').write_text('x')
    setup.SHARED_PROFILE = ('r.xz', len(blob), hashlib.sha256(blob).hexdigest(), (h / 'src.xz').as_uri())
    dl, setup.download = setup.download, lambda url, path, what='': path.write_bytes((h / 'src.xz').read_bytes())
    try:
        st = {'speed': {'pgo': 'use'}, 'pgo-key': 'k', 'pgo-src': {'lift': 'old', 'files': {}}}
        setup.pgo_shared(st, h)
        f = h / st['pgo-profile']
        check(f.read_bytes() == b'profile' * 1000 and [x.name for x in (h / 'build/pgo').iterdir()] == [f.name], '[0571] unpacked; an older one removed')
        check(setup.pgo_merge(st) == st['pgo-profile'] and setup.pgo_outdated(st, h) == '' and setup.pgo_state(st, h)[0] == 'fast', '[0571] used for the build, never called outdated')
        check('ready-made recording. Nothing to do' in setup.pgo_guide(st, h), '[0571] the guide says which one is in use')
        setup.SHARED_PROFILE = ('q.xz', len(blob), '0' * 64, 'x')
        before = dict(st)
        try:
            setup.pgo_shared(st, h); check(False, '[0571] a wrong file must stop')
        except setup.Fail:
            check(st == before and f.is_file(), '[0571] a wrong download is refused and changes nothing')
    finally:
        setup.ROOT, setup.SHARED_PROFILE, setup.download = saved_root, real, dl

print('all ok' if ok else 'FAILURES'); sys.exit(0 if ok else 1)

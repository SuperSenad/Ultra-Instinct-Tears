#!/usr/bin/env python3
"""[UIT 0540] RecompLauncher support, chunk A: RECOMPLAUNCHER=1 turns the self-updates off, setup.py keeps the shipped
launcher, and UltraInstinctTearsLauncher.exe --prepare follows RecompLauncher's setup-step protocol (docs/DEVELOPERS.md,
"prepare"): progress lines, "progress 1 Already built", wrong-input, exit codes, one argument per file (--game=...).
usage: python3 tools/tests/test_recomplauncher.py [<linux launcher>]   (default: build/launcher/ultrainstincttears-launcher; tools/build_launcher.py --target linux, see RELEASING.md)
Synthetic stand-ins only (tools/test_installer.py make_game, tools/tests/gp_fixtures.py); no game files, no real keys."""
import os, pathlib, re, shutil, subprocess, sys, tempfile, time

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT / 'tools' / 'tests'))
import test_installer as TI  # noqa: E402
import gp_fixtures as F  # noqa: E402

DEFAULT = ROOT / 'build' / 'launcher' / 'ultrainstincttears-launcher'   # the Linux test build (tools/build_launcher.py --target linux)
EXE = str(pathlib.Path(sys.argv[1]).resolve()) if len(sys.argv) > 1 else str(DEFAULT) if DEFAULT.is_file() else ''
fails = []


def check(ok, what):
    print(('ok   ' if ok else 'FAIL ') + what)
    if not ok:
        fails.append(what)


STUB = r'''import json, os, pathlib, sys, time
root = pathlib.Path(__file__).resolve().parent.parent
args = sys.argv[1:]
(root / 'logs').mkdir(exist_ok=True)
(root / 'logs' / 'stub-args.txt').write_text(' '.join(args))
prog = args[args.index('--progress') + 1]
def w(**k): pathlib.Path(prog).write_text(json.dumps(k))
w(state='running', pct=30, title='Building the game', line='step one')
time.sleep(0.7)
fail = os.environ.get('STUB_FAIL')
if fail:
    w(state='failed', pct=30, detail=fail)
    sys.exit(1)
(root / 'UltraInstinctTears.exe').write_bytes(b'stand-in')
(root / 'data').mkdir(exist_ok=True)
(root / 'data' / 'setup.json').write_text('{}')
w(state='done', pct=100, title='Done')
'''


def tree(base, name='uit', version='1.2.1 (commit abc1234)'):
    d = pathlib.Path(base) / name
    (d / 'tools').mkdir(parents=True)
    (d / 'tools' / 'update.py').write_text(STUB)
    (d / 'VERSION.txt').write_text(version + '\n')
    for p in ('deps/python/python.exe', 'deps/clang64/bin/clang.exe', 'deps/clang64/bin/ninja.exe', 'deps/shaders/ultrs-shaders.exe'):
        (d / p).parent.mkdir(parents=True, exist_ok=True)
        (d / p).write_bytes(b'stand-in')
    return d


def prepare(d, *args, env_extra=None):
    env = dict(os.environ, TOTK_LAUNCHER_PYTHON=sys.executable, RECOMPLAUNCHER='1', UIT_SETUP_API='http://127.0.0.1:9/none')
    env.update(env_extra or {})
    r = subprocess.run([EXE, '--prepare', '--dir', str(d), *(['--script', 'test'] if env_extra and 'UIT_SETUP_TEST_EXEFS' in env_extra else []), *args], capture_output=True, text=True, env=env, timeout=120)
    lines = [l for l in r.stdout.splitlines() if l.strip()]
    return r.returncode, lines


def stub_args(d):
    p = d / 'logs' / 'stub-args.txt'
    return p.read_text() if p.is_file() else None


def main():
    if not EXE:
        sys.exit(__doc__)
    tmp = pathlib.Path(tempfile.mkdtemp(prefix='uitrl'))
    try:
        # ---- the protocol
        d = tree(tmp)
        hashes = TI.make_game(tmp / 'dump')
        hx = {'UIT_SETUP_TEST_EXEFS': ';'.join(f'{k}={v}' for k, v in hashes.items())}
        rc, out = prepare(d, f'--game={tmp / "dump"}', env_extra=hx)
        check(rc == 0, 'folder: exit 0')
        check(all(re.fullmatch(r'progress (0|1|[01]\.\d\d) \S.*', l) for l in out), 'folder: every line is "progress <0..1> text"')
        pcts = [float(l.split()[1]) for l in out]
        check(pcts == sorted(pcts) and out[-1].startswith('progress 1 '), 'folder: progress never goes back and ends at 1')
        check((stub_args(d) or '').startswith('firstbuild --dump ') and str(tmp / 'dump') in stub_args(d), 'folder: update.py firstbuild --dump <folder>')
        check((d / 'data' / 'recomplauncher-built.txt').is_file(), 'folder: the finished mark is written after the build')
        check(not (d / 'ultrainstincttears.cfg').exists(), 'folder: no settings file is made')
        # the stand-in hashes only count in a test run (--script given), as in the installer
        dn = tree(tmp, 'uit-nohash')
        r = subprocess.run([EXE, '--prepare', '--dir', str(dn), f'--game={tmp / "dump"}'], capture_output=True, text=True,
                           env=dict(os.environ, TOTK_LAUNCHER_PYTHON=sys.executable, **hx), timeout=60)
        last = [l for l in r.stdout.splitlines() if l.strip()][-1:]
        check(r.returncode == 1 and last and last[0].startswith('wrong-input game ') and stub_args(dn) is None, 'the stand-in hash override is ignored without --script')
        # ---- already built
        (d / 'logs' / 'stub-args.txt').unlink()
        rc, out = prepare(d, f'--game={tmp / "dump"}', env_extra=hx)
        check(rc == 0 and out == ['progress 1 Already built'], 'again: exactly "progress 1 Already built", exit 0')
        check(stub_args(d) is None, 'again: nothing was built')
        rc, out = prepare(d)   # without the copy (keeps_copy): the argument is left out
        check(rc == 0 and out == ['progress 1 Already built'], 'again without the copy: Already built')
        # ---- a new release: built again from what the last build kept
        (d / 'VERSION.txt').write_text('1.2.2 (commit def5678)\n')
        rc, out = prepare(d)
        check(rc == 0 and stub_args(d) == f'rebuild --progress {d / "logs" / "prepare-progress.json"}', 'new release, no copy: update.py rebuild')
        check(out[-1] == 'progress 1 Built', 'new release: ends on progress 1')
        # no copy and nothing kept
        d2 = tree(tmp, 'uit2')
        rc, out = prepare(d2)
        check(rc == 1 and out[-1].startswith('wrong-input game '), 'no copy, nothing kept: wrong-input game')
        check(stub_args(d2) is None, 'no copy, nothing kept: nothing was started')
        # ---- wrong files
        for what in ('main', 'sdk'):
            dd = tree(tmp, 'uit-' + what)
            bad = tmp / ('bad-' + what)
            h2 = TI.make_game(bad, wrong=what)
            rc, out = prepare(dd, f'--game={bad}', env_extra={'UIT_SETUP_TEST_EXEFS': ';'.join(f'{k}={v}' for k, v in h2.items())})
            check(rc == 1 and out[-1].startswith('wrong-input game ') and ('different version' in out[-1] or 'missing' in out[-1]), f'wrong {what}: wrong-input game, exit 1')
            check(stub_args(dd) is None, f'wrong {what}: nothing was built')
        # ---- packages (synthetic)
        pk = tmp / 'pk'
        pk.mkdir()
        (pk / 'base.nsp').write_bytes(F.pfs0(F.base_entries()))
        (pk / 'upd.nsp').write_bytes(F.pfs0(F.upd_entries()))
        (pk / 'upd.xci').write_bytes(F.xci(F.upd_entries()))
        (pk / 'prod.keys').write_bytes(F.KEYS_TEXT.encode())
        (pk / 'nohead.keys').write_text('titlekek_00 = ' + '11' * 16 + '\n')
        d3 = tree(tmp, 'uit3')
        rc, out = prepare(d3, f'--game={pk / "base.nsp"}', f'--update={pk / "upd.nsp"}', f'--prod-keys={pk / "prod.keys"}')
        a = stub_args(d3) or ''
        check(rc == 0 and a.startswith('firstbuild --base ') and ' --update ' in a and ' --keys ' in a, 'packages: update.py firstbuild --base --update --keys')
        check(not any(s in '\n'.join(out) for s in F.SECRETS) and 'header_key' not in '\n'.join(out), 'packages: no key value is printed')
        d4 = tree(tmp, 'uit4')
        rc, out = prepare(d4, f'--game={pk / "base.nsp"}', f'--prod-keys={pk / "prod.keys"}')
        check(rc == 1 and out[-1].startswith('wrong-input update '), 'packages: no update -> wrong-input update')
        rc, out = prepare(d4, f'--game={pk / "base.nsp"}', f'--update={pk / "upd.xci"}', f'--prod-keys={pk / "prod.keys"}')
        check(rc == 1 and out[-1].startswith('wrong-input update '), 'packages: the update as an XCI -> wrong-input update')
        rc, out = prepare(d4, f'--game={pk / "base.nsp"}', f'--update={pk / "upd.nsp"}', f'--prod-keys={pk / "nohead.keys"}')
        check(rc == 1 and out[-1].startswith('wrong-input prod '), 'packages: keys without header_key -> wrong-input prod')
        check(stub_args(d4) is None, 'packages: nothing was built for any of them')
        # ---- a failed build: the reason is the last line
        d5 = tree(tmp, 'uit5')
        rc, out = prepare(d5, f'--game={tmp / "dump"}', env_extra=dict(hx, STUB_FAIL='tools/setup.py failed (exit 1); see logs/x.log'))
        check(rc == 1 and out[-1].startswith('tools/setup.py failed') and not (d5 / 'data' / 'recomplauncher-built.txt').exists(), 'failure: exit 1, reason last, no finished mark')
        d6 = tree(tmp, 'uit6')
        rc, out = prepare(d6, f'--game={pk / "base.nsp"}', f'--update={pk / "upd.nsp"}', f'--prod-keys={pk / "prod.keys"}',
                          env_extra={'STUB_FAIL': 'The update is not 1.4.3.'})
        check(rc == 1 and out[-1] == 'wrong-input game The update is not 1.4.3.', 'package problem told by update.py: wrong-input game <words>')
        # ---- a path with spaces: the installer's rule, stopped before anything is built
        d7 = tree(tmp, 'with space')
        rc, out = prepare(d7, f'--game={tmp / "dump"}', env_extra=hx)
        check(rc == 1 and 'space' in out[-1] and stub_args(d7) is None, 'a space in the install path: stopped early, reason last, nothing built')
        rc, out = prepare(tree(tmp, 'uit-é'), f'--game={tmp / "dump"}', env_extra=hx)
        check(rc == 1 and 'special letter' in out[-1], 'a special letter in the install path: stopped early')
        # ---- RECOMPLAUNCHER=1 in the launcher itself (script mode, no network, update.py is a stand-in)
        d8 = tree(tmp, 'uit8')
        (d8 / 'UltraInstinctTears.exe').write_bytes(b'stand-in')
        base = dict(os.environ, SDL_VIDEODRIVER='offscreen', SDL_AUDIODRIVER='dummy', HOME=str(tmp / 'home'), TOTK_LAUNCHER_PYTHON=sys.executable)
        base.pop('RECOMPLAUNCHER', None)
        script = 'startupcheck:0;checkucheck:%s;press:update;%s;save;quit'
        r = subprocess.run([EXE, '--dir', str(d8), '--size', '1280x720', '--script', script % ('off', 'title:Install update;bodyhas:RecompLauncher keeps this up to date;cancel;nodialog')],
                           capture_output=True, text=True, env=dict(base, RECOMPLAUNCHER='1'), timeout=60)
        check(r.returncode == 0 and 'FAIL' not in r.stdout + r.stderr, 'launcher with RECOMPLAUNCHER=1: no start-up check, Install update says RecompLauncher keeps it up to date')
        check('update check: off (RecompLauncher keeps the game up to date)' in r.stdout + r.stderr, 'launcher with RECOMPLAUNCHER=1: the log says why the check is off')
        r = subprocess.run([EXE, '--dir', str(d8), '--size', '1280x720', '--script', 'startupcheck:30;checkucheck:armed;save;quit'],
                           capture_output=True, text=True, env=base, timeout=60)
        check(r.returncode == 0 and 'FAIL' not in r.stdout + r.stderr, 'launcher without the variable: the start-up check is armed as before')
        r = subprocess.run([EXE, '--dir', str(d8), '--size', '1280x720', '--script', 'startupcheck:30;checkucheck:armed;save;quit'],
                           capture_output=True, text=True, env=dict(base, RECOMPLAUNCHER='0'), timeout=60)
        check(r.returncode == 0 and 'FAIL' not in r.stdout + r.stderr, 'launcher with RECOMPLAUNCHER=0: the start-up check is armed as before')
        # ---- tools/update.py and tools/setup.py
        up = ROOT / 'tools' / 'update.py'
        def upd(*a, rl=True):
            env = dict(os.environ, UIT_UPDATE_API='http://127.0.0.1:9')
            env.pop('RECOMPLAUNCHER', None)
            if rl:
                env['RECOMPLAUNCHER'] = '1'
            return subprocess.run([sys.executable, str(up), *a], capture_output=True, text=True, env=env, timeout=60)
        zipf = tmp / 'nothing.zip'
        for sub in (['check'], ['download'], ['install', str(zipf)]):
            r = upd(*sub)
            check(r.returncode != 0 and 'RecompLauncher keeps Ultra Instinct Tears up to date' in r.stdout + r.stderr, f'update.py {sub[0]} with RECOMPLAUNCHER=1: refused with a clear message, exit {r.returncode}')
            r = upd(*sub, rl=False)
            check('RecompLauncher keeps' not in r.stdout + r.stderr, f'update.py {sub[0]} without it: not refused')
        r = upd('scan', '--tsv', '--online')
        check(r.returncode == 0 and 'online' not in r.stdout.split('current', 1)[-1], 'update.py scan --online with RECOMPLAUNCHER=1: no GitHub lookup')
        r = upd('scan', '--tsv', '--online', rl=False)
        check(r.returncode == 0 and '\nonline' in '\n' + r.stdout, 'update.py scan --online without it: asks GitHub as before (here: an "online" line)')
        src = (ROOT / 'tools' / 'setup.py').read_text()
        i = src.index("rl_keep = os.environ.get('RECOMPLAUNCHER') == '1' and exe.is_file()")
        j = src.index("subprocess.run([sys.executable, 'tools/build_launcher.py'")
        between = src[i:j]
        check(i < j and 'if rl_keep:' in between and 'else:' in between and 'not rl_keep' in between and src[:j].rstrip().endswith('else:\n        launcher ='), 'setup.py: the launcher is built only when it is not kept (source check; setup.py itself was not run)')
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print(f'{len(fails)} failed' if fails else 'all passed')
    sys.exit(1 if fails else 0)


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
"""The ThinLTO link command on Windows (MinGW ld.lld, not lld-link): jobs, cache, GHASH, debug info.

The game is linked with clang -fuse-ld=lld targeting x86_64-w64-windows-gnu, which runs ld.lld -m i386pep.
That driver takes GNU-style flags and rewrites them for the COFF linker (--thinlto-jobs=N becomes
/opt:lldltojobs=N, --thinlto-cache-dir= becomes /lldltocache:). /DEBUG:GHASH is passed with -Xlink.
"""
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import types

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import build_game  # noqa: E402

fails = []


def check(cond, what):
    print(('ok   ' if cond else 'FAIL ') + what, flush=True)
    if not cond:
        fails.append(what)


def flags(lto='thin', opt='O2', pgo='off'):
    a = types.SimpleNamespace(opt=opt, lto=lto, pgo=pgo, profile='build/pgo/uit.profdata')
    # speed_flags mutates module globals; restore afterwards
    saved = (build_game.CFLAGS, build_game.GAME_CFLAGS, build_game.GAME_O0_FLAGS, build_game.LINK_EXTRA)
    try:
        build_game.speed_flags(a)
        return build_game.CFLAGS, build_game.GAME_CFLAGS, build_game.GAME_O0_FLAGS, build_game.LINK_EXTRA
    finally:
        (build_game.CFLAGS, build_game.GAME_CFLAGS, build_game.GAME_O0_FLAGS, build_game.LINK_EXTRA) = saved


def ninja_text(lto='thin', cpus=8):
    """Write build.ninja the same way tools/tests/test_o0_try.py does, with a few stand-in game files."""
    with tempfile.TemporaryDirectory() as d:
        tree = pathlib.Path(d)
        files = subprocess.run(['git', '-C', str(ROOT), 'ls-files', '-co', '--exclude-standard'],
                               capture_output=True, text=True, check=True).stdout.split('\n')
        for f in files:
            if f and (f.startswith(('tools/', 'src/', 'assets/', 'third_party/inter/')) or '/' not in f):
                p = ROOT / f
                if p.is_file():
                    (tree / f).parent.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(p, tree / f)
        gen = tree / 'data/generated'
        for m in ('main', 'subsdk0', 'sdk'):
            (gen / m).mkdir(parents=True)
            (gen / m / f'{m}_stub.c').write_text('int x_%s;\n' % m)
        sysroot = tree / 'fake64'
        (sysroot / 'bin').mkdir(parents=True)
        (sysroot / 'bin/clang.exe').write_text('')
        shim = ('import sys; sys.path.insert(0, "tools"); import build_game as b; '
                'b.compile_then_link = lambda *a, **k: 0; b.frame_report = lambda *a: 0; b.main()')
        args = ['--generated', 'data/generated', '--target', 'ultratears', '--cpus', str(cpus),
                '--no-dlss', '--lto', lto]
        r = subprocess.run([sys.executable, '-c', shim, *args], cwd=tree, capture_output=True, text=True,
                           env=dict(os.environ, ULTRS_CLANG64=str(sysroot / 'bin')))
        if r.returncode:
            check(False, f'build_game.py ran:\n{r.stdout}\n{r.stderr}')
            return '', False
        text = (tree / 'build/build.ninja').read_text()
        cache = (tree / 'build/lto-cache').is_dir()
        return text, cache


def unit_flags():
    cflags, game, o0, link = flags('thin')
    check('-gcodeview-ghash' in cflags.split() and '-g' in cflags.split() and '-gcodeview' in cflags.split(),
          'host compile: full CodeView plus type hashes (-gcodeview-ghash)')
    check('-gline-tables-only' in game.split() and '-gcodeview-ghash' in game.split(),
          'generated game C: line tables only, with the same type hashes')
    check('-gline-tables-only' in o0.split() and '-flto=thin' not in o0,
          'unoptimized game C: line tables only, no ThinLTO')
    check('--thinlto-jobs=$ltojobs' in link, 'ThinLTO jobs: GNU --thinlto-jobs (MinGW ld.lld), ninja $ltojobs')
    check('--thinlto-cache-dir=build/lto-cache' in link,
          'ThinLTO cache directory is under build/ (the updater leaves that folder alone)')
    check('cache_size_bytes=16g' in link and 'prune_after=336h' in link and 'prune_interval=24h' in link,
          'ThinLTO cache policy: 16 GB, keep for two weeks, prune at most once a day')
    check('/opt:lldltojobs' not in link and '/lldltocache' not in link,
          'no lld-link spellings on the clang -Wl line (MinGW ld.lld would treat them as unknown)')
    cflags_off, _, _, link_off = flags('off')
    check('--thinlto-jobs' not in link_off and '-flto=thin' not in link_off,
          'without ThinLTO: no ThinLTO link flags')
    check('-gcodeview-ghash' in cflags_off, 'type hashes are also emitted when ThinLTO is off')


def ninja():
    text, cache = ninja_text('thin', cpus=12)
    if not text:
        return
    # The command is one line: "  command = clang ..."
    cmd = ''
    for line in text.splitlines():
        if line.startswith('  command = clang -fuse-ld=lld'):
            cmd = line
            break
    check(bool(cmd), 'build.ninja has a clang -fuse-ld=lld link rule (MinGW ld.lld, not lld-link)')
    check('lld-link' not in text, 'build.ninja never invokes lld-link')
    check('-Wl,--thinlto-jobs=$ltojobs' in cmd, 'link rule: --thinlto-jobs=$ltojobs (expanded per link)')
    check('-Wl,--thinlto-cache-dir=build/lto-cache' in cmd, 'link rule: cache dir build/lto-cache')
    check('prune_interval=24h' in cmd and 'cache_size_bytes=16g' in cmd, 'link rule: cache prune policy')
    check('-Wl,--threads=$ltojobs' in cmd, 'link rule: --threads=$ltojobs (PDB merge and the rest of the link)')
    check('-Wl,-Xlink,-debug:ghash' in cmd, 'link rule: -Xlink,-debug:ghash (MinGW form of /DEBUG:GHASH)')
    check('-Wl,--pdb=$pdb' in cmd, 'link rule: --pdb still writes the PDB')
    check('\n  ltojobs = 12\n' in text, 'the link edge sets ltojobs to --cpus (12 here)')
    check(cache, 'build/lto-cache is created with the ninja file')
    cflags = next((ln for ln in text.splitlines() if ln.startswith('cflags = ')), '')
    gameflags = next((ln for ln in text.splitlines() if ln.startswith('gameflags = ')), '')
    check('-gcodeview-ghash' in cflags and '-gline-tables-only' not in cflags,
          'cflags (host): full CodeView plus type hashes')
    check('-gline-tables-only' in gameflags and '-gcodeview-ghash' in gameflags,
          'gameflags: line tables only, with type hashes')

    text_off, cache_off = ninja_text('off', cpus=12)
    cmd_off = next((ln for ln in text_off.splitlines() if ln.startswith('  command = clang -fuse-ld=lld')), '')
    check('--thinlto-jobs' not in cmd_off, 'ThinLTO off: no --thinlto-jobs on the link line')
    check('-Wl,-Xlink,-debug:ghash' in cmd_off and '-Wl,--threads=$ltojobs' in cmd_off,
          'ThinLTO off: GHASH and --threads still apply (the PDB merge is the same)')
    check(not cache_off, 'ThinLTO off: no lto-cache directory is created')


def main():
    unit_flags()
    ninja()
    if fails:
        print(f'{len(fails)} failed')
        return 1
    print('ok: ThinLTO link flags (MinGW ld.lld jobs, cache, GHASH, game line tables)')
    return 0


if __name__ == '__main__':
    sys.exit(main())

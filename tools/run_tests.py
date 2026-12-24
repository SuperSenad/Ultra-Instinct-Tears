"""Builds and runs the tests in tools/tests (C, C++ and Python) and says which passed, failed or were skipped.

The C / C++ tests carry their own build line in a comment at the top ("cc -O2 ... -o /tmp/t && /tmp/t"). This script
reads that line, so there is no second list to keep up to date: a new test with such a line is run by itself. The few
tests without one are in EXTRA below. Everything is built in a temporary folder; nothing is written to the repository.
No game files are needed.

    python3 tools/run_tests.py                 all tests
    python3 tools/run_tests.py hitch dirty     only the tests with one of these words in their name
    python3 tools/run_tests.py --list          what would be run, without running it
    python3 tools/run_tests.py --kind c        only C / C++ tests ("py": only the Python ones)
    python3 tools/run_tests.py -j 2 --timeout 300 --verbose

What some tests need (without it they are skipped and the reason is printed):
    UIT_SDL3=<prefix>   an SDL3 install (include/SDL3 and lib): the launcher and overlay tests; else pkg-config sdl3
    zstd.h, vulkan.h    libzstd-dev and libvulkan-dev on Debian / Ubuntu
    UIT_CC / UIT_CXX    the compiler for "cc" / "c++" lines (default: clang when there is one)
These are box tests for Linux (the game itself only builds for Windows). Exit code: 0 when nothing failed.
"""
import argparse
import concurrent.futures
import os
import pathlib
import re
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parents[1]
TESTS = ROOT / 'tools' / 'tests'
FS = ('src/host/modfs.c src/host/restbl.c src/host/romfix.c src/host/prompts.c src/host/prompt_live.c src/host/uit_display.c')

# Tests without a complete build line of their own: compiler arguments, then the runs (arguments of each).
EXTRA = {
    'test_ap_ranges.c': ('-O2', ['']),
    'test_fs_mods.c': (f'-O1 -w -Isrc -Isrc/host {FS} src/host/save_txn.c -lzstd -lm -lpthread',
                       ['on', 'off', 'none', 'norestbl', 'vanilla']),
    'test_fs_romfix.c': (f'-O1 -w -Isrc -Isrc/host {FS} src/host/save_txn.c -lzstd -lm -lpthread', ['']),
    'test_hdr_final.c': ('-O1 -Wall -Isrc/gfx -Isrc/gfx/nvn/include -Isrc src/gfx/vkb_hdr.c src/gfx/vkb_hdr_spv.c -lpthread', ['']),
    'test_readahead.c': ('-O2 -Isrc/gfx', ['']),
    'test_save_txn.c': (f'-O1 -w -Isrc -Isrc/host {FS} -lzstd -lm -lpthread', ['']),
    'test_sbsize.c': ('-O2 -Isrc/gfx', ['']),
    'test_tbud.c': ('-O2 -Isrc/gfx -lm', ['']),
    'test_uwlog.c': ('-O2 -pthread -Isrc/gfx', ['']),
    'test_wtq.c': ('-O2 -pthread -Isrc/gfx -Isrc/gfx/nvn', ['']),
}
# Built and run by a script of their own, which is what runs them here.
DRIVEN = {
    'test_benchcmp.cpp': ['sh', 'tools/tests/run_benchcmp.sh'],
    'test_ap_stub.c': ['sh', 'tools/tests/run_ap_stub.sh'],
    'test_excl_preempt.c': ['sh', 'tools/tests/run_excl_preempt.sh'],
    'test_gamepics.cpp': ['sh', 'tools/tests/run_gamepics.sh'],
    'test_armor3d.cpp': ['sh', 'tools/tests/run_armor3d.sh'],
}
# Need something this script cannot supply.
SKIP = {
    'test_frame_core.c': 'run by test_frame_core.py',
    'test_presync_prescan.c': 'run by test_presync_prescan.py',
    'test_framegen.cpp': 'needs a Vulkan device: sh tools/tests/run_framegen.sh',
    'test_unzip.cpp': 'run by tools/test_installer.py',
    'test_overlay.cpp': 'several objects: see its build line',
    'test_fpcr_host.c': 'several objects: see its build line',
    'test_gfx_selfcall.py': 'needs --builder and --clang (the Windows toolchain)',
    'test_recomplauncher.py': 'needs a built launcher (see RELEASING.md)',
    'test_prompts.py': 'needs the test_prompts.c program in /tmp/t (see its top)',
}
# Other arguments than its build line gives (the full run of this one takes minutes).
ARGS = {'test_imgidx.c': [['quick']]}
# Runs that must fail: they show the bug the test is about, with the old behaviour switched on.
MUST_FAIL = {('test_shadow_pending.c', 'old')}
# These check times or a share that depends on how threads interleave: on a busy PC one try can miss, so they get three.
# The result says when it took more than one.
TIMED = {'test_core_spin.py', 'test_urecycle.c'}
# Output that means "something is missing on this PC", not "the code is wrong".
MISSING = re.compile(r"No module named '(?!tools)[\w.]+'|cannot find \S*libclang_rt|glslangValidator not found|"
                     r"No such file or directory: '[^']*(?:clang|glslang|spirv)[^']*'|vkCreateInstance\([^\n]*: -9|"
                     r"fatal error: '?(?:zstd\.h|vulkan/\S+|SDL3/\S+?)'?(?: file not found|: No such file)")


def sdl3():
    """The compiler and linker flags for SDL3, or None."""
    p = os.environ.get('UIT_SDL3')
    if p:
        return [f'-I{p}/include'], [f'-L{p}/lib', '-lSDL3', f'-Wl,-rpath,{p}/lib']
    if shutil.which('pkg-config') and subprocess.run(['pkg-config', '--exists', 'sdl3']).returncode == 0:
        get = lambda a: shlex.split(subprocess.run(['pkg-config', a, 'sdl3'], capture_output=True, text=True).stdout)
        return get('--cflags'), get('--libs')
    return None


def compiler(word):
    cxx = word in ('c++', 'g++', 'clang++')
    own = os.environ.get('UIT_CXX' if cxx else 'UIT_CC')
    if own:
        return own
    return shutil.which('clang++' if cxx else 'clang') or shutil.which('c++' if cxx else 'cc') or word


COMMAND = re.compile(r'(?:^|(?<=[\s:(]))(?:cc|gcc|clang|c\+\+|g\+\+|clang\+\+)\s+-')


def documented(path):
    """The first build command in the comment at the top of a test, its continuation lines joined; None without one."""
    head = path.read_text(encoding='utf-8', errors='replace').splitlines()[:40]
    strip = lambda s: re.sub(r'\*/\s*$', '', re.sub(r'^\s*(?://+|/\*+|\*)?\s?', '', s)).rstrip()
    for i, raw in enumerate(head):
        if not re.match(r'\s*(//|/\*|\*)', raw):
            continue
        text = strip(raw)
        starts = [m.start() for m in COMMAND.finditer(text) if path.name not in text[:m.start()]]
        if not starts:
            continue
        cmd, k = text[starts[-1]:], i + 1       # the last one before the file's name: prose may name a compiler too
        while k < len(head) and (cmd.endswith('\\') or not re.search(r'&&|\s-o\s', cmd)) and re.match(r'\s*(//|\*)', head[k]):
            cmd = cmd.rstrip('\\').rstrip() + ' ' + strip(head[k]).strip()
            k += 1
        if path.name in cmd:
            return cmd
    return None


def plan(path, tmp):
    """(build command, [(environment, run command)]) of a C / C++ test; raises LookupError(reason) when it is skipped."""
    exe = str(tmp / path.stem)
    rel = path.relative_to(ROOT).as_posix()
    if path.name in EXTRA:
        flags, runs = EXTRA[path.name]
        flags = shlex.split(flags)
        libs = [f for f in flags if f.startswith('-l')]
        return ([compiler('cc'), *[f for f in flags if f not in libs], rel, *libs, '-o', exe],
                [({}, [exe, *shlex.split(r)]) for r in runs])
    line = documented(path)
    if not line:
        raise LookupError('no build line at its top (add one, or an entry in EXTRA)')
    line = re.sub(r'\s-[IL]<[^>]*>(?:/\w+)?', lambda m: ' @SDL@' if 'SDL' in m.group(0) else '', line)   # -I<zstd.h folder>
    line = re.split(r'\s;|\s{3,}\(|\s\[', line)[0]                  # "; -DPROBE=1 must fail", "   (from the repo root)", "[out-dir]"
    parts = re.split(r'\s*&&\s*', line)
    words = shlex.split(parts[0])
    out, args, i = None, [], 1
    while i < len(words):
        w = words[i]
        if w == '-o' and i + 1 < len(words):
            out, i = words[i + 1], i + 2
            continue
        args.append(w.replace('x86_64_v3', 'x86-64-v3') if w.startswith('-march=') else w)   # zig cc's spelling
        i += 1
    if '@SDL@' in args or '-lSDL3' in args:
        s = sdl3()
        if not s:
            raise LookupError('SDL3 not found (UIT_SDL3=<prefix>)')
        args = s[0] + [a for a in args if a not in ('@SDL@', '-lSDL3')] + s[1]
    runs = []
    for part in parts[1:]:
        m = re.match(r'for (\w+) in (.*?); do (.*?)(?: \|\| .*)?; done', part)      # for m in "" sync; do /tmp/t $m; done
        each = [re.sub(r'\$' + m.group(1) + r'\b', v, m.group(3)) for v in shlex.split(m.group(2))] if m else [part]
        for one in each:
            env, argv = {}, shlex.split(one)
            while argv and re.match(r'\w+=', argv[0]):
                k, v = argv.pop(0).split('=', 1)
                env[k] = v
            if argv and (argv[0] == out or argv[0].startswith('./')):
                runs.append((env, [exe, *argv[1:]]))
    if path.name in ARGS:
        runs = [({}, [exe, *a]) for a in ARGS[path.name]]
    libs = [a for a in args if a.startswith('-l')]                  # after the sources, whatever the order in the comment
    return [compiler(words[0]), *[a for a in args if a not in libs], *libs, '-o', exe], runs or [({}, [exe])]


def call(cmd, env, timeout, tmp):
    """(exit code, output); the exit code is None after a timeout. A test's own children end with it."""
    e = {**os.environ, 'TMPDIR': str(tmp), 'PYTHONDONTWRITEBYTECODE': '1', **env}
    p = subprocess.Popen(cmd, cwd=ROOT, env=e, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         start_new_session=os.name == 'posix')
    try:
        out = p.communicate(timeout=timeout)[0]
        return p.returncode, out.decode('utf-8', 'replace')
    except subprocess.TimeoutExpired:
        if os.name == 'posix':
            os.killpg(p.pid, signal.SIGKILL)
        else:
            p.kill()
        return None, p.communicate()[0].decode('utf-8', 'replace')


def run(path, base, timeout):
    """(result, note, output, seconds) of one test; result: pass, fail, skip."""
    t0 = time.monotonic()
    done = lambda r, note='', out='': (r, note, out, time.monotonic() - t0)
    if path.name in SKIP:
        return done('skip', SKIP[path.name])
    tmp = base / path.name.replace('.', '_')
    tmp.mkdir()
    if path.suffix == '.py':
        steps = [({}, [sys.executable, str(path)])]
    elif path.name in DRIVEN:
        if path.name in ('test_gamepics.cpp', 'test_armor3d.cpp') and not sdl3():
            return done('skip', 'SDL3 not found (UIT_SDL3=<prefix>)')
        steps = [({}, DRIVEN[path.name])]
    else:
        try:
            build, steps = plan(path, tmp)
        except LookupError as e:
            return done('skip', str(e))
        rc, out = call(build, {}, timeout, tmp)
        if rc != 0:
            m = MISSING.search(out)
            return done('skip', m.group(0)) if m else done('fail', 'does not build', shlex.join(build) + '\n' + out)
    log = ''
    for env, cmd in steps:
        rc, out = call(cmd, env, timeout, tmp)
        log += out
        if rc is None:
            return done('fail', f'no end after {timeout} s', log)
        if (path.name, *cmd[1:]) in MUST_FAIL:
            if rc == 0:
                return done('fail', f'"{cmd[1]}" must fail (it switches the old bug on) and did not', log)
            continue
        if rc != 0:
            m = MISSING.search(out)
            shown = ' '.join([*(f'{k}={v}' for k, v in env.items()), pathlib.Path(cmd[0]).name, *cmd[1:]])
            return done('skip', m.group(0)) if m else done('fail', f'exit code {rc}: {shown}', log)
    if re.match(r'SKIP\b', log):
        return done('skip', log.splitlines()[0][:120])
    return done('pass', '', log)


def run_timed(path, base, timeout):
    for n in range(1, 4):
        sub = base / f'try{n}'
        sub.mkdir(exist_ok=True)
        r = run(path, sub, timeout)
        if r[0] != 'fail' or path.name not in TIMED:
            break
    return (r[0], f'passed on try {n} (depends on timing)', *r[2:]) if r[0] == 'pass' and n > 1 else r


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('words', nargs='*', help='only tests with one of these words in their name')
    ap.add_argument('-j', '--jobs', type=int, default=1, help='tests at the same time (default 1: several measure time)')
    ap.add_argument('--timeout', type=int, default=600, help='seconds for one build or run (default 600)')
    ap.add_argument('--kind', choices=('c', 'py'), help='only the C / C++ or only the Python tests')
    ap.add_argument('--list', action='store_true', help='print the commands, run nothing')
    ap.add_argument('--verbose', action='store_true', help='print the output of tests that pass too')
    a = ap.parse_args()
    suffixes = {'c': ('.c', '.cpp'), 'py': ('.py',), None: ('.c', '.cpp', '.py')}[a.kind]
    tests = [p for p in sorted(TESTS.glob('test_*')) if p.suffix in suffixes and (not a.words or any(w in p.name for w in a.words))]
    if not tests:
        print('no test has that name')
        return 2
    if os.name == 'posix':
        os.makedirs('/tmp/t', exist_ok=True)       # a few tests write there by name
    count, failed = {'pass': 0, 'fail': 0, 'skip': 0}, []
    with tempfile.TemporaryDirectory(prefix='uit-tests-') as d:
        base = pathlib.Path(d)
        if a.list:
            for p in tests:
                try:
                    if p.name in SKIP:
                        raise LookupError(SKIP[p.name])
                    print(p.name + ': ' + (shlex.join(DRIVEN[p.name]) if p.name in DRIVEN else 'python' if p.suffix == '.py'
                                           else shlex.join(plan(p, base)[0])))
                except LookupError as e:
                    print(f'{p.name}: skipped, {e}')
            return 0
        with concurrent.futures.ThreadPoolExecutor(max(1, a.jobs)) as pool:
            for p, (result, note, out, sec) in zip(tests, pool.map(lambda p: run_timed(p, base, a.timeout), tests)):
                count[result] += 1
                print(f'{result.upper():4}  {p.name}  ({sec:.1f} s)' + (f'  {note}' if note else ''), flush=True)
                if result == 'fail':
                    failed.append(p.name)
                if out and (result == 'fail' or a.verbose):
                    print('      | ' + '\n      | '.join(out.rstrip().splitlines()[-25:]), flush=True)
    print(f"\n{count['pass']} passed, {count['fail']} failed, {count['skip']} skipped")
    if failed:
        print('failed: ' + ' '.join(failed))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())

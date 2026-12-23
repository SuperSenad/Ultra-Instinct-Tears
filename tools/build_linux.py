#!/usr/bin/env python3
"""[UIT 0573] EXPERIMENTAL: builds the game for Linux (x86-64), from the same sources as the Windows build.

    python3 tools/build_linux.py --check        everything but the game's own code, linked with empty game tables: shows that
                                                the port still builds for Linux. Needs no game files. Not playable.
    python3 tools/build_linux.py                the game: also compiles the translated code in data/generated (made on Windows by
                                                setup.py, or by tools/gen_game.py from your own dump). A first build takes long.

What it needs (Ubuntu / Debian names): clang, libvulkan-dev, libopus-dev, libvpx-dev, libzstd-dev and SDL3 (3.4 or newer:
pkg-config sdl3, or --sdl PREFIX). --vulkan-headers DIR for newer Vulkan headers than the system's.

State: it compiles and links and starts; nobody has played with it yet. Not there: DLSS (Windows only; FSR works on every
card), the CPU profiler and the memory watch (development tools), and setup itself: tools/setup.py still runs on Windows only.
"""
import argparse
import concurrent.futures
import os
import pathlib
import shlex
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import build_game as win  # noqa: E402   the one list of source files

FFX = 'third_party/FidelityFX'
SWAP = {'src/runtime/platform/windows.c': 'src/runtime/platform/linux.c', 'src/host/profiler.c': 'src/host/devtools_none.c',
        'src/host/watch.c': None}
BASE = '-march=x86-64-v3 -g1 -fno-strict-aliasing -D_FILE_OFFSET_BITS=64 -w'
EMPTY = ''.join(f'const unsigned long long {m}_fn_addrs[1]; void (*const {m}_fn_ptrs[1])(void*); const unsigned long long {m}_fn_count = 0;\n'
                for m in ('main', 'subsdk0', 'sdk')) + (
    'const int main_aspect_patch, main_cheat_amiibo_patch, main_cheat_arrows_patch, main_cheat_durability_patch, main_cheat_stamina_patch, '
    'main_fxaa_flag_patch, main_lod_patch, main_output_res_patch, main_quality_patch, main_render_res_patch, main_shadow_patch, '
    'main_shadow_probes, main_rowcache_stage, main_rowcache_n;\n'
    'const unsigned long long main_shadow_probe_sites[1], main_rowcache_g[1], main_rowcache_v[1], main_rowcache_lo, main_rowcache_hi;\n'
    'const unsigned main_rowcache_name_off[1]; const char main_lift_build[] = "none";\n')


def pkg(name, what):
    r = subprocess.run(['pkg-config', what, name], capture_output=True, text=True)
    return shlex.split(r.stdout) if r.returncode == 0 else None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--check', action='store_true', help='build without the game\'s code (no game files needed)')
    ap.add_argument('--generated', default='data/generated')
    ap.add_argument('--sdl', help='an SDL3 install (include/ and lib/) instead of pkg-config')
    ap.add_argument('--vulkan-headers', help='a folder with vulkan/vulkan.h')
    ap.add_argument('-j', type=int, default=os.cpu_count() or 1)
    ap.add_argument('--out', help='default: ultrainstincttears in the game folder; build/linux/uit-check with --check')
    a = ap.parse_args()
    os.chdir(ROOT)
    obj = pathlib.Path('build/linux')
    obj.mkdir(parents=True, exist_ok=True)
    win.version_files(ROOT / 'build'), win.icon_header(ROOT / 'build'), win.font_header(ROOT / 'build')
    if a.sdl:
        sdl_c, sdl_l = [f'-I{a.sdl}/include'], [f'-L{a.sdl}/lib', '-lSDL3', f'-Wl,-rpath,{os.path.abspath(a.sdl)}/lib']
    else:
        sdl_c, sdl_l = pkg('sdl3', '--cflags'), pkg('sdl3', '--libs')
        if sdl_l is None:
            sys.exit('SDL3 not found: install its development files, or give --sdl PREFIX')
    common = shlex.split(BASE) + (['-I' + a.vulkan_headers] if a.vulkan_headers else []) + sdl_c + ['-Ibuild']
    jobs = []   # (output, [command, ...]: the first that works)

    def add(src, flags):
        out = obj / (src.replace('/', '_') + '.o')
        cc = ['clang++', '-std=c++17'] if src.endswith('.cpp') else ['clang', '-std=gnu11']
        jobs.append((out, [cc + common + flags + ['-MD', '-MF', f'{out}.d', '-c', src, '-o', str(out)]]))

    for src in win.RUNTIME + win.TARGETS['ultratears']:
        src = SWAP.get(src, src)
        if src and src not in win.GFX:
            add(src, ['-O2', '-Isrc', '-Isrc/runtime', '-Isrc/host', '-Isrc/gfx', '-Isrc/gfx/nvn', '-Isrc/gfx/nvn/include', '-Isrc/vk', '-Ithird_party'])
    gfx = ['-O2', '-D_GNU_SOURCE', '-DTOTK_NO_DLSS'] + win.GFX_INCLUDES.split() + ['-Isrc/runtime/platform/posix', '-Isrc', '-Isrc/runtime', '-Isrc/host']
    for src in win.GFX:
        if src in ('src/vk/vk_fsr3.cpp', 'src/vk/vk_fg.cpp') or src.startswith(FFX):
            add(src, gfx + ['-Isrc/vk', '-include', f'{FFX}/ffx_compat.h', f'-I{FFX}/sdk/include', f'-I{FFX}/sdk/src/shared',
                            f'-I{FFX}/sdk/src/backends/shared', f'-I{FFX}/spirv', f'-I{FFX}'])
        else:
            add(src, gfx)
    add('src/runtime/platform/posix/posix.c', ['-O2', '-Isrc/runtime/platform/posix'])
    if a.check:
        empty = obj / 'empty_game.c'
        win.write_if_changed(empty, EMPTY)
        add(empty.as_posix(), ['-O2'])
    else:
        gen = pathlib.Path(a.generated)
        game = [c.as_posix() for m in ('main', 'subsdk0', 'sdk') for c in sorted((gen / m).glob('*.c'))]
        if not game:
            sys.exit(f'{gen} has no translated game code. It is made from your own copy of the game: run setup.py on Windows, or '
                     'tools/gen_game.py on your extracted files. (--check builds everything else without it.)')
        for c in game:   # -O2 within 4 minutes, else -O0 as the Windows build does with the few huge files
            out = obj / (pathlib.Path(c).parent.name + '_' + pathlib.Path(c).stem + '.o')
            cmd = ['clang', '-std=gnu11'] + common + ['-Isrc/runtime', '-MD', '-MF', f'{out}.d', '-c', c, '-o', str(out)]
            jobs.append((out, [cmd + ['-O2'], cmd + ['-O0', '-Dalways_inline=noinline']]))

    def fresh(out, cmds):
        try:
            t = out.stat().st_mtime
            if pathlib.Path(f'{out}.cmd').read_text() != repr(cmds):
                return False
            deps = pathlib.Path(f'{out}.d').read_text().replace('\\\n', ' ').split(':', 1)[1].split()
            return all(os.stat(d).st_mtime <= t for d in deps)
        except (OSError, IndexError):
            return False

    def build(job):
        out, cmds = job
        if fresh(out, cmds):
            return None
        err = ''
        for k, c in enumerate(cmds):
            try:
                r = subprocess.run(c, capture_output=True, text=True, timeout=240 if k + 1 < len(cmds) else None)
            except subprocess.TimeoutExpired:
                continue
            if r.returncode == 0:
                pathlib.Path(f'{out}.cmd').write_text(repr(cmds))
                return None
            err = r.stderr
        return f'{out}: {err.strip()[:2000]}'

    bad = 0
    with concurrent.futures.ThreadPoolExecutor(a.j) as ex:
        for n, e in enumerate(ex.map(build, jobs), 1):
            if e:
                bad += 1
                print(e, flush=True)
            if n % 200 == 0:
                print(f'{n} of {len(jobs)} files', flush=True)
    if bad:
        sys.exit(f'{bad} of {len(jobs)} files do not compile for Linux')
    exe = a.out or ('build/linux/uit-check' if a.check else 'ultrainstincttears')
    lst = obj / 'link.txt'
    lst.write_text('\n'.join(str(j[0]) for j in jobs))
    r = subprocess.run(['clang++', '-o', exe, f'@{lst}'] + sdl_l + ['-lopus', '-lvpx', '-lzstd', '-lm', '-lpthread', '-ldl', '-rdynamic'])
    if r.returncode:
        sys.exit('the link failed: the lines above say why')
    print(f'{len(jobs)} files compiled and linked: {exe}' + (' (without the game\'s code: a build check, not playable)' if a.check else ''))


if __name__ == '__main__':
    main()

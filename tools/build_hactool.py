"""[UIT 0531] Build hactool from third_party/hactool (SciresM/hactool at 1d64a83 with its bundled mbedtls 2.6.1 and the
patches in tools/hactool/, see third_party/hactool/README-UIT.md). The game-package route of tools/setup.py
(tools/game_package.py) uses it to decrypt the player's own base game and update and to merge them.

Adapted from totk-pc-recomp's tools/build_hactool.py (MIT, Copyright (c) 2026 Valiantsin Dzerakh): the same pinned
commit and patches, built here without make or MSYS2: every C file is compiled by the clang the build already uses
(deps\\clang64 on Windows, the builder package's clang 23), so nothing new is downloaded.

  python tools/build_hactool.py [--cc CMD] [--windres CMD] [--target windows|linux] [--out DIR]

Writes <out>/hactool.exe (Windows) or <out>/hactool and <out>/LICENSE (hactool's ISC license). Default out: deps\\hactool.
"""
import argparse
import concurrent.futures
import os
import pathlib
import shlex
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
SRC = ROOT / 'third_party' / 'hactool'
COMMIT = '1d64a83450e025622f3468c28fc4164dad2c5ef6'
# hactool's Makefile (the object list of its hactool$(EXEEXT) rule, and its CFLAGS line)
HACTOOL_C = ('save', 'sha', 'aes', 'extkeys', 'rsa', 'npdm', 'bktr', 'kip', 'packages', 'pki', 'pfs0', 'hfs0',
             'nca0_romfs', 'romfs', 'utils', 'nax0', 'nso', 'lz4', 'nca', 'xci', 'main', 'filepath', 'ConvertUTF', 'cJSON')
DEFINES = ['-D_BSD_SOURCE', '-D_POSIX_SOURCE', '-D_POSIX_C_SOURCE=200112L', '-D_DEFAULT_SOURCE',
           '-D__USE_MINGW_ANSI_STDIO=1', '-D_FILE_OFFSET_BITS=64']
CFLAGS = ['-O2', '-std=gnu11', '-w']   # third-party code: its warnings are not ours to fix


# the mbedtls modules hactool links (the members its link pulls from libmbedcrypto.a; the rest is not shipped)
MBEDTLS_C = ('aes', 'aesni', 'arc4', 'bignum', 'blowfish', 'camellia', 'ccm', 'cipher', 'cipher_wrap', 'cmac', 'des', 'gcm',
             'gf128mul', 'md', 'md5', 'md_wrap', 'ripemd160', 'sha1', 'sha256', 'sha512')


def sources():
    lib = [SRC / 'mbedtls' / 'library' / f'{n}.c' for n in MBEDTLS_C]
    return [SRC / f'{n}.c' for n in HACTOOL_C] + lib


def exe_name(target):
    return 'hactool.exe' if target == 'windows' else 'hactool'


def build(out, cc, windres=None, target='windows', jobs=None, log=print):
    """Compile and link; returns the path of the program. cc / windres: command lists."""
    out = pathlib.Path(out)
    out.mkdir(parents=True, exist_ok=True)
    exe = out / exe_name(target)
    inc = ['-I', str(SRC / 'mbedtls' / 'include')]
    if target == 'windows':   # strings.h, which the builder's trimmed sysroot lacks (third_party/hactool/compat)
        inc += ['-I', str(SRC / 'compat')]
    with tempfile.TemporaryDirectory(prefix='hactool-') as tmp:
        tmp = pathlib.Path(tmp)
        jobs_ = []
        for i, src in enumerate(sources()):
            obj = tmp / f'{i:03d}-{src.stem}.o'
            jobs_.append((src, obj, [*cc, *inc, *DEFINES, *CFLAGS, '-c', str(src), '-o', str(obj)]))

        def one(job):
            src, obj, cmd = job
            r = subprocess.run(cmd, capture_output=True, text=True)
            return src, r.returncode, r.stdout + r.stderr

        with concurrent.futures.ThreadPoolExecutor(jobs or os.cpu_count() or 4) as pool:
            for src, rc, text in pool.map(one, jobs_):
                if rc:
                    raise RuntimeError(f'hactool: {src.name} did not compile:\n{text}')
        objs = [str(o) for _, o, _ in jobs_]
        link = [*cc, '-o', str(exe), *objs]
        if target == 'windows':
            res = tmp / 'hactool.res.o'
            r = subprocess.run([*windres, '-O', 'coff', '-I', str(SRC), str(SRC / 'hactool.rc'), '-o', str(res)],
                               capture_output=True, text=True, cwd=SRC)
            if r.returncode:
                raise RuntimeError(f'hactool: the resource did not compile:\n{r.stdout}{r.stderr}')
            link += [str(res), '-static', '-Wl,--subsystem,console']
        r = subprocess.run(link, capture_output=True, text=True)
        if r.returncode:
            raise RuntimeError(f'hactool: the link failed:\n{r.stdout}{r.stderr}')
    shutil.copyfile(SRC / 'LICENSE', out / 'LICENSE')
    log(f'{exe}: hactool {COMMIT[:7]} + tools/hactool/*.patch')
    return exe


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', help='the C compiler command (default: deps\\clang64\\bin\\clang.exe on Windows, else cc)')
    ap.add_argument('--windres', help='Windows: the resource compiler command (default: llvm-windres next to the clang)')
    ap.add_argument('--target', choices=('windows', 'linux'), default='windows' if os.name == 'nt' else 'linux')
    ap.add_argument('--out', type=pathlib.Path, default=ROOT / 'deps' / 'hactool')
    a = ap.parse_args()
    if a.cc:
        cc = shlex.split(a.cc)
    elif os.name == 'nt':
        cc = [str(ROOT / 'deps' / 'clang64' / 'bin' / 'clang.exe')]
    else:
        cc = ['cc']
    windres = shlex.split(a.windres) if a.windres else [str(pathlib.Path(cc[0]).with_name(
        'llvm-windres.exe' if os.name == 'nt' else 'llvm-windres'))]
    try:
        build(a.out, cc, windres, a.target)
    except RuntimeError as e:
        sys.exit(str(e))


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
"""[UIT 0531] tools/pdb_check.py: the game's PDB is the one of its link. Synthetic PE and MSF files built here (no compiler
needed); with --cc (a clang for x86_64-w64-windows-gnu) a real link is checked too. Also: the profiler names nothing from
the export table when the PDB is missing (the code that decides it is in src/host/profiler.c)."""
import os
import pathlib
import struct
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import pdb_check  # noqa: E402

FAILS = []


def check(cond, what):
    print(('ok    ' if cond else 'FAIL  ') + what)
    if not cond:
        FAILS.append(what)


def make_exe(path, guid, age, pdb_path=b'C:\\g\\build\\UltraInstinctTears.pdb', debug=True):
    """a minimal PE32+ with one section holding a debug directory and an RSDS record"""
    b = bytearray(0x600)
    b[0:2] = b'MZ'
    struct.pack_into('<I', b, 0x3C, 0x80)
    b[0x80:0x84] = b'PE\0\0'
    struct.pack_into('<HH', b, 0x84, 0x8664, 1)          # machine, 1 section
    struct.pack_into('<H', b, 0x94, 240)                 # optional header size
    opt = 0x98
    struct.pack_into('<H', b, opt, 0x20B)
    sec = opt + 240
    b[sec:sec + 8] = b'.rdata\0\0'
    struct.pack_into('<IIII', b, sec + 8, 0x200, 0x1000, 0x200, 0x400)   # vsize, va, rawsize, raw
    if debug:
        struct.pack_into('<II', b, opt + 112 + 6 * 8, 0x1000, 28)
        rsds = b'RSDS' + guid + struct.pack('<I', age) + pdb_path + b'\0'
        struct.pack_into('<IIHHIIII', b, 0x400, 0, 0, 0, 0, 2, len(rsds), 0x1040, 0x440)
        b[0x440:0x440 + len(rsds)] = rsds
    pathlib.Path(path).write_bytes(bytes(b))


def make_pdb(path, guid, age, bs=4096, cut=False):
    """a minimal MSF 7.00 file: stream 0 empty, stream 1 (info) with version, signature, age, GUID"""
    info = struct.pack('<III', 20000404, 0x12345678, age) + guid
    nblocks = 5
    blocks = [bytearray(bs) for _ in range(nblocks)]
    # block 3: the info stream; block 4: the directory; block 2: the directory's block map
    blocks[3][:len(info)] = info
    d = struct.pack('<I', 2) + struct.pack('<II', 0, len(info)) + struct.pack('<I', 3)
    blocks[4][:len(d)] = d
    blocks[2][:4] = struct.pack('<I', 4)
    head = pdb_check.MSF_MAGIC + struct.pack('<IIIIII', bs, 1, nblocks, len(d), 0, 2)
    blocks[0][:len(head)] = head
    data = b''.join(bytes(x) for x in blocks)
    pathlib.Path(path).write_bytes(data[:bs * 3] if cut else data)


tmp = pathlib.Path(tempfile.mkdtemp(prefix='uit-pdb-test-'))
G1, G2 = bytes(range(16)), bytes(range(16, 32))
(tmp / 'build').mkdir()
exe = tmp / 'UltraInstinctTears.exe'
make_exe(exe, G1, 1)
make_pdb(tmp / 'build' / 'UltraInstinctTears.pdb', G1, 1)
check(pdb_check.check(exe) is None, 'a matching PDB in build\\ (the default place) is accepted')
check(pdb_check.exe_codeview(exe)[2] == 'C:\\g\\build\\UltraInstinctTears.pdb', 'the PDB path the link wrote is read')
make_pdb(tmp / 'other.pdb', G2, 1)
r = pdb_check.check(exe, tmp / 'other.pdb')
check(r is not None and 'another link' in r, f'a PDB of another link is refused: {r}')
make_pdb(tmp / 'age.pdb', G1, 2)
r = pdb_check.check(exe, tmp / 'age.pdb')
check(r is not None and 'age' in r, f'another age is refused: {r}')
r = pdb_check.check(exe, tmp / 'missing.pdb')
check(r is not None and 'missing' in r, f'a missing PDB is said: {r}')
make_pdb(tmp / 'cut.pdb', G1, 1, cut=True)
r = pdb_check.check(exe, tmp / 'cut.pdb')
check(r is not None and ('cut short' in r or 'past the end' in r), f'a cut PDB is said: {r}')
(tmp / 'junk.pdb').write_bytes(b'not a pdb' * 100)
r = pdb_check.check(exe, tmp / 'junk.pdb')
check(r is not None and 'not a PDB' in r, f'a file that is not a PDB: {r}')
nodbg = tmp / 'nodbg.exe'
make_exe(nodbg, G1, 1, debug=False)
r = pdb_check.check(nodbg, tmp / 'build' / 'UltraInstinctTears.pdb')
check(r is not None and 'no debug directory' in r, f'an executable linked without a PDB: {r}')
for bs in (512, 8192):
    make_pdb(tmp / f'bs{bs}.pdb', G1, 1, bs=bs)
    check(pdb_check.check(exe, tmp / f'bs{bs}.pdb') is None, f'block size {bs} (a PDB over 4 GiB uses 8192)')

# the profiler: no PDB means no export-table names for the game's own addresses, and a log line says so
src = (ROOT / 'src' / 'host' / 'profiler.c').read_text(encoding='utf-8')
check('(in_exe && exe_pdb == 0) || !SymFromAddr' in src, 'profiler.c: without the PDB the exports are not used for exe addresses')
check('WARNING: the game\'s PDB was not loaded' in src and '[UIT 0531] symbols: %s' in src, 'profiler.c: the log says whether the PDB loaded')
check('SymSetSearchPath' in src or '%s\\\\build;%s' in src, 'profiler.c: the build folder is searched first')
check('pdb_check' in (ROOT / 'tools' / 'setup.py').read_text(encoding='utf-8'), 'setup.py checks the PDB after the link')
check('pdb_check' in (ROOT / 'tools' / 'report.py').read_text(encoding='utf-8'), 'report.py says whether the PDB matches')

cc = next((a.split('=', 1)[1] for a in sys.argv[1:] if a.startswith('--cc=')), os.environ.get('UIT_TEST_WINCC'))
if cc:   # a real lld link: the record and the PDB agree, and a second link makes the first PDB another link's
    (tmp / 'a.c').write_text('int main(void){return 0;}\n')
    ok = subprocess.run([cc, '-g', str(tmp / 'a.c'), '-Wl,-Xlink,-debug:ghash', f'-Wl,--pdb={tmp / "a.pdb"}', '-o', str(tmp / 'a.exe')]).returncode == 0
    check(ok and pdb_check.check(tmp / 'a.exe', tmp / 'a.pdb') is None, 'a real link with the build\'s PDB flags matches')
    os.replace(tmp / 'a.exe', tmp / 'old.exe')
    subprocess.run([cc, '-g', str(tmp / 'a.c'), f'-Wl,--pdb={tmp / "a.pdb"}', '-o', str(tmp / 'a.exe')])
    check(pdb_check.check(tmp / 'old.exe', tmp / 'a.pdb') is not None, 'the PDB of a later link is refused for the earlier exe')
else:
    print('skip  the real link (no --cc= / UIT_TEST_WINCC)')
print(f'{len(FAILS)} failed' if FAILS else 'all passed')
sys.exit(1 if FAILS else 0)

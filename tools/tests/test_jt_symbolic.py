"""[UIT 0515] The symbolic jump-table resolver (tools/lifter/jt_symbolic.py, from totk-pc-recomp) on real compiler
output, no game files: switch statements of many shapes (dense, offset ranges, masked indices, in loops with the
table base hoisted, nested, on bytes and 64-bit values, with selects of constants) are compiled for AArch64 by clang
at -O1, -O2 and -Os and linked at a fixed address. For every computed `br`:
  * the truth: each function is run in the lifter's interpreter (a64emu.py) from its entry for many indices until it
    reaches the br; every target it takes there is recorded;
  * the symbolic result must cover every target seen (a missing target would crash the game at "no function at")
    and lie in the function; it is compared with the emulation-based resolver;
  * the share it resolves is reported, with how many neither resolves (those stay all-labels / -O0).
Needs clang and ld.lld with the AArch64 target (CLANG_BIN, default the clang on PATH).
    python3 tools/tests/test_jt_symbolic.py"""
import collections, os, pathlib, random, shutil, subprocess, sys, tempfile, types
HERE = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(HERE / 'tools' / 'lifter'))
os.environ['TOTK_LIFT_JT_SYMBOLIC'] = '1'
import gen  # noqa: E402
from a64emu import Emu, Stop  # noqa: E402
from lifter import Lifter, bits  # noqa: E402

BIN = pathlib.Path(os.environ.get('CLANG_BIN') or os.path.dirname(os.path.realpath(shutil.which('clang') or 'clang')))
BASE = 0x8000100000
fails = 0
def check(c, w):
    global fails
    print(('ok   ' if c else 'FAIL ') + w, flush=True)
    fails += not c

R = random.Random(5)
def cases_body(n, var, off=0):
    return ''.join(f'case {off + k}: return h{k % 12}({var} + {k});\n' for k in range(n))

FUNCS = []
for i, n in enumerate((5, 9, 17, 33, 70)):
    FUNCS += [
        f'int dense{i}(int x) {{ switch (x) {{ {cases_body(n, "x")} default: return -1; }} }}',
        f'int off{i}(int x) {{ switch (x) {{ {cases_body(n, "x", 100)} default: return -2; }} }}',
        f'int mask{i}(unsigned x) {{ switch (x & 15) {{ {cases_body(16, "x")} }} return 0; }}',
        f'int chr{i}(const char *s) {{ switch (*s) {{ {cases_body(min(n, 26), "*s", 97)} default: return 0; }} }}',
        f'long u64{i}(unsigned long x) {{ switch (x) {{ {cases_body(n, "(int)x")} default: return 7; }} }}',
        f'int loop{i}(const int *a, int m) {{ int t = 0; for (int j = 0; j < m; j++) {{ switch (a[j]) {{ '
        + ''.join(f'case {k}: t += h{k % 12}(j); break;\n' for k in range(n)) + 'default: t--; } } return t; }',
        f'int shr{i}(unsigned x) {{ switch (x >> 3) {{ {cases_body(n, "(int)x")} default: return 3; }} }}',
        f'int sel{i}(int x, int y) {{ int k = y ? 2 : 5; switch (x + k) {{ {cases_body(n, "x", 2)} default: return 4; }} }}',
        f'int both{i}(int x, int y) {{ if (x > 3 && y < 9) {{ switch (x) {{ {cases_body(n, "y", 4)} default: return 1; }} }} return 0; }}',
        f'int nest{i}(int x, int y) {{ switch (x) {{ '
        + ''.join(f'case {k}: switch (y) {{ {cases_body(6, "x+" + str(k))} default: return {k}; }}\n' for k in range(min(n, 8)))
        + 'default: return -3; } }']
HELP = ''.join(f'volatile int g{k};\n__attribute__((noinline)) int h{k}(int v) {{ g{k} += v; return v * {k + 3}; }}\n' for k in range(12))
SRC = HELP + '\n'.join(FUNCS) + '\nvoid _start(void) {}\n'

def build(opt, d):
    c, o, elf = d / 'sw.c', d / f'sw{opt}.o', d / f'sw{opt}.elf'
    c.write_text(SRC)
    subprocess.run([str(BIN / 'clang'), '--target=aarch64-linux-gnu', opt, '-ffreestanding', '-fno-pic', '-fno-asynchronous-unwind-tables',
                    '-mno-outline-atomics', '-c', str(c), '-o', str(o)], check=True)
    subprocess.run([str(BIN / 'ld.lld'), '-static', f'--image-base={BASE:#x}', f'-Ttext={BASE:#x}', '-e', '_start',
                    str(o), '-o', str(elf)], check=True)
    secs = {}
    for l in subprocess.run([str(BIN / 'llvm-readelf'), '-SW', str(elf)], capture_output=True, text=True, check=True).stdout.splitlines():
        p = l.replace('[ ', '[').split()
        if len(p) > 6 and p[1] in ('.text', '.rodata', '.data', '.bss'):
            secs[p[1]] = (int(p[3], 16), int(p[4], 16), int(p[5], 16))
    syms = []
    for l in subprocess.run([str(BIN / 'llvm-nm'), '-S', '--numeric-sort', '--defined-only', str(elf)], capture_output=True, text=True, check=True).stdout.splitlines():
        p = l.split()
        if len(p) == 4 and p[2] in 'tT':
            syms.append((p[3], int(p[0], 16), int(p[1], 16)))
    raw = elf.read_bytes()
    top = max(a + s for a, _, s in secs.values())
    image = bytearray(top - BASE)
    for name, (a, off, size) in secs.items():
        if name != '.bss':
            image[a - BASE:a - BASE + size] = raw[off:off + size]
    ta, _, ts = secs['.text']
    ro = secs.get('.rodata', (ta, 0, 0))
    m = gen.Module.__new__(gen.Module)
    words = tuple(int.from_bytes(image[ta - BASE + 4 * i:ta - BASE + 4 * i + 4], 'little') for i in range(ts // 4))
    m.name, m.base, m.lo, m.hi, m.words = 'main', BASE, ta, ta + ts, words
    m.lifter, m.cache, m.stats, m.mu, m.spins = Lifter(BASE, 'c'), {}, collections.Counter(), None, {}
    m.nso = types.SimpleNamespace(image=bytes(image), text=(ta - BASE, ts), rodata=(ro[0] - BASE, ro[2]), eh_start=0)
    return m, syms, image

def truth(image, entry, br_pc, rn, idxs, ptr):
    seen, ran = set(), 0
    img = bytes(image) + bytes(0x10000)
    for v in idxs:
        e = Emu(img, BASE)
        buf = BASE + len(image) + 0x100
        if ptr:
            for j in range(8):
                for q in range(4):
                    e.mem[buf + 4 * j + q] = ((v & 0xFFFFFFFF) >> (8 * q)) & 0xFF
            e.x[0], e.x[1] = buf, 4
        else:
            e.x[0] = e.x[1] = v & 0xFFFFFFFFFFFFFFFF
        e.sp, e.pc, e.x[30] = BASE + len(image) + 0x8000, entry, 0xDEAD0000
        try:
            for _ in range(5000):
                if e.pc == br_pc:
                    seen.add(e.get(rn)); ran += 1; break
                if e.pc == 0xDEAD0000:
                    break
                e.step()
        except Stop:
            pass
    return seen, ran

total = collections.Counter()
with tempfile.TemporaryDirectory() as d:
    d = pathlib.Path(d)
    for opt in ('-O1', '-O2', '-Os'):
        m, syms, image = build(opt, d)
        for name, a, size in syms:
            if size == 0 or name[0] == 'h' or name == '_start':
                continue
            entry, end = a, a + size
            for br in range(entry, end, 4):
                w = m.word(br)
                if (w & 0xFFFFFC1F) != 0xD61F0000 or not m.computed_target(br, entry):
                    continue
                total['brs'] += 1
                emu = m.jump_table(br, entry, end)
                sym = m.jump_table_symbolic(br, entry, end)
                idxs = list(range(0, 256)) if name.startswith('chr') else \
                    list(range(-8, 140)) + [R.randrange(-2**31, 2**31) for _ in range(20)] + [255, 256, 1 << 32, -1]
                seen, ran = truth(image, entry, br, bits(w, 5, 5), idxs, name.startswith(('chr', 'loop')))
                seen.discard(None)
                total['emu'] += bool(emu); total['sym'] += bool(sym)
                total['sym_only'] += bool(sym) and not emu
                total['emu_only'] += bool(emu) and not sym
                total['neither'] += not sym and not emu
                total['seen_any'] += bool(seen)
                if sym:
                    miss = seen - set(sym)
                    if miss or any(not (entry <= t < end) for t in sym):
                        total['wrong'] += 1
                        print(f'  {opt} {name} br {br:x}: symbolic {len(sym)} targets misses {sorted(hex(t) for t in miss)[:5]}')
                    if emu and set(emu) != set(sym):
                        total['disagree'] += 1
                        print(f'  {opt} {name} br {br:x}: emulation {len(emu)} vs symbolic {len(sym)} (seen {len(seen)})')
                if emu and seen - set(emu):
                    total['emu_wrong'] += 1
                total['ran'] += ran
check(total['brs'] >= 60 and total['seen_any'] >= total['brs'] * 0.8,
      f'{total["brs"]} computed brs in the compiled switches; the interpreter reached {total["seen_any"]} of them ({total["ran"]} runs)')
check(total['wrong'] == 0, f'symbolic tables cover every target the code takes and stay in the function ({total["wrong"]} wrong)')
check(total['sym'] >= total['emu'], f'resolved: symbolic {total["sym"]}, emulation {total["emu"]}; symbolic only {total["sym_only"]}, '
      f'emulation only {total["emu_only"]}, neither {total["neither"]}; emulation missed a taken target {total["emu_wrong"]}')
print(f'info: emulation and symbolic results differ on {total["disagree"]} brs')
gen.JT_SYMBOLIC = False
check(m.jump_table_symbolic(BASE, BASE, BASE + 4) is None, 'TOTK_LIFT_JT_SYMBOLIC=0: nothing resolved symbolically')
print('test_jt_symbolic: ' + ('PASS' if not fails else f'{fails} FAILED'))
sys.exit(1 if fails else 0)

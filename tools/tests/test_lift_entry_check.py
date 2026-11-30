"""[UIT 0463] TOTK_LIFT_NO_ENTRY_CHECK=1 (launcher: Performance > CPU+ > Leave out the unused entry check): every lifted
function starts with FN_ENTER, a check of g_fnprof for a function-entry profiler (src/runtime/cpu.h). Nothing in this
version sets g_fnprof, so the lifter may define UIT_NO_FN_ENTER in its files and the check is empty.
                     py -3 tools/tests/test_lift_entry_check.py
1. Nothing in src/ sets g_fnprof (if a profiler that does ever comes back, this fails and the switch must go).
2. Off: no define in the generated file; on: the define comes before cpu.h, and the FN_ENTER line stays (the register
   cache finds the function body by it).
3. A lifted function built both ways gives the same registers and memory, and with the define the object has no
   reference to g_fnprof.
Needs a C compiler for this machine (CC, default clang)."""
import os, pathlib, re, subprocess, sys, tempfile
from collections import Counter
HERE = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(HERE / 'tools' / 'lifter'))
os.environ['TOTK_LIFT_SPIN_GATES'] = '0'
import gen
from lifter import Lifter
CC = os.environ.get('CC') or 'clang'
ok = True
def check(c, w):
    global ok; print(('ok   ' if c else 'FAIL ') + w, flush=True); ok &= bool(c)

sets = []
for p in (HERE / 'src').rglob('*.[ch]'):
    for i, l in enumerate(p.read_text(errors='replace').splitlines()):
        if re.search(r'\bg_fnprof\s*(=[^=]|\+\+|--|[-+|&^]=)|&\s*g_fnprof\b', l):
            sets.append(f'{p.relative_to(HERE)}:{i + 1}')
check(not sets, 'nothing in src/ sets g_fnprof' + (': ' + ', '.join(sets) if sets else ''))

BASE = 0x800100000
# f: x0 = x0 * 3 + x1, loop x2 times; ret
words = [0xAA1F03E3,             # mov x3, xzr
         0x8B000863,             # add x3, x3, x0, lsl #2
         0x8B010063,             # add x3, x3, x1
         0xF1000442,             # subs x2, x2, #1
         0x54FFFFA1,             # b.ne -3
         0xAA0303E0, 0xD65F03C0]  # mov x0, x3; ret
def lift(on):
    gen.NO_ENTRY_CHECK = on
    m = gen.Module.__new__(gen.Module)
    m.name, m.base, m.lo, m.hi, m.words = 'main', BASE, BASE, BASE + 4 * len(words), words
    m.lifter, m.cache, m.stats, m.mu, m.spins = Lifter(BASE, 'c'), {}, Counter(), None, {}
    labels, ext, tables = m.scan(BASE, m.hi)
    body = m.emit_function(BASE, m.hi, labels, tables, {})
    return gen.file_text(m, body, set(), [BASE], {})
off, on = lift(False), lift(True)
check('UIT_NO_FN_ENTER' not in off and 'FN_ENTER(' in off, 'off: no define, the FN_ENTER line as always')
check(on.startswith('#define UIT_NO_FN_ENTER 1\n') and on.index('UIT_NO_FN_ENTER') < on.index('#include "cpu.h"') and 'FN_ENTER(' in on
      and on.split('\n', 1)[1] == off, 'on: the define before cpu.h, the rest of the file the same')
H = r'''
#include "cpu.h"
#include <stdio.h>
volatile int g_fnprof;
int g_simd_nanvec = 1;
void fnprof_hit(uint64_t a, uint64_t l, uint64_t x) { (void)a; (void)l; (void)x; }
void rt_dispatch(Cpu *c) { (void)c; }
void rt_udf(Cpu *c, uint64_t p) { (void)c; (void)p; }
void FN(Cpu *c);
int main(void) { static Cpu c; uint64_t h = 0; for (int i = 1; i < 200; i++) { c.x[0] = i * 7919u; c.x[1] = i; c.x[2] = i % 13 + 1; FN(&c); h = h * 31 + c.x[0] + c.nzcv; } printf("%llx\n", (unsigned long long)h); return 0; }
'''.replace('FN', gen.fname(BASE))
with tempfile.TemporaryDirectory() as d:
    t = pathlib.Path(d)
    res = []
    for tag, src in (('off', off), ('on', on)):
        (t / f'{tag}.c').write_text(src); (t / 'h.c').write_text(H)
        p = subprocess.run([CC, '-O2', '-w', '-fno-strict-aliasing', f'-I{HERE / "src/runtime"}', '-c', str(t / f'{tag}.c'), '-o', str(t / f'{tag}.o')], capture_output=True, text=True)
        q = p.returncode == 0 and subprocess.run([CC, '-O2', '-w', f'-I{HERE / "src/runtime"}', str(t / f'{tag}.o'), str(t / 'h.c'), '-o', str(t / tag)], capture_output=True, text=True)
        if not q or q.returncode:
            check(False, f'{tag}: builds: ' + (p.stderr or (q and q.stderr) or '')[-600:]); continue
        nm = subprocess.run(['nm', str(t / f'{tag}.o')], capture_output=True, text=True).stdout
        res.append((subprocess.run([str(t / tag)], capture_output=True, text=True).stdout, 'g_fnprof' in nm))
    check(len(res) == 2 and res[0][0] == res[1][0] and res[0][0], 'the function gives the same results both ways')
    check(len(res) == 2 and res[0][1] and not res[1][1], 'with the define the object no longer reads g_fnprof')
print('PASS' if ok else 'FAIL'); sys.exit(0 if ok else 1)

"""[UIT 0462] tools/lifter/abi_flags.py: the flags are not written back at calls and returns (TOTK_LIFT_ABI_FLAGS=1,
with TOTK_LIFT_REGCACHE=1 and TOTK_LIFT_REGCACHE_FLAGS=1) only where the module's own code keeps the calling rule.
                     py -3 tools/tests/test_abi_flags.py [random programs] [states]
1. The check on small hand-written AArch64 functions (assembled with clang): code that keeps the rule leaves the
   write-backs out; a function that tests the flags at its entry keeps them at the calls to it and at every call
   through a register; a caller that tests the callee's flags after the call (also behind a branch) keeps them at
   every return; a test after a new compare is no reason to keep them. Each one is also run: old code and new code
   end in the same registers and memory.
2. Random programs (loops, compares, csel / ccmp / adcs, bl, blr through the dispatcher, svc, loads and stores) in two
   kinds: keeping the rule (every function and every return from a call sets the flags before testing them) and
   not keeping it (anything goes): lifted with the register cache and operand flags, without and with this switch,
   run from the same random states: the registers and memory must match (the flags left in the Cpu struct after the
   outermost return are not compared: no game code reads them). The first kind must leave write-backs out, the
   second must keep them wherever its code needs them.
3. Off: the C is exactly as before.
4. Across modules (tools/gen_game.py lifts main, subsdk0 and sdk side by side and they swap their facts): a test after
   a call into another module keeps the flags at the returns of both; a module's facts missing: the safe side.
Control: with the check switched off (TOTK_LIFT_ABI_MUTANT=1, every write-back left out) programs that break the
rule must differ.
Needs clang with the AArch64 target and ld.lld / llvm-objcopy (LLVM=<bin folder>, default PATH) and a C compiler for
this machine (CC, default clang)."""
import os, pathlib, random, re, shutil, struct, subprocess, sys, tempfile
from collections import Counter
HERE = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(HERE / 'tools' / 'lifter'))
os.environ['TOTK_LIFT_REGCACHE'] = '1'
os.environ['TOTK_LIFT_REGCACHE_FLAGS'] = '1'
os.environ['TOTK_LIFT_SPIN_GATES'] = '0'
import regcache, gen, restrict, abi_flags
from lifter import Lifter

NPROG = int(sys.argv[1]) if len(sys.argv) > 1 else 120
NSTATE = int(sys.argv[2]) if len(sys.argv) > 2 else 8
CC = os.environ.get('CC') or 'clang'
ok = True
def check(c, w):
    global ok; print(('ok   ' if c else 'FAIL ') + w, flush=True); ok &= bool(c)
def tool(n):
    d = os.environ.get('LLVM')
    p = str(pathlib.Path(d) / n) if d else shutil.which(n)
    if not p or not os.path.exists(p):
        print(f'SKIP test_abi_flags: {n} not found (set LLVM to an LLVM bin folder)'); sys.exit(0)
    return p
CLANG, LLD, NM, OBJCOPY = tool('clang'), tool('ld.lld'), tool('llvm-nm'), tool('llvm-objcopy')
BASE = 0x800100000

def assemble(asm, t):
    (t / 'a.s').write_text(asm)
    subprocess.run([CLANG, '--target=aarch64-linux-gnu', '-c', str(t / 'a.s'), '-o', str(t / 'a.o')], check=True)
    subprocess.run([LLD, f'-Ttext={BASE:#x}', '-e', '0', str(t / 'a.o'), '-o', str(t / 'a.elf')], check=True)
    syms = {}
    for l in subprocess.run([NM, '--defined-only', str(t / 'a.elf')], capture_output=True, text=True, check=True).stdout.splitlines():
        p = l.split()
        if len(p) == 3 and p[1] in 'Tt':
            syms[p[2]] = int(p[0], 16)
    subprocess.run([OBJCOPY, '-O', 'binary', '--only-section=.text', str(t / 'a.elf'), str(t / 'a.bin')], check=True)
    data = (t / 'a.bin').read_bytes()
    return list(struct.unpack(f'<{len(data) // 4}I', data)), syms

def lift(words, fns, abi, on=True, flags=None):
    """fns: [(start, end)]; abi: TOTK_LIFT_ABI_FLAGS; flags: TOTK_LIFT_REGCACHE_FLAGS (default: as on). Returns (C, STATE copy, STATS copy)."""
    regcache.ON, regcache.FLAGS = on, on if flags is None else flags
    restrict.ON, restrict.ALL = False, False
    abi_flags.ON = abi
    abi_flags.STATE['ready'] = False
    mod = gen.Module.__new__(gen.Module)
    mod.name, mod.base, mod.lo, mod.hi, mod.words = 'main', BASE, BASE, BASE + 4 * len(words), words
    mod.lifter, mod.cache, mod.stats, mod.mu, mod.spins = Lifter(BASE, 'c'), {}, Counter(), None, {}
    scans = {}
    for a, e in fns:
        labels, ext, tables = mod.scan(a, e)
        scans[a] = (e, labels, tables)
    if abi and regcache.FLAGS:   # (as gen.py: the check runs only with the operand flags)
        abi_flags.analyze(mod, scans)
    src = ['#include "cpu.h"', '#include "simd.h"', '#include "regcache.h"'] + [f'void {gen.fname(a)}(Cpu *c);' for a, _ in fns]
    for a, e in fns:
        _, labels, tables = scans[a]
        src += restrict.apply(mod.emit_function(a, e, labels, tables, {}), False, on)
    st = dict(abi_flags.STATE, call_keep=set(abi_flags.STATE['call_keep']))
    return '\n'.join(src) + '\n', st, dict(abi_flags.STATS)

HARNESS = r'''
#include "cpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
volatile int g_fnprof;
int g_simd_nanvec = 1;
void fnprof_hit(uint64_t a, uint64_t l, uint64_t x) { (void)a; (void)l; (void)x; }
DECLS
void rt_dispatch(Cpu *c) { switch (c->pc) { CASES } printf("bad dispatch %llx\n", (unsigned long long)c->pc); exit(3); }
void rt_svc(Cpu *c, uint32_t imm, uint64_t pc) { c->x[0] = c->x[0] * 0x9E3779B97F4A7C15ull + imm + pc; c->x[19] ^= imm; c->x[7] += 3; c->nzcv ^= 0x60000000ull; }
void rt_brk(Cpu *c, uint32_t i, uint64_t p) { (void)c; (void)i; (void)p; exit(4); }
void rt_udf(Cpu *c, uint64_t p) { (void)c; printf("udf %llx\n", (unsigned long long)p); exit(5); }
void rt_bad_entry(Cpu *c, uint64_t a, uint64_t f) { (void)c; (void)a; (void)f; exit(6); }
void rt_spin_gate(Cpu *c, uint64_t h) { (void)c; (void)h; }
uint64_t rt_ticks(void) { return 0; }
static uint64_t sm(uint64_t *s) { uint64_t z = (*s += 0x9E3779B97F4A7C15ull); z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; return z ^ (z >> 31); }
#define BUFSZ 8192
#define STKSZ 4096
int main(int argc, char **argv) {
    int n = atoi(argv[1]);
    uint8_t *buf = mmap((void *)0x30000000, BUFSZ + STKSZ, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (buf != (uint8_t *)0x30000000) return 7;
    uint8_t *stk = buf + BUFSZ;
    for (int s = 0; s < n; s++) {
        static Cpu cpu; Cpu *c = &cpu; memset(c, 0, sizeof *c);
        uint64_t st = 1000 + s;
        for (int i = 0; i < 31; i++) c->x[i] = (s & 1) ? sm(&st) : sm(&st) & 0xff;
        for (int i = 0; i < (int)BUFSZ; i++) buf[i] = (uint8_t)sm(&st);
        memset(stk, 0, STKSZ);
        c->nzcv = (sm(&st) & 0xf) << 28; c->sp = (uint64_t)(uintptr_t)(stk + STKSZ - 64);
        c->x[27] = (uint64_t)(uintptr_t)buf; c->x[26] = A2;
        FN0(c);
        uint64_t h = 1469598103934665603ull;
#define MIX(v) h = (h ^ (uint64_t)(v)) * 1099511628211ull
        for (int i = 0; i < 31; i++) MIX(c->x[i]);
        MIX(c->sp - (uint64_t)(uintptr_t)stk);
        for (int i = 0; i < (int)BUFSZ; i++) MIX(buf[i]);
        for (int i = 0; i < (int)STKSZ; i++) MIX(stk[i]);
        printf("%016llx\n", (unsigned long long)h);
    }
    return 0;
}
'''

def run(src, fns, entry, a2, t, tag, nstate=NSTATE):
    h = (HARNESS.replace('DECLS', ' '.join(f'void {gen.fname(a)}(Cpu *c);' for a, _ in fns))
         .replace('CASES', ' '.join(f'case {a:#x}ull: {gen.fname(a)}(c); return;' for a, _ in fns))
         .replace('FN0', gen.fname(entry)).replace('A2', f'{a2:#x}ull'))
    (t / f'{tag}.c').write_text(src)
    (t / 'h.c').write_text(h)
    p = subprocess.run([CC, '-O2', '-w', '-fno-strict-aliasing', f'-I{HERE / "src/runtime"}', str(t / f'{tag}.c'), str(t / 'h.c'), '-o', str(t / tag)],
                       capture_output=True, text=True)
    if p.returncode:
        print(p.stderr[-1500:]); return None
    try:
        q = subprocess.run([str(t / tag), str(nstate)], capture_output=True, text=True, timeout=30)
    except subprocess.TimeoutExpired:
        return ('timeout',)
    return (q.returncode, q.stdout)

def fns_of(words, syms):
    starts = sorted(syms.values())
    return [(a, starts[i + 1] if i + 1 < len(starts) else BASE + 4 * len(words)) for i, a in enumerate(starts)]

# ---------------------------------------------------------------- 1. hand-written cases
CASES = {
 # keeps the rule: compares before every test, a loop around a call (the case that packed the flags every pass)
 'keeps': '''
  .globl main_; .globl leaf; .globl leaf2
main_: stp x29, x30, [sp, #-32]!
  mov x19, #6
1: mov x0, x19
  bl leaf
  add x20, x20, x0
  mov x0, x20
  blr x26
  eor x21, x21, x0
  subs x19, x19, #1
  b.ne 1b
  mov x0, x20
  mov x1, x21
  ldp x29, x30, [sp], #32
  ret
leaf: cmp x0, #3
  csel x0, x0, x1, lt
  cinc x0, x0, eq
  ret
leaf2: tst x0, #1
  cset x0, ne
  ret
''',
 # leaf tests the flags its caller set (not allowed by the rule)
 'entry_reads': '''
  .globl main_; .globl leaf; .globl leaf2
main_: stp x29, x30, [sp, #-32]!
  mov x19, #5
1: cmp x19, #3
  mov x0, x19
  bl leaf
  add x20, x20, x0
  cmp x19, #2
  mov x0, x20
  blr x26
  eor x21, x21, x0
  subs x19, x19, #1
  b.ne 1b
  mov x0, x20
  mov x1, x21
  ldp x29, x30, [sp], #32
  ret
leaf: csel x0, x0, x1, lt
  ret
leaf2: cset x0, hi
  ret
''',
 # the caller tests the flags its callee set (an outlined compare)
 'call_reads': '''
  .globl main_; .globl leaf; .globl leaf2
main_: stp x29, x30, [sp, #-32]!
  mov x19, #7
1: mov x0, x19
  bl leaf
  csinc x20, x20, x19, ge
  mov x0, x20
  blr x26
  cbz x1, 2f
  add x21, x21, #1
2: cinc x21, x21, eq
  subs x19, x19, #1
  b.ne 1b
  mov x0, x20
  mov x1, x21
  ldp x29, x30, [sp], #32
  ret
leaf: cmp x0, #4
  ret
leaf2: tst x0, #2
  ret
''',
}
with tempfile.TemporaryDirectory() as d:
    t = pathlib.Path(d)
    for name, asm in CASES.items():
        words, syms = assemble(asm, t)
        fns = fns_of(words, syms)
        old, _, _ = lift(words, fns, False)
        new, st, stats = lift(words, fns, True)
        ro = run(old, fns, syms['main_'], syms['leaf2'], t, 'old')
        rn = run(new, fns, syms['main_'], syms['leaf2'], t, 'new')
        check(ro is not None and ro[0] == 0 and ro == rn, f'{name}: old and new code end in the same registers and memory')
        if name == 'keeps':
            check(not st['call_keep'] and not st['blr_keep'] and not st['ret_keep'] and stats['dropped_ret'] >= 2 and stats['dropped_call'] >= 1,
                  f'keeps: nothing kept, write-backs left out at {stats["dropped_call"]} calls and {stats["dropped_ret"]} returns')
            check('RCPK_' not in new and 'rcob_' not in new, 'keeps: no flags packed anywhere (the loop around the calls no longer packs them)')
        if name == 'entry_reads':
            check(st['call_keep'] == {syms['leaf'], syms['leaf2']} and st['blr_keep'] and not st['ret_keep'],
                  'entry_reads: both functions that test the flags at their entry are found; calls to them and through a register keep the write-back')
            m = re.search(r'(.*)c->x\[30\] = 0x[0-9a-f]+ull; f_%x\(c\);' % syms['leaf'], new)
            check(m and ('c->nzcv = ' in m.group(1) or 'rc_nz' not in new.split('void f_%x' % syms['main_'])[1].split('\nvoid ')[0]),
                  'entry_reads: the flags are written back before the call (or stay in the Cpu struct)')
        if name == 'call_reads':
            check(st['ret_keep'] and stats['dropped_ret'] == 0, 'call_reads: a test after the call (also one behind a branch) keeps the flags at every return')
    # a test after a new compare (the rule kept): not a reason
    words, syms = assemble('.globl f; .globl g\nf: stp x29, x30, [sp, #-16]!\n bl g\n cmp x0, #1\n cset x0, eq\n ldp x29, x30, [sp], #16\n ret\ng: mov x0, #1\n ret\n', t)
    _, st, _ = lift(words, fns_of(words, syms), True)
    check(not st['ret_keep'] and not st['call_keep'], 'a test after a new compare keeps the rule')
    # [UIT 0530] the log of the flag read sites (logging only): roots by kind, a read after a call that may not come
    # back, a read at a branch target; the generated C is the same with and without the log
    for name in ('entry_reads', 'call_reads'):
        words, syms = assemble(CASES[name], t)
        fns = fns_of(words, syms)
        new, st, _ = lift(words, fns, True)
        S = dict(abi_flags.SITES)
        line = abi_flags.sites_summary('main')
        if name == 'entry_reads':
            check(S['entry_root'] == 2 and S['by_kind_e'] == {'csel/cset/ccmp (condition)': 2} and S['cont_read'] == 0,
                  f'read sites (0530): entry_reads: 2 entries read the flags directly, both conditions: {line}')
        else:
            check(S['cont_read'] == 2 and S['entry_root'] == 0 and S['cont_read_noret'] == 0,
                  f'read sites (0530): call_reads: 2 returns from calls read them directly: {line}')
    nr = '.globl f; .globl die\nf: stp x29, x30, [sp, #-16]!\n cmp x0, #3\n b.lt 2f\n bl die\n2: cset x0, lt\n ldp x29, x30, [sp], #16\n ret\ndie: mov x1, #1\n1: b 1b\n'
    words, syms = assemble(nr, t)
    new, st, _ = lift(words, fns_of(words, syms), True)
    S = dict(abi_flags.SITES)
    check(st['ret_keep'] and S['cont_read'] == 1 and S['cont_read_noret'] == 1 and S['cont_read_merge'] == 1
          and S['cont_read_both'] == 1 and S['noret_functions'] == 1 and 'callee has no return path' in abi_flags.sites_summary('main'),
          f'read sites (0530): a read after a call to a function with no return path, at a branch target, is labelled so (and still keeps the flags): {abi_flags.sites_summary("main")}')
    saved = abi_flags._sites
    abi_flags._sites = lambda *a_: {}
    new2, st2, _ = lift(words, fns_of(words, syms), True)
    abi_flags._sites = saved
    check(new2 == new and st2['ret_keep'] == st['ret_keep'], 'read sites (0530): the generated C does not depend on the log')
    # 3. off: the same C as before
    words, syms = assemble(CASES['keeps'], t)
    fns = fns_of(words, syms)
    a, _, _ = lift(words, fns, False)
    abi_flags.ON = False
    check(a == lift(words, fns, False)[0] and abi_flags.STATE['ready'] is False, 'off: the C is exactly as without it')

# ---------------------------------------------------------------- 4. across modules (tools/gen_game.py lifts them side by side)
XMOD = r"""
import json, os, sys
from collections import Counter
sys.path.insert(0, sys.argv[1])
import gen, abi_flags
from lifter import Lifter
name, base, words = sys.argv[2], int(sys.argv[3], 16), [int(w, 16) for w in sys.argv[4].split(',')]
m = gen.Module.__new__(gen.Module)
m.name, m.base, m.lo, m.hi, m.words = name, base, base, base + 4 * len(words), words
m.lifter, m.cache, m.stats, m.mu, m.spins = Lifter(base, 'c'), {}, Counter(), None, {}
labels, ext, tables = m.scan(base, m.hi)
st = abi_flags.exchange(m, {base: (m.hi, labels, tables)}, {}, {}, name, sys.argv[5])
print(json.dumps({'ret_keep': st['ret_keep'], 'blr_keep': st['blr_keep'], 'complete': st['complete'], 'call_keep': sorted(st['call_keep'])}))
"""
import json
with tempfile.TemporaryDirectory() as d:
    t = pathlib.Path(d)
    (t / 'x.py').write_text(XMOD)
    (t / 'A').mkdir(); (t / 'B').mkdir()
    A, B = 0x800100000, 0x800200000
    wa = [0xF100101F, 0xD65F03C0]   # A: cmp x0, #4; ret (hands its compare back)
    wb = [0xA9BF7BFD, 0x94000000 | ((A - (B + 4)) // 4) & 0x3FFFFFF, 0x9A9F17E0, 0xA8C17BFD, 0xD65F03C0]   # B: bl A; cset x0, eq
    def start(name, base, words, peers, run, wait='60'):   # (run: one token per pair, as tools/gen_game.py gives each run)
        env = dict(os.environ, TOTK_LIFT_ABI_FLAGS='1', TOTK_LIFT_ABI_PEERS=peers, TOTK_LIFT_ABI_RUN=run, TOTK_LIFT_ABI_WAIT=wait)
        return subprocess.Popen([sys.executable, str(t / 'x.py'), str(HERE / 'tools' / 'lifter'), name, f'{base:x}',
                                 ','.join(f'{w:x}' for w in words), str(t / name)], stdout=subprocess.PIPE, text=True, env=env)
    pa, pb = start('A', A, wa, 'A,B', 'run-1'), start('B', B, wb, 'A,B', 'run-1')
    ra, rb = json.loads(pa.communicate()[0]), json.loads(pb.communicate()[0])
    check(ra['complete'] and rb['complete'] and ra['ret_keep'] and rb['ret_keep'],
          'across modules: a test in one module after a call into another keeps the flags at the returns of both')
    wb2 = wb[:2] + [0xF100041F] + wb[2:]   # B': bl A; cmp x0, #1; cset x0, eq (keeps the rule)
    pa, pb = start('A', A, wa, 'A,B', 'run-2'), start('B', B, wb2, 'A,B', 'run-2')
    ra2, rb2 = json.loads(pa.communicate()[0]), json.loads(pb.communicate()[0])
    check(ra2['complete'] and not ra2['ret_keep'] and not rb2['ret_keep'] and not ra2['blr_keep'],
          'across modules: code that keeps the rule in both modules keeps nothing')
    (t / 'abi-flags-B.json').unlink()
    pa = start('A', A, wa, 'A,B', 'run-3', '2')
    ra = json.loads(pa.communicate()[0])
    check(not ra['complete'] and ra['ret_keep'] and ra['blr_keep'], 'across modules: another module\'s facts missing: the safe side (returns, calls through a register and calls out keep them)')

# ---------------------------------------------------------------- 2. random programs
r = random.Random(462)
POOL, READ = list(range(0, 24)), list(range(0, 29))
def rr(pool=POOL): return r.choice(pool)
def alu(flags_ok=True):
    while True:
        k = r.randrange(16); sf = r.random() < 0.75; S = 1 << 31 if sf else 0
        d, n, m = rr(), rr(READ), rr(READ)
        reads = k in (6, 7, 8, 14)
        if reads and not flags_ok:
            continue
        if k == 0: return (0x11000000 | S | r.randrange(4096) << 10 | n << 5 | d) | (r.randrange(4) << 29 & 0x60000000)
        if k == 1: return 0x0B000000 | S | r.randrange(3) << 22 | m << 16 | r.randrange(32 if not sf else 64) << 10 | n << 5 | d | (r.randrange(4) << 29)
        if k == 2: return [0x0A000000, 0x2A000000, 0x4A000000, 0x6A000000][r.randrange(4)] | S | r.randrange(4) << 22 | m << 16 | r.randrange(32 if not sf else 64) << 10 | n << 5 | d
        if k == 3: return 0xD2800000 | r.randrange(4) << 21 | r.randrange(65536) << 5 | d
        if k == 4: return 0xF2800000 | r.randrange(4) << 21 | r.randrange(65536) << 5 | d
        if k == 5: return 0x9B000000 | m << 16 | rr(READ) << 10 | n << 5 | d
        if k == 6: return 0x1A800000 | S | m << 16 | r.randrange(14) << 12 | r.randrange(2) << 10 | n << 5 | d
        if k == 7: return 0x7A400000 | S | m << 16 | r.randrange(14) << 12 | n << 5 | r.randrange(16)
        if k == 8: return [0x1A000000, 0x3A000000, 0x5A000000, 0x7A000000][r.randrange(4)] | S | m << 16 | n << 5 | d
        if k == 9:
            s = r.randrange(1, 63); return 0xD3400000 | s << 16 | 63 << 10 | n << 5 | d
        if k == 10: return 0xF9400000 | r.randrange(512) << 10 | 27 << 5 | d
        if k == 11: return 0xF9000000 | r.randrange(512) << 10 | 27 << 5 | rr(READ)
        if k == 12: return 0x39400000 | r.randrange(4096) << 10 | 27 << 5 | d
        if k == 13: return 0x39000000 | r.randrange(4096) << 10 | 27 << 5 | rr(READ)
        if k == 14: return [0xD53B4200 | d, 0xD51B4200 | rr(READ)][r.randrange(2)]
        return 0xF1000000 | r.randrange(4096) << 10 | n << 5 | 31
CMP = lambda: 0xF1000000 | r.randrange(4096) << 10 | rr(READ) << 5 | 31   # cmp xN, #imm: sets all four
def block(n, first_def):
    ws = ([CMP()] if first_def else []) + [alu() for _ in range(n)]
    for _ in range(n // 6):
        i = r.randrange(1 if first_def else 0, len(ws) - 1); j = r.randrange(i + 1, len(ws) + 1); off = j - i
        ws[i] = [0x54000000 | off << 5 | r.randrange(14), 0xB4000000 | off << 5 | rr(READ), 0x36000000 | r.randrange(32) << 19 | off << 5 | rr(READ)][r.randrange(3)]
    return ws
def program(keeps):
    def leaf(cnt):
        ws = [0xA9BE7BFD, 0xD2800000 | r.randrange(1, 12) << 5 | cnt]
        top = len(ws)
        ws += block(r.randrange(4, 30), keeps)
        ws += [0xF1000400 | cnt << 5 | cnt]
        ws += [0x54000001 | ((top - len(ws)) & 0x7FFFF) << 5]
        ws += [0xF9000FE0 | rr(READ), 0xF9400FE0 | rr(), 0xA8C27BFD, 0xD65F03C0]
        if keeps:   # the first instruction tests nothing: the flags are set before the loop's first test
            ws[1:1] = [CMP()]
        return ws
    f1, f2 = leaf(25), leaf(24)
    f0 = [0xA9BE7BFD, 0xD2800000 | r.randrange(1, 9) << 5 | 28]
    top = len(f0)
    f0 += block(r.randrange(6, 40), keeps)
    for k in [k for k, p in (('bl', .3), ('blr', .5), ('svc', .7)) if r.random() > p]:
        f0.append(k)
        if keeps:
            f0.append(CMP())
        f0 += [alu() for _ in range(r.randrange(0, 4))]
    f0 += [0xF1000400 | 28 << 5 | 28, None]
    f0[-1] = 0x54000001 | ((top - (len(f0) - 1)) & 0x7FFFF) << 5
    f0 += [0xF9000FE0 | rr(READ), 0xF9400FE0 | rr(), 0xA8C27BFD, 0xD65F03C0]
    pre_n = 3
    a0 = BASE; a1 = a0 + 4 * (len(f0) + pre_n); a2 = a1 + 4 * len(f1)
    out = []
    for i, w in enumerate(f0):
        if w == 'blr': out.append(0xD63F0000 | 26 << 5)
        elif w == 'svc': out.append(0xD4000001 | r.randrange(1, 0x80) << 5)
        else: out.append(w)
    pre = [0xD2800000 | (a2 & 0xFFFF) << 5 | 26, 0xF2A00000 | (a2 >> 16 & 0xFFFF) << 5 | 26, 0xF2C00000 | (a2 >> 32 & 0xFFFF) << 5 | 26]
    words = out[:1] + pre + out[1:]
    for i, w in enumerate(words):
        if w == 'bl':
            words[i] = 0x94000000 | ((a1 - (a0 + 4 * i)) // 4) & 0x3FFFFFF
    f0n = len(words)
    words += f1 + f2
    return words, [(a0, a0 + 4 * f0n), (a1, a2), (a2, a0 + 4 * len(words))], a2

tot = Counter()
with tempfile.TemporaryDirectory() as d:
    t = pathlib.Path(d)
    for keeps in (True, False):
        mism = bad = 0
        for pi in range(NPROG):
            words, fns, a2 = program(keeps)
            ref, _, _ = lift(words, fns, False)
            new, st, stats = lift(words, fns, True)
            ro, rn = run(ref, fns, fns[0][0], a2, t, 'ref'), run(new, fns, fns[0][0], a2, t, 'new')
            if ro is None or rn is None:
                check(False, f'program {pi}: the C compiles'); sys.exit(1)
            if ro != rn:
                mism += 1
                if mism <= 2:
                    (pathlib.Path(tempfile.gettempdir()) / f'abi_mismatch_{keeps}_{pi}.c').write_text(new)
                    print(f'  program {pi} ({"keeps" if keeps else "any"}): {ro[:2]!r:.80} vs {rn[:2]!r:.80}')
            elif ro[0] != 0:
                bad += 1
            if pi % 4 == 0:   # [UIT 0463] the same code with the unused entry check left out
                tot['ne', 'n'] += 1
                tot['ne', 'diff'] += run('#define UIT_NO_FN_ENTER 1\n' + new, fns, fns[0][0], a2, t, 'ne') != ro
            last = new
            k = 'keeps' if keeps else 'any'
            tot[k, 'drop'] += stats['dropped_call'] + stats['dropped_ret']
            tot[k, 'kept'] += stats['kept']
            tot[k, 'flagged'] += bool(st['call_keep'] or st['blr_keep'] or st['ret_keep'])
        kind = 'keeping the rule' if keeps else 'any code'
        check(mism == 0 and bad == 0, f'{NPROG} random programs ({kind}) x {NSTATE} states: the same registers and memory ({mism} differ, {bad} stopped early)')
    check(tot['keeps', 'drop'] > NPROG and tot['keeps', 'flagged'] == 0,
          f'keeping the rule: write-backs left out {tot["keeps", "drop"]} times, no program flagged')
    check(tot['any', 'flagged'] > NPROG // 2,
          f'any code: {tot["any", "flagged"]} of {NPROG} programs break the rule and keep write-backs ({tot["any", "kept"]} kept, {tot["any", "drop"]} left out where allowed)')
    # the check has teeth: trusting the rule everywhere (TOTK_LIFT_ABI_MUTANT=1) must break programs that do not keep it
    os.environ['TOTK_LIFT_ABI_MUTANT'] = '1'
    mm = 0
    for pi in range(40):
        words, fns, a2 = program(False)
        ro = run(lift(words, fns, False)[0], fns, fns[0][0], a2, t, 'ref')
        rn = run(lift(words, fns, True)[0], fns, fns[0][0], a2, t, 'new')
        mm += ro != rn
    del os.environ['TOTK_LIFT_ABI_MUTANT']
    check(mm > 0, f'control: with the check switched off (every write-back left out) {mm} of 40 such programs differ')
    # on by default (test build 5) while "Flags from the compared values" is off: the C is exactly as with it off
    nd = 0
    for pi in range(40):
        words, fns, a2 = program(pi % 2 == 0)
        nd += lift(words, fns, True, flags=False)[0] != lift(words, fns, False, flags=False)[0]
    check(nd == 0, f'0462 on without "Flags from the compared values": 40 programs converted exactly as with it off ({nd} differ)')
    check(tot['ne', 'n'] > 0 and tot['ne', 'diff'] == 0,
          f'{tot["ne", "n"]} of them also with the unused entry check left out (0463, UIT_NO_FN_ENTER): the same ({tot["ne", "diff"]} differ)')
    # the Windows build's compiler (tools/gen_game.py output is built with it on the player's PC)
    zw = HERE.parent / 'ltools' / 'zwcc'
    if zw.exists():
        for tag, code in (('0462', last), ('0462 and 0463', '#define UIT_NO_FN_ENTER 1\n' + last)):
            (t / 'w.c').write_text(code)
            p = subprocess.run([str(zw), '-O2', '-mcpu=x86_64_v3', '-Wall', '-Werror', '-Wno-unused-function', '-Wno-unused-label',
                                '-fno-strict-aliasing', f'-I{HERE / "src/runtime"}', '-c', str(t / 'w.c'), '-o', str(t / 'w.o')],
                               capture_output=True, text=True)
            check(p.returncode == 0, f'the Windows compiler builds the {tag} code without warnings' + ('' if p.returncode == 0 else ': ' + p.stderr[-800:]))
print('PASS' if ok else 'FAIL'); sys.exit(0 if ok else 1)

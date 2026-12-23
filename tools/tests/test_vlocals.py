"""[UIT 0516] Differential test of the V registers in C locals (tools/lifter/vlocals.py, the RT_VLOCALS accessors of
src/runtime/simd.h; from totk-pc-recomp, MIT). Random AArch64 programs heavy on FP and AdvSIMD (scalar and vector
arithmetic, lane moves, conversions, across-lane, table lookups, crypto, loads and stores of whole registers, lanes and
structures, fcmp / fcsel, moves between X and V registers) in loops, with bl, blr through the dispatcher and svc, whose
callees and svc change V registers too, are assembled by clang, lifted with the old code and with V registers in
locals (K = 8, the build's, and K = 2 and 32, and the plain form of a function built -O0), also with the register cache and restrict, compiled, run from the same
random states, and every X and V register, the flags, the buffer and the stack must come out the same. Also: the
forms a function keeps in the Cpu (VMASK 0), and the Windows compiler builds the code without warnings.
    python3 tools/tests/test_vlocals.py [programs] [states]
Needs clang + ld.lld with the AArch64 target (CLANG_BIN, default the clang on PATH) and a host C compiler (CC)."""
import os, pathlib, random, re, shutil, subprocess, sys, tempfile
from collections import Counter
HERE = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(HERE / 'tools' / 'lifter'))
os.environ['TOTK_LIFT_REGCACHE'] = '1'
os.environ['TOTK_LIFT_SPIN_GATES'] = '0'
os.environ['TOTK_LIFT_VLOCALS'] = '1'
import regcache
import gen
import restrict
import vlocals
from lifter import Lifter

NPROG = int(sys.argv[1]) if len(sys.argv) > 1 else 120
NSTATE = int(sys.argv[2]) if len(sys.argv) > 2 else 6
CC = os.environ.get('CC') or 'clang'
BIN = pathlib.Path(os.environ.get('CLANG_BIN') or os.path.dirname(os.path.realpath(shutil.which('clang') or 'clang')))
BASE = 0x800100000
ok = True
def check(c, w):
    global ok; print(('ok   ' if c else 'FAIL ') + w, flush=True); ok &= bool(c)

check(vlocals.ON, 'V registers in locals on (TOTK_LIFT_VLOCALS=1) and the runtime headers pass its check')
r = random.Random(516)
def V(): return r.choice(range(32)) if r.random() < 0.4 else r.choice(range(12))   # (a few registers used often)
def X(): return r.randrange(0, 24)
def XR(): return r.randrange(0, 29)
LBL = [0]

def insn():
    k = r.randrange(46)
    d, n, m, a = V(), V(), V(), V()
    s, dd = r.choice('sd'), r.choice(['4s', '2s', '2d'])
    i = r.randrange
    if k == 0: return f'{r.choice(["fadd", "fsub", "fmul", "fdiv", "fmax", "fmin", "fmaxnm", "fminnm", "fabd", "fnmul"])} {s}{d}, {s}{n}, {s}{m}'
    if k == 1: return f'{r.choice(["fmadd", "fmsub", "fnmadd", "fnmsub"])} {s}{d}, {s}{n}, {s}{m}, {s}{a}'
    if k == 2: return f'{r.choice(["fadd", "fsub", "fmul", "fmax", "fmin", "fmla", "fmls", "faddp", "fdiv", "fabd"])} v{d}.{dd}, v{n}.{dd}, v{m}.{dd}'
    if k == 3:
        t = r.choice(['4s', '2s']); return f'{r.choice(["fmla", "fmul", "fmls"])} v{d}.{t}, v{n}.{t}, v{m % 16}.s[{i(4)}]'
    if k == 4:
        t = r.choice(['4s', '8h', '16b', '2s', '4h', '8b'])
        return f'{r.choice(["add", "sub", "mul", "smax", "umin", "sqadd", "uqsub", "cmeq", "cmgt", "cmhi", "addp", "uabd"])} v{d}.{t}, v{n}.{t}, v{m}.{t}'
    if k == 5:
        t = r.choice(['4s', '8h', '16b', '2s', '8b']); return f'{r.choice(["add", "sub", "cmeq", "cmge", "smin", "umax", "sqsub", "uhadd"])} v{d}.{t}, v{n}.{t}, v{m}.{t}'
    if k == 6:
        t = r.choice(['16b', '8b']); return f'{r.choice(["and", "orr", "eor", "bic", "orn", "bsl", "bif", "bit"])} v{d}.{t}, v{n}.{t}, v{m}.{t}'
    if k == 7:
        t, sh = r.choice([('4s', 32), ('8h', 16), ('2d', 64), ('16b', 8)]); return f'{r.choice(["ushr", "sshr", "shl", "usra", "srshr"])} v{d}.{t}, v{n}.{t}, #{i(1, sh)}'
    if k == 8:
        t = r.choice(['4s', '8h', '16b', '2d', '2s']); return f'{r.choice(["zip1", "zip2", "uzp1", "uzp2", "trn1", "trn2"])} v{d}.{t}, v{n}.{t}, v{m}.{t}'
    if k == 9: return f'ext v{d}.16b, v{n}.16b, v{m}.16b, #{i(16)}'
    if k == 10: return f'dup v{d}.4s, w{XR()}' if r.random() < 0.5 else f'dup v{d}.2d, x{XR()}'
    if k == 11: return f'dup v{d}.4s, v{n}.s[{i(4)}]' if r.random() < 0.5 else f'dup {s}{d}, v{n}.{s}[{i(2)}]'
    if k == 12: return r.choice([f'ins v{d}.s[{i(4)}], w{XR()}', f'ins v{d}.d[{i(2)}], x{XR()}', f'ins v{d}.b[{i(16)}], w{XR()}'])
    if k == 13: return r.choice([f'mov v{d}.s[{i(4)}], v{n}.s[{i(4)}]', f'mov v{d}.d[{i(2)}], v{n}.d[{i(2)}]', f'mov v{d}.16b, v{n}.16b'])
    if k == 14: return r.choice([f'umov w{X()}, v{n}.s[{i(4)}]', f'umov x{X()}, v{n}.d[{i(2)}]', f'smov x{X()}, v{n}.h[{i(8)}]', f'umov w{X()}, v{n}.b[{i(16)}]'])
    if k == 15: return r.choice([f'fmov s{d}, w{XR()}', f'fmov d{d}, x{XR()}', f'fmov v{d}.d[1], x{XR()}', f'fmov w{X()}, s{n}', f'fmov x{X()}, d{n}', f'fmov x{X()}, v{n}.d[1]'])
    if k == 16: return r.choice([f'fcvt d{d}, s{n}', f'fcvt s{d}, d{n}', f'fcvt h{d}, s{n}', f'fcvt s{d}, h{n}'])
    if k == 17: return r.choice([f'scvtf {s}{d}, w{XR()}', f'ucvtf {s}{d}, x{XR()}', f'scvtf v{d}.4s, v{n}.4s', f'ucvtf v{d}.2d, v{n}.2d'])
    if k == 18: return r.choice([f'fcvtzs w{X()}, {s}{n}', f'fcvtzu x{X()}, {s}{n}', f'fcvtzs v{d}.4s, v{n}.4s', f'fcvtms w{X()}, {s}{n}', f'fcvtas x{X()}, d{n}'])
    if k == 19: return f'{r.choice(["frintm", "frintp", "frintz", "frinta", "frintn", "fsqrt", "fabs", "fneg"])} {s}{d}, {s}{n}'
    if k == 20: return f'{r.choice(["frintm", "frintz", "fsqrt", "fabs", "fneg", "frecpe", "frsqrte"])} v{d}.{dd}, v{n}.{dd}'
    if k == 21: return r.choice([f'addv s{d}, v{n}.4s', f'umaxv b{d}, v{n}.16b', f'sminv h{d}, v{n}.8h', f'uaddlv d{d}, v{n}.4s', f'fmaxv s{d}, v{n}.4s', f'fminnmv s{d}, v{n}.4s'])
    if k == 22: return r.choice([f'saddlp v{d}.2d, v{n}.4s', f'uadalp v{d}.4s, v{n}.8h', f'xtn v{d}.4h, v{n}.4s', f'xtn2 v{d}.8h, v{n}.4s', f'uxtl v{d}.2d, v{n}.2s', f'sqxtn v{d}.8b, v{n}.8h'])
    if k == 23:
        ln = i(1, 5); regs = ', '.join(f'v{(n + j) & 31}.16b' for j in range(ln))
        return f'{r.choice(["tbl", "tbx"])} v{d}.16b, {{{regs}}}, v{m}.16b'
    if k == 24: return r.choice([f'aese v{d}.16b, v{n}.16b', f'aesmc v{d}.16b, v{n}.16b', f'aesd v{d}.16b, v{n}.16b', f'aesimc v{d}.16b, v{n}.16b'])
    if k == 25: return r.choice([f'sha256h q{d}, q{n}, v{m}.4s', f'sha256su0 v{d}.4s, v{n}.4s', f'sha1c q{d}, s{n}, v{m}.4s', f'sha1h s{d}, s{n}', f'sha256su1 v{d}.4s, v{n}.4s, v{m}.4s'])
    if k == 26: return r.choice([f'pmull v{d}.1q, v{n}.1d, v{m}.1d', f'pmull2 v{d}.1q, v{n}.2d, v{m}.2d', f'pmull v{d}.8h, v{n}.8b, v{m}.8b'])
    if k == 27: return r.choice([f'fcvtn v{d}.2s, v{n}.2d', f'fcvtn2 v{d}.4s, v{n}.2d', f'fcvtl v{d}.2d, v{n}.2s', f'fcvtl2 v{d}.2d, v{n}.4s', f'fcvtxn s{d}, d{n}'])
    if k == 28: return r.choice([f'movi v{d}.4s, #{i(256)}', f'movi d{d}, #0xff00ff00ff00ff00', f'mvni v{d}.8h, #{i(256)}', f'fmov v{d}.4s, #1.5', f'fmov {s}{d}, #-2.0', f'movi v{d}.2d, #0'])
    if k == 29: return f'fcmp {s}{n}, {s}{m}' if r.random() < 0.7 else f'fcmpe {s}{n}, #0.0'
    if k == 30: return f'fcsel {s}{d}, {s}{n}, {s}{m}, {r.choice(["eq", "ne", "lt", "ge", "vs", "hi"])}'
    if k == 31: return f'fccmp {s}{n}, {s}{m}, #{i(16)}, {r.choice(["eq", "ne", "mi"])}'
    if k == 32: return f'{r.choice(["ldr", "str"])} q{d}, [x27, #{16 * i(400)}]'
    if k == 33: return f'{r.choice(["ldr", "str"])} {r.choice("bhsd")}{d}, [x27, #{8 * i(500)}]'
    if k == 34: return f'{r.choice(["ldp", "stp"])} q{d}, q{n if n != d else (d + 1) & 31}, [x27, #{32 * i(32)}]'
    if k == 35: return f'{r.choice(["ldp", "stp"])} {s}{d}, {s}{n if n != d else (d + 1) & 31}, [x27, #{8 * i(32)}]'
    if k in (36, 37):
        e = r.choice(['4s', '16b', '2d', '8h', '2s']); cnt = i(1, 5) if k == 36 else 1
        op = r.choice(['ld1', 'st1']) if k == 36 else r.choice(['ld2', 'st2', 'ld3', 'st3', 'ld4', 'st4'])
        if k == 37: cnt = int(op[2]); e = e if e != '2s' else '4s'
        regs = ', '.join(f'v{(d + j) & 31}.{e}' for j in range(cnt))
        return f'add x22, x27, #{16 * i(250)}\n    {op} {{{regs}}}, [x22]'
    if k == 38:
        cnt = i(1, 5); e = r.choice(['s', 'b', 'h', 'd']); lane = i({'b': 16, 'h': 8, 's': 4, 'd': 2}[e])
        op = r.choice(['ld', 'st']) + str(cnt)
        regs = ', '.join(f'v{(d + j) & 31}.{e}' for j in range(cnt))
        return f'add x22, x27, #{16 * i(250)}\n    {op} {{{regs}}}[{lane}], [x22]'
    if k == 39: return f'add x22, x27, #{16 * i(250)}\n    ld1r {{v{d}.4s}}, [x22]'
    if k == 40: return r.choice([f'str q{d}, [sp, #{16 * i(1, 3)}]', f'ldr q{d}, [sp, #{16 * i(1, 3)}]'])
    if k == 41: return f'add x{X()}, x{XR()}, x{XR()}'
    if k == 42: return f'eor x{X()}, x{XR()}, x{XR()}, lsl #{i(64)}'
    if k == 43: return f'cmp x{XR()}, x{XR()}'
    if k == 44: return f'{r.choice(["sqrdmulh", "sqdmulh", "mul", "mla"])} v{d}.4s, v{n}.4s, v{m % 16}.s[{i(4)}]'
    return f'{r.choice(["cnt", "rev64", "not", "abs", "neg"])} v{d}.16b, v{n}.16b'

def block(n):
    out, pend = [], []
    for j in range(n):
        while pend and pend[0][0] == j:
            out.append(pend.pop(0)[1] + ':')
        if r.random() < 0.12 and j < n - 1:
            LBL[0] += 1; lab = f'.Lb{LBL[0]}'
            br = r.choice([f'b.{r.choice(["eq", "ne", "lt", "gt", "vs", "mi"])} {lab}', f'cbz x{XR()}, {lab}', f'tbnz x{XR()}, #{r.randrange(64)}, {lab}'])
            out.append(br); pend.append((r.randrange(j + 1, n + 1), lab)); pend.sort()
        else:
            out.append(insn())
    out += [p[1] + ':' for p in pend]
    return out

def program():
    def leaf(name, cnt):
        LBL[0] += 1; top = f'.Lt{LBL[0]}'
        return ([f'{name}:', 'stp x29, x30, [sp, #-48]!', f'mov x{cnt}, #{r.randrange(1, 6)}', f'{top}:'] + block(r.randrange(4, 24))
                + [f'subs x{cnt}, x{cnt}, #1', f'b.ne {top}', 'ldp x29, x30, [sp], #48', 'ret'])
    LBL[0] += 1; top = f'.Lt{LBL[0]}'
    f0 = ['F0:', 'stp x29, x30, [sp, #-48]!', f'mov x28, #{r.randrange(1, 5)}', f'{top}:'] + block(r.randrange(8, 40))
    ncall = r.random(); calls = []
    if ncall > 0.3: calls.append('bl F1')
    if ncall > 0.5: calls.append('blr x26')
    if ncall > 0.7: calls.append(f'svc #{r.randrange(1, 0x80)}')
    for c in calls:
        f0.append(c); f0 += block(r.randrange(0, 6))
    f0 += ['subs x28, x28, #1', f'b.ne {top}', 'ldp x29, x30, [sp], #48', 'ret']
    return f0 + leaf('F1', 25) + leaf('F2', 24), calls

def assemble(lines, d):
    s = d / 'p.s'
    s.write_text('.text\n.globl _start\n_start:\n' + '\n'.join(('    ' + l if not l.endswith(':') else l) for l in lines) + '\n')
    p = subprocess.run([str(BIN / 'clang'), '--target=aarch64-linux-gnu', '-march=armv8-a+crypto+aes+sha2', '-c', str(s), '-o', str(d / 'p.o')],
                       capture_output=True, text=True)
    if p.returncode:
        return None, p.stderr
    subprocess.run([str(BIN / 'ld.lld'), '-static', f'-Ttext={BASE:#x}', '-e', '_start', str(d / 'p.o'), '-o', str(d / 'p.elf')], check=True)
    subprocess.run([str(BIN / 'llvm-objcopy'), '-O', 'binary', '--only-section=.text', str(d / 'p.elf'), str(d / 'p.bin')], check=True)
    syms = {}
    for l in subprocess.run([str(BIN / 'llvm-nm'), str(d / 'p.elf')], capture_output=True, text=True, check=True).stdout.splitlines():
        p_ = l.split()
        if len(p_) == 3 and p_[2] in ('F0', 'F1', 'F2'):
            syms[p_[2]] = int(p_[0], 16)
    raw = (d / 'p.bin').read_bytes()
    words = [int.from_bytes(raw[j:j + 4], 'little') for j in range(0, len(raw), 4)]
    end = BASE + len(raw)
    return words, [(syms['F0'], syms['F1']), (syms['F1'], syms['F2']), (syms['F2'], end)]

def lift(words, fns, rc=False, rst=False, k=0):
    regcache.ON, regcache.FLAGS, regcache.TRUST = rc, rc, rc
    restrict.ON = rst
    mod = gen.Module.__new__(gen.Module)
    mod.name, mod.base, mod.lo, mod.hi, mod.words = 'main', BASE, BASE, BASE + 4 * len(words), words
    mod.lifter, mod.cache, mod.stats, mod.mu, mod.spins = Lifter(BASE, 'c'), {}, Counter(), None, {}
    # (k < 0: the plain form gen.py gives a function built -O0)
    src = (['#define RT_VLOCALS 1'] if k else []) + ['#include "cpu.h"', '#include "simd.h"', '#include "regcache.h"']
    src += [f'void {gen.fname(a)}(Cpu *c);' for a, _ in fns]
    for a, e in fns:
        labels, ext, tables = mod.scan(a, e)
        lines = restrict.apply(mod.emit_function(a, e, labels, tables, {}), False, rst or rc)
        src += vlocals.rewrite('\n'.join(lines), max(k, 0)).split('\n') if k else lines
    return '\n'.join(src) + '\n'

HARNESS = r'''
#include "cpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
volatile int g_fnprof;
int g_simd_nanvec = 1;
void fnprof_hit(uint64_t a, uint64_t l, uint64_t x) { (void)a; (void)l; (void)x; }
void FN0(Cpu *c); void FN2(Cpu *c);
void rt_dispatch(Cpu *c) { if (c->pc == A2) { FN2(c); return; } printf("bad dispatch %llx\n", (unsigned long long)c->pc); exit(3); }
void rt_svc(Cpu *c, uint32_t imm, uint64_t pc) {   /* changes V registers as a callee may: the caller must read them again */
    c->x[0] = c->x[0] * 0x9E3779B97F4A7C15ull + imm + pc; c->nzcv ^= 0x60000000ull;
    for (int i = 0; i < 32; i += 3) c->v[(i + imm) & 31] = c->v[(i + imm) & 31] * 0x9E3779B97F4A7C15ull + i + imm;
}
void rt_brk(Cpu *c, uint32_t i, uint64_t p) { (void)c; (void)i; (void)p; exit(4); }
void rt_udf(Cpu *c, uint64_t p) { (void)c; printf("udf %llx\n", (unsigned long long)p); exit(5); }
void rt_bad_entry(Cpu *c, uint64_t a, uint64_t f) { (void)c; (void)a; (void)f; exit(6); }
void rt_spin_gate(Cpu *c, uint64_t h) { (void)c; (void)h; }
uint64_t rt_ticks(void) { return 0; }
static uint64_t sm(uint64_t *s) { uint64_t z = (*s += 0x9E3779B97F4A7C15ull); z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; return z ^ (z >> 31); }
static uint64_t fpv(uint64_t *s) {   /* mostly ordinary floats and doubles, some NaNs, infinities, denormals, zeros */
    uint64_t z = sm(s); unsigned k = z & 15;
    if (k < 9) { union { float f[2]; uint64_t u; } x; x.f[0] = (float)((int)(z >> 8 & 0xffff) - 32768) / 64.0f; x.f[1] = (float)((int)(z >> 24 & 0xfff) - 2048) / 8.0f; return x.u; }
    if (k < 12) { union { double d; uint64_t u; } x; x.d = (double)((int64_t)(z >> 12) % 100000) / 7.0; return x.u; }
    if (k == 12) return 0x7fc000007f800001ull;
    if (k == 13) return 0x0000000100000001ull;
    return z;
}
static uint8_t *buf, *stk;
#define BUFSZ 8192
#define STKSZ 4096
int main(int argc, char **argv) {
    int n = atoi(argv[1]);
    buf = mmap((void *)0x30000000, BUFSZ + STKSZ, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (buf != (uint8_t *)0x30000000) return 7;
    stk = buf + BUFSZ;
    for (int s = 0; s < n; s++) {
        static Cpu cpu; Cpu *c = &cpu; memset(c, 0, sizeof *c);
        uint64_t st = 1000 + s;
        for (int i = 0; i < 31; i++) c->x[i] = (s & 1) ? sm(&st) : sm(&st) & 0xff;
        for (int i = 0; i < 32; i++) c->v[i] = (u128)fpv(&st) << 64 | fpv(&st);
        for (int i = 0; i < (int)BUFSZ; i += 8) { uint64_t v = fpv(&st); memcpy(buf + i, &v, 8); }
        memset(stk, 0, STKSZ);
        c->nzcv = (sm(&st) & 0xf) << 28; c->sp = (uint64_t)(uintptr_t)(stk + STKSZ - 64);
        c->x[27] = (uint64_t)(uintptr_t)buf; c->x[26] = A2;
        FN0(c);
        uint64_t h = 1469598103934665603ull;
#define MIX(v) h = (h ^ (uint64_t)(v)) * 1099511628211ull
        for (int i = 0; i < 31; i++) MIX(c->x[i]);
        for (int i = 0; i < 32; i++) { MIX((uint64_t)c->v[i]); MIX((uint64_t)(c->v[i] >> 64)); }
        MIX(c->sp - (uint64_t)(uintptr_t)stk); MIX(c->nzcv);
        for (int i = 0; i < (int)BUFSZ; i++) MIX(buf[i]);
        for (int i = 0; i < (int)STKSZ; i++) MIX(stk[i]);
        printf("%016llx\n", (unsigned long long)h);
    }
    return 0;
}
'''

# ---------------------------------------------------------------- forms kept in the Cpu, and the rewrite's shapes
st0 = Counter()
fov = 'void f_1(Cpu *c) {\n    c->v[3] = c->v[4];\n    { extern float totk_fov_factor; float f_; __builtin_memcpy(&f_, &c->v[0], 4); f_ *= totk_fov_factor; c->v[0] = 0; __builtin_memcpy(&c->v[0], &f_, 4); }\n    return;\n}'
out = vlocals.rewrite(fov, 8, st0)
check('const unsigned VMASK = 0;' in out and '&c->v[0]' in out and st0['unsupported_functions'] == 1,
      'the FOV patch\'s register address keeps its function in the Cpu (VMASK 0, the old code)')
expr = 'void f_2(Cpu *__restrict c) {\n    c->v[1] = c->v[2];\n    c->x[0] = uit_thing(c) + 1;\n    return;\n}'
check('const unsigned VMASK = 0;' in vlocals.rewrite(expr, 8, st0), 'a call that passes c inside an expression keeps the function in the Cpu')
host = ('void f_3(Cpu *__restrict c) {   /* [UIT 0086] memcpy */\n    if (uit_nl_mode) { uit_nl_call(c, 3, f_3_lifted); return; }\n'
        '    c->v[1] = c->v[2];\n    uit_md_load(c, 4);\n    VHI64(5) = c->x[1];\n    c->x[30] = 0x10ull; f_4(c);\n    __attribute__((musttail)) return rt_dispatch(c);\n}')
o3 = vlocals.rewrite(host, 8, st0)
check(re.search(r'\{ [^{}]*uit_nl_call\(c, 3, f_3_lifted\); VSYNC_IN\(1\); VSYNC_IN\(2\); VSYNC_IN\(5\); vd_ = 0; \}', o3)
      and re.search(r'VSYNC_OUT_D\(1\); VSYNC_OUT_D\(5\); uit_md_load\(c, 4\); VSYNC_IN', o3)
      and re.search(r'VSYNC_OUT_D\(5\); f_4\(c\); VSYNC_IN', o3) and 'VLSET(5, vu64, 1, c->x[1])' in o3
      and re.search(r'\{ VSYNC_OUT_D\(1\); VSYNC_OUT_D\(5\); __attribute__\(\(musttail\)\) return rt_dispatch\(c\); \}', o3),
      'host fronts (uit_nl_call, uit_md_load), guest calls and tail calls get their stores and full read-backs; '
      'a lane write through VHI64 becomes VLSET')

cm = ('void f_5(Cpu *__restrict c) {\n    /* a { brace } and c in a comment */ c->v[1] = c->v[2];\n'
      '    __asm__ volatile("" : : : "memory");   /* [UIT 0190] } */\n    return;\n}\nvoid f_6(Cpu *c) {\n    c->v[3] = c->v[4];\n}\n')
o5 = vlocals.rewrite(cm, 8, st0)
check(o5.count('const unsigned VMASK = 0x6u;') == 1 and o5.count('const unsigned VMASK = 0x18u;') == 1 and o5.count('VSYNC_OUT_D(1);') == 2,
      'comments with braces or c in them neither end a function early nor keep it in the Cpu')

pl = vlocals.rewrite('void f_7(Cpu *c) {\n    VHI64(5) = c->x[1];\n    c->v[1] = c->v[2];\n}\n', 0, st0)
check('const unsigned VMASK = 0;' in pl and 'VLSET(5, vu64, 1, c->x[1])' in pl and 'c->v[1] = c->v[2]' in pl,
      'the plain form (a function built -O0, or one this rewrite does not know) keeps c->v and turns view writes into VLSET')

# ---------------------------------------------------------------- differential programs
vlocals.STATS.clear()
mism, compiled, bad_exit, asm_fail, last_vl, last_rc, last_v8 = 0, 0, 0, 0, '', '', ''
kinds = Counter()
VARIANTS = (('old', {}), ('vl8', {'k': 8}), ('vl2', {'k': 2}), ('vl32', {'k': 32}), ('vl0', {'k': -1}), ('rc', {'rc': True, 'rst': True}),
            ('rcvl8', {'rc': True, 'rst': True, 'k': 8}))
with tempfile.TemporaryDirectory() as dname:
    d = pathlib.Path(dname)
    pi = 0
    while compiled < NPROG and pi < NPROG * 3:
        pi += 1
        lines, calls = program()
        words, fns = assemble(lines, d)
        if words is None:
            asm_fail += 1
            if asm_fail <= 3:
                print('  (assembler refused a program: ' + fns.strip().splitlines()[0][:160] + ')')
            continue
        srcs = [(tag, lift(words, fns, **kw)) for tag, kw in VARIANTS]
        last_vl = dict(srcs)['rcvl8']
        last_rc = dict(srcs)['rc']
        last_v8 = dict(srcs)['vl8']
        for c_ in calls:
            kinds[c_.split()[0]] += 1
        res = []
        for tag, src in srcs:
            (d / f'{tag}.c').write_text(src)
            h = HARNESS.replace('FN0', gen.fname(fns[0][0])).replace('FN2', gen.fname(fns[2][0])).replace('A2', hex(fns[2][0]) + 'ull')
            (d / 'h.c').write_text(h)
            p = subprocess.run([CC, '-O2', '-w', '-fno-strict-aliasing', '-mfma', f'-I{HERE / "src/runtime"}', str(d / f'{tag}.c'), str(d / 'h.c'),
                                '-o', str(d / tag), '-lm'], capture_output=True, text=True)
            if p.returncode:
                print(p.stderr[-2500:])
                (pathlib.Path(tempfile.gettempdir()) / f'vlocals_fail_{tag}.c').write_text(src)
                (pathlib.Path(tempfile.gettempdir()) / 'vlocals_fail.s').write_text('\n'.join(lines))
                check(False, f'program {pi}: {tag} C compiles'); sys.exit(1)
            try:
                q = subprocess.run([str(d / tag), str(NSTATE)], capture_output=True, text=True, timeout=30)
                res.append((q.returncode, q.stdout))
            except subprocess.TimeoutExpired:
                res.append((-1, f'timeout {tag}'))
        compiled += 1
        if any(x != res[0] for x in res[1:]):
            mism += 1
            if mism <= 3:
                for tag, src in srcs:
                    (pathlib.Path(tempfile.gettempdir()) / f'vlocals_mismatch_{pi}_{tag}.c').write_text(src)
                (pathlib.Path(tempfile.gettempdir()) / f'vlocals_mismatch_{pi}.s').write_text('\n'.join(lines))
                print(f'  program {pi}: ' + ', '.join(f'{t} {x[0]} {x[1][:17]!r}' for (t, _), x in zip(srcs, res)))
        elif res[0][0] != 0:
            bad_exit += 1
            print(f'  program {pi}: all exit {res[0][0]} {res[0][1][:60]!r}')
st = vlocals.STATS
check(compiled >= NPROG, f'{compiled} programs assembled and lifted ({asm_fail} refused by the assembler and replaced)')
check(mism == 0, f'{compiled} random FP / SIMD programs x {NSTATE} states: the old code, V registers in locals (K = 8, 2, 32, and the plain form), '
      f'the register cache + restrict alone and with K = 8 end in the same X and V registers, flags and memory ({mism} differ)')
check(bad_exit == 0, f'every program ran to the end ({bad_exit} stopped early)')
check(all(kinds[k] for k in ('bl', 'blr', 'svc')), f'calls are covered: bl {kinds["bl"]}, blr {kinds["blr"]}, svc {kinds["svc"]} (svc changes V registers)')
check(st['functions'] > compiled and st['call_syncs'] > 0 and st['exit_syncs'] > 0,
      f'the rewrite was used: {st["functions"]} functions with {st["registers"]} local registers, {st["call_syncs"]} calls and '
      f'{st["exit_syncs"]} exits synced, {st["unsupported_functions"]} kept in the Cpu')
zw = HERE.parent / 'ltools' / 'zwcc'
def zwcc(code):
    with tempfile.TemporaryDirectory() as dname:
        (pathlib.Path(dname) / 'w.c').write_text(code)
        return subprocess.run([str(zw), '-O2', '-mcpu=x86_64_v3', '-Wall', '-Werror', '-Wno-unused-function', '-Wno-unused-label',
                               '-fno-strict-aliasing', f'-I{HERE / "src/runtime"}', '-c', str(pathlib.Path(dname) / 'w.c'),
                               '-o', str(pathlib.Path(dname) / 'w.o')], capture_output=True, text=True)
def warns(p):
    return sorted(set(re.sub(r'^\S+:\d+:\d+: ', '', l) for l in p.stderr.splitlines() if ': error: ' in l or ': warning: ' in l))
if zw.exists() and last_vl:
    p = zwcc(last_v8)
    check(p.returncode == 0, 'the Windows compiler (-O2 x86-64-v3 -Wall -Werror) builds the V-locals code without warnings'
          + ('' if p.returncode == 0 else ': ' + p.stderr[-1500:]))
    w0, w1 = warns(zwcc(last_rc)), warns(zwcc(last_vl))
    check(set(w1) <= set(w0), 'with the register cache too, V locals add no warning to those the cached code has '
          f'({len(w0)} kinds there: ' + '; '.join(w0)[:200] + ')' + ('' if set(w1) <= set(w0) else ' new: ' + '; '.join(sorted(set(w1) - set(w0)))))
else:   # a PC without it (GitHub's test machine): the checks above still count
    print('note the Windows compiler (ltools/zwcc) is not here: the V-locals code was not built with it')
print('PASS' if ok else 'FAIL'); sys.exit(0 if ok else 1)

"""[UIT 0516] V registers in C locals (TOTK_LIFT_VLOCALS=1, fixed on): a rewrite of each emitted function's C.

Adapted from totk-pc-recomp recomp/vlocals.py @ 889da4e (MIT License, Copyright (c) 2026 Valiantsin Dzerakh; see
NOTICE and LICENSE-totk-pc-recomp in this folder). The register forms simd_c.py writes (c->v[n], the lane forms
((T *)&c->v[n])[i], VREG / VQ / VW / VS32 ..., and the runtime/simd.h helpers that name registers by number) become
the RT_VLOCALS accessors of runtime/simd.h; the K registers a function names most often live in a local
`u128 vr[32]` that clang keeps in XMM registers. They are loaded at the function's entry; before every call that
passes the Cpu (guest calls, rt_dispatch, rt_svc / rt_udf / rt_brk, rt_spin_gate, the host fronts uit_nl_call,
uit_rc_*, uit_md_load, rt_split_cold, rt_bad_entry, and any other function that is not a runtime header inline)
and at every exit the written ones are stored back (only where they may be dirty), and after a call all of them are
read again (no callee-saved trust for V registers). A function with any form this module does not know (an address
of a register such as the FOV patch's &c->v[d], a register number that is not a constant, the Cpu pointer used any
other way) keeps every register in the Cpu struct: VMASK 0, the code is the old code.
Tested by tools/tests/test_vlocals.py (random FP / SIMD programs, with and without, compared after running).
"""
import os
import pathlib
import re
from collections import Counter

ROOT = pathlib.Path(os.environ.get('TOTK_LIFT_ROOT') or pathlib.Path(__file__).resolve().parents[2])
RUNTIME = ROOT / 'src' / 'runtime'
HEADERS = ('cpu.h', 'simd.h', 'simd_fp.h', 'regcache.h')
STATS = Counter()
# K: 8 cut guest time 3.9-6.2 % in totk-pc-recomp's measurements against K = 0
LOCALS = int(os.environ.get('TOTK_LIFT_VLOCALS_K', '8') or 8)

HELPERS = {
    'fp_op_s': ['op', 'd', 'n', 'm'],
    'fp_op_d': ['op', 'd', 'n', 'm'],
    'fp_fma_s': ['na', 'nn', 'd', 'n', 'm', 'a'],
    'fp_fma_d': ['na', 'nn', 'd', 'n', 'm', 'a'],
    'sl_gen': ['op', 'sz', 'ne', 'd', 'szd', 'offd', 'keep', 'n', 'szn', 'offn', 'm', 'szm', 'offm', 'bidx', 'bimm'],
    'sl_addlp': ['u', 'acc', 'Q', 'sz', 'd', 'n'],
    'sl_across': ['op', 'u', 'Q', 'sz', 'd', 'n'],
    'sl_pmull64': ['part', 'd', 'n', 'm'],
    'sv_fred_s': ['op', 'd', 'n'],
    'sv_fcvtl': ['sz', 'part', 'd', 'n'],
    'sv_fcvtn': ['sz', 'part', 'odd', 'd', 'n'],
    'sv_tbl': ['Q', 'len', 'tbx', 'd', 'n', 'm'],
    'sv_aes': ['op', 'd', 'n'],
    'sv_sha1hash': ['op', 'd', 'n', 'm'],
    'sv_sha256hash': ['part1', 'd', 'n', 'm'],
    'sv_sha_misc': ['op', 'd', 'n', 'm'],
    'sl_ldm': ['Q', 'sz', 'selem', 'rpt', 't', 'ea'],
    'sl_stm': ['Q', 'sz', 'selem', 'rpt', 't', 'ea'],
    'sl_lds': ['sz', 'selem', 'idx', 't', 'ea'],
    'sl_sts': ['sz', 'selem', 'idx', 't', 'ea'],
    'sl_ldr': ['Q', 'sz', 'selem', 't', 'ea'],
}

REG_PARAMS = ('d', 'n', 'm', 'a', 't')
LANE_T = {'sa16': 'vu16', 'sa32': 'vu32', 'sa64': 'vu64', 'saf32': 'vf32', 'saf64': 'vf64', 'uint8_t': 'vu8',
          'uint16_t': 'vu16', 'uint32_t': 'vu32', 'uint64_t': 'vu64', 'float': 'vf32', 'double': 'vf64'}
PLAIN = '\n    const unsigned VMASK = 0; u128 *const vr = c->v; unsigned vd_ = 0, *const vdp = &vd_; (void)vr; (void)vdp;'

RET = re.compile(r'(?:__attribute__\(\(musttail\)\)\s*)?\breturn\b[^;]*;')
RET_BLOCK = re.compile(r'(\{ [^{}]*?(?:__attribute__\(\(musttail\)\) )?return\b[^;]*; \})')
LANE = re.compile(r'\(\((\w+) \*\)&c->v\[')
WHOLE = re.compile(r'\bc->v\[')
USES = re.compile(r'\b(' + '|'.join(['VSET', 'VLSET', 'VGET', 'VLANE', 'VS8', 'VS16', 'VS32', 'VS64', 'VSF32', 'VSF64',
                                     'VHI64', 'VREG', 'VQ', 'VW', 'FP_SETS', 'FP_SETD', 'SV_FOP_S', 'SV_FOP_D']
                                    + sorted(HELPERS)) + r')\(')


class Unsupported(ValueError):
    pass


def _close(s, i):
    """s[i-1] opens a bracket; the index after its match"""
    d = 1
    while d:
        d += {'[': 1, ']': -1}.get(s[i], 0)
        i += 1
    return i


def _stmt_end(s, i):
    """index of the ';' that ends the expression starting at s[i]"""
    d = 0
    while True:
        ch = s[i]
        if ch in '([{':
            d += 1
        elif ch in ')]}':
            d -= 1
        elif ch == ';' and d == 0:
            return i
        i += 1


def _args(s, i):
    """arguments of the call whose '(' is s[i]"""
    d, cur, out = 0, '', []
    while True:
        ch = s[i]
        if ch == '(':
            d += 1
            if d == 1:
                i += 1
                continue
        elif ch == ')':
            d -= 1
            if d == 0:
                out.append(cur.strip())
                return out
        elif ch == ',' and d == 1:
            out.append(cur.strip())
            cur = ''
            i += 1
            continue
        cur += ch
        i += 1


def accessors(t):
    """c->v forms of emitted C -> the RT_VLOCALS accessors of runtime/simd.h"""
    out, i = [], 0
    while True:
        m1, m2 = LANE.search(t, i), WHOLE.search(t, i)
        m = min((x for x in (m1, m2) if x), key=lambda x: x.start(), default=None)
        if not m:
            out.append(t[i:])
            return ''.join(out)
        out.append(t[i:m.start()])
        if m is m1:
            e = _close(t, m.end())
            if m.group(1) not in LANE_T or t[e:e + 2] != ')[':
                raise Unsupported(f'V register pointer form {t[m.start():e + 10]!r}')
            je = _close(t, e + 2)
            reg, lane, vt = accessors(t[m.end():e - 1]), t[e + 2:je - 1], LANE_T[m.group(1)]
            a = re.match(r'\s*=(?!=)', t[je:])
            if a:
                se = _stmt_end(t, je + a.end())
                out.append(f'VLSET({reg}, {vt}, {lane}, {accessors(t[je + a.end():se]).strip()})')
                i = se
            else:
                out.append(f'VLANE({reg}, {vt}, {lane})')
                i = je
            continue
        if t[m.start() - 1:m.start()] == '&':
            raise Unsupported(f'V register address {t[m.start() - 1:m.start() + 20]!r}')
        e = _close(t, m.end())
        reg = accessors(t[m.end():e - 1])
        a = re.match(r'\s*=(?!=)', t[e:])
        if a:
            se = _stmt_end(t, e + a.end())
            out.append(f'VSET({reg}, {accessors(t[e + a.end():se]).strip()})')
            i = se
        else:
            out.append(f'VGET({reg})')
            i = e


def _lit(a):
    a = a.strip().rstrip('uUlL')
    if re.fullmatch(r'-\d+', a):
        return -1
    return int(a, 0) if re.fullmatch(r'0x[0-9a-fA-F]+|\d+', a) else None


def registers(body):
    """(Counter of register uses, set of written registers) of a body in accessor form"""
    used, wr = Counter(), set()
    for m in USES.finditer(body):
        name = m.group(1)
        args = _args(body, m.end() - 1)
        if name in HELPERS:
            for p, a in zip(['c'] + HELPERS[name], args):
                if p not in REG_PARAMS:
                    continue
                v = _lit(a)
                if v == -1:
                    continue
                if v is None:
                    raise Unsupported(f'register argument {a!r} of {name}')
                span = 4 if p == 't' or (name == 'sv_tbl' and p == 'n') else 1
                rs = [(v + k) & 31 for k in range(span)]
                used.update(rs)
                if p == 'd' or (p == 't' and name.startswith('sl_ld')):
                    wr.update(rs)
            continue
        pos, write = {'VREG': (1, False), 'VQ': (2, False), 'VW': (2, True), 'SV_FOP_S': (2, True),
                      'SV_FOP_D': (2, True), 'VSET': (0, True), 'VLSET': (0, True), 'FP_SETS': (0, True),
                      'FP_SETD': (0, True)}.get(name, (0, False))
        v = _lit(args[pos])
        if v is None or v < 0:
            raise Unsupported(f'register {args[pos]!r} of {name}')
        used[v] += 1
        if write:
            wr.add(v)
    return used, wr



FN = re.compile(r'^(?:static )?void (\w+)\(Cpu \*(?:__restrict )?c\) \{[ \t]*(?:/\*[^\n]*?\*/)?[ \t]*$', re.M)
CUSE = re.compile(r'\bc\b')
ASM_ESC = re.compile(r'"r"\(c\)')


def _header_names():
    """functions and macros the runtime headers define (inline: they see only what they are passed)"""
    names = set()
    for h in HEADERS:
        p = RUNTIME / h
        if p.is_file():
            t = p.read_text(errors='replace')
            names |= set(re.findall(r'^\s*#\s*define\s+(\w+)\(', t, re.M))
            names |= set(re.findall(r'^(?:static\s+inline|SI|SN|static)\b[^;={(]*?\b(\w+)\s*\(', t, re.M))
            for fn in re.findall(r'\bFN\((\w+)\)\s*\(', t):
                names |= {fn + '_s', fn + '_d'}
            for mac, pfx in (('EXCL', ('ldx', 'stx', 'lda', 'stl')), ('ADC_IMPL', ('adc', 'sbc', 'adcs', 'sbcs'))):
                for n in re.findall(r'^' + mac + r'\((\d+)', t, re.M):
                    names |= {p_ + n for p_ in pfx}
    return names


def headers_ok(report=True):
    """No runtime header may reach the V registers except simd.h's register block (both forms), its FP_SETS /
    FP_SETD and the helpers in HELPERS (which take VCTX); and simd.h must have the RT_VLOCALS block."""
    bad = []
    for h in HEADERS:
        p = RUNTIME / h
        if not p.is_file():
            return False
        t = p.read_text(errors='replace')
        if h == 'simd.h' and ('#ifdef RT_VLOCALS' not in t or '#define VSYNC_OUT_D' not in t):
            bad.append('simd.h: no RT_VLOCALS block')
        lines = t.splitlines()
        blk = (next((i for i, l in enumerate(lines) if l.startswith('// ---- registers:')), -1),
               next((i for i, l in enumerate(lines) if l.startswith('#define LD128')), -1)) if h == 'simd.h' else (-1, -1)
        for i, l in enumerate(lines):
            if not re.search(r'->\s*v\b', l) or l.lstrip().startswith('//'):
                continue
            if blk[0] <= i < blk[1] or (h == 'simd.h' and re.match(r'#define FP_SET[SD]\(d, x\) \(c->v\[d\] = ', l)):
                continue
            bad.append(f'{h}:{i + 1}')
        if h == 'simd.h':
            for name in HELPERS:
                if not re.search(r'^SI void ' + name + r'\(VCTX,', t, re.M):
                    bad.append(f'simd.h: {name} does not take VCTX')
                if f'#define {name}(c, ...) {name}(c, vr, VMASK, vdp, __VA_ARGS__)' not in t:
                    bad.append(f'simd.h: no RT_VLOCALS call macro for {name}')
    if bad and report:
        print('vlocals: off: ' + ', '.join(bad))
    return not bad


ON = os.environ.get('TOTK_LIFT_VLOCALS', '0') == '1' and LOCALS > 0
if ON:
    ON = headers_ok()
SAFE = (_header_names() - set(HELPERS)) if ON else set()

# a lane write through a scalar view (simd_c.py: INS Vd.D[1], Xn is `VHI64(d) = x;`): the RT_VLOCALS views are values
VIEW_SET = re.compile(r'\b(VHI64|VS8|VS16|VS32|VS64|VSF32|VSF64)\((\d+)\) = ')
VIEW_LANE = {'VHI64': ('vu64', 1), 'VS8': ('vu8', 0), 'VS16': ('vu16', 0), 'VS32': ('vu32', 0), 'VS64': ('vu64', 0),
             'VSF32': ('vf32', 0), 'VSF64': ('vf64', 0)}


def _views(t):
    out, i = [], 0
    while True:
        m = VIEW_SET.search(t, i)
        if not m:
            out.append(t[i:])
            return ''.join(out)
        se = _stmt_end(t, m.end())
        vt, lane = VIEW_LANE[m.group(1)]
        out.append(t[i:m.start()] + f'VLSET({m.group(2)}, {vt}, {lane}, {t[m.end():se].strip()})')
        i = se


def _calls(body):
    """(names of the functions outside the runtime headers that a statement passes c to, how many such statements);
    raises Unsupported for any other use of c that could reach the V registers"""
    names, n = set(), 0
    for m in CUSE.finditer(body):
        s, e = m.start(), m.end()
        if re.match(r'\s*->', body[e:]):
            continue
        if body[s - 4:e + 1] == '"r"(c)':
            continue
        pm = re.search(r'\b([A-Za-z_]\w*)\s*\($', body[:s])
        if not pm or body[e:e + 1] not in (')', ','):
            raise Unsupported(f'Cpu pointer use {body[max(0, s - 30):e + 10]!r}')
        name = pm.group(1)
        if name in HELPERS or name in SAFE:
            continue
        # the call must be a whole statement: name(c ...);
        close = _close(body.replace('(', '[').replace(')', ']'), pm.end())
        if body[close:close + 1] != ';':
            raise Unsupported(f'call {name} inside an expression')
        pre = body[:pm.start()].rstrip()
        if re.search(r'\breturn\s*$', pre):
            continue   # a tail call: an exit, synced as one
        if not (pre == '' or pre[-1] in ';{}):' or pre.endswith('else')):
            raise Unsupported(f'call {name} after {pre[-20:]!r}')
        names.add(name)
        n += 1
    return names, n


def rewrite_one(body, k, stats):
    """Body of one C function (text between its braces)."""
    orig = body
    if k <= 0:   # every register in the Cpu, in a chunk compiled with RT_VLOCALS (a function built -O0)
        if not (USES.search(body) or WHOLE.search(body)):
            return orig
        stats['plain_functions'] += 1
        return PLAIN + _views(orig)
    body = COMMENT.sub(' ', body)   # (comments carry no code; one naming c or a register must not decide anything)
    try:
        new = accessors(_views(body))
        cnt, written = registers(new)
        if cnt:
            names, ncalls = _calls(new)
    except Unsupported:
        # a form this rewrite does not know: every register stays in c->v (VMASK 0)
        stats['unsupported_functions'] += 1
        return PLAIN + _views(orig)
    if not cnt:
        return orig   # (no V register named: unchanged)
    body = new
    local = {r for r, _ in sorted(cnt.items(), key=lambda x: (-x[1], x[0]))[:k]}
    written &= local
    load = ''.join(f'VSYNC_IN({r}); ' for r in sorted(local))
    store = ''.join(f'VSYNC_OUT_D({r}); ' for r in sorted(written))
    call = re.compile(r'\b(?:' + '|'.join(sorted(map(re.escape, names))) + r')\(c[,)][^;]*;') if names else None
    done = [0]

    def at_ret(m):
        stats['exit_syncs'] += 1
        return '{ ' + store + m.group(0) + ' }'

    def at_call(m):
        stats['call_syncs'] += 1
        done[0] += 1
        return '{ ' + store + m.group(0) + ' ' + load + 'vd_ = 0; }'

    body = RET.sub(at_ret, body)
    if call:
        parts = RET_BLOCK.split(body)
        body = ''.join(p if i % 2 else call.sub(at_call, p) for i, p in enumerate(parts))
    if done[0] != ncalls:   # (every call found must have its syncs; anything else: the old code)
        stats['unsupported_functions'] += 1
        stats['call_syncs'] -= done[0]
        return PLAIN + _views(orig)
    stats['functions'] += 1
    stats['registers'] += len(local)
    mask = sum(1 << r for r in local)
    return (f'\n    const unsigned VMASK = {mask:#x}u; u128 vr[32]; unsigned vd_ = 0, *const vdp = &vd_; {load.rstrip()}'
            + body + ('\n    ' + store.rstrip() if store else ''))


COMMENT = re.compile(r'/\*.*?\*/|//[^\n]*', re.S)


def _body_end(t, i):
    """index after the '}' that closes the function body opened just before t[i]; comments and string and character
    literals are skipped"""
    d = 1
    while d:
        ch = t[i]
        if t.startswith('/*', i):
            i = t.index('*/', i + 2) + 2
            continue
        if t.startswith('//', i):
            i = t.index('\n', i)
            continue
        if ch in '"\'':
            j = i + 1
            while t[j] != ch:
                j += 2 if t[j] == '\\' else 1
            i = j + 1
            continue
        d += {'{': 1, '}': -1}.get(ch, 0)
        i += 1
    return i


def rewrite(text, k=None, stats=None):
    """C text of emitted functions with K registers each in locals; other text unchanged."""
    k = LOCALS if k is None else k
    stats = STATS if stats is None else stats
    out, pos = [], 0
    for m in FN.finditer(text):
        if m.start() < pos:
            continue
        i = _body_end(text, m.end())
        out.append(text[pos:m.end()])
        out.append(rewrite_one(text[m.end():i - 1], k, stats) + text[i - 1])
        pos = i
    out.append(text[pos:])
    return ''.join(out)


def apply(lines, plain=False):
    """gen.py: one function's lines (and its fronts / parts) -> the same with V registers in locals; plain: all of them
    in the Cpu (VMASK 0), as a function in a chunk that defines RT_VLOCALS must be when it gets no locals"""
    return rewrite('\n'.join(lines), 0 if plain else None).split('\n') if ON else lines

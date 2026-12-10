"""[UIT 0190] `Cpu *__restrict c` in the lifted functions (TOTK_LIFT_RESTRICT=1; off by default), and a memory
clobber at every loop header whenever it or the register cache is on.

The lifted code reads and writes the game's memory through plain pointers made from guest addresses (cpu.h LD/ST, may_alias
types). Without more information the compiler must assume any of those stores may land in the Cpu structure, so it
writes every guest register back to `c` before each guest store and reads it again after: loops that load and store
guest memory spend most of their time on that traffic. The Cpu structure is never in guest memory (guest.c
guest_cpu_new: host heap, outside the reserved guest range; the game has no pointer to it), which is exactly what
`restrict` on the parameter states: within the function, only pointers based on `c` reach *c. The register cache
(regcache.py, UIT 0078) rests on the same fact.

What else reaches a thread's Cpu, and why it stays correct:
- every lifted call, rt_dispatch / rt_svc / rt_spin_gate / rt_brk / rt_udf, the zstd sites and the native libc front
  take `c` (or `c->x`), so the compiler treats them as reading and writing *c, as before;
- the other calls lifted code makes (rt_ticks, uit_cheat_*, fnprof_hit) do not touch any Cpu;
- host code that reaches the Cpu through the thread's own pointer (guest.c t_cpu: guest_call_args / GCALL, guest_cpu())
  runs inside an HLE function. An HLE stub (`f_<addr>(Cpu *c) { hle_<name>(c); }`) keeps `Cpu *c` and passes `c`
  through an empty asm statement first: should the HLE be inlined into lifted code (ThinLTO), `c` is still handed to
  code the compiler cannot see, with a memory clobber, before the HLE runs, so nothing is kept in registers across it;
- fault handlers (platform/windows.c, watch.c) only read the Cpu (crash reports, the debug watch).

The function's control flow is unchanged (the instrumentation hash of each function stays the same), so a PGO profile
made without it still applies. Applied to the final lines (after regcache.apply and native_libc.front).

Loops that wait on memory another thread writes. The game waits on a flag with a plain load in a loop (a relaxed
std::atomic load is `ldr; cbz` on AArch64; the hardware reads memory again each pass). The C of that loop only
re-read memory because it also stored the loaded value into c->x[n], which "might" have been the flag. Once the
compiler knows that store does not touch guest memory (restrict here; the register cache's locals, UIT 0078, do the
same), the load is loop-invariant and is hoisted: `L: jmp L`, the thread never sees the flag (box test:
tools/tests/test_lift_restrict.py). So with either on, every loop header (a label some later goto jumps back to,
L_dispatch, the function entry) gets an empty asm statement with a memory clobber: guest memory is read again each
pass, as on the Switch, while the registers kept in locals or behind restrict stay in PC registers. The spin waits of
spin_waits_v143.txt (UIT 0077) already call rt_spin_gate on their back-edge, which the compiler cannot see into, so
they were safe; the barrier covers every other loop (waits the search does not recognise, and loops whose only call is
to a lifted function the compiler can see into after ThinLTO). It adds no instruction, and the instrumentation hash
stays the same."""
import os
import re
from collections import Counter

ON = os.environ.get('TOTK_LIFT_RESTRICT', '') == '1'
# [UIT 0192] TOTK_LIFT_RESTRICT_ALL=1: every function definition, as 0190 did (default: only functions with a loop
# barrier or register-cache locals)
ALL = os.environ.get('TOTK_LIFT_RESTRICT_ALL', '') == '1'
STATS = Counter()
# [UIT 0192] 1: the 0190 barrier at every function entry instead of before each tail call (for comparison only)
ENTRY_BARRIER = os.environ.get('TOTK_LIFT_ENTRY_BARRIER', '') == '1'
DEF = re.compile(r'^void (f_[0-9a-f]+(?:_lifted|_any|_r[0-9a-f]+)?)\(Cpu \*c\) \{')   # [UIT 0370, 0371] _any, _r<start>: gen.py split
ESCAPE = '    __asm__ volatile("" : : "r"(c) : "memory");   /* [UIT 0190] restrict.py: c escapes before the HLE */'


BARRIER = '__asm__ volatile("" : : : "memory");'
LABEL = re.compile(r'^(L_[0-9a-f]+:;|L_dispatch:)\s*$')
GOTO = re.compile(r'goto (L_[0-9a-f]+|L_dispatch);')


TAIL = '__attribute__((musttail)) return '
# [UIT 0456] a line that reads or writes a V register (simd_c.py: c->v[n], the VS32 / VSF32 / VQ / VW / VREG views, the fp_ /
# sv_ / sl_ / simd_ helpers)
VREG_USE = re.compile(r'c->v\[|\bV(?:S|SF|Q|W|REG|HI)\d*\(|\b(?:fp|sv|sl|simd)_\w+\(c\b')
SPLIT_MARK = '/* [UIT 0370] fast part of a split function: optimized (tools/build_game.py) */'   # = gen.py's


# [UIT 0527] TOTK_LIFT_LOOP_ADDR=1 (launcher: Performance > Expert tuning > Game code > Lighter loop barriers): a loop whose lines make no call
# gets no memory clobber at its header; each guest address computed inside it (`uint64_t ea = ...;`, the only form the
# lifter writes for a guest load or store other than literal loads from read-only code and the atomics, which the
# compiler never moves out of a loop) goes through an empty volatile asm instead, so the compiler cannot prove the
# address is the same on every pass and loads (and stores) it again each time, as the Switch does. The registers it
# keeps in PC registers or C locals then stay there across the loop instead of being written to the Cpu struct and
# read back on every pass. A loop with any call (a lifted function ThinLTO may inline, whose loads would carry no such
# asm), DC ZVA's memset, inline asm, a return, L_dispatch or a switch keeps the memory clobber at its header, and so
# does a header that any such loop shares. Why every cycle stays covered: each cycle has a backward goto s -> t with
# t <= x <= s for each of its lines x (the first jump back at or below x on the way round from x), so every line of a
# cycle lies in the range of one of its own back edges; that range is either call-free (its addresses are opaque) or
# its header t, which is on the cycle, keeps the clobber. tools/tests/test_lift_restrict.py (spin waits, the edits)
# and tools/tests/test_lift_loop_addr.py (random programs against the clobber-only code) test it.
LOOP_ADDR = os.environ.get('TOTK_LIFT_LOOP_ADDR', '') == '1'
OPAQUE = '__asm__ volatile("" : "+r"(ea));'
EA_DECL = re.compile(r'(\buint64_t ea = [^;{}]*;)')
CALL = re.compile(r'\b([A-Za-z_]\w*)\s*\(')
C_WORDS = {'if', 'else', 'switch', 'case', 'while', 'for', 'do', 'return', 'sizeof', 'goto', 'default', 'break'}


def _safe_names():
    """the runtime headers' inline helpers and macros (regcache.SAFE without the host functions it allows)"""
    try:
        import regcache
    except ImportError:
        return set()
    return set(regcache._safe_names()) - set(getattr(regcache, 'HOST_SAFE', ()))


_SAFE = None


def _call_free(l):
    """True if line l makes no call: only the runtime headers' inline helpers and macros, no asm, return, switch"""
    global _SAFE
    if _SAFE is None:
        _SAFE = _safe_names() - {'memset', 'memcpy', 'memmove'}
    if '__asm__' in l or re.search(r'\breturn\b|\bswitch\b|L_dispatch', l):
        return False
    return all(n in _SAFE or n in C_WORDS for n in CALL.findall(l))


MEM = re.compile(r'\b(LD|ST)(8|16|32|64|128)\(')


def _loop_access(l):
    """[UIT 0527] a line of a call-free loop that computes a guest address: its loads and stores through volatile
    (LDV / STV: the compiler keeps their addressing, but neither moves them out of the loop nor drops them) when they
    are all plain LD / ST of ea, else the address made opaque (the helpers that take ea, e.g. sl_ldm)"""
    if not re.search(r'\bsl_\w+\(', l):
        STATS['loop_addr_volatile'] += len(MEM.findall(l))
        return MEM.sub(lambda m: f'{m.group(1)}V{m.group(2)}(', l)
    STATS['loop_addr_opaque'] += len(EA_DECL.findall(l))
    return EA_DECL.sub(lambda m: m.group(1) + ' ' + OPAQUE, l)


def loop_barriers(lines):
    """[UIT 0190] A memory clobber at every loop header: L_dispatch and each label that a goto at or after it jumps
    to (the lines are in address order). [UIT 0192] and right before each tail call: a cycle of tail calls is the
    only other way the C can loop (the compiler turns a tail call to itself, also one it gets by inlining, into a
    jump back). 0190 put that barrier at each function's entry instead; once a small function is inlined into its
    caller, an entry barrier makes the caller write every register it holds back to the Cpu struct and read it again
    (a call-heavy kernel ran 39% slower: tools/tests/bench_lift.py), while a barrier before a tail call sits where the
    registers are written back anyway."""
    at = {}
    for i, l in enumerate(lines):
        m = LABEL.match(l)
        if m:
            at[m.group(1).rstrip(':;')] = i
    back = {'L_dispatch'} & set(at)
    # [UIT 0370] in the fast part of a split function (gen.py SPLIT_MARK) the dispatch switch's jumps are not loop
    # edges of their own: every cycle through them passes L_dispatch, which has the barrier. (Elsewhere, as before:
    # the switch comes after every label, so each of them got one.)
    split = any(l == SPLIT_MARK for l in lines)
    for i, l in enumerate(lines):
        if split and i and lines[i - 1] == 'L_dispatch:' and l.startswith('    switch (c->pc'):
            continue
        for t in GOTO.findall(l):
            if t in at and at[t] <= i:
                back.add(t)
    keep, opaque = set(back), set()
    if LOOP_ADDR:   # [UIT 0527]
        edges = {}
        for i, l in enumerate(lines):
            for t in GOTO.findall(l):
                if t in at and at[t] <= i and t != 'L_dispatch':
                    edges.setdefault(t, []).append(i)
        free = set()
        for t, srcs in edges.items():
            ok_t = True
            for s in srcs:
                rng = range(at[t] + 1, s + 1)
                if all(_call_free(lines[k]) for k in rng):
                    opaque.update(rng)
                else:
                    ok_t = False
            if ok_t and not split:
                free.add(t)
        keep = back - free
    out = []
    for i, l in enumerate(lines):
        if i in opaque and EA_DECL.search(l):
            l = _loop_access(l)
        if ENTRY_BARRIER and DEF.match(l) and l.rstrip().endswith('{'):
            out.append(l)
            out.append(f'    {BARRIER}   /* [UIT 0190] guest memory is read again in each loop (restrict.py) */')
            STATS['entry_barriers'] += 1
            continue
        if TAIL in l and not ENTRY_BARRIER:
            n = l.count(TAIL)
            l = l.replace(TAIL, BARRIER + ' ' + TAIL)
            STATS['tail_barriers'] += n
        out.append(l)
        m = LABEL.match(l)
        if m and m.group(1).rstrip(':;') in back:
            if m.group(1).rstrip(':;') in keep:
                out.append(f'    {BARRIER}')
                STATS['loop_barriers'] += 1
            else:
                STATS['loop_addr_headers'] += 1   # [UIT 0527] a call-free loop: its addresses are opaque instead
    return out


def apply(lines, hle_stub=False, loops=None):
    """The function's lines with `Cpu *__restrict c` in its definitions; an HLE stub keeps `Cpu *c` and gets the
    escape before the HLE call. loops (default: ON): the loop-header barriers (also wanted with the register cache
    alone)."""
    if loops is None:
        loops = ON
    if hle_stub:
        if ON:
            STATS['hle_stubs'] += 1
            return [lines[0], ESCAPE] + lines[1:]
        return lines
    if loops:
        lines = loop_barriers(lines)
    if not ON:
        return lines
    if not ALL and not any(l.strip() == BARRIER or OPAQUE in l or 'rc_' in l or VREG_USE.search(l) for l in lines):
        # [UIT 0192] only where it pays: a function with a loop or the register cache. In a small straight-line function
        # restrict gains nothing and makes the compiler keep more values in callee-saved registers (a push / pop of
        # up to 7 around the cold FN_ENTER check), which made a call-heavy kernel 6% slower (tools/tests/bench_lift.py)
        # [UIT 0456] and a function that uses the FP / SIMD registers: since the FP slow paths no longer take the Cpu
        # (runtime/simd.h SIMD_COLD_CPU), restrict lets the compiler drop the V register stores each FP result made
        STATS['plain'] += 1
        return lines
    out = []
    for l in lines:
        m = DEF.match(l)
        if m:
            l = f'void {m.group(1)}(Cpu *__restrict c) {{' + l[m.end():]
            STATS['functions'] += 1
        out.append(l)
    return out

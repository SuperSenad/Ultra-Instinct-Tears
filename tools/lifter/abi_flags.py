"""[UIT 0462] Condition flags are not handed across calls (TOTK_LIFT_ABI_FLAGS=1, needs TOTK_LIFT_REGCACHE=1 and
TOTK_LIFT_REGCACHE_FLAGS=1; launcher: Performance > CPU+ > Flags not handed across calls).

The register cache writes the condition flags (NZCV) back to the Cpu struct before every call and every return, so
the code on the other side could read them. The AArch64 calling convention (AAPCS64) says nothing on the other side
may: the flags are not an argument, not a result and not preserved, so a compiled caller sets them again before it
tests them after a call, and a compiled function sets them before its first test. Packing NZCV from the compared
values costs about ten instructions at every return of a function that keeps its flags in a local and at every
call made while a compare is still live in a loop (regcache.flags_pass then has to keep building the packed form).

Before trusting that, this module checks the module's own code (the lifter's C of every instruction, the same text
regcache.py rewrites): from every function entry (and seed alias) and from the instruction after every bl / blr, it
follows the function's branches until the flags are set; a flag read reached first (b.cond, csel, ccmp, adc, mrs
nzcv, ...) breaks the rule there. Then:
  * a function whose entry reads the flags, or hands them on unchanged to a call or a tail call of such a function:
    direct calls to it keep the write-back, and so do all calls through a register (blr: the target is not known);
  * any read after a call (or a hand-on to such a function): every return keeps packing the flags;
so the rule is only used where the code shows it holds. Tail calls (b to another function), jumps through a
register, system calls, traps, host calls and patches keep the write-back as before. Off: nothing changes."""
import os
import re
import sys

ON = os.environ.get('TOTK_LIFT_ABI_FLAGS', '0') == '1'
STATE = {'ready': False, 'call_keep': set(), 'blr_keep': False, 'ret_keep': False, 'lo': 0, 'hi': 0, 'outside_keep': False}
STATS = {'entries': 0, 'calls': 0, 'entry_reads': 0, 'call_reads': 0, 'dropped_call': 0, 'dropped_ret': 0, 'kept': 0}
EXAMPLES = []
SITES = {}   # [UIT 0530] the log only: why the flags are kept (resolve(); summary() prints it)

R_READ = re.compile(r'\bCOND_[A-Z]{2}\(c\)|\bFLAG_[NZCV]\(c\)|\b(?:adc|sbc|adcs|sbcs)(?:32|64)\(c, ')
R_DEF = re.compile(r'\b(?:adds|subs|logic|adcs|sbcs)(?:32|64)\(c, |\bc->nzcv\s*=(?!=)')
R_LHS = re.compile(r'\bc->nzcv\s*=(?!=)')


def classify(ins):
    """'read' (the flags are read, before any write in the same instruction), 'def' (all four are set) or None"""
    k = ins.kind
    if k == 'asm':
        return 'read' if ins.asm is not None and getattr(ins.asm, 'flags', False) else None
    if k == 'bcond':
        t = ins.cond or ''
    elif k in ('op', 'trap'):
        t = ins.code or ''
    else:
        return None
    if R_READ.search(t) or re.search(r'\bc->nzcv\b', R_LHS.sub('', t)):
        return 'read'
    if R_DEF.search(t):
        return 'def'
    return None


KINDS = None   # [UIT 0530] {address: kind} of the flag reads _walk stops at, while facts() runs


def read_kind(ins):
    """[UIT 0530] for the log: the kind of instruction that reads the flags"""
    if ins.kind == 'asm':
        return 'asm (mrs nzcv or similar)'
    if ins.kind == 'bcond':
        return 'b.cond'
    if ins.kind == 'trap':
        return 'trap'
    t = ins.code or ''
    if re.search(r'\b(?:adc|sbc|adcs|sbcs)(?:32|64)\(c, ', t):
        return 'adc/sbc (carry in)'
    if re.search(r'\bc->nzcv\b', R_LHS.sub('', t)):
        return 'reads nzcv (mrs, ccmp)'
    return 'csel/cset/ccmp (condition)'


def _walk(m, start, entry, end, tables):
    """What the flags undefined at start reach before a definition: [('read', at)] for a flag read, ('call', target)
    for a bl / blr (target None) and ('tail', target) for a jump out of the function (target None: through a
    register), where they are handed on."""
    seen, work, out = set(), [start], []
    while work:
        p = work.pop()
        while entry <= p < end and p not in seen:
            seen.add(p)
            ins = m.lift(p)
            c = classify(ins)
            if c == 'read':
                if KINDS is not None:   # [UIT 0530] what kind of read (the log only)
                    KINDS[p] = read_kind(ins)
                return [('read', p)]
            if c == 'def':
                break
            k = ins.kind
            if k == 'bcond':
                if isinstance(ins.target, int):
                    work.append(ins.target)
                p += 4
            elif k == 'b':
                if isinstance(ins.target, int) and entry <= ins.target < end:
                    p = ins.target
                    continue
                out.append(('tail', ins.target if isinstance(ins.target, int) else None))
                break
            elif k == 'br':
                jt = tables.get(p)
                if jt == 'all':
                    if KINDS is not None:
                        KINDS[p] = 'unresolved jump table'
                    return [('read', p)]   # (unresolved: counted as a read, the safe side)
                if jt:
                    work.extend(t for t in jt if isinstance(t, int))
                else:
                    out.append(('tail', None))
                break
            elif k in ('bl', 'blr'):
                out.append(('call', ins.target if k == 'bl' and isinstance(ins.target, int) else None))
                break
            elif k == 'ret':
                break   # (handed back: a read after the call that made it is found there)
            else:
                p += 4
    return out


def facts(m, entries, hle=(), aliases=None):
    """This module's side of the check: where the undefined flags go from every entry and every return from a call
    (only the ones that reach something: a read, a call or a jump out)."""
    global KINDS
    ent, cont = {}, {}
    n_ent = n_cont = 0
    KINDS, info = {}, {'noret': [], 'merge': [], 'callee': {}}
    for a, (end, labels, tables) in sorted(entries.items()):
        if a in hle:
            continue
        # [UIT 0530] the log only: a function with no ret, no jump through a register and no jump out of it (it can
        # only end in a call that does not come back, a trap or a loop; not proven here: the calls it makes)
        kinds = [m.lift(p).kind for p in range(a, end, 4)]
        if 'ret' not in kinds and 'br' not in kinds and not any(
                k == 'b' and not (isinstance(m.lift(a + 4 * i).target, int) and a <= m.lift(a + 4 * i).target < end)
                for i, k in enumerate(kinds)):
            info['noret'].append(a)
        for s in [a] + sorted((aliases or {}).get(a, ())):
            n_ent += 1
            ex = _walk(m, s, a, end, tables)
            if ex:
                ent[s] = ex
        for p in range(a, end, 4):
            if m.lift(p).kind in ('bl', 'blr') and p + 4 < end:
                n_cont += 1
                ex = _walk(m, p + 4, a, end, tables)
                if ex:
                    cont[p + 4] = ex
                    if ex[0][0] == 'read':   # [UIT 0530] the log only
                        t = m.lift(p).target
                        info['callee'][p + 4] = t if m.lift(p).kind == 'bl' and isinstance(t, int) else None
                        if p + 4 in (labels or ()):
                            info['merge'].append(p + 4)
    kinds_, KINDS = KINDS, None
    return {'ent': ent, 'cont': cont, 'n_ent': n_ent, 'n_cont': n_cont, 'lo': m.lo, 'hi': m.hi,
            'kinds': kinds_, 'info': info}


def resolve(own, peers=(), complete=True):
    """own, peers: facts() of this module and of the other modules translated with it. complete=False (a module's facts
    missing): calls out of this module, calls through a register and every return keep the flags."""
    EXAMPLES.clear()
    for k in STATS:
        STATS[k] = 0
    ent, cont = {}, {}
    for f in (own,) + tuple(peers):
        ent.update(f['ent'])
        cont.update(f['cont'])
    STATS['entries'], STATS['calls'] = own['n_ent'], own['n_cont']

    def reaches(ex, readers):
        for k, t in ex:
            if k == 'read' or (t is None and readers) or t in readers:
                return True
        return False
    # an entry that reads them, or hands them on (call / tail call) to code that does: its callers' flags are wanted
    readers = {s for s, ex in ent.items() if any(k == 'read' for k, _ in ex)}
    while True:
        more = {s for s, ex in ent.items() if s not in readers and reaches(ex, readers)}
        if not more:
            break
        readers |= more
    if os.environ.get('TOTK_LIFT_ABI_MUTANT') == '1':   # test only: trust the rule everywhere (must fail on code that breaks it)
        readers, complete = set(), True
    ret_keep = not complete
    for s, ex in sorted(cont.items()):
        if os.environ.get('TOTK_LIFT_ABI_MUTANT') == '1':
            break
        if reaches(ex, readers):
            ret_keep = True
            STATS['call_reads'] += own['lo'] <= s < own['hi']
            if len(EXAMPLES) < 8:
                EXAMPLES.append(f'after the call at {s - 4:#x}: ' + ', '.join(f'{k} {t:#x}' if t else k for k, t in ex))
    STATS['entry_reads'] = sum(own['lo'] <= s < own['hi'] for s in readers)
    for s in sorted(readers)[:max(0, 8 - len(EXAMPLES))]:
        EXAMPLES.append(f'entry {s:#x}: ' + ', '.join(f'{k} {t:#x}' if t else k for k, t in ent[s]))
    _sites(own, ent, cont, readers)   # [UIT 0530]
    STATE.update(ready=True, call_keep=readers, blr_keep=bool(readers) or not complete, ret_keep=ret_keep,
                 lo=own['lo'], hi=own['hi'], outside_keep=not complete, complete=complete)
    return STATE


def _sites(own, ent, cont, readers):
    """[UIT 0530] The log only (changes nothing): which flag reads make every return keep packing the flags.
    Roots: entries and returns from calls of this module whose flags reach a read directly (by kind of read); the rest
    of the readers are entries that hand their flags on to a reader by a known call or tail call, or to a target that
    is not known (blr, br) while any reader exists. A direct read after a call is also counted when the call is to a
    function of this module with no ret, no jump through a register and no jump out of it (a call that may never come
    back; not proven) and when the instruction after the call is also a branch target (code another path jumps to,
    with flags that path set)."""
    SITES.clear()
    lo, hi = own['lo'], own['hi']
    kinds, info = own.get('kinds') or {}, own.get('info') or {}
    noret = set(info.get('noret', ()))
    merge = set(info.get('merge', ()))
    callee = info.get('callee', {})
    c = {'entry_root': 0, 'entry_known': 0, 'entry_unknown': 0, 'cont_read': 0, 'cont_known': 0, 'cont_unknown': 0,
         'cont_read_noret': 0, 'cont_read_merge': 0, 'cont_read_both': 0, 'noret_functions': len(noret)}
    by_kind_e, by_kind_c, ex_e, ex_c = {}, {}, [], []

    def why(ex):
        if ex and ex[0][0] == 'read':
            return 'read'
        if any(k != 'read' and t is not None and t in readers for k, t in ex):
            return 'known'
        return 'unknown'
    for s_, ex in sorted(ent.items()):
        if s_ not in readers or not lo <= s_ < hi:
            continue
        w = why(ex)
        if w == 'read':
            c['entry_root'] += 1
            k = kinds.get(ex[0][1], '?')
            by_kind_e[k] = by_kind_e.get(k, 0) + 1
            if len(ex_e) < 6:
                ex_e.append(f'{s_:#x} ({k} at {ex[0][1]:#x})')
        else:
            c['entry_' + w] += 1
    for s_, ex in sorted(cont.items()):
        if not lo <= s_ < hi:
            continue
        if not any(k == 'read' or (t is None and readers) or t in readers for k, t in ex):
            continue
        w = why(ex)
        if w != 'read':
            c['cont_' + w] += 1
            continue
        c['cont_read'] += 1
        k = kinds.get(ex[0][1], '?')
        by_kind_c[k] = by_kind_c.get(k, 0) + 1
        nr, mg = callee.get(s_) in noret, s_ in merge
        c['cont_read_noret'] += nr
        c['cont_read_merge'] += mg
        c['cont_read_both'] += nr and mg
        if len(ex_c) < 6:
            ex_c.append(f'after the call at {s_ - 4:#x} ({k} at {ex[0][1]:#x}'
                        + (', callee has no return path' if nr else '') + (', also a branch target' if mg else '') + ')')
    SITES.update(c, by_kind_e=by_kind_e, by_kind_c=by_kind_c, ex_e=ex_e, ex_c=ex_c)
    return SITES


def sites_summary(name):
    """[UIT 0530] the log line of _sites (logging only: nothing in the generated code depends on it)"""
    s = SITES
    if not s:
        return f'{name}: flag read sites (0530): not checked'
    kv = lambda d: ', '.join(f'{v} {k}' for k, v in sorted(d.items(), key=lambda kv: -kv[1])) or 'none'
    return (f'{name}: flag read sites (0530, logging only): entries that read the flags: {s["entry_root"]} directly ({kv(s["by_kind_e"])}), '
            f'{s["entry_known"]} by handing them to a known reader, {s["entry_unknown"]} by handing them to an unknown target '
            f'(blr/br); returns from calls whose flags are read (each makes every return pack the flags): {s["cont_read"]} '
            f'directly ({kv(s["by_kind_c"])}; {s["cont_read_noret"]} after a call to one of the {s["noret_functions"]} functions '
            f'with no return path found, {s["cont_read_merge"]} where the next instruction is also a branch target, '
            f'{s["cont_read_both"]} both), {s["cont_known"]} by a call to a known reader, {s["cont_unknown"]} by a call or jump to '
            f'an unknown target | ' + ', '.join(s['ex_e'] + s['ex_c']))


def analyze(m, entries, hle=(), aliases=None):
    """One module on its own (the tests, the benchmark): facts() and resolve()."""
    return resolve(facts(m, entries, hle, aliases))


def exchange(m, entries, hle, aliases, name, outdir):
    """[gen.py] TOTK_LIFT_ABI_PEERS=main,subsdk0,sdk and TOTK_LIFT_ABI_RUN=<token> (tools/gen_game.py, which lifts the
    modules side by side): calls and returns cross modules, so each module writes its facts next to its folder and
    waits for the others' (same token) before it writes any C. A module's facts missing after TOTK_LIFT_ABI_WAIT
    seconds (default 1800): the safe side (resolve complete=False)."""
    import json, time
    own = facts(m, entries, hle, aliases)
    peers = [p for p in os.environ.get('TOTK_LIFT_ABI_PEERS', '').split(',') if p and p != name]
    token = os.environ.get('TOTK_LIFT_ABI_RUN', '')
    if not peers or not token:
        return resolve(own, (), complete=not peers)
    d = os.path.dirname(os.path.abspath(outdir))

    def enc(f):
        return {'token': token, 'lo': f['lo'], 'hi': f['hi'], 'n_ent': f['n_ent'], 'n_cont': f['n_cont'],
                'ent': {f'{k:x}': v for k, v in f['ent'].items()}, 'cont': {f'{k:x}': v for k, v in f['cont'].items()}}

    def dec(j):
        ex = lambda v: [(k, t) for k, t in v]
        return {'lo': j['lo'], 'hi': j['hi'], 'n_ent': j['n_ent'], 'n_cont': j['n_cont'],
                'ent': {int(k, 16): ex(v) for k, v in j['ent'].items()}, 'cont': {int(k, 16): ex(v) for k, v in j['cont'].items()}}
    mine = os.path.join(d, f'abi-flags-{name}.json')
    try:   # [UIT 0496] one writer per file; a part file of its own, swapped in with retries (Windows: Defender, indexer)
        sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
        import fsutil
        tmp = os.path.join(d, f'abi-flags-{name}.json.{os.getpid()}.part')
        with open(tmp, 'w') as f:
            json.dump(enc(own), f)
        try:
            fsutil.replace_retry(tmp, mine)
        finally:
            if os.path.exists(tmp):
                os.remove(tmp)
    except OSError as e:   # only a hand-over to the other modules: never fatal. They read it as it is written, or wait.
        print(f'{name}: WARNING: the flags file could not be swapped in ({e}); writing it in place', file=sys.stderr, flush=True)
        try:
            with open(mine, 'w') as f:
                json.dump(enc(own), f)
        except OSError as e2:
            print(f'{name}: WARNING: the flags file could not be written ({e2}): the other modules take the safe side after '
                  f'{os.environ.get("TOTK_LIFT_ABI_WAIT", "1800")} s', file=sys.stderr, flush=True)
    wait = float(os.environ.get('TOTK_LIFT_ABI_WAIT', '1800'))
    t0, got, seen = time.time(), {}, {}
    while True:
        for p in peers:
            if p in got:
                continue
            path = os.path.join(d, f'abi-flags-{p}.json')
            try:
                # [UIT 0496] an old run's file is read once, not every second (a reader holding it open blocked the
                # writer's replace on Windows); read whole and closed at once
                st_ = os.stat(path)
                key = (st_.st_mtime_ns, st_.st_size)
                if seen.get(p) == key:
                    continue
                seen[p] = key
                with open(path, 'rb') as f:
                    data = f.read()
                j = json.loads(data)
                if j.get('token') == token:
                    got[p] = dec(j)
            except (OSError, ValueError):
                seen.pop(p, None)
        if len(got) == len(peers) or time.time() - t0 > wait:
            break
        time.sleep(1)
    st = resolve(own, list(got.values()), complete=len(got) == len(peers))
    st['peers'] = sorted(got)
    return st


R_BL = re.compile(r'\s*c->x\[30\] = 0x[0-9a-f]+ull; (?:f_([0-9a-f]+)\(c\);|c->pc = 0x([0-9a-f]+)ull; rt_dispatch\(c\);)')
R_BLR = re.compile(r'\s*c->pc = [^;]+; c->x\[30\] = 0x[0-9a-f]+ull; rt_dispatch\(c\);')


def droppable(line):
    """True if the flags write-back before this (old-form) line may be left out: a call or a return the check allows"""
    if not (ON and STATE['ready']):
        return False
    if line == '    return;':
        return not STATE['ret_keep']
    mm = R_BL.fullmatch(line)
    if mm:
        t = int(mm.group(1) or mm.group(2), 16)
        if STATE.get('outside_keep') and not (STATE['lo'] <= t < STATE['hi']):
            return False
        return t not in STATE['call_keep']
    if R_BLR.fullmatch(line):
        return not STATE['blr_keep']
    return False


def summary(name):
    s, st = STATE, STATS
    if not s['ready']:
        return f'{name}: flags across calls: not checked, nothing changed'
    parts = [f'{name}: flags across calls (0462): {st["entries"]} entries and {st["calls"]} returns from calls checked'
             + ('' if s.get('complete', True) else ' (the other modules\' facts are missing: calls out of this module, '
                'calls through a register and returns keep the flags)'),
             f'{st["entry_reads"]} entries read the flags' + (' (calls to them and calls through a register keep them)' if st['entry_reads'] else ''),
             f'{st["call_reads"]} reads after a call' + (' (every return keeps packing them)' if st['call_reads'] else ''),
             f'write-back left out at {st["dropped_call"]} calls and {st["dropped_ret"]} returns, kept at {st["kept"]}']
    return '; '.join(parts) + ('' if not EXAMPLES else ' | ' + ', '.join(EXAMPLES))

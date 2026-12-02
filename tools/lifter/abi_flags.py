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
    ent, cont = {}, {}
    n_ent = n_cont = 0
    for a, (end, labels, tables) in sorted(entries.items()):
        if a in hle:
            continue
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
    return {'ent': ent, 'cont': cont, 'n_ent': n_ent, 'n_cont': n_cont, 'lo': m.lo, 'hi': m.hi}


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
    STATE.update(ready=True, call_keep=readers, blr_keep=bool(readers) or not complete, ret_keep=ret_keep,
                 lo=own['lo'], hi=own['hi'], outside_keep=not complete, complete=complete)
    return STATE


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

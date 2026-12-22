#!/usr/bin/env python3
"""[UIT 0560] Reads a benchmark trace of the CPU profiler (TOTK_PROF_TRACE=1: diag/profile-trace<N>.bin + .txt) and folds it
on a fixed rate, 30 Hz unless given: which functions run at one phase of that beat only.
  python3 tools/prof_trace.py diag/profile-trace1 [--hz 30] [--thread INDEX] [--top 40]
Times are self (the function itself ran) and total (it was anywhere in the call chain), in ms a beat."""
import argparse, collections, struct
import numpy as np

def load(stem):
    b = open(stem + '.bin', 'rb').read()
    assert b[:8] == b'UITTRC1\0', 'not a trace'
    n, nf, depth, lost = struct.unpack_from('<4I', b, 8)
    fr = np.frombuffer(b, '<u4', nf, 24)
    rec = np.dtype([('t', '<u4'), ('th', '<u2'), ('d', 'u1'), ('g', 'u1'), ('pc', '<u8', depth)])
    r = np.frombuffer(b, rec, n, 24 + 4 * nf)
    th, fn, name = {}, {}, {}
    for l in open(stem + '.txt', errors='replace'):
        p = l.rstrip('\n').split(' ', 4 if l[0] == 'T' else 3)
        if p[0] == 'T': th[int(p[1])] = (int(p[2]), int(p[3]), p[4] if len(p) > 4 else '')
        elif p[0] == 'P': fn[int(p[1], 16)] = int(p[2], 16); name[int(p[2], 16)] = p[3]
    return fr, r, th, fn, name, lost

def main():
    a = argparse.ArgumentParser(); a.add_argument('stem'); a.add_argument('--hz', type=float, default=30.0)
    a.add_argument('--thread', type=int); a.add_argument('--top', type=int, default=40); o = a.parse_args()
    fr, r, th, fn, name, lost = load(o.stem)
    t = r['t'] / 1e6
    f = fr[fr > 0] / 1e6; dt = np.diff(f) * 1e3; mid = (f[1:] + f[:-1]) / 2
    print(f'{len(r)} samples ({lost} lost), {len(f)} frames, {1000 / dt.mean():.1f} FPS')
    best = max(((abs(np.sum((dt - dt.mean()) * np.exp(-2j * np.pi * h * mid))), h) for h in np.arange(o.hz - .1, o.hz + .1, .001)))
    hz = best[1]; B = 16; span = t.max() - t.min(); beats = span * hz
    passes = len(np.unique(r['t'])); ms = span * 1e3 / passes          # what one sample stands for
    print(f'beat {hz:.3f} Hz, frame time follows it by {2 * best[0] / len(dt):.2f} ms; {passes / span:.0f} passes a second')
    ph = ((t * hz) % 1 * B).astype(int); fph = ((mid * hz) % 1 * B).astype(int)
    print('phase            ' + ' '.join(f'{i:5d}' for i in range(B)))
    print('frame ms         ' + ' '.join(f'{dt[fph == i].mean() if (fph == i).any() else 0:5.1f}' for i in range(B)))
    print('\nbusy share of each thread by phase (%):')
    per = passes / B
    for k in sorted(th, key=lambda k: -(r['th'] == k).sum()):
        m = r['th'] == k
        if m.sum() * ms < span * 10: continue                             # under 1% busy
        c = np.bincount(ph[m], minlength=B) / per * 100
        print(f'{k:3d}{"g" if th[k][1] else " "} {th[k][2][:12]:12s} ' + ' '.join(f'{x:5.1f}' for x in c))
    sel = np.ones(len(r), bool) if o.thread is None else r['th'] == o.thread
    selfc, tot = collections.defaultdict(lambda: np.zeros(B)), collections.defaultdict(lambda: np.zeros(B))
    for p, d, pcs in zip(ph[sel], r['d'][sel], r['pc'][sel]):
        fs = [fn.get(int(x), int(x)) for x in pcs[:d]]
        selfc[fs[0]][p] += 1
        for x in set(fs): tot[x][p] += 1
    for title, c in (('total', tot), ('self', selfc)):
        print(f'\n{title}: by how unevenly it runs (ms a beat above its quietest quarter)')
        rows = []
        for x, v in c.items():
            lo = np.sort(v)[:B // 4].mean() * B
            rows.append(((v.sum() - lo) * ms / beats, v.sum() * ms / beats, v / max(v.max(), 1) * 9, x))
        rows.sort(key=lambda q: -q[0])
        for e, s, v, x in rows[:o.top]:
            print(f'{e:7.3f} of {s:7.3f}  {"".join(str(int(q)) for q in v)}  {name.get(x, hex(x))[:110]}')
if __name__ == '__main__': main()

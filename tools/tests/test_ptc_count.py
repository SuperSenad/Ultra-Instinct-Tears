#!/usr/bin/env python3
"""[UIT 0522] The pool lookup statistics (backend_vk.c ptc_count) count per thread and add to the shared totals in
batches (src/gfx/vkb_bcnt.h, tools/tests/test_bcnt.c), with no locked add left on the lookup path; every chunk's end
(mt_record) flushes the recording thread's counts.
    python3 tools/tests/test_ptc_count.py"""
import pathlib, re, sys

root = pathlib.Path(__file__).resolve().parents[2]
src = (root / 'src/gfx/backend_vk.c').read_text()
fails = []
def check(cond, what):
    print(('ok   ' if cond else 'FAIL ') + what)
    if not cond: fails.append(what)

body = lambda start: (lambda s: s[:s.index('\n}\n')])(src[src.index(start):])
pc = body('static void ptc_count(int hit) {')
check('vkb_bcnt_add(&t_ptc_hits, ptc_total(1));' in pc and 'vkb_bcnt_add(&t_ptc_misses, ptc_total(0));' in pc, 'ptc_count adds to per-thread batches')
check('__atomic' not in pc, 'no atomic add per lookup in ptc_count')
check('static __thread vkb_bcnt_local t_ptc_hits, t_ptc_misses;' in src, 'the batches are per thread')
mr = body('static void mt_record(mt_chunk *c) {')
check('ptc_flush();' in mr and mr.index('ptc_flush();') > mr.index('vk.vkEndCommandBuffer(c->cb);'), 'each chunk flushes its thread\'s counts at its end')
for fn in ('void vkb_pool_use(uint64_t addr, uint64_t len, int write) {', 'int vkb_pool_addr(uint64_t addr, uint64_t len, VkBuffer *buf, VkDeviceSize *off) {'):
    b = body(fn)
    check('__atomic_fetch_add' not in b, fn.split('(')[0] + ': no locked add on the lookup path')
check('__atomic_fetch_add(hit ? &g_ptc_n' not in src, 'the old per-lookup atomic add is gone')
print('all ok' if not fails else f'{len(fails)} failure(s)')
sys.exit(1 if fails else 0)

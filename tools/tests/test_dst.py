#!/usr/bin/env python3
"""[UIT 0523] Descriptor sub-timers (vkb.h DST_*): the functions in src/gfx/backend_vk.c, compiled with a fake clock,
time every 16th vkb_dst_begin of a thread (the per-frame line scales by calls / timed), and 'writing new ones'
(DST_WRITE in vkb_draw.c resolve_set) excludes the driver's part (DST_GET from vkb_desc.c). Broken variants must
fail: DST_WRITE without the subtraction, and timing every call. Source checks: the hooks are where the line says."""
import os, re, subprocess, sys, tempfile
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
def src(p): return open(os.path.join(ROOT, p), encoding="utf-8").read()
fails = []
def check(ok, msg):
    if not ok: fails.append(msg); print("FAIL", msg)

be, draw, desc, hdr = src("src/gfx/backend_vk.c"), src("src/gfx/vkb_draw.c"), src("src/gfx/vkb_desc.c"), src("src/gfx/vkb.h")
m = re.search(r"static vkb_cnt g_dst_ticks\[DST_N\].*?\nuint64_t vkb_dst_get_take\(void\) \{[^\n]*\n", be, re.S)
check(m is not None, "backend_vk.c: the vkb_dst_* block")
enum = re.search(r"enum \{ DST_HASH, DST_WRITE, DST_GET, DST_BIND, DST_N \};", hdr)
check(enum is not None, "vkb.h: the DST_* enum")
w = re.search(r"if \(tw\) \{ uint64_t g = vkb_dst_get_take\(\); vkb_dst_add\(DST_WRITE, tw \+ g\); \}", draw)
check(w is not None, "vkb_draw.c: DST_WRITE adds the time since tw less the driver's part")

HARNESS = r'''
#include <stdint.h>
#include <stdio.h>
#define VKB_MAXREC 8
typedef struct { uint64_t v; char pad[56]; } vkb_cnt[VKB_MAXREC];
static int vkb_worker(void) { return 0; }
static void vkb_cnt_add(vkb_cnt c, uint64_t n) { c[vkb_worker()].v += n; }
static uint64_t vkb_cnt_sum(const vkb_cnt c) { uint64_t s = 0; for (int i = 0; i < VKB_MAXREC; i++) s += c[i].v; return s; }
static uint64_t g_clock = 1000;   // (a tick of 0 means "not timed")
static uint64_t vkb_ubt_tick(void) { return g_clock; }
@@ENUM@@
@@BLOCK@@
// resolve_set's write as vkb_draw.c has it: 10 ticks in vkb_db_set, 3 of them the driver's (vkGetDescriptorEXT)
static void one(void) {
    uint64_t ts = vkb_dst_begin() ? vkb_ubt_tick() : 0;
    g_clock += 2;   // hash + lookup
    uint64_t tw = 0;
    if (ts) { vkb_dst_add(DST_HASH, ts); tw = vkb_ubt_tick(); }
    g_clock += 4;
    uint64_t tg = vkb_dst_on() ? vkb_ubt_tick() : 0; g_clock += 3; if (tg) vkb_dst_add(DST_GET, tg);
    g_clock += 3;
    @@WRITE@@
}
int main(void) {
    for (int i = 0; i < 1600; i++) one();
    uint64_t c = vkb_cnt_sum(g_dst_calls), n = vkb_cnt_sum(g_dst_timed);
    printf("%llu %llu %llu %llu %llu\n", (unsigned long long)c, (unsigned long long)n, (unsigned long long)vkb_cnt_sum(g_dst_ticks[DST_HASH]),
           (unsigned long long)vkb_cnt_sum(g_dst_ticks[DST_WRITE]), (unsigned long long)vkb_cnt_sum(g_dst_ticks[DST_GET]));
    return 0;
}
'''
def run(block, write):
    code = HARNESS.replace("@@ENUM@@", enum.group(0)).replace("@@BLOCK@@", block.replace("static __thread", "static")).replace("@@WRITE@@", write)
    with tempfile.TemporaryDirectory() as d:
        c, exe = os.path.join(d, "t.c"), os.path.join(d, "t")
        open(c, "w").write(code)
        r = subprocess.run(["cc", "-O1", "-Wall", "-o", exe, c], capture_output=True, text=True)
        if r.returncode: print(r.stderr); return None
        return [int(x) for x in subprocess.run([exe], capture_output=True, text=True).stdout.split()]
def good(v):   # 1600 calls, 100 timed; per timed call hash 2, write 10 - 3 = 7, driver 3
    return v == [1600, 100, 200, 700, 300]
if m and enum and w:
    real = run(m.group(0), w.group(0))
    check(real is not None and good(real), "the real functions: calls %s" % real)
    nosub = run(m.group(0), "if (tw) { vkb_dst_add(DST_WRITE, tw); }")
    check(nosub is not None and not good(nosub), "the variant without the subtraction was not caught")
    every = run(m.group(0).replace("!(t_dst_seq++ & 15)", "1"), w.group(0))
    check(every is not None and not good(every), "the time-every-call variant was not caught")
# the hooks
rs = draw[draw.index("static VkDescriptorSet resolve_set("):draw.index("static void bind_set_(VkCommandBuffer cb, VkDescriptorSet set, int compute);")]
check(rs.count("vkb_dst_begin()") == 1 and rs.index("vkb_dst_begin()") < rs.index("dh_add("), "resolve_set: one vkb_dst_begin, before the hash")
check(rs.count("return ") == rs.count("if (ts) vkb_dst_add(DST_HASH, ts);") + 2, "resolve_set: every early return adds DST_HASH")
check("if (tg) vkb_dst_add(DST_GET, tg);" in rs and rs.index("vkUpdateDescriptorSets") < rs.index("if (tg) vkb_dst_add(DST_GET, tg);"),
      "resolve_set: set allocation + update timed as the driver")
check(re.search(r"uint64_t tg = vkb_dst_on\(\) \? vkb_ubt_tick\(\) : 0;[^\n]*\n\s*vk\.vkGetDescriptorEXT\([^\n]*\n\s*if \(tg\) vkb_dst_add\(DST_GET, tg\);", desc),
      "vkb_desc.c: vkGetDescriptorEXT timed as DST_GET")
check(re.search(r"static void bind_set\(VkCommandBuffer cb, VkDescriptorSet set, int compute\) \{[^\n]*\n\s*uint64_t t0 = vkb_dst_on\(\)[^\n]*\n\s*bind_set_\(cb, set, compute\);\n\s*if \(t0\) vkb_dst_add\(DST_BIND, t0\);", draw),
      "vkb_draw.c: bind_set timed as DST_BIND")
check("per frame: [UIT 0523] descriptors of draws and dispatches" in be, "backend_vk.c: the per-frame line")
print("FAILURES" if fails else "ok")
sys.exit(1 if fails else 0)

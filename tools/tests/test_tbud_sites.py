#!/usr/bin/env python3
"""[UIT 0526] The thread budget and the emulation layers at their sites:
  * the threads registered for their cycle counts: the translation thread (x_thread), each recording thread (mt_thread),
    the game's main thread (once, from its submit / CallCommands, while TOTK_CRITPATH is on);
  * the frame interval taken at each present before the 300-frame report (its last frame goes into that report), the
    report's [UIT 0526] lines written from uit_cp_report;
  * the cumulative counters: the frame thread's fence / drain / acquire waits and the translation thread's kinds never
    set back to 0 (uit_crit.h), each recording thread's waits for chunks timed around its condition wait only;
  * the layers: presync (both returns), draw-path syncs (the exclusive lock path), write-watch scans, the copy back,
    CallCommands and CopyCommands, the virtual pool gather; the main thread's waits read under G;
  * the launcher's TOTK_CRITPATH entry mentions the new lines; ASCII.
Broken variants must fail: the present after the report, presync's early return not counted, the idle timing missing
from the condition wait."""
import os, re, sys
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
rd = lambda p: open(os.path.join(ROOT, p), encoding="utf-8", errors="replace").read()
NV, BK, PR, CR, TH, TX, INI = (rd(p) for p in ("src/gfx/nvn/hle_nvn.c", "src/gfx/backend_vk.c", "src/gfx/uit_prof.c", "src/gfx/uit_crit.h",
                                               "src/host/threads.c", "src/gfx/vkb_tex.c", "launcher/settings.ini"))
def body(src, head, end="\n}\n"):
    i = src.index(head); return src[i:src.index(end, i)]

def check_nv(nv):
    e = []
    if "uit_tb_register(TB_X);" not in body(nv, "static void *x_thread(void *unused) {"): e.append("translation thread registered")
    pr = body(nv, "    if (uit_cp_on()) {   // [UIT 0232] TOTK_CRITPATH: the [critical path] lines every 300 presents", "\n    }\n")
    a, b = pr.find("uit_tb_present(now);"), pr.find("uit_cp_report(")
    if not (0 <= a < b): e.append("the frame interval taken before the report")
    for f in ("NVN(nvnCommandBufferCallCommands,", "NVN(nvnCommandBufferCopyCommands,"):
        bb = body(nv, f)
        if not re.search(r"uint64_t lt = uit_lay_t0\(\);.*\n\s*for \(int i = 0; i < n; i\+\+\) inline_recording\(c, h\[i\]\);\n\s*uit_lay_add\(LAY_CALLCMD, lt\);", bb):
            e.append("%s timed" % f)
    if "if (uit_cp_on()) tb_main_note();" not in nv: e.append("main thread registered from its submits")
    return e
def check_bk(bk):
    e = []
    mt = body(bk, "static void *mt_thread(void *arg) {")
    if "uit_tb_register(TB_REC0 + t_worker);" not in mt: e.append("recording threads registered")
    if not re.search(r"uint64_t i0 = runtime_now_ns\(\);\n\s*while \(g_mt_next >= g_mt_avail && g_ps_wake == ps_seen\) pthread_cond_wait\(&g_mt_cv, &g_mt_mu\);\n\s*if \(t_worker > 0 && t_worker < VKB_MAXREC\) atomic_fetch_add_explicit\(&g_rec_idle_ns\[t_worker\], runtime_now_ns\(\) - i0", mt):
        e.append("idle timed around the condition wait only")
    ps = body(bk, "static void shadow_presync(void) {")
    if ps.count("uit_lay_add(LAY_PRESYNC, lt);") != 2: e.append("presync: both ends counted")
    if "uit_lay_add(LAY_LATESYNC, lt);" not in bk: e.append("draw-path syncs counted")
    if "uit_lay_add_ns(LAY_WWSCAN, d);" not in bk or "uit_lay_add_ns(LAY_WB, runtime_now_ns() - sw_w0);" not in bk: e.append("scans, copy back counted")
    return e
fails = []
def check(ok, msg):
    if not ok: fails.append(msg); print("FAIL", msg)
for x in check_nv(NV) + check_bk(BK): check(False, x)
check("if (c == CPT_FRAME) atomic_fetch_add_explicit(&uit_cp_tot[k], ns, memory_order_relaxed);" in CR, "frame thread totals")
check("atomic_fetch_add_explicit(&uit_cx_tot[k], v, memory_order_relaxed);" in CR, "translation thread totals")
check("uit_tb_report(nf);   // [UIT 0526]" in body(PR, "void uit_cp_report("), "report lines")
mw = body(TH, "int runtime_main_waits(uint64_t w[4]) {")
check("g_lock();" in mw and "g_unlock();" in mw and mw.index("g_lock();") < mw.index("x->tw[i]") < mw.index("g_unlock();"), "main thread's waits under G")
check("if (t_us.ns[US_GATHER]) uit_lay_add_ns(LAY_VPOOL, t_us.ns[US_GATHER]);" in TX, "virtual pool gather counted")
ent = INI[INI.index("[TOTK_CRITPATH]"):]; ent = ent[:ent.index("\n\n")]
check("[UIT 0526]" in ent and "emulation" in ent, "launcher entry describes the new lines")
for name, t in (("uit_tbud.h", rd("src/gfx/uit_tbud.h")), ("entry", ent)):
    check(all(ord(c) < 128 for c in t), name + " ASCII")
for name, t in (("hle_nvn.c", NV), ("backend_vk.c", BK), ("uit_prof.c", PR), ("threads.c", TH), ("vkb_tex.c", TX)):
    for ln in t.split("\n"):
        if "0526" in ln: check(all(ord(c) < 128 for c in ln), "%s ASCII: %s" % (name, ln[:60]))
# broken variants
pr_old = "void uit_tb_present(uint64_t now); uit_tb_present(now);   // [UIT 0526] the frame interval just ended (before the report: its last frame)\n"
nv2 = NV.replace(pr_old, "")
nv2 = nv2.replace("cp_t0 = now; cp_n = 0; }\n", "cp_t0 = now; cp_n = 0; }\n        " + pr_old, 1)
check(check_nv(nv2), "variant: present after the report")
check(check_bk(BK.replace("if (g_presync_sub == sub) { vkb_rw_write_end(&g_pool_mu); uit_lay_add(LAY_PRESYNC, lt); return; }",
                          "if (g_presync_sub == sub) { vkb_rw_write_end(&g_pool_mu); return; }")), "variant: early return not counted")
check(check_bk(BK.replace("uint64_t i0 = runtime_now_ns();\n            while", "while")), "variant: idle not timed there")
print("FAILURES" if fails else "ok")
sys.exit(1 if fails else 0)

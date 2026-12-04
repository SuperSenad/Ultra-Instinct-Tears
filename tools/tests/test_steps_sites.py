#!/usr/bin/env python3
"""[UIT 0524] Step timers at their sites (development measurement, src/gfx/backend_vk.c and vkb_tex.c):
  * shadow_writeback: every step is marked, in the order the work runs (free old snapshot, sort and merge, snapshot,
    verify gather, host memory, copy commands), timing starts after the pools lock is taken, and the long-hold line
    is written only after the lock is released (a log under the lock would lengthen the hold it measures);
  * first uploads: timing starts before the upload lock, every step of the non-ASTC path is marked, and the
    "[UIT 0524] first upload ... split" line follows the [UIT 0523] first-upload line under the same condition
    (the 0523 line itself unchanged);
  * image creation: create() wraps create_in with the steps, both PK_CREATE sites still time create(), and the
    queries, vkCreateImage and memory are each marked right after the call;
  * every [UIT 0524] log format is ASCII and, filled with sample values, matches the pattern a log reader uses.
Broken variants must fail: a missing mark, a mark out of order, the long-hold log moved under the lock, the split
line printed for every upload, the create mark before vkCreateImage."""
import os, re, sys
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BK = open(os.path.join(ROOT, "src/gfx/backend_vk.c"), encoding="utf-8").read()
TX = open(os.path.join(ROOT, "src/gfx/vkb_tex.c"), encoding="utf-8").read()

def body(src, head, end):
    i = src.index(head)
    return src[i:src.index(end, i)]

def check_wb(src):
    errs = []
    b = body(src, "static void shadow_writeback(VkCommandBuffer cb) {", "\n}\n")
    order = ["SW_FREE", "SW_MERGE", "SW_SNAP", "SW_VERIFY", "SW_HOST", "SW_COPY", "SW_END"]
    at = [b.find("vkb_steps_mark(&S, %s," % k) for k in order]
    if min(at) < 0: errs.append("shadow_writeback: a step is not marked")
    elif at != sorted(at): errs.append("shadow_writeback: steps out of order")
    lock, begin = b.find("vkb_rw_write(&g_pool_mu, LK_POOLS);"), b.find("vkb_steps_begin(&S,")
    if not (0 <= lock < begin): errs.append("shadow_writeback: timing does not start after the lock")
    for k, call in [("SW_SNAP", "m3_snapshot(g_wb_ranges, g_wb_nranges);"), ("SW_VERIFY", "vf_gather(&total);"),
                    ("SW_HOST", "wbst_get(vkb_slot(), total, &st);")]:
        c, m = b.find(call), b.find("vkb_steps_mark(&S, %s," % k)
        if not (0 <= c < m): errs.append("shadow_writeback: %s not marked after %s" % (k, call))
    if not (0 <= b.find("vkb_steps_mark(&S, SW_END,") < b.find("vkb_rw_write_end(&g_pool_mu);")):
        errs.append("shadow_writeback: the last mark is not before the release")
    rel, log = b.find("vkb_rw_write_end(&g_pool_mu);"), b.find('VLOG("[UIT 0524] pools lock in shadow_writeback')
    if not (0 <= rel < log): errs.append("shadow_writeback: the long-hold line is not after the release")
    if b.count("vkb_rw_write_end(&g_pool_mu);") != 1: errs.append("shadow_writeback: one release")
    if "lim && held >= lim" not in b[rel:]: errs.append("shadow_writeback: the line is not limited to long holds")
    return errs

def check_up(src):
    errs = []
    tu = body(src, "int vkb_tex_upload(VkCommandBuffer cb, vkb_image *im) {", "int vkb_tex_upload_full(")
    if not (0 <= tu.find("vkb_steps_begin(&t_us, t0);") < tu.find("pthread_mutex_lock(&g_up_mu);\n        us_mark(US_LOCK);")):
        errs.append("upload: timing does not start before the upload lock")
    l23 = tu.find('VLOG("[UIT 0523] first upload of texture %llu not streamed')
    l24 = tu.find('VLOG("[UIT 0524] first upload of texture %llu split')
    cond = tu.find("if (t_fu_class != FU_STREAMED && L.size >= (4u << 20)")
    close = tu.find("\n        }\n", l23)
    if not (0 <= cond < l23 < l24 < close): errs.append("upload: the split line does not follow the 0523 line in its block")
    up = body(src, "static int tex_upload(VkCommandBuffer cb, vkb_image *im) {", "\n}\n")
    for k in ["US_CHECK", "US_GATHER", "US_ALLOC", "US_DESW", "US_CONV", "US_CMD", "US_ASTC", "US_FREE"]:
        if "us_mark(%s);" % k not in up: errs.append("upload: %s not marked" % k)
    g, m = up.find("totk_vpool_gather((uintptr_t)im->storage, L.size, gathered);"), up.find("us_mark(US_GATHER);")
    if not (0 <= g < m): errs.append("upload: the gather not marked after it")
    d, m = up.find("int bad = nvn_deswizzle(d, level, layer, src, rows, pitch);"), up.find("us_mark(US_DESW);")
    if not (0 <= d < m) or up.find("us_mark(US_ALLOC);") > d: errs.append("upload: deswizzle and upload memory not split")
    return errs

def check_ic(src):
    errs = []
    if src.count("ok = create(&e->im, t);\n            vkb_step_add(PK_CREATE, t0);") != 1 or \
       src.count("int ok = create(&pre->im, t);\n        vkb_step_add(PK_CREATE, t0);") != 1:
        errs.append("create: the PK_CREATE sites changed")
    cr = body(src, "static int create(vkb_image *im, const tex_t *t) {", "\n}\n")
    if "create_in(im, t, &S)" not in cr or "ic_done(&S, t, im, ok)" not in cr: errs.append("create: not wrapped")
    ci = body(src, "static int create_in(vkb_image *im, const tex_t *t, vkb_steps *S) {", "\n}\n")
    for call, mark in [("vk.vkGetPhysicalDeviceFormatProperties(", "vkb_steps_mark(S, IC_QUERY,"),
                       ("VkResult r = vk.vkCreateImage(", "vkb_steps_mark(S, IC_CREATE,"),
                       ("int memok = vkb_mem_image(", "vkb_steps_mark(S, memok && im->alloc ? IC_MEM_SHARED : IC_MEM_OWN,")]:
        c = ci.find(call)
        nxt = ci[ci.index("\n", c) + 1:].lstrip(" ") if c >= 0 else ""
        if c < 0 or not nxt.startswith(mark):   # the next line
            errs.append("create: %s not marked right after %s" % (mark, call))
    q = ci.find("vk.vkGetPhysicalDeviceImageFormatProperties(")
    if q < 0 or ci.find("vkb_steps_mark(S, IC_QUERY,", q) < 0: errs.append("create: the image format query not marked")
    return errs

fails = []
def check(ok, msg):
    if not ok: fails.append(msg); print("FAIL", msg)
for e in check_wb(BK) + check_up(TX) + check_ic(TX): check(False, e)

# broken variants
check(check_wb(BK.replace("    vkb_steps_mark(&S, SW_SNAP, runtime_now_ns());\n", "", 1)), "variant: a missing shadow_writeback mark")
sw = body(BK, "static void shadow_writeback(VkCommandBuffer cb) {", "\n}\n")
swapped = sw.replace("vkb_steps_mark(&S, SW_MERGE,", "@@").replace("vkb_steps_mark(&S, SW_SNAP,", "vkb_steps_mark(&S, SW_MERGE,").replace("@@", "vkb_steps_mark(&S, SW_SNAP,")
check(check_wb(BK.replace(sw, swapped)), "variant: shadow_writeback marks out of order")
moved = sw.replace("    vkb_rw_write_end(&g_pool_mu);\n", "", 1).replace("             (g_sh_out_bytes - sw_out0) / 1048576.0, host, cpu);\n    }\n",
                                                                     "             (g_sh_out_bytes - sw_out0) / 1048576.0, host, cpu);\n    }\n    vkb_rw_write_end(&g_pool_mu);\n", 1)
check(moved != sw and check_wb(BK.replace(sw, moved)), "variant: the long-hold log under the lock")
tu = body(TX, "int vkb_tex_upload(VkCommandBuffer cb, vkb_image *im) {", "int vkb_tex_upload_full(")
i = tu.index("            char steps[512];\n            vkb_steps_fmt(&t_us,"); j = tu.index("(unsigned long long)vkb_frame());\n", i) + len("(unsigned long long)vkb_frame());\n")
every = tu[:i] + tu[j:].replace("    t_fu_class = -1;", tu[i:j] + "    t_fu_class = -1;", 1)
check(check_up(TX.replace(tu, every)), "variant: the split line printed for every upload")
check(check_up(TX.replace("    us_mark(US_GATHER);\n", "", 1)), "variant: the gather not marked")
ci = body(TX, "static int create_in(vkb_image *im, const tex_t *t, vkb_steps *S) {", "\n}\n")
early = ci.replace("    VkResult r = vk.vkCreateImage(vkc.device, &ci, NULL, &im->img);\n    vkb_steps_mark(S, IC_CREATE, runtime_now_ns());\n",
                   "    vkb_steps_mark(S, IC_CREATE, runtime_now_ns());\n    VkResult r = vk.vkCreateImage(vkc.device, &ci, NULL, &im->img);\n")
check(early != ci and check_ic(TX.replace(ci, early)), "variant: the create mark before vkCreateImage")

# formats: ASCII, and filled with samples they match the readers' patterns
def fmts(src):
    out = []
    for m in re.finditer(r'(?:VLOG\(|snprintf\(last, sizeof last, )((?:"(?:[^"\\]|\\.)*"\s*)+)', src):
        f = "".join(re.findall(r'"((?:[^"\\]|\\.)*)"', m.group(1)))
        if "[UIT 0524]" in f: out.append(f)
    return out
F = fmts(BK) + fmts(TX)
check(len(F) == 6, "six [UIT 0524] lines (found %d)" % len(F))
for f in F: check(all(32 <= ord(c) < 127 for c in f), "ASCII: %s" % f[:60])
for path in ("src/gfx/vkb_steps.h", "src/gfx/backend_vk.c", "src/gfx/vkb_tex.c"):
    t = open(os.path.join(ROOT, path), encoding="utf-8").read()
    for ln, line in enumerate(t.split("\n"), 1):
        if "0524" in line or "us_name" in line or "ic_name" in line or "sw_name" in line:
            check(all(ord(c) < 128 for c in line), "%s:%d ASCII" % (path, ln))
STEPS = r"[A-Za-z0-9 ()_]+? \d+\.\d\d ms(?:; [A-Za-z0-9 ()_]+? \d+\.\d\d ms)*"
PAT = {
    "pools lock in shadow_writeback": r"^\[UIT 0524\] pools lock in shadow_writeback: held (\d+\.\d\d) ms \(waited \d+\.\d\d ms to take it\) by thread \d+, present (\d+), \d+\.\d\d s; (%s); ranges \d+ -> \d+, verify ranges \d+, snapshot \d+\.\d MiB, copied \d+\.\d MiB, host memory (grew \d+\.\d -> \d+\.\d MiB|no growth, \d+\.\d MiB) for \d+\.\d MiB; thread on CPU about (\d+%%|unknown) of the hold$" % STEPS,
    "copy back at submission end": r"^per frame: \[UIT 0524\] copy back at submission end \(shadow_writeback, pools lock held\): \d+\.\d\d calls, \d+\.\d{3} ms; (%s); longest hold \d+\.\d\d ms; host memory grew \d+ times$" % STEPS,
    "first upload of texture": r"^\[UIT 0524\] first upload of texture (\d+) split: (\d+\.\d\d) ms: (%s|nothing timed); deswizzle wrote into (upload memory|host rows \(TOTK_TEX_HOSTROWS\)); present (\d+)$" % STEPS,
    "new images in present": r"^\[UIT 0524\] new images in present (\d+): \d+, (\d+\.\d\d) ms: (%s); memory: \d+ in shared blocks, \d+ of their own$" % STEPS,
    "new image for texture": r"^\[UIT 0524\] new image for texture \d+: (\d+\.\d\d) ms: (%s); format 0x[0-9a-f]+ target \d+ \d+x\d+x\d+, \d+ levels, (failed|in a shared block|memory of its own); present (\d+), \d+\.\d\d s$" % STEPS,
    "per frame: [UIT 0524] new images": r"^per frame: \[UIT 0524\] new images \d+\.\d\d, \d+\.\d{3} ms: (%s); memory \d+\.\d\d in shared blocks, \d+\.\d\d of their own; the slowest since the last line \d+\.\d\d ms \(present \d+\)$" % STEPS,
}
SAMPLE = {"%s": None, "%d": 3, "%u": 7, "%llu": 69450, "%.2f": 12.34, "%.3f": 1.234, "%.1f": 64.0, "%#x": 0x25, "%.0f%%": None}
steps_sample = "sort and merge 1.20 ms; snapshot (TOTK_VK_WB_MERGE3) 50.00 ms; copy commands 0.30 ms"
def fill(f, strs):
    k = iter(strs); out = ""; i = 0
    for m in re.finditer(r"%(?:%|[#.0-9]*(?:llu|lu|[dufxsp]))", f):
        out += f[i:m.start()]; t = m.group(0); i = m.end()
        if t == "%%": out += "%"
        elif t == "%s": out += next(k)
        elif t == "%#x": out += "0x25"
        elif t.endswith("f"): out += ("%" + t[1:]) % 12.34
        else: out += str(7)
    return out + f[i:]
STR = {
    "pools lock in shadow_writeback": [steps_sample, "grew 1.0 -> 64.0 MiB for 40.1 MiB", "97%"],
    "copy back at submission end": [steps_sample],
    "first upload of texture": [steps_sample, "upload memory"],
    "new images in present": [steps_sample],
    "new image for texture": [steps_sample, "in a shared block"],
    "per frame: [UIT 0524] new images": [steps_sample],
}
for f in F:
    key = next((k for k in PAT if k in f), None)
    check(key is not None, "a pattern for: %s" % f[:60])
    if key:
        line = fill(f, STR[key]).replace('\\"', '"')
        check(re.match(PAT[key], line) is not None, "pattern %r matches %s" % (key, line))
print("FAILURES" if fails else "ok")
sys.exit(1 if fails else 0)

#!/usr/bin/env python3
"""[UIT 0523] First uploads by path (src/gfx/vkb_tex.c): vkb_fu_class, compiled on its own, maps every case (a texture
in a virtual pool is counted there whatever its format; ASTC streamed / whole; everything else not ASTC); broken
variant must fail (ASTC tested before the virtual pool). Source checks: stream_block is the only streaming
eligibility test (astc_upload's condition is it, the old inline condition is gone, its conditions are the old ones),
and the per-upload state (t_fu_class) is set only for a first upload and reset after every vkb_tex_upload."""
import os, re, subprocess, sys, tempfile
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
s = open(os.path.join(ROOT, "src/gfx/vkb_tex.c"), encoding="utf-8").read()
fails = []
def check(ok, msg):
    if not ok: fails.append(msg); print("FAIL", msg)

enum = re.search(r"enum \{ FU_STREAMED, FU_ASTC_WHOLE, FU_VPOOL, FU_OTHER, FU_N \};", s)
fn = re.search(r"int vkb_fu_class\(int astc, int gathered, int streamed\) \{[^\n]*\n[^\n]*\n\}", s)
check(enum and fn, "vkb_tex.c: FU_* and vkb_fu_class")
HARNESS = r'''#include <stdio.h>
@@E@@
@@F@@
int main(void) {
    int ok = vkb_fu_class(0, 0, 0) == FU_OTHER && vkb_fu_class(0, 1, 0) == FU_VPOOL && vkb_fu_class(1, 1, 0) == FU_VPOOL &&
             vkb_fu_class(1, 1, 1) == FU_VPOOL && vkb_fu_class(1, 0, 1) == FU_STREAMED && vkb_fu_class(1, 0, 0) == FU_ASTC_WHOLE &&
             vkb_fu_class(0, 0, 1) == FU_OTHER;
    puts(ok ? "ok" : "bad");
    return !ok;
}
'''
def run(f):
    with tempfile.TemporaryDirectory() as d:
        c, exe = os.path.join(d, "t.c"), os.path.join(d, "t")
        open(c, "w").write(HARNESS.replace("@@E@@", enum.group(0)).replace("@@F@@", f))
        r = subprocess.run(["cc", "-Wall", "-o", exe, c], capture_output=True, text=True)
        if r.returncode: print(r.stderr); return None
        return subprocess.run([exe]).returncode == 0
if enum and fn:
    check(run(fn.group(0)) is True, "vkb_fu_class maps every case")
    broken = fn.group(0).replace("return gathered ? FU_VPOOL : !astc ? FU_OTHER : streamed ? FU_STREAMED : FU_ASTC_WHOLE;",
                                 "return !astc ? FU_OTHER : gathered ? FU_VPOOL : streamed ? FU_STREAMED : FU_ASTC_WHOLE;")
    check(broken != fn.group(0) and run(broken) is False, "the ASTC-before-virtual-pool variant was not caught")

# stream_block: the only eligibility test, with the conditions astc_upload had before 0523
sb = re.search(r"static const char \*stream_block\(const vkb_image \*im, int may_stream\) \{(.*?)\n\}", s, re.S)
check(sb is not None, "stream_block")
if sb:
    body = sb.group(1)
    for cond in ["!may_stream", "!tc()->async", "im->bc7", "im->depth > 1", "NVN_TEXTURE_TARGET_3D", "NVN_TEXTURE_TARGET_1D ",
                 "NVN_TEXTURE_TARGET_1D_ARRAY", "im->levels < 2", "im->levels > 16", "im->gpu_written"]:
        check(cond in body, "stream_block tests %s" % cond)
    check(body.count("return \"") == 8 and body.strip().endswith("return NULL;"), "stream_block: 8 reasons, else eligible")
au = s[s.index("static void astc_upload("):s.index("size_t at = 0;", s.index("static void astc_upload("))]
check("if (!stream_block(im, may_stream)) {" in au, "astc_upload: streaming only when stream_block allows it")
check("im->levels >= 2 && im->levels <= 16" not in s and "may_stream && tc()->async" not in s, "the old inline condition is gone")
check(s.count("stream_block(") == 3, "stream_block: defined once, used by astc_upload and the reason only")
check("split && __atomic_load_n(&g_s_pending_bytes, __ATOMIC_RELAXED) > tc()->max_pending" in au, "the pending limit is unchanged")
check("astc_upload(cb, im, src, bw, bh, srgb, first && !gathered);" in s, "astc_upload's may_stream is unchanged")

# per-upload state
tu = s[s.index("int vkb_tex_upload(VkCommandBuffer cb, vkb_image *im) {"):s.index("int vkb_tex_upload_full(")]
call = tu.index("r = tex_upload(vkb_cmd(), im);")
reset = tu.find("t_fu_class = -1;", call)
check(reset > tu.index("up_count(r,") and "return" not in tu[call:reset] and tu.rstrip().endswith("return r;\n}"),
      "vkb_tex_upload resets t_fu_class after every tex_upload, before any return")
check(tu.count("return ") == 3, "vkb_tex_upload: returns before tex_upload leave t_fu_class untouched (only tex_upload sets it)")
up = s[s.index("static int tex_upload(VkCommandBuffer cb, vkb_image *im) {"):]
up = up[:up.index("\n}\n")]
check(re.search(r"if \(first\) \{   // \[UIT 0523\][^\n]*\n\s*t_fu_class = vkb_fu_class\(astc_path, gathered != NULL, 0\);", up), "tex_upload: the path set for a first upload only")
check(up.count("t_fu_class =") == 2, "tex_upload: set once, streamed once")
check("[UIT 0523] first texture uploads by path" in s and "[UIT 0523] first upload of texture %llu not streamed" in s, "the log lines")
print("FAILURES" if fails else "ok")
sys.exit(1 if fails else 0)

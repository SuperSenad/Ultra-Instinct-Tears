#!/usr/bin/env python3
"""[UIT 0525] TOTK_VK_UBO_SET at its sites (src/gfx/vkb_shader.c, vkb_desc.c, vkb_draw.c, backend_vk.c):
  * off leaves every path as before: one graphics layout, shader objects with one set, the draw's one resolve_set /
    bind_set, pools of 2048 sets, the layout fingerprint without the 0525 part;
  * on: the graphics layout without c0..c16, a third layout with only them (vkb_uboset_in), pipeline layout and every
    graphics shader object with both sets, compute with its one set; the SPIR-V rewritten right after the binding
    remap, a shader whose rewrite fails (or, in check, whose check fails) not drawn;
  * the draw: writes routed by binding while t_split, both sets looked up, the first looked up again when the second
    replaced the descriptor memory (vkb_db_gen), set 1 bound at firstSet 1 (descriptor buffers and sets alike);
  * check: a set found by its two hashes is used only when the third agrees;
  * the per-frame line, the launcher entry (choices Off, On, Check; default Off), ASCII.
Broken variants must fail: the re-lookup after new descriptor memory removed, set 1 bound at firstSet 0, the third-hash
test removed, the off path changed to split."""
import os, re, sys
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
rd = lambda p: open(os.path.join(ROOT, p), encoding="utf-8").read()
SH, DR, DE, BK, INI = rd("src/gfx/vkb_shader.c"), rd("src/gfx/vkb_draw.c"), rd("src/gfx/vkb_desc.c"), rd("src/gfx/backend_vk.c"), rd("launcher/settings.ini")

def body(src, head, end="\n}\n"):
    i = src.index(head); return src[i:src.index(end, i)]

def check_draw(dr):
    e = []
    bs = body(dr, "static void bind_split(VkCommandBuffer cb) {")
    if "resolve_set(&P[0], 0)" not in bs or "resolve_set(&P[1], 2)" not in bs: e.append("bind_split: both sets looked up")
    if not re.search(r"vkb_db_gen\(\) != gen && tries < 3\) \{[^}]*continue; \}", bs): e.append("bind_split: looked up again after new descriptor memory")
    if bs.find("bind_set(cb, s0, 0);") < bs.find("continue;"): e.append("bind_split: bound only once both are final")
    b_ = body(dr, "static void bind_set_(VkCommandBuffer cb, VkDescriptorSet set, int compute) {")
    if b_.count("compute == 2 ? 1 : 0") != 2: e.append("bind_set_: set 1 at firstSet 1 for descriptor buffers and sets")
    rs = body(dr, "static VkDescriptorSet resolve_set(writes_t *W, int compute) {")
    if rs.count("if (chk && B->chk[compute][k] != h3) { chk_bad(compute); break; }") != 2: e.append("resolve_set: the third hash tested on both reuse paths")
    if rs.count("B->chk[compute][at] = h3;") != 2: e.append("resolve_set: the third hash kept on both paths")
    site = body(dr, "    if ((t_split = vkb_ubo_set_mode() != 0)) B->wsplit[0].n = B->wsplit[1].n = 0;", "set_dynamic_state(")
    if "else bind_set(cb, resolve_set(W, 0), 0);" not in site: e.append("draw: off as before")
    for f in ("static void put_buf(", "static void put_img("):
        if "if (t_split) W = &B->wsplit[vkb_uboset_is_ubo(binding)];" not in body(dr, f): e.append("%s routes by binding" % f)
    if ".maxSets = vkb_ubo_set_mode() ? 4096 : 2048," not in dr: e.append("pools: 2048 sets off")
    return e

fails = []
def check(ok, msg):
    if not ok: fails.append(msg); print("FAIL", msg)
for x in check_draw(DR): check(False, x)

ml = body(SH, "static void make_layouts(void) {")
check("if (li == 2 && !split) break;" in ml, "make_layouts: no third layout off")
check("if (split && !compute && !vkb_uboset_in(base + r[k].off + i, li == 2)) continue;" in ml, "make_layouts: bindings by set")
check(".setLayoutCount = split && !compute ? 2 : 1" in ml, "pipeline layouts: graphics two sets on, compute one")
check('if (li == 2) g_layout_fp[0] = shbin_fnv(&fp, sizeof fp, shbin_fnv("UIT-0525", 8, g_layout_fp[0]));' in ml, "the binary cache key includes the split")
cr = body(SH, "static VkResult create_object_raw(")
check(".setLayoutCount = !compute && vkb_ubo_set_mode() ? 2 : 1, .pSetLayouts = layout};" in cr, "shader objects: two sets for graphics on")
i, j = SH.index("} else spv[i + 3] = remap[old];"), SH.index("if (nvn_stage != 5 && vkb_ubo_set_mode()) {")
check(0 < i < j < SH.index("if (dref_clamp_on()) {", j), "the rewrite right after the binding remap")
rw = SH[j:SH.index("if (dref_clamp_on()) {", j)]
check("s->unsupported = 1;" in rw and "vkb_uboset_spv_ok(spv, nw)" in rw, "a failed rewrite or check: not drawn")
check("if (split && c != 1 && !vkb_uboset_in(b, c == 2)) used = 0;" in DE, "descriptor buffer offsets only of declared bindings")
check("vkb_db_layouts(g_layout, split ? 3 : 2);" in SH, "descriptor buffer layouts: three on")

# broken variants
check(check_draw(DR.replace("if (vkb_db_on() && vkb_db_gen() != gen && tries < 3) { vkb_cnt_add(g_us_redo, 1); continue; }", "")), "variant: no re-lookup")
check(check_draw(DR.replace("compute == 2 ? 1 : 0, 1, &idx, &off);", "0, 1, &idx, &off);")), "variant: set 1 at firstSet 0")
check(check_draw(DR.replace("if (chk && B->chk[compute][k] != h3) { chk_bad(compute); break; }", "", 1)), "variant: no third-hash test")
check(check_draw(DR.replace("else bind_set(cb, resolve_set(W, 0), 0);", "else bind_split(cb);")), "variant: off changed")

# log line and launcher entry
m = re.search(r'VLOG\("per frame: \[UIT 0525\] descriptor sets \(TOTK_VK_UBO_SET %s\)(.*?)",', BK, re.S)
check(m is not None and "per frame: [UIT 0525] descriptor sets (TOTK_VK_UBO_SET off)" in BK, "per-frame lines on and off")
# the entry itself: from its [section] line to the next [section] line (the launcher layout moved [TOTK_SPIN_GATE] above it)
_i = INI.index("[TOTK_VK_UBO_SET]")
_j = INI.find("\n[", _i + 1)
ent = INI[_i:_j if _j >= 0 else len(INI)]
check("tab = performance" in ent and "section = Expert tuning" in ent and "group = GPU command recording" in ent and "default = -" in ent and "choices = -:Off|1:On|2:Check" in ent, "launcher entry")
check("totk-pc-recomp" in ent, "launcher entry credits totk-pc-recomp")
for p in ("src/gfx/vkb_uboset.h",):
    check(all(ord(c) < 128 for c in rd(p)), "%s ASCII" % p)
for t, name in ((SH, "vkb_shader.c"), (DR, "vkb_draw.c"), (DE, "vkb_desc.c"), (BK, "backend_vk.c"), (ent, "settings entry")):
    for ln in t.split("\n"):
        if "0525" in ln or "UBO_SET" in ln: check(all(ord(c) < 128 for c in ln), "%s ASCII: %s" % (name, ln[:60]))
print("FAILURES" if fails else "ok")
sys.exit(1 if fails else 0)

#!/usr/bin/env python3
"""[UIT 0525] The uniform buffer set rewrite (src/gfx/vkb_uboset.h vkb_uboset_spv) on real SPIR-V: a fragment shader in
UIT's numbering (support buffer 64, c1 and c5 at 66 and 70, a storage buffer at 82, a texture at 98, all in set 0) is
compiled with glslangValidator, rewritten by the header compiled on its own, then checked with spirv-dis (the
uniform buffers in set 1, everything else in set 0, bindings unchanged) and spirv-val (still valid for Vulkan 1.3).
Broken variant must fail: moving every variable to set 1. Skipped (exit 0, says so) where the Vulkan SDK tools are
missing."""
import os, re, shutil, subprocess, sys, tempfile
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
tools = {t: shutil.which(t) for t in ("glslangValidator", "spirv-dis", "spirv-val", "cc")}
if not all(tools.values()):
    print("skipped: missing", ", ".join(t for t, p in tools.items() if not p)); sys.exit(0)
GLSL = """#version 450
layout(set = 0, binding = 64) uniform Support { vec4 s; } sup;
layout(set = 0, binding = 66) uniform C1 { vec4 a; } c1;
layout(set = 0, binding = 70) uniform C5 { vec4 b[4]; } c5;
layout(set = 0, binding = 82) buffer S0 { vec4 d[]; } sb;
layout(set = 0, binding = 98) uniform sampler2D tex;
layout(location = 0) out vec4 o;
void main() { o = sup.s + c1.a + c5.b[1] + sb.d[0] + texture(tex, vec2(0.5)); }
"""
HARNESS = r'''#include <stdio.h>
#include <stdlib.h>
#include "vkb_uboset.h"
int main(int argc, char **argv) {
    FILE *f = fopen(argv[1], "rb"); static uint32_t w[1 << 16]; size_t n = fread(w, 4, 1 << 16, f); fclose(f);
    int r;
    if (argc > 3) { for (size_t i = 5; i < n; i += w[i] >> 16) if ((w[i] & 0xffff) == 71 && (w[i] >> 16) == 4 && w[i + 2] == 34) w[i + 3] = 1; r = 0; }
    else r = vkb_uboset_spv(w, n);
    printf("%d %d\n", r, vkb_uboset_spv_ok(w, n));
    f = fopen(argv[2], "wb"); fwrite(w, 4, n, f); fclose(f);
    return 0;
}
'''
fails = []
def check(ok, msg):
    if not ok: fails.append(msg); print("FAIL", msg)
with tempfile.TemporaryDirectory() as d:
    src, spv, out, bad = (os.path.join(d, x) for x in ("s.frag", "s.spv", "o.spv", "b.spv"))
    open(src, "w").write(GLSL)
    r = subprocess.run([tools["glslangValidator"], "-V", "--target-env", "vulkan1.3", src, "-o", spv], capture_output=True, text=True)
    check(r.returncode == 0, "glslang: " + r.stdout + r.stderr)
    h, exe = os.path.join(d, "h.c"), os.path.join(d, "h")
    open(h, "w").write(HARNESS)
    r = subprocess.run([tools["cc"], "-O1", "-I", os.path.join(ROOT, "src/gfx"), h, "-o", exe], capture_output=True, text=True)
    check(r.returncode == 0, "harness: " + r.stderr)
    res = subprocess.run([exe, spv, out], capture_output=True, text=True).stdout.split()
    check(res == ["2", "1"], "two uniform buffers moved, check passes (got %s)" % res)
    dis = subprocess.run([tools["spirv-dis"], out], capture_output=True, text=True).stdout
    names = dict(re.findall(r"OpName %(\w+) \"(\w+)\"", dis))
    sets = {m[0]: int(m[1]) for m in re.findall(r"OpDecorate %(\w+) DescriptorSet (\d+)", dis)}
    binds = {m[0]: int(m[1]) for m in re.findall(r"OpDecorate %(\w+) Binding (\d+)", dis)}
    by = {names.get(k, k): (sets.get(k), b) for k, b in binds.items()}
    check(by.get("c1") == (1, 66) and by.get("c5") == (1, 70), "uniform buffers in set 1, bindings kept: %s" % by)
    check(by.get("sup") == (0, 64) and by.get("sb") == (0, 82) and by.get("tex") == (0, 98), "the rest in set 0: %s" % by)
    v = subprocess.run([tools["spirv-val"], "--target-env", "vulkan1.3", out], capture_output=True, text=True)
    check(v.returncode == 0, "spirv-val: " + v.stdout + v.stderr)
    res = subprocess.run([exe, spv, bad, "broken"], capture_output=True, text=True).stdout.split()
    check(res[1:] == ["0"], "the move-everything variant was not caught")
print("FAILURES" if fails else "ok")
sys.exit(1 if fails else 0)

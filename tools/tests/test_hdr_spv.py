"""[UIT 0492] HDR output's shader rewrites (src/gfx/vkb_hdr_spv.c) on stand-ins shaped like the game's translated
shaders (tools/tests/hdr/game_*.frag; no game code): the tonemap is recognised and replaced by shaders/hdr_tonemap.frag
with the game's bindings, any other shader is left alone, and the FSR 1 pass loses its output clamps only (its internal
clamps stay); every result passes spirv-val.
    python3 tools/tests/test_hdr_spv.py [path/to/glslang/bin]"""
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BIN = sys.argv[1] if len(sys.argv) > 1 else os.environ.get('UIT_GLSLANG_BIN', '')
def tool(name):
    p = os.path.join(BIN, name) if BIN else shutil.which(name)
    if not p or not os.path.exists(p): sys.exit(f'{name} not found (give the Vulkan SDK bin folder)')
    return p
GLSL, VAL, DIS = tool('glslangValidator'), tool('spirv-val'), tool('spirv-dis')
CC = os.environ.get('CC', 'cc')

def run(*a, **k): return subprocess.run(a, check=True, capture_output=True, text=True, **k).stdout
fails = 0
def check(ok, what):
    global fails
    if not ok: fails += 1; print('FAIL', what)

with tempfile.TemporaryDirectory() as t:
    exe = os.path.join(t, 'spv_tool')
    run(CC, '-O1', '-Wall', '-I' + os.path.join(ROOT, 'src/gfx'), os.path.join(ROOT, 'tools/tests/hdr/spv_tool.c'),
        os.path.join(ROOT, 'src/gfx/vkb_hdr_spv.c'), '-o', exe)
    def spv(src, name):
        o = os.path.join(t, name + '.spv')
        run(GLSL, '-V', '--target-env', 'vulkan1.3', src, '-o', o)
        return o
    repl = spv(os.path.join(ROOT, 'src/vk/shaders/hdr_tonemap.frag'), 'repl')
    game = spv(os.path.join(ROOT, 'tools/tests/hdr/game_tonemap.frag'), 'game')
    # the game's dense bindings moved around, and a set, as another translation could give them
    dis = run(DIS, '--raw-id', game)
    moved = os.path.join(t, 'moved.spvasm')
    remap = {'Binding 0': 'Binding 7', 'Binding 1': 'Binding 5', 'Binding 2': 'Binding 9', 'Binding 3': 'Binding 2', 'Binding 4': 'Binding 4'}
    lines = []
    for ln in dis.splitlines():
        if 'OpDecorate' in ln and 'Binding' in ln:
            for k, v in remap.items():
                if ln.endswith(k): ln = ln[:-len(k)] + v; break
        if 'OpDecorate' in ln and 'DescriptorSet 0' in ln: ln = ln.replace('DescriptorSet 0', 'DescriptorSet 1')
        lines.append(ln)
    open(moved, 'w').write('\n'.join(lines) + '\n')
    game2 = os.path.join(t, 'game2.spv')
    run(tool('spirv-as'), '--target-env', 'vulkan1.3', moved, '-o', game2)
    for g, binds in ((game, {'support_buffer': 0, 'fp_t_tcb_8': 3, 'fp_t_tcb_A': 4, 'fp_c1': 1, 'fp_c3': 2}),
                     (game2, {'support_buffer': 7, 'fp_t_tcb_8': 2, 'fp_t_tcb_A': 4, 'fp_c1': 5, 'fp_c3': 9})):
        out = os.path.join(t, 'swapped.spv')
        r = run(exe, 'swap', g, repl, out).strip()
        check(r == '1', f'tonemap recognised ({os.path.basename(g)}): {r}')
        run(VAL, '--target-env', 'vulkan1.3', out)
        d = run(DIS, out)
        check(open(out, 'rb').read() != open(g, 'rb').read(), 'replaced')
        check('Neutwo' in open(os.path.join(ROOT, 'src/vk/shaders/hdr_tonemap.frag')).read(), 'replacement source')
        names = {ln.split()[1]: ln.split('"')[1] for ln in d.splitlines() if ' OpName ' in ln and '"' in ln}
        bind = {}
        sets = {}
        for ln in d.splitlines():
            p = ln.split()
            if len(p) >= 4 and p[0] == 'OpDecorate' and p[2] == 'Binding': bind[names.get(p[1])] = int(p[3])
            if len(p) >= 4 and p[0] == 'OpDecorate' and p[2] == 'DescriptorSet': sets[names.get(p[1])] = int(p[3])
        for k, v in binds.items(): check(bind.get(k) == v, f'{k} binding {bind.get(k)} (want {v})')
        want_set = 1 if g == game2 else 0
        for k in binds: check(sets.get(k) == want_set, f'{k} set {sets.get(k)} (want {want_set})')
    other = spv(os.path.join(ROOT, 'tools/tests/hdr/game_other.frag'), 'other')
    out = os.path.join(t, 'other_out.spv')
    check(run(exe, 'swap', other, repl, out).strip() == '0', 'another shader is not the tonemap')
    check(open(out, 'rb').read() == open(other, 'rb').read(), 'another shader unchanged')
    check(run(exe, 'unclamp', other, out).strip() == '0', 'another shader: no FSR unclamp')
    check(run(exe, 'unclamp', repl, out).strip() == '0', 'the replacement: no FSR unclamp')
    fsr = spv(os.path.join(ROOT, 'tools/tests/hdr/game_fsr.frag'), 'fsr')
    before = run(DIS, fsr).count('FClamp')
    r = run(exe, 'unclamp', fsr, out).strip()
    check(r == '3', f'FSR output clamps changed: {r} (want 3)')
    run(VAL, '--target-env', 'vulkan1.3', out)
    d = run(DIS, out)
    check(d.count('FClamp') == before - 3 and before == 5, f'internal clamps kept ({d.count("FClamp")} of {before})')
    check(d.count('FMax') >= 3, 'output clamps are max(x, 0)')
    check(os.path.getsize(out) == os.path.getsize(fsr) - 3 * 4, 'one word shorter per clamp')
print('ok: HDR shader rewrites (tonemap found and swapped with the game\'s bindings, FSR output clamps removed; spirv-val clean)'
      if not fails else f'{fails} failed')
sys.exit(1 if fails else 0)

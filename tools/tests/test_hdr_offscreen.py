"""[UIT 0492] HDR10's offscreen frames (tools/tests/hdr/offscreen.c) on any Vulkan device, a software one (Mesa
lavapipe) included: compiles the real shaders with glslang, builds the harness against the system Vulkan loader and runs
it. Exit 77 (skipped) without a Vulkan device.
    python3 tools/tests/test_hdr_offscreen.py [path/to/glslang/bin]"""
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BIN = sys.argv[1] if len(sys.argv) > 1 else os.environ.get('UIT_GLSLANG_BIN', '')
GLSL = os.path.join(BIN, 'glslangValidator') if BIN else shutil.which('glslangValidator')
SH = os.path.join(ROOT, 'src/vk/shaders')
with tempfile.TemporaryDirectory() as t:
    for name, src, defs in (('hdr_encode', 'hdr_encode.comp', []), ('hdr_ui_frag', 'hdr_ui.frag', []),
                            ('hdr_fullscreen_vert', 'hdr_fullscreen.vert', []), ('hdr_tonemap', 'hdr_tonemap.frag', []),
                            ('fsr1_easu16', 'fsr1_easu.comp', ['-DFSR_16F'])):
        subprocess.run([GLSL, '-V', '--target-env', 'vulkan1.3', *defs, os.path.join(SH, src), '-o', os.path.join(t, name + '.spv')],
                       check=True, capture_output=True)
    subprocess.run([GLSL, '-V', '--target-env', 'vulkan1.3', os.path.join(ROOT, 'tools/tests/hdr/tonemap_test.vert'),
                    '-o', os.path.join(t, 'tonemap_vert.spv')], check=True, capture_output=True)
    exe = os.path.join(t, 'offscreen')
    subprocess.run([os.environ.get('CC', 'cc'), '-O1', '-Wall', '-I' + os.path.join(ROOT, 'src/vk'),
                    os.path.join(ROOT, 'tools/tests/hdr/offscreen.c'), '-lvulkan', '-lm', '-o', exe], check=True)
    r = subprocess.run([exe, t])
    sys.exit(r.returncode)

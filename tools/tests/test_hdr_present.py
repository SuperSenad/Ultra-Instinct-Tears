"""[UIT 0492] src/vk/present_hdr.c (with present_color.c) on any Vulkan device, a software one (Mesa lavapipe) included:
tools/tests/hdr/present_harness.c, then the same harness's fail-closed decision. Exit 77 (skipped) without a device.
    python3 tools/tests/test_hdr_present.py"""
import os, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
with tempfile.TemporaryDirectory() as t:
    exe = os.path.join(t, 'present_harness')
    subprocess.run([os.environ.get('CC', 'cc'), '-O1', '-Wall', '-Wno-unused-function', '-I' + os.path.join(ROOT, 'src/vk'),
                    os.path.join(ROOT, 'tools/tests/hdr/present_harness.c'), os.path.join(ROOT, 'src/vk/present_hdr.c'),
                    os.path.join(ROOT, 'src/vk/present_color.c'), '-lvulkan', '-lm', '-lpthread', '-o', exe], check=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith('TOTK_')}
    r = subprocess.run([exe], env=env)
    if r.returncode:
        sys.exit(r.returncode)
    sys.exit(subprocess.run([exe, 'decide'], env=env).returncode)

#!/usr/bin/env python3
"""[UIT 0511] One source for the defaults: launcher/settings.ini. A bool with "default = on" and "on = 1" (or a
setting with "env_default = yes") reaches setup's translation (lift_options), the build record (built-settings.txt),
setup's own switches (setting_or_default) and the game (build/uit_defaults.h, applied by src/host/boot.c) when the
settings file has no line for it; a player's Off (written as 0) wins everywhere.
No clang needed for most checks (cc is used for the header when present):  python3 tools/tests/test_uit_defaults.py"""
import os, pathlib, shutil, subprocess, sys, tempfile
ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import uit_defaults, setup  # noqa: E402

fails = 0
def check(ok, what):
    global fails
    print(('ok    ' if ok else 'FAIL  ') + what)
    fails += not ok

S = uit_defaults.load()
imp = uit_defaults.implied()
ON = ['TOTK_LIFT_REGCACHE', 'TOTK_LIFT_REGCACHE_FLAGS', 'TOTK_LIFT_RESTRICT', 'TOTK_LIFT_FPCR_HOST', 'TOTK_LIFT_ISOLATE_O0',
      'TOTK_SETUP_O0_TRY', 'TOTK_LIFT_SPLIT_HUGE', 'TOTK_LIFT_ABI_FLAGS', 'TOTK_LIFT_NO_ENTRY_CHECK', 'TOTK_LIFT_REGCACHE_WIDE',
      'TOTK_VK_PCORES', 'TOTK_THREAD_MMCSS', 'TOTK_HYBRID_PLACEMENT', 'TOTK_WAIT_ON_ADDRESS', 'TOTK_PREEMPT_POINTS',
      'TOTK_ASYNC_PREEMPT', 'TOTK_SPIN_GATE', 'TOTK_ZSTD_NATIVE', 'TOTK_NATIVE_LIBC']
for k in ON:
    check(imp.get(k) == '1', f'{k}: on by default ({imp.get(k)!r})')
# every implied bool can be switched Off by the launcher (an Off of "-" would read as the default again)
for k, s in S.items():
    if s.get('type', 'bool') == 'bool' and s.get('default') == 'on' and s.get('on', '1') not in ('-', ''):
        check(s.get('off') not in (None, '', '-') and s.get('off') != s.get('on'), f'{k}: its Off is written ({s.get("off")!r})')
    if s.get('env_default') == 'yes':
        vals = [c.split(':', 1)[0] for c in s.get('choices', '').split('|')]
        check('-' not in vals and s.get('default') in vals, f'{k}: env_default choice has no "-" and lists its default')
# nothing that was the runtime's own default before is exported (the launcher and the code agreed on those)
check(not any(k in imp for k in ('TOTK_UPSCALER', 'TOTK_FPS', 'TOTK_FSR', 'TOTK_DLSS_MODE', 'TOTK_BG_MUTE')),
      'settings whose absence the code already handles are not exported')

# setup: a fresh folder, a folder whose cfg lacks the lines, the player's Off, the environment
saved = {k: os.environ.pop(k, None) for k in ON}
t = pathlib.Path(tempfile.mkdtemp(prefix='uit-0511-'))
root = setup.ROOT
try:
    setup.ROOT = t
    o = setup.lift_options()
    for k in ('TOTK_LIFT_REGCACHE', 'TOTK_LIFT_REGCACHE_FLAGS', 'TOTK_LIFT_RESTRICT', 'TOTK_LIFT_FPCR_HOST', 'TOTK_LIFT_ISOLATE_O0'):
        check(o.get(k) == '1', f'fresh install: {k}=1 in the translation ({o.get(k)!r})')
    cfg = t / 'ultrainstincttears.cfg'
    cfg.write_text('TOTK_FPS=120\nTOTK_FOV=110\n')
    check(setup.lift_options().get('TOTK_LIFT_REGCACHE') == '1', 'existing install whose cfg lacks the line: on')
    cfg.write_text('TOTK_LIFT_REGCACHE=0\nTOTK_LIFT_RESTRICT=-\n')
    o = setup.lift_options()
    check(o.get('TOTK_LIFT_REGCACHE') == '1', "[UIT 0513] an older file's Off (0) for a fixed setting is ignored")
    check(o.get('TOTK_LIFT_RESTRICT') == '1', '"-" is the default (on)')
    os.environ['TOTK_LIFT_FPCR_HOST'] = '0'
    check(setup.lift_options().get('TOTK_LIFT_FPCR_HOST') == '0', "the environment's 0 wins")
    del os.environ['TOTK_LIFT_FPCR_HOST']
    cfg.write_text('')
    check(setup.setting_or_default('TOTK_SETUP_O0_TRY') == '1', 'setup: Try to optimize the unoptimized game files is on by default')
    cfg.write_text('TOTK_SETUP_O0_TRY=0\n')
    check(setup.setting_or_default('TOTK_SETUP_O0_TRY') == '1', "[UIT 0513] setup: an older file's Off for it is ignored (fixed)")
    os.environ['TOTK_SETUP_O0_TRY'] = '0'
    check(setup.setting_or_default('TOTK_SETUP_O0_TRY') == '0', "setup: the environment's 0 still wins")
    del os.environ['TOTK_SETUP_O0_TRY']
    cfg.write_text('TOTK_LIFT_SPLIT_HUGE=0\n')
    check(setup.lift_options().get('TOTK_LIFT_SPLIT_HUGE') == '0', "a setting the launcher still shows: the player's Off (0) is kept")
    # the build record: the values the build used (so the launcher offers no rebuild for a default)
    (t / 'launcher').mkdir()
    shutil.copy(ROOT / 'launcher' / 'settings.ini', t / 'launcher' / 'settings.ini')
    shutil.copy(ROOT / 'launcher' / 'fixed-settings.ini', t / 'launcher' / 'fixed-settings.ini')
    cfg.write_text('')
    setup.write_built_settings(t)
    rec = dict(l.split('=', 1) for l in (t / 'data' / setup.BUILT_SETTINGS).read_text().splitlines() if '=' in l and not l.startswith('#'))
    check(rec.get('TOTK_LIFT_SPLIT_HUGE') == '1' and 'TOTK_LIFT_REGCACHE' not in rec, f'built-settings.txt records the defaults of the shown settings only ({rec})')
    # a lift stamp of an old install (without the options) differs from the new one, so the next setup run translates again
    old = 'TOTK_LIFT_ABI_FLAGS=1,TOTK_LIFT_NO_ENTRY_CHECK=1,TOTK_LIFT_SPLIT_HUGE=1'
    new = ','.join(f'{k}={v}' for k, v in sorted(setup.lift_options().items()))
    check(new != old and 'TOTK_LIFT_REGCACHE=1' in new, 'an install translated without them is translated again')
finally:
    setup.ROOT = root
    for k, v in saved.items():
        if v is not None: os.environ[k] = v
    shutil.rmtree(t, ignore_errors=True)

# the game's table: valid C, every implied key, and boot.c's rule (set only when not set)
fx = uit_defaults.fixed()
check(len(fx) > 100 and not (set(fx) & set(S)), f'[UIT 0513] {len(fx)} fixed settings, none of them still in settings.ini')
check(fx.get('TOTK_LIFT_CALLEE_TRUST') == '1' and imp.get('TOTK_LIFT_CALLEE_TRUST') == '1', '[UIT 0512] the callee-saved trust is part of every build')
check(all(imp.get(k) == v for k, v in fx.items() if v != '-') and not any(k in imp for k, v in fx.items() if v == '-'),
      'fixed values reach the defaults table; "-" ones are left to the code')
h = uit_defaults.header(imp, fx.keys())
check(all(f'    "{k}",' in h for k in fx), 'build/uit_defaults.h lists every fixed key')
check(all(f'{{"{k}", "{v}"}}' in h for k, v in imp.items()), 'build/uit_defaults.h lists every default')
cc = shutil.which('cc') or shutil.which('clang')
if cc:
    d = pathlib.Path(tempfile.mkdtemp())
    (d / 'uit_defaults.h').write_text(h)
    (d / 't.c').write_text('''#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "uit_defaults.h"
int main(void) {
    setenv("TOTK_LIFT_REGCACHE", "0", 1);   /* as from the settings file */
    (void)uit_fixed_keys;
    for (int i = 0; uit_default_env[i][0]; i++) if (!getenv(uit_default_env[i][0])) setenv(uit_default_env[i][0], uit_default_env[i][1], 0);
    printf("%s %s %s\\n", getenv("TOTK_LIFT_REGCACHE"), getenv("TOTK_VK_PCORES"), getenv("TOTK_HYBRID_PLACEMENT"));
    return 0;
}
''')
    r = subprocess.run([cc, '-Wall', '-Werror', '-I', str(d), str(d / 't.c'), '-o', str(d / 't')], capture_output=True, text=True)
    check(r.returncode == 0, 'the header compiles without warnings' + (': ' + r.stderr[:300] if r.returncode else ''))
    if r.returncode == 0:
        out = subprocess.run([str(d / 't')], capture_output=True, text=True).stdout.split()
        check(out == ['0', '1', '1'], f"boot rule: the settings file's 0 kept, missing ones get the default ({out})")
    shutil.rmtree(d, ignore_errors=True)
boot = (ROOT / 'src' / 'host' / 'boot.c').read_text()
check('apply_default_env();' in boot and boot.index('apply_default_env();') > boot.index('default_exefs();'),
      'boot.c applies the table after the settings file is read')
check('fixed_key(line)) g_fixed_skipped++' in boot, '[UIT 0513] boot.c ignores lines for fixed settings in the settings file')
print('test_uit_defaults: ' + ('PASS' if not fails else f'{fails} FAILED'))
sys.exit(1 if fails else 0)

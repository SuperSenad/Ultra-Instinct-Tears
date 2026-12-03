"""[UIT 0462, 0463] "Flags not handed across calls" (TOTK_LIFT_ABI_FLAGS) and "Leave out the unused entry check"
(TOTK_LIFT_NO_ENTRY_CHECK) are on by default: for a new install and a settings file that never set them, setup converts
with them; the launcher writes a player's Off as 0, which setup keeps. 0462 still needs "Flags from the compared values"
(TOTK_LIFT_REGCACHE_FLAGS=1): without it the lifter converts as before and says so.
usage: python tools/tests/test_lift_defaults_0462.py
"""
import importlib, os, pathlib, shutil, subprocess, sys, tempfile

HERE = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(HERE / 'tools'))
import setup  # noqa: E402
KEYS = ('TOTK_LIFT_ABI_FLAGS', 'TOTK_LIFT_NO_ENTRY_CHECK')
fails = []
def check(c, what):
    print(('ok   ' if c else 'FAIL ') + what)
    if not c: fails.append(what)

ini = (HERE / 'launcher/settings.ini').read_text(errors='replace').replace('\r\n', '\n')
for k in KEYS:
    a = ini.index(f'[{k}]\n'); sec = ini[a:ini.index('\n\n', a)]
    f = dict(l.split(' = ', 1) for l in sec.splitlines()[1:] if ' = ' in l)
    check(f.get('default') == 'on' and f.get('on') == '1' and f.get('off') == '0' and f.get('rebuild') == 'yes', f'settings.ini {k}: default on, On 1, Off 0, rebuild')
    check('stays off' not in sec and 'Full path: Performance > CPU+ > ' + f.get('name', '?') in sec, f'settings.ini {k}: text says on by default, full path')
    if k == 'TOTK_LIFT_ABI_FLAGS':
        check(f.get('needs') == 'TOTK_LIFT_REGCACHE_FLAGS=1', 'settings.ini: 0462 still needs Flags from the compared values')

saved = {k: os.environ.pop(k, None) for k in KEYS}
t = pathlib.Path(tempfile.mkdtemp(prefix='uit-0462-'))
root = setup.ROOT
try:
    setup.ROOT = t
    cfg = t / 'ultrainstincttears.cfg'
    o = setup.lift_options()
    check(all(o.get(k) == '1' for k in KEYS), f'new install: both on ({[o.get(k) for k in KEYS]})')
    for k in KEYS:
        for text, want, what in (('TOTK_FPS=60\n', '1', 'never set'), (f'{k}=-\n', '1', '"-"'), (f'{k}=1\n', '1', 'On'), (f'{k}=0\n', '0', "the player's Off")):
            cfg.write_text(text)
            got = setup.lift_options().get(k)
            check(got == want, f'{k}: settings file {what}: {got!r}')
    cfg.write_text('TOTK_FPS=60\n')
    os.environ['TOTK_LIFT_ABI_FLAGS'] = '0'
    check(setup.lift_options().get('TOTK_LIFT_ABI_FLAGS') == '0', "the environment's 0 wins over the default")
    del os.environ['TOTK_LIFT_ABI_FLAGS']
    # [UIT 0511] since test build 11 the register cache and its flags are on by default too (settings.ini)
    check(setup.lift_options().get('TOTK_LIFT_REGCACHE_FLAGS') == '1', 'Flags from the compared values is on by default (UIT 0511)')
finally:
    setup.ROOT = root
    for k, v in saved.items():
        os.environ.pop(k, None)
        if v is not None: os.environ[k] = v
    shutil.rmtree(t, ignore_errors=True)

# the lifter: 0462 on with the register cache but without the operand flags -> the same C as 0462 off
code = r'''
import os, sys
sys.path.insert(0, sys.argv[1])
import regcache, abi_flags
print(regcache.ON, regcache.FLAGS, abi_flags.ON)
'''
for env, want in (({'TOTK_LIFT_REGCACHE': '1', 'TOTK_LIFT_ABI_FLAGS': '1'}, 'True False True'),
                  ({'TOTK_LIFT_REGCACHE': '1', 'TOTK_LIFT_REGCACHE_FLAGS': '1', 'TOTK_LIFT_ABI_FLAGS': '1'}, 'True True True')):
    e = {k: v for k, v in os.environ.items() if not k.startswith('TOTK_LIFT_')}; e.update(env)
    out = subprocess.run([sys.executable, '-c', code, str(HERE / 'tools/lifter')], env=e, capture_output=True, text=True).stdout.strip()
    check(out == want, f'lifter reads {sorted(env)} as {out!r}')
src = (HERE / 'tools/lifter/gen.py').read_text()
check("if abi_flags.ON and regcache.FLAGS and m.lifter.sc:" in src and 'Flags from the compared values is off' in src,
      'gen.py: the check runs only with the operand flags, and says when it is not used')
rc = (HERE / 'tools/lifter/regcache.py').read_text()
check("abi = [k == 'unit' and FLAGS and abi_flags.droppable(l)" in rc, 'regcache.py: nothing is left out without the operand flags')
if fails:
    print(f'test_lift_defaults_0462: {len(fails)} FAILED'); sys.exit(1)
print('test_lift_defaults_0462: all passed')

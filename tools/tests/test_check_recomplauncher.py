#!/usr/bin/env python3
"""[UIT 0541] tools/check_recomplauncher.py: the committed recomplauncher.json passes (RecompLauncher's schema, when the
jsonschema package is installed, and the cross-checks with the launcher's --prepare parser, setup.py and the packaging),
and each kind of mistake is found. Needs no game files and no network."""
import copy, json, pathlib, sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import check_recomplauncher as C  # noqa: E402

fails = []


def check(ok, what):
    print(('ok   ' if ok else 'FAIL ') + what)
    if not ok:
        fails.append(what)


good = json.loads((ROOT / 'recomplauncher.json').read_text(encoding='utf-8'))
notes = []
errs = C.check(good, notes=notes)
check(not errs, 'the committed recomplauncher.json has no problem' + ('' if not errs else ': ' + '; '.join(errs)))
try:
    import jsonschema  # noqa: F401
    check(not notes, 'the schema check ran')
    schema_ran = True
except ImportError:
    print('note: jsonschema is not installed: the schema cases below are skipped')
    schema_ran = False


def mutate(fn):
    m = copy.deepcopy(good)
    fn(m)
    return C.check(m)


def has(errs, text):
    return any(text in e for e in errs)


check(has(mutate(lambda m: m['prepare']['args'].append('--no-such-flag')), '--no-such-flag is not read'), 'a flag the launcher does not read is found')
check(has(mutate(lambda m: m['prepare']['args'].__setitem__(1, '--game')), 'needs its value in the same argument'), 'a value flag written without its =value is found')
check(has(mutate(lambda m: m['prepare']['args'].__setitem__(0, '--prepare=1')), 'takes no value'), 'a value on a flag that takes none is found')
check(has(mutate(lambda m: m['prepare']['args'].__setitem__(1, '--game={input:nope}')), '{input:nope}'), 'an unknown input is found')
check(has(mutate(lambda m: m['prepare']['args'].__setitem__(1, '--game={disc}')), 'not a RecompLauncher path name'), 'an unknown {name} is found')
check(has(mutate(lambda m: m['saves'].__setitem__(0, '{documents}/uit')), 'must start with {install} or {data}'), 'a save path outside {install} and {data} is found')
check(has(mutate(lambda m: m['saves'].__setitem__(0, '{install}/../x')), 'climb out'), 'a path that climbs out with .. is found')
check(has(mutate(lambda m: m['start'].__setitem__('program', ['Game.exe'])), 'start.program'), 'another program is found')
check(has(mutate(lambda m: m['prepare'].__setitem__('done', ['{install}/x'])), 'prepare.done'), 'a done list without the game exe and the finished mark is found')
check(has(mutate(lambda m: m['prepare'].__setitem__('keeps_copy', False)), 'keeps_copy'), 'keeps_copy off is found')
check(has(mutate(lambda m: m['prepare']['args'].__setitem__(1, '--game')), 'prepare.args'), 'two-argument copy form is found')
check(has(mutate(lambda m: m.__setitem__('repo', 'kuraeow/ultratears')), 'repo is'), 'another project\'s repo is found')
check(has(mutate(lambda m: m['inputs'][0]['formats'][1].__setitem__('requires', ['gone'])), "requires 'gone'"), 'a requires naming no input is found')
check(has(mutate(lambda m: m['inputs'][2].__setitem__('shared', 'switch.prod-keys')), 'shared'), 'a "shared" key type is found')
if schema_ran:
    check(has(mutate(lambda m: m.__setitem__('format', 2)), 'schema:'), 'a schema violation is found')
    check(has(mutate(lambda m: m['prepare']['options'][0]['license'].__setitem__('url', 'not-a-url')), 'schema:'), 'a license URL that is not https is found')
# the launcher's prefix lengths are checked against the flag text
src = 'a.substr(0, 7) == "--game=" a.substr(0, 9) == "--update=" a.substr(0, 11) == "--prod-keys="'
flags, bad = C.prepare_flags(src)
check(len(bad) == 1 and '--prod-keys' in bad[0], 'a wrong prefix length in the launcher\'s parser is found')
flags, bad = C.prepare_flags((ROOT / 'launcher' / 'main.cpp').read_text(encoding='utf-8'))
check(not bad and {'--prepare', '--game', '--update', '--prod-keys', '--get-dlss', '--accept-nvidia-license'} <= set(flags), 'the launcher reads every --prepare flag with the right prefix length')
print(f'{len(fails)} failed' if fails else 'all passed')
sys.exit(1 if fails else 0)

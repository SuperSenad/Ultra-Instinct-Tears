#!/usr/bin/env python3
"""[UIT 0541] Check recomplauncher.json (RecompLauncher support, https://github.com/elripalda/RecompLauncher docs/DEVELOPERS.md).

usage: python3 tools/check_recomplauncher.py [recomplauncher.json] [--schema FILE] [--require-schema]

1. The file against RecompLauncher's JSON schema (tools/recomplauncher.schema.json, vendored from their docs, GPL-3.0, see
   NOTICE). Needs the "jsonschema" package; without it this part is skipped and says so (--require-schema makes that an error).
2. The file against this project, the checks their schema cannot make:
   - every --flag in prepare.args and prepare.options[].args is one the launcher's --prepare parser reads (launcher/main.cpp),
     and a flag written as --name=<value> is read by a prefix of exactly that length;
   - {input:<id>} names an input of the file, other {...} names are RecompLauncher's ({install}, {data}), and a path starts
     with {install} or {data} (never outside, never with "..");
   - a file the player picks reaches --prepare as one argument (--game={input:game}), the keeps_copy form;
   - the program is the launcher the release zip ships (tools/make_rl_zip.py), and prepare.done names the game exe
     (tools/setup.py GAME_EXE) and the finished mark the launcher writes (launcher/installer.inc);
   - no "shared" key types, no top-level "game", repo is this project's.
Exit 0: fine. Prints one line per problem otherwise."""
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
REPO = 'SuperSenad/Ultra-Instinct-Tears'
KNOWN_BRACES = {'install', 'data'}


def prepare_flags(src):
    """{flag: takes_value} from the argument loop of launcher/main.cpp app_main: a == "--x" and a.substr(0, N) == "--x=";
    also the flags whose prefix length N does not fit the text (reported by the caller)."""
    flags, bad = {}, []
    for m in re.finditer(r'a == "(--[\w-]+)"', src):
        flags[m.group(1)] = False
    for m in re.finditer(r'a\.substr\(0, (\d+)\) == "(--[\w-]+)="', src):
        n, name = int(m.group(1)), m.group(2)
        flags[name] = True
        if n != len(name) + 1:
            bad.append(f'launcher/main.cpp reads {name}= with a prefix of {n} characters, not {len(name) + 1}')
    return flags, bad


def walk_strings(o, path=''):
    if isinstance(o, str):
        yield path, o
    elif isinstance(o, dict):
        for k, v in o.items():
            yield from walk_strings(v, f'{path}.{k}' if path else k)
    elif isinstance(o, list):
        for i, v in enumerate(o):
            yield from walk_strings(v, f'{path}[{i}]')


def check(manifest, schema_path=None, root=ROOT, require_schema=False, notes=None):
    """A list of problems (empty: fine). notes: a list that gets lines about what was skipped."""
    root = pathlib.Path(root)
    notes = notes if notes is not None else []
    errs = []
    schema_path = pathlib.Path(schema_path or root / 'tools' / 'recomplauncher.schema.json')
    try:
        import jsonschema
        schema = json.loads(schema_path.read_text(encoding='utf-8'))
        v = jsonschema.validators.validator_for(schema)(schema)
        for e in sorted(v.iter_errors(manifest), key=lambda e: list(map(str, e.path))):
            errs.append(f'schema: {"/".join(map(str, e.path)) or "(top)"}: {e.message[:200]}')
    except ImportError:
        (errs if require_schema else notes).append('the jsonschema package is not installed: the schema check was skipped')
    src = (root / 'launcher' / 'main.cpp').read_text(encoding='utf-8')
    flags, bad = prepare_flags(src)
    errs += bad
    if '--prepare' not in flags:
        errs.append('launcher/main.cpp has no --prepare flag')
    inputs = {i.get('id'): i for i in manifest.get('inputs', [])}
    if 'game' in manifest:
        errs.append('top-level "game" is deprecated: write the copy as the input "game"')
    if manifest.get('repo') != REPO:
        errs.append(f'repo is {manifest.get("repo")!r}, this project is {REPO}')
    for i in inputs.values():
        if 'shared' in i:
            errs.append(f'input {i.get("id")}: "shared" key types are not for new files')
        for f in i.get('formats', []):
            for r in f.get('requires', []):
                if r not in inputs:
                    errs.append(f'input {i.get("id")}: requires {r!r}, which is not an input')
    prep = manifest.get('prepare', {})
    arglists = [('prepare.args', prep.get('args', []))] + [(f'prepare.options[{k}].args', o.get('args', [])) for k, o in enumerate(prep.get('options', []))]
    for where, args in arglists:
        for a in args:
            if not isinstance(a, str) or not a.startswith('--'):
                errs.append(f'{where}: {a!r} is not a --flag (this launcher reads --name or --name=value)')
                continue
            name, eq, val = a.partition('=')
            if name not in flags:
                errs.append(f'{where}: {name} is not read by the launcher\'s --prepare parser (launcher/main.cpp)')
            elif eq and not flags[name]:
                errs.append(f'{where}: {name} takes no value in launcher/main.cpp')
            elif not eq and flags[name]:
                errs.append(f'{where}: {name} needs its value in the same argument ({name}=...), the form keeps_copy needs')
    for path, s in walk_strings({k: v for k, v in manifest.items() if k not in ('$schema', 'label', 'help', 'note', 'name')}):
        if path.endswith(('.label', '.help', '.note', '.name')) or '.license.' in path:
            continue
        for m in re.finditer(r'\{([^}]*)\}', s):
            n = m.group(1)
            if n.startswith('input:'):
                if n[6:] not in inputs:
                    errs.append(f'{path}: {{{n}}} is not an input of this file')
            elif n not in KNOWN_BRACES:
                errs.append(f'{path}: {{{n}}} is not a RecompLauncher path name')
        if any(w in path for w in ('.path', 'saves', 'done')) and '{input:' not in s and not path.startswith(('prepare.args', 'prepare.options')):
            if not (s.startswith('{install}') or s.startswith('{data}')) or '..' in s.split('/'):
                errs.append(f'{path}: {s!r} must start with {{install}} or {{data}} and not climb out with ..')
    for where, ent in [('start', manifest.get('start', {})), ('prepare', prep)]:
        if ent.get('program') != ['UltraInstinctTearsLauncher.exe']:
            errs.append(f'{where}.program is {ent.get("program")!r}: the release zip ships UltraInstinctTearsLauncher.exe')
    setup = (root / 'tools' / 'setup.py').read_text(encoding='utf-8')
    m = re.search(r"GAME_EXE, LAUNCHER_EXE = '([^']+)', '([^']+)'", setup)
    game_exe, launcher_exe = m.groups() if m else (None, None)
    if launcher_exe and prep.get('program') != [launcher_exe]:
        errs.append(f'prepare.program differs from tools/setup.py LAUNCHER_EXE ({launcher_exe})')
    done = prep.get('done', [])
    if game_exe and f'{{install}}/{game_exe}' not in done:
        errs.append(f'prepare.done does not name {{install}}/{game_exe} (tools/setup.py GAME_EXE)')
    mark = re.search(r'"data"\), "(recomplauncher-built\.txt)"', (root / 'launcher' / 'installer.inc').read_text(encoding='utf-8'))
    if not mark or f'{{install}}/data/{mark.group(1)}' not in done:
        errs.append('prepare.done does not name the finished mark launcher/installer.inc writes (data/recomplauncher-built.txt)')
    if prep and not prep.get('keeps_copy'):
        errs.append('prepare.keeps_copy is off: the launcher rebuilds without the copy (update.py rebuild), so it must be on')
    for a in prep.get('args', []):
        if '{input:' in a and not re.fullmatch(r'--[\w-]+=\{input:[\w-]+\}', a):
            errs.append(f'prepare.args: {a!r} must be one argument, --flag={{input:id}}')
    return errs


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    schema = sys.argv[sys.argv.index('--schema') + 1] if '--schema' in sys.argv else None
    if schema:
        args = [a for a in args if a != schema]
    path = pathlib.Path(args[0]) if args else ROOT / 'recomplauncher.json'
    notes = []
    errs = check(json.loads(path.read_text(encoding='utf-8')), schema, ROOT, '--require-schema' in sys.argv, notes)
    for n in notes:
        print(f'note: {n}')
    for e in errs:
        print(f'{path.name}: {e}')
    print(f'check_recomplauncher: {path.name}: {len(errs)} problem(s)')
    return 1 if errs else 0


if __name__ == '__main__':
    sys.exit(main())

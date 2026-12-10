#!/usr/bin/env python3
"""[UIT 0540] tools/check_ui_paths.py: every "Tab > Section > Group > Setting" the project quotes resolves to a place the
launcher shows (launcher/settings.ini plus its own buttons), and the checker itself tells good paths from bad ones."""
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import check_ui_paths as C  # noqa: E402

fails = 0


def check(cond, what):
    global fails
    if not cond:
        fails += 1
        print('FAIL', what)


rows = C.schema()
places = C.tree(rows)
by = {r['key']: r for r in rows}

# 1. the schema: known tabs, a group for every setting, no setting named twice inside one group
check(all(r.get('tab') in C.TABS.values() for r in rows), 'every setting on a known tab')
check(all(r.get('group') and r.get('name') for r in rows), 'every setting has a group and a name')
seen = set()
for r in rows:
    k = (r['tab'], r['section'], r['group'], r['name'])
    check(k not in seen, f'{k} twice')
    seen.add(k)

# 2. the checker on known text
def bad(text):
    return [ok for _, _, ok, rest in C.find_paths(text, places) if not ok or rest.lstrip().startswith(('+', '(folded)', '>'))]

up = by['TOTK_UPSCALER']
good = f"{up['tab']} > {C.shown_group(up, rows)} > {up['name']}: AMD FSR 1"
check(not bad(good), 'a real setting path resolves: ' + good)
check(not bad('see About > Rebuild the game.'), 'a launcher button resolves')
check(bad('Graphics > No such group > Upscaler'), 'an unknown group is caught')
check(bad(f"{up['tab']} > {C.shown_group(up, rows)} > Upscale method"), 'an unknown setting is caught')
check(bad('Performance > CPU+ > GPU command threads'), 'an old group is caught')
pm = by['TOTK_PRESENT_MODE']
wrapped = f"{pm['tab']} > {C.shown_group(pm, rows)} >\n// {pm['name']}"
check(not bad(wrapped), 'a path wrapped onto a comment line resolves')
if pm.get('folded'):
    check(bad(f"{pm['tab']} > {pm['group']}+ > {pm['name']}"), 'the "+" spelling of a folded group is caught')
check(C.folded_label('Shaders') == 'More shader settings' and C.folded_label('Display') == 'More display settings',
      'folded labels as launcher/main.cpp emit_groups writes them')

# 3. every expert or developer setting sits in a folded section or group (the first screen of a tab stays calm)
for r in rows:
    if r['group'] in ('Threads and cores', 'GPU command recording', 'Memory pool copies', 'Game code') or \
            r['tab'] == 'Advanced' and r['section'] == 'Developer tools':
        check(r['section'] in ('Expert tuning', 'Developer tools'), f"{r['key']} inside a folded section")

# 4. the project's own text
problems = C.check(C.scan_files(), rows)
for p in problems: print('unresolved:', p)
check(not problems, 'every quoted launcher path resolves')

print('test_ui_paths:', 'ok' if not fails else f'{fails} failure(s)')
sys.exit(1 if fails else 0)

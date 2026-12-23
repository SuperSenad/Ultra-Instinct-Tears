#!/usr/bin/env python3
"""Check that every launcher path the project quotes ("Tab > Group > Setting", "Tab > Section > Group > Setting",
"Tab > Group", "About > Rebuild the game", ...) names a place the launcher really shows (UIT 0540).

The launcher builds its tabs from launcher/settings.ini (tab / section / group / name per setting) plus a few buttons of
its own (launcher/main.cpp: Play, Mods, Saves, About). A path starts with a tab name followed by " > "; each further
segment must be a section, group or setting name of that tab, in that order, and may end with ": value" or any other
text. Groups ending in "+" (folded) are named without the "+".

usage: python3 tools/check_ui_paths.py [--all] [FILE ...]     (default: scan_files(); exit 1 when a path does not resolve)
launcher/fixed-settings.ini is not scanned: its middle column is where a removed setting used to be.
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
TABS = {'graphics': 'Graphics', 'performance': 'Performance', 'game': 'Game', 'mods': 'Mods', 'saves': 'Saves',
        'advanced': 'Advanced'}
# The launcher's own items (not settings): launcher/main.cpp build_items / about_tab / the Mods tab and its dialogs.
EXTRA = {
    'Play': ['Play', 'Play with log', 'Recommended for this PC', 'Reset all settings', 'Open game folder', 'Quit'],
    'About': ['Open game folder', 'Open ultrainstincttears.cfg', 'Open logs folder', 'Open save backups', 'Install update',
              'Install update > Restart launcher', 'Install update > Play', 'Rebuild the game', 'Report a problem', 'Faster game code (PGO)', 'Compare benchmarks',
              'PGO button'],
    'Mods': ['Disable Mods', 'Enable Mods', 'Install from a file', 'Install a mod folder', 'Turn all mods on',
             'Open the mods folder'],
    'Saves': ['Save editor', 'Slots'],
}
# What players and testers read: the launcher's own text, the docs, the issue templates, the overlay (its rows quote
# their launcher place), and the messages setup, the updater and the mod installer print. Code comments elsewhere may
# name settings that were retired (launcher/fixed-settings.ini) by their old place; --all lists those too.
SCAN_GLOBS = ['launcher/settings.ini', 'launcher/*.cpp', 'launcher/*.h', 'launcher/*.inc', '*.md', 'docs/*.md',
              '.github/**/*.yml', 'src/host/uit_overlay.c', 'src/host/uit_overlay.h', 'src/host/overlay_live.c',
              'tools/setup.py', 'tools/update.py', 'tools/report.py', 'tools/mods.py', 'tools/warm_shaders.py',
              'tools/game_package.py', 'tools/check_release_notes.py']
ALL_GLOBS = SCAN_GLOBS + ['src/**/*.c', 'src/**/*.h', 'tools/**/*.py', 'tools/tests/*.c', 'tools/tests/*.cpp']
SKIP = {'launcher/fixed-settings.ini', 'tools/check_ui_paths.py', 'tools/tests/test_ui_paths.py'}


def scan_files(globs=None):
    out = []
    for g in globs or SCAN_GLOBS:
        for p in sorted(ROOT.glob(g)):
            rel = p.relative_to(ROOT).as_posix()
            if rel not in SKIP and rel not in out: out.append(rel)
    return out
START = re.compile(r'(?<![A-Za-z])(Play|Graphics|Performance|Game|Mods|Saves|Advanced|About) >\s+')


def schema(path=None):
    """[{key, tab, section, group, name}] from settings.ini (tab as shown: "Graphics")"""
    out, cur = [], None
    for line in (path or ROOT / 'launcher' / 'settings.ini').read_text(encoding='utf-8').splitlines():
        m = re.match(r'^\[([^\]]+)\]\s*$', line)
        if m:
            cur = {'key': m.group(1), 'section': ''}
            out.append(cur)
            continue
        m = re.match(r'^(\w+)\s*=\s*(.*)$', line)
        if m and cur is not None and m.group(1) in ('tab', 'section', 'group', 'name'):
            v = m.group(2).strip()
            if m.group(1) == 'tab': v = TABS.get(v, v)
            if m.group(1) == 'group':
                cur['folded'] = v.endswith('+')
                v = v[:-1] if v.endswith('+') else v
            cur.setdefault(m.group(1), v) if m.group(1) != 'section' else cur.__setitem__('section', v)
    return out


def folded_label(group):
    """launcher/main.cpp emit_groups: the folded part of a group that also has a visible part reads "More <group> settings"
    (first letter lowercased; a plural "s" dropped: "Shaders" -> "More shader settings")"""
    low = group[:1].lower() + group[1:]
    if len(low) > 2 and low.endswith('s') and low[-2] != 's': low = low[:-1]
    return 'More ' + low + ' settings'


def shown_group(r, rows):
    """the group's heading as the launcher shows it"""
    if r.get('folded') and any(o['tab'] == r['tab'] and o['section'] == r['section'] and o['group'] == r['group'] and
                               not o.get('folded') for o in rows):
        return folded_label(r['group'])
    return r['group']


def tree(rows):
    """{tab: set of valid segment tuples} (every prefix of a real place, without the tab)"""
    t = {}
    for r in rows:
        s = t.setdefault(r['tab'], set())
        chain = ([r['section']] if r['section'] else []) + [shown_group(r, rows), r['name']]
        for i in range(1, len(chain) + 1): s.add(tuple(chain[:i]))
    for tab, items in EXTRA.items():
        s = t.setdefault(tab, set())
        for it in items:
            p = tuple(it.split(' > '))
            for i in range(1, len(p) + 1): s.add(p[:i])
    return t


_SEG = {}
SEP = re.compile(r'\s*>[ \t]*(?:\r?\n[ \t]*(?://|#)?[ \t]*)?(?=\S)')


def seg_re(name):
    """a segment as written in text: spaces may be a line break (plus a comment marker), markdown ** around it"""
    if name not in _SEG:
        body = r'\s+(?:(?://|#)\s*)?'.join(re.escape(w) for w in name.split(' '))
        _SEG[name] = re.compile(r'(?:\*\*)?' + body + r'(?:\*\*)?')
    return _SEG[name]


def find_paths(text, places):
    """yield (offset, segments, ok, rest): each path in text; ok = it resolves; rest = the text after the last segment"""
    done = 0
    for m in START.finditer(text):
        if m.start() < done: continue   # "Game > Saves > ...": "Saves" is a group here, not a tab
        tab, pos = m.group(1), m.end()
        valid = places.get(tab, set())
        segs = []
        while True:
            nexts = sorted({p[len(segs)] for p in valid if len(p) > len(segs) and tuple(p[:len(segs)]) == tuple(segs)},
                           key=len, reverse=True)
            hit = None
            for n in nexts:   # a name may wrap onto the next line (a comment's "//" or "#" there is skipped)
                m2 = seg_re(n).match(text, pos)
                if m2 and (m2.end() >= len(text) or not text[m2.end()].isalnum()):
                    hit, end = n, m2.end()
                    break
            if hit is None:   # nothing after "Tab > " or after a further " > ": not a place the launcher shows
                done = pos
                yield m.start(), [tab] + segs, False, text[pos:pos + 60]
                break
            segs.append(hit)
            pos = end
            sep = SEP.match(text, pos)
            if sep: pos = sep.end()
            else:
                done = pos
                yield m.start(), [tab] + segs, True, text[pos:pos + 60]
                break


def check(files, rows=None):
    places = tree(rows or schema())
    bad = []
    for f in files:
        p = ROOT / f if not pathlib.Path(f).is_absolute() else pathlib.Path(f)
        if not p.is_file(): continue
        text = p.read_text(encoding='utf-8', errors='replace')
        joins = []   # (offset in the joined text, newlines removed there)
        if p.suffix in ('.c', '.cpp', '.h', '.inc', '.py'):   # "...Advanced > "  "Updates and reports": one string
            parts, last, cut = [], 0, 0
            q = '"' if p.suffix != '.py' else '[\'"]'
            for m in re.finditer(q + r'[ \t]*\r?\n[ \t]*' + q, text):
                parts.append(text[last:m.start()])
                cut += m.end() - m.start()
                joins.append((m.start() - cut + (m.end() - m.start()), m.group(0).count('\n')))
                last = m.end()
            text = ''.join(parts) + text[last:]
        for off, segs, ok, rest in find_paths(text, places):
            # a path that stops at the tab, or one that stops before a further " > " it could not follow
            if not ok or re.match(r'(\+|\s*\(folded\))?\s*> ', rest):
                line = text.count('\n', 0, off) + 1 + sum(n for o, n in joins if o <= off)
                bad.append(f'{f}:{line}: {" > ".join(segs)} > {rest.splitlines()[0] if rest else ""}'.rstrip())
    return bad


def main(argv):
    args = [a for a in argv[1:] if a != '--all']
    files = args or scan_files(ALL_GLOBS if '--all' in argv else None)
    bad = check(files)
    for b in bad: print('check_ui_paths:', b)
    print(f'check_ui_paths: {len(files)} file(s), {len(bad)} path(s) that do not resolve')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))

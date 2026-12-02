#!/usr/bin/env python3
"""[UIT 0377] Lint release notes before they go on GitHub (the launcher's "Update available" dialog shows their top).

usage: python3 tools/check_release_notes.py NOTES.md [--allow-unicode] [--preview]
Fails (exit 1) on:
  * a hard-wrapped paragraph or list item: a line that runs on into the next non-blank line. Write each paragraph and
    each list item as one long line (GitHub and the launcher wrap it). A line ending in two spaces or a backslash is a
    deliberate break and is allowed; so are code fences and tables.
  * a character outside ASCII: launchers before 0377 read the notes through the Windows code page, so an en dash shows
    as '?' and a character the code page lacks (an arrow) stops the update check. --allow-unicode makes it a warning.
  * [UIT 0495] no installer first: the first "## " section must be "## Download and run the installer" and name
    UltraInstinctTears-Setup.exe (attached to the release, first); the source zip may only come up after it, as the
    alternative (the checksum line aside). --no-installer turns this off for notes that are not a release's.
Warns when there is no "SHA-256 (<zip>): <hex>" line (the updater checks the download against it) and when the first
block is not a "# " title. --preview prints what the launcher shows (both the 0377 blocks and the older plain form).
See RELEASING.md."""
import argparse
import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

BLOCK_START = re.compile(r'\s*(#{1,6}\s|[-*+]\s|\d{1,3}[.)]\s|>|\||```|~~~|<!--|([-*_])(\s*\2){2,}\s*$)')


INSTALLER_HEADING = '## Download and run the installer'
INSTALLER = 'UltraInstinctTears-Setup.exe'


def installer_problems(lines):
    """[UIT 0495] installer-first releases: the errors, each naming a line"""
    heads = [(i, ln.strip()) for i, ln in enumerate(lines) if re.match(r'##\s', ln.strip())]
    if not heads or not heads[0][1].lower().startswith(INSTALLER_HEADING.lower()):
        where = f'line {heads[0][0] + 1} ("{heads[0][1][:40]}")' if heads else 'no "## " section'
        return [f'{where}: the first section must be "{INSTALLER_HEADING}", with the steps for {INSTALLER} (RELEASE-NOTES-STYLE.md)']
    start = heads[0][0]
    end = next((i for i, _ in heads[1:]), len(lines))
    errors = []
    if not any(INSTALLER in ln for ln in lines[start:end]):
        errors.append(f'line {start + 1}: the installer section does not name {INSTALLER}')
    for i, ln in enumerate(lines[:start]):
        if 'UltraInstinctTears-src.zip' in ln and not re.search(r'(?i)sha-?256', ln):
            errors.append(f'line {i + 1}: the source zip comes up before the installer steps; put it lower down, as the alternative')
    return errors


def lint(text, allow_unicode=False, require_installer=True):
    """(errors, warnings) as lists of strings, each naming a line."""
    errors, warnings = [], []
    lines = text.replace('\r\n', '\n').split('\n')
    fence = comment = False
    for i, line in enumerate(lines):
        n = i + 1
        t = line.strip()
        bad = sorted({c for c in line if ord(c) > 127})
        if bad:
            msg = f'line {n}: non-ASCII {" ".join(repr(c) for c in bad)} (older launchers show "?" or fail the update check)'
            (warnings if allow_unicode else errors).append(msg)
        if t.startswith('```') or t.startswith('~~~'):
            fence = not fence
            continue
        if '<!--' in t and '-->' not in t:
            comment = True
        if comment:
            comment = '-->' not in t or t.endswith('<!--')
            continue
        if fence or not t or t.startswith('|') or re.match(r'#{1,6}\s', t):
            continue
        if re.fullmatch(r'([-*_])(\s*\1){2,}', t):
            continue
        nxt = lines[i + 1] if i + 1 < len(lines) else ''
        if not nxt.strip() or BLOCK_START.match(nxt):
            continue
        if line.endswith('  ') or line.endswith('\\'):
            continue   # a deliberate line break
        errors.append(f'line {n}: hard-wrapped: it runs on into line {n + 1} ("{nxt.strip()[:40]}..."); join them into one line')
    if require_installer:
        errors += installer_problems(lines)
    if not re.search(r'(?im)^.*sha-?256.*\b[0-9a-f]{64}\b', text):
        warnings.append('no "SHA-256 (UltraInstinctTears-src.zip): <hex>" line: the updater then checks only the .sha256 asset')
    first = next((ln.strip() for ln in lines if ln.strip() and not ln.strip().startswith('<!--')), '')
    if first and not first.startswith('# '):
        warnings.append('the first line is not a "# " title: the dialog shows the top of the notes first')
    return errors, warnings


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('notes', type=pathlib.Path)
    ap.add_argument('--allow-unicode', action='store_true')
    ap.add_argument('--preview', action='store_true')
    ap.add_argument('--no-installer', action='store_true', help='not a release: no installer section needed')
    a = ap.parse_args()
    text = a.notes.read_text(encoding='utf-8')
    errors, warnings = lint(text, a.allow_unicode, not a.no_installer)
    for w in warnings:
        print(f'{a.notes}: warning: {w}')
    for e in errors:
        print(f'{a.notes}: error: {e}')
    if a.preview:
        import update
        md, cut = update.notes_text(text, markdown=True)
        print('---- the launcher (0377 and later) shows:\n' + md + ('\n[Full notes on the release page]' if cut else ''))
        print('---- older launchers show (as plain text):\n' + update.notes_text(text))
    if errors:
        print(f'{a.notes}: {len(errors)} problem(s); see RELEASING.md')
        return 1
    print(f'{a.notes}: ok')
    return 0


if __name__ == '__main__':
    sys.exit(main())

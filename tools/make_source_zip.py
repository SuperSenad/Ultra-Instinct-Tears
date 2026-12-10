"""Make the source package the launcher's updater installs: <out>/UltraInstinctTears-src.zip of HEAD with VERSION.txt.

usage: python tools/make_source_zip.py [--out ..] [--version 0.0.0-fps] [--name UltraInstinctTears-src.zip]
[UIT 0157] A plain "git archive" has no VERSION.txt (it is not tracked): installed over a folder, the folder's old
VERSION.txt stayed and the folder, launcher and exe went on naming the previous version (the 843a8f7 zip said cc3add4).
This adds "UltraInstinctTears/VERSION.txt" with HEAD's commit. Refuses a dirty tree: the package must be the commit it names.
[UIT 0282] For a GitHub release (RELEASING.md): the version defaults to HEAD's tag vX.Y.Z (else 0.0.0-fps), and
<zip>.sha256 is written next to the zip ("<sha256>  UltraInstinctTears-src.zip", the sha256sum format): attach both to
the release; the launcher's updater checks the download against it.
[UIT 0377] --notes FILE: lint the release notes first (tools/check_release_notes.py: no hard-wrapped paragraphs, ASCII
only) and make nothing when they fail.
[UIT 0433] --setup: also make UltraInstinctTears-Setup.exe (tools/build_installer.py: the Windows launcher with this
package inside), the file a new player downloads. --cxx / --rc / --sdl go to tools/build_launcher.py (a cross build).
[UIT 0541] --setup also makes UltraInstinctTears-v<version>-Windows-x64.zip (tools/make_rl_zip.py), the file RecompLauncher installs.
"""
import argparse
import hashlib
import pathlib
import subprocess
import sys
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import version  # noqa: E402


def git(*a):
    return subprocess.run(['git', *a], cwd=ROOT, capture_output=True, text=True, check=True).stdout.strip()


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--out', default=str(ROOT.parent))
    ap.add_argument('--version', default=None, help='default: the tag vX.Y.Z on HEAD, else 0.0.0-fps')
    ap.add_argument('--name', default='UltraInstinctTears-src.zip')
    ap.add_argument('--notes', type=pathlib.Path, help='[UIT 0377] the release notes: linted first, nothing is made if they fail')
    ap.add_argument('--setup', action='store_true', help='[UIT 0433] also make UltraInstinctTears-Setup.exe (the first-time installer)')
    ap.add_argument('--cxx', help='--setup: as tools/build_launcher.py --cxx')
    ap.add_argument('--rc', help='--setup: as tools/build_launcher.py --rc')
    ap.add_argument('--sdl', help='--setup: as tools/build_launcher.py --sdl')
    a = ap.parse_args()
    if a.notes:
        import check_release_notes
        errors, warnings = check_release_notes.lint(a.notes.read_text(encoding='utf-8'))
        for w in warnings:
            print(f'{a.notes}: warning: {w}')
        if errors:
            sys.exit('\n'.join(f'{a.notes}: error: {e}' for e in errors) + '\nmake_source_zip: fix the release notes first (RELEASING.md)')
    if a.setup and a.sdl:   # [UIT 0542] release builds use the builder's SDL3 (see RELEASING.md)
        sys.exit('make_source_zip: --sdl is not for release packages: the release launcher uses the builder\'s SDL3. Leave --sdl out.')
    a.version = a.version or version.release() or '0.0.0-fps'
    if git('status', '--porcelain', '--untracked-files=no'):
        sys.exit('make_source_zip: the working tree has changes: commit them first')
    commit = git('rev-parse', '--short=7', 'HEAD')
    out = pathlib.Path(a.out) / a.name
    out.parent.mkdir(parents=True, exist_ok=True)   # --out dist (RELEASING.md)
    tmp = out.with_name(out.name + '.tmp')
    subprocess.run(['git', 'archive', '--format=zip', '--prefix=UltraInstinctTears/', 'HEAD', '-o', str(tmp)], cwd=ROOT, check=True)
    with zipfile.ZipFile(tmp, 'a', zipfile.ZIP_DEFLATED) as z:
        if 'UltraInstinctTears/VERSION.txt' not in z.namelist():
            z.writestr('UltraInstinctTears/VERSION.txt', version.version_txt(a.version, commit))
    tmp.replace(out)
    h = hashlib.sha256()
    with open(out, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    side = out.with_name(out.name + '.sha256')
    side.write_text(f'{h.hexdigest()}  {out.name}\n', encoding='ascii', newline='\n')
    print(f'{out}: {version.version_txt(a.version, commit).strip()}')
    print(f'{side}: {h.hexdigest()}')
    if a.setup:   # [UIT 0433]
        import build_installer
        build_installer.make(out, out.parent, cxx=a.cxx, rc=a.rc, sdl=a.sdl)
        import make_rl_zip   # [UIT 0541] RecompLauncher's file: the same Windows launcher (before the package was appended), the package, recomplauncher.json
        make_rl_zip.make(out, ROOT / 'build' / 'launcher' / 'setup-launcher.exe', out.parent)


if __name__ == '__main__':
    main()

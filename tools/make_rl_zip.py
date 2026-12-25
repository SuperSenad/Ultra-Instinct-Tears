"""[UIT 0541] Make UltraInstinctTears-v<version>-Windows-x64.zip: the release file RecompLauncher installs.

usage: python3 tools/make_rl_zip.py --zip dist/UltraInstinctTears-src.zip --launcher build/launcher/setup-launcher.exe [--out DIR]
       python3 tools/make_source_zip.py --out dist --setup     (RELEASING.md: makes this one too)

RecompLauncher never runs an installer (docs/DEVELOPERS.md "Releases that install cleanly": a portable zip, one folder on top is
fine, the system and processor in the name, recomplauncher.json at the top next to the program). This is the source package
(tools/make_source_zip.py) without its UltraInstinctTears/ folder on top, plus the Windows launcher as
UltraInstinctTearsLauncher.exe: the one program RecompLauncher starts (and uit-meshcodec.exe, which it uses for the armor models). Its setup step is that launcher with --prepare, which
builds the game on the player's PC from tools/ (recomplauncher.json: prepare). Nothing from the game is in it.
Also writes <zip>.sha256 (the sha256sum format). The notes at the end of the run say what was checked."""
import argparse
import hashlib
import json
import pathlib
import re
import sys
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
TOP = 'UltraInstinctTears/'
LAUNCHER = 'UltraInstinctTearsLauncher.exe'
HELPER = 'uit-meshcodec.exe'   # [UIT 0585] unpacks the armor models for the save editor; the launcher here is not built again, so it ships too
MANIFEST = 'recomplauncher.json'


def version_of(z):
    """'1.2.1' from VERSION.txt in the source package ('Ultra Instinct Tears 1.2.1 (commit abc1234)')."""
    t = z.read(TOP + 'VERSION.txt').decode('ascii', 'replace').split()
    if len(t) < 4 or t[:3] != ['Ultra', 'Instinct', 'Tears']:
        sys.exit(f'make_rl_zip: VERSION.txt is not "Ultra Instinct Tears <version> (commit <sha>)": {" ".join(t)!r}')
    return t[3].lstrip('v')


def make(src_zip, launcher, out_dir):
    src_zip, launcher, out_dir = pathlib.Path(src_zip), pathlib.Path(launcher), pathlib.Path(out_dir)
    if not launcher.is_file():
        sys.exit(f'make_rl_zip: {launcher} is not there: build the Windows launcher first (tools/build_launcher.py --target windows)')
    helper = launcher.with_name(HELPER)   # tools/build_launcher.py puts it next to the launcher
    if not helper.is_file():
        sys.exit(f'make_rl_zip: {helper} is not there: tools/build_launcher.py did not build it (its output says why)')
    with zipfile.ZipFile(src_zip) as zin:
        version = version_of(zin)
        names = [i for i in zin.infolist() if i.filename.startswith(TOP) and i.filename != TOP]
        if TOP + MANIFEST not in zin.namelist():
            sys.exit(f'make_rl_zip: {MANIFEST} is not in the source package: commit it first')
        out = out_dir / f'UltraInstinctTears-v{re.sub("-g[0-9a-f]+$", "", version)}-Windows-x64.zip'   # [UIT 0597] 1.3.4-1-g1234567 is 1.3.4-1
        out_dir.mkdir(parents=True, exist_ok=True)
        tmp = out.with_name(out.name + '.tmp')
        with zipfile.ZipFile(tmp, 'w', zipfile.ZIP_DEFLATED) as zout:
            stamp = zin.getinfo(TOP + MANIFEST).date_time
            zi = zipfile.ZipInfo(MANIFEST, stamp)   # first: the file RecompLauncher looks for
            zi.compress_type, zi.external_attr = zipfile.ZIP_DEFLATED, 0o100644 << 16
            zout.writestr(zi, zin.read(TOP + MANIFEST))
            for name, file in ((LAUNCHER, launcher), (HELPER, helper)):
                zi = zipfile.ZipInfo(name, stamp)
                zi.compress_type, zi.external_attr = zipfile.ZIP_DEFLATED, 0o100755 << 16
                zout.writestr(zi, file.read_bytes())
            for info in names:
                rel = info.filename[len(TOP):]
                if rel in (MANIFEST, LAUNCHER, HELPER):
                    continue
                ni = zipfile.ZipInfo(rel, info.date_time)
                # the source package is written with DOS attributes; a Unix unzip would make those folders unreadable
                if rel.endswith('/'):
                    ni.compress_type, ni.external_attr = zipfile.ZIP_STORED, (0o40755 << 16) | 0x10
                    zout.writestr(ni, b'')
                else:
                    ni.compress_type, ni.external_attr = info.compress_type, 0o100644 << 16
                    zout.writestr(ni, zin.read(info.filename))
    tmp.replace(out)
    h = hashlib.sha256()
    with open(out, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    side = out.with_name(out.name + '.sha256')
    side.write_text(f'{h.hexdigest()}  {out.name}\n', encoding='ascii', newline='\n')
    # what RecompLauncher will read, checked as it is in the zip
    with zipfile.ZipFile(out) as z:
        top = [n for n in z.namelist() if '/' not in n.rstrip('/')]
        for need in (MANIFEST, LAUNCHER, HELPER, 'VERSION.txt'):
            if need not in top:
                sys.exit(f'make_rl_zip: {need} is not at the top of {out.name}')
        import check_recomplauncher
        notes = []
        errs = check_recomplauncher.check(json.loads(z.read(MANIFEST)), notes=notes)
        if errs:
            sys.exit('make_rl_zip: recomplauncher.json in the zip has problems:\n' + '\n'.join(errs))
        for n in notes:
            print(f'make_rl_zip: note: {n}')
    print(f'{out}: {out.stat().st_size / (1 << 20):.1f} MB (version {version}; {MANIFEST} and {LAUNCHER} at the top)')
    print(f'{side}: {h.hexdigest()}')
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--zip', required=True, help='the source package (tools/make_source_zip.py)')
    ap.add_argument('--launcher', required=True, help='the Windows launcher, without a package appended')
    ap.add_argument('--out', help='default: next to the source package')
    a = ap.parse_args()
    make(a.zip, a.launcher, a.out or pathlib.Path(a.zip).parent)


if __name__ == '__main__':
    main()

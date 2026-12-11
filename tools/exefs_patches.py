"""[UIT 0479] ExeFS code patches of the mods (.ips, IPS32, IPSwitch .pchtxt) for the game's main, built into the game.

The game's code is translated ahead of time, so a patch file cannot change it while the game runs. Instead the
update's translation step (tools/setup.py step_lift) gathers the patch files of the mods that are on, in load order,
into one list of byte writes; the translator applies them to main's image before it reads the code
(tools/lifter/nso.py, TOTK_EXEFS_PATCHES) and keeps a copy in the game (generated/main/main_exefs_patches.c), which
the loader writes into main's memory at start, before relocation (src/runtime/loader.c), so data the files change
(constants, tables) changes too. Turning such a mod on or off, or adding one, makes the next update translate again.

    python tools/exefs_patches.py --exefs <exefs dir> --mods <mods dir> --out <patch list> [--status <file>]

Files: <mod>/exefs/*.ips|*.pchtxt (and atmosphere/contents/<title>/exefs, atmosphere/exefs_patches/<name>/, or any
folder of the mod but romfs). A file is for main when its build id matches: an IPS file's name, a pchtxt's @nsobid line (trailing zeros may be left out).
Offsets as emulators read them: IPS offsets count the 0x100-byte NSO header; a pchtxt offset adds its
@flag offset_shift first. Where mods write the same byte, the one higher in the load order wins.

Patch list (--out): "# uit-exefs-patches 1 <build id>" then one write per line: <offset in main's image, hex>
<bytes, hex> <mod>. No line when nothing applies (the file still holds the header). --status: one line per patch
file, tab separated: <mod> <path in mod> <used|other-version|bad> <bytes or reason>. UIT's own code; the approach
(a rebuild for code patches) follows totk-pc-recomp's docs/mods.md.
"""
import argparse
import pathlib
import re
import struct
import sys

NSO_HEADER = 0x100
HEADER = 'uit-exefs-patches 1'


def parse_ips(data):
    """[(offset as in the file, bytes)] of an IPS or IPS32 file; ValueError when damaged."""
    if data.startswith(b'IPS32'):
        at, wide, end = 5, True, b'EEOF'
    elif data.startswith(b'PATCH'):
        at, wide, end = 5, False, b'EOF'
    else:
        raise ValueError('not an IPS file')
    out = []
    while True:
        if data[at:at + len(end)] == end and (at + len(end) == len(data) or len(data) - at - len(end) <= 4):
            return out   # (an IPS file may carry a 3-byte truncation size after EOF)
        n_off = 4 if wide else 3
        if at + n_off + 2 > len(data):
            raise ValueError('IPS file ends inside a record')
        off = int.from_bytes(data[at:at + n_off], 'big')
        size = struct.unpack_from('>H', data, at + n_off)[0]
        at += n_off + 2
        if size:
            if at + size > len(data):
                raise ValueError('IPS record past the end of the file')
            out.append((off, data[at:at + size]))
            at += size
        else:   # RLE: count, value
            if at + 3 > len(data):
                raise ValueError('IPS RLE record past the end of the file')
            count = struct.unpack_from('>H', data, at)[0]
            out.append((off, bytes([data[at + 2]]) * count))
            at += 3


def parse_pchtxt(text):
    """(build id or '', [(offset as emulators count it, bytes)]) of an IPSwitch file; ValueError when damaged."""
    bid, shift, on, out = '', 0, False, []
    for n, raw in enumerate(text.splitlines(), 1):
        line = raw.split('//')[0].strip()
        if not line or line.startswith('#'):
            continue
        low = line.lower()
        if low.startswith('@nsobid-'):
            bid = low[len('@nsobid-'):].strip()
        elif low.startswith('@flag'):
            f = line.split()
            if len(f) >= 3 and f[1].lower() == 'offset_shift':
                shift = int(f[2], 0)
        elif low.startswith('@enabled'):
            on = True
        elif low.startswith('@disabled'):
            on = False
        elif low.startswith('@stop'):
            break
        elif line.startswith('@'):
            continue   # other flags (print_values, ...)
        elif on:
            m = re.match(r'^([0-9A-Fa-f]+)\s+(?:"((?:[^"\\]|\\.)*)"|([0-9A-Fa-f]+))\s*$', line)
            if not m:
                raise ValueError(f'line {n}: not "<offset> <hex bytes>" or a quoted string')
            if m.group(2) is not None:
                val = m.group(2).encode('utf-8').decode('unicode_escape').encode('latin-1')
            else:
                if len(m.group(3)) % 2:
                    raise ValueError(f'line {n}: an odd number of hex digits')
                val = bytes.fromhex(m.group(3))
            out.append((int(m.group(1), 16) + shift, val))
    return bid, out


def same_build(a, b):
    a, b = a.lower().rstrip('0'), b.lower().rstrip('0')
    return bool(a) and a == b


def read_order(md):
    """[(name, on)] as tools/mods.py read_order (unlisted folders first and on; then the file's order, top first)."""
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
    import mods   # noqa: E402
    return mods.read_order(md)


def patch_files(mod):
    """(path in the mod, file) of one mod folder's .ips / .pchtxt files, sorted by path: in exefs/ (also under
    atmosphere/contents/<title>/), atmosphere/exefs_patches/<name>/, or anywhere outside a romfs folder, as the Mods tab
    finds them (src/host/modfs.c). Which ones are for main is the build id's call."""
    out = []

    def walk(d, depth):
        if depth > 5:
            return
        for f in sorted(d.iterdir(), key=lambda p: p.name.lower()):
            if f.is_dir():
                if f.name.lower() not in ('romfs', 'cheats'):
                    walk(f, depth + 1)
            elif f.is_file() and f.suffix.lower() in ('.ips', '.pchtxt'):
                out.append((f.relative_to(mod).as_posix(), f))
    walk(mod, 0)
    return out


def builtin_sites():
    """Offsets in main of the instructions UIT's own patches replace (tools/lifter/patches.py): a file that writes
    there would stop the lift (each of them checks the game's own word), so such a file is left out."""
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent / 'lifter'))
    try:
        import patches   # noqa: E402
    except Exception:
        return set()
    return {a - patches.MAIN for a in patches.PATCHES}


def gather(build_id, size, mods_dir, order=None, builtin=()):
    """(writes {offset: (byte, mod)}, status lines) for the mods that are on; order: [(name, on)] top first;
    builtin: offsets of instructions UIT patches itself (builtin_sites)."""
    order = read_order(mods_dir) if order is None else order
    image, status = {}, []
    for name, on in reversed(order):   # lowest first: a higher mod writes over it
        mod = mods_dir / name
        if not on or not mod.is_dir():
            continue
        for rel, f in patch_files(mod):
            try:
                if f.suffix.lower() == '.ips':
                    bid, recs = f.stem, parse_ips(f.read_bytes())
                else:
                    bid, recs = parse_pchtxt(f.read_text(encoding='utf-8', errors='replace'))
            except (ValueError, OSError) as e:
                status.append((name, rel, 'bad', str(e)))
                continue
            if not same_build(bid, build_id):
                status.append((name, rel, 'other-version', bid or 'no build id'))
                continue
            bad = next((o for o, v in recs if o < NSO_HEADER or o - NSO_HEADER + len(v) > size), None)
            if bad is not None:
                status.append((name, rel, 'bad', f'a write at {bad:#x} is outside main'))
                continue
            clash = next((b for b in sorted(builtin) for o, v in recs if o - NSO_HEADER < b + 4 and b < o - NSO_HEADER + len(v)), None)
            if clash is not None:
                status.append((name, rel, 'bad', f'changes an instruction Ultra Instinct Tears patches itself (main+{clash:#x}); '
                               'its own setting does this instead'))
                continue
            n = 0
            for o, v in recs:
                for i, b in enumerate(v):
                    image[o - NSO_HEADER + i] = (b, name)
                n += len(v)
            status.append((name, rel, 'used', f'{n} bytes'))
    return image, status


def runs(image):
    """[(offset, bytes, mod)] of consecutive writes of one mod."""
    out = []
    for o in sorted(image):
        b, m = image[o]
        if out and out[-1][0] + len(out[-1][1]) == o and out[-1][2] == m and len(out[-1][1]) < 256:
            out[-1][1].append(b)
        else:
            out.append((o, bytearray([b]), m))
    return [(o, bytes(v), m) for o, v, m in out]


def list_text(build_id, image):
    lines = [f'# {HEADER} {build_id}']
    lines += [f'{o:x} {v.hex()} {m.replace(" ", "_")}' for o, v, m in runs(image)]
    return '\n'.join(lines) + '\n'


def read_list(path, build_id):
    """[(offset, bytes)] of a patch list for this build id; [] when it is for another one or missing."""
    try:
        lines = pathlib.Path(path).read_text().splitlines()
    except OSError:
        return []
    if not lines or not lines[0].startswith(f'# {HEADER} ') or not same_build(lines[0].split()[-1], build_id):
        return []
    out = []
    for l in lines[1:]:
        f = l.split()
        if len(f) >= 2:
            out.append((int(f[0], 16), bytes.fromhex(f[1])))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--exefs', required=True)
    ap.add_argument('--mods', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--status')
    a = ap.parse_args()
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent / 'lifter'))
    from nso import Nso   # noqa: E402
    main_nso = Nso(str(pathlib.Path(a.exefs) / 'main'), patches=False)
    image, status = gather(main_nso.build_id, main_nso.size, pathlib.Path(a.mods), builtin=builtin_sites())
    text = list_text(main_nso.build_id, image)
    out = pathlib.Path(a.out)
    if not out.is_file() or out.read_text() != text:
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(text)
    if a.status:
        pathlib.Path(a.status).write_text(''.join('\t'.join(s) + '\n' for s in status))
    for s in status:
        print('\t'.join(s))
    print(f'exefs patches: {len(image)} bytes of main from {sum(1 for s in status if s[2] == "used")} file(s)')


if __name__ == '__main__':
    main()

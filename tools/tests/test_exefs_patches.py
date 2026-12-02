"""[UIT 0479] tools/exefs_patches.py and the lifter's use of its list (tools/lifter/nso.py): IPS / IPS32 / pchtxt
parsing, the load order (a higher mod wins a byte), other-version / damaged / out-of-range files and ones that touch
UIT's own patch sites left out, the list round trip, and a small NSO patched before its code is read.

    python tools/tests/test_exefs_patches.py      (needs lz4, as the lifter)
"""
import os
import pathlib
import struct
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
REPO = HERE.parent.parent
sys.path.insert(0, str(REPO / 'tools'))
sys.path.insert(0, str(REPO / 'tools/lifter'))
import exefs_patches as xp   # noqa: E402

fails = 0


def check(ok, what):
    global fails
    if not ok:
        fails += 1
        print('FAIL:', what)


def ips(recs, wide=False):
    out = bytearray(b'IPS32' if wide else b'PATCH')
    for off, v in recs:
        out += off.to_bytes(4 if wide else 3, 'big')
        if isinstance(v, tuple):   # RLE: (count, byte)
            out += b'\0\0' + struct.pack('>H', v[0]) + bytes([v[1]])
        else:
            out += struct.pack('>H', len(v)) + v
    return bytes(out + (b'EEOF' if wide else b'EOF'))


def nso(path, bid):
    """An uncompressed NSO: MOD0 at 0x10, an empty dynamic section, 0x2000 bytes of text."""
    text = bytearray(0x2000)
    struct.pack_into('<I', text, 4, 0x10)
    text[0x10:0x14] = b'MOD0'
    struct.pack_into('<7i', text, 0x14, 0x40, 0, 0, 0, 0, 0, 0)   # dynamic at 0x50: DT_NULL
    for i in range(0x100, 0x2000, 4):
        struct.pack_into('<I', text, i, 0xD503201F)   # nop
    hdr = bytearray(0x100)
    hdr[0:4] = b'NSO0'
    for i, (fo, mo, sz) in enumerate(((0x100, 0, len(text)), (0x100 + len(text), len(text), 0), (0x100 + len(text), len(text), 0))):
        struct.pack_into('<III', hdr, 0x10 + i * 0x10, fo, mo, sz)
        struct.pack_into('<I', hdr, 0x60 + i * 4, sz)
    hdr[0x40:0x40 + len(bid)] = bid
    path.write_bytes(bytes(hdr) + bytes(text))


def main():
    # parsing
    check(xp.parse_ips(ips([(0x100, b'\x01\x02'), (0x200, (3, 0xAA))])) == [(0x100, b'\x01\x02'), (0x200, b'\xaa' * 3)], 'IPS + RLE')
    check(xp.parse_ips(ips([(0x1000000, b'\x05')], wide=True)) == [(0x1000000, b'\x05')], 'IPS32')
    check(xp.parse_ips(ips([(0x100, b'\x01')]) + b'\x00\x10\x00') == [(0x100, b'\x01')], 'IPS truncation size after EOF')
    for bad in (b'PATCH\x00\x01', b'XXXXX', ips([(0x100, b'\x01\x02')])[:-5]):
        try:
            xp.parse_ips(bad)
            check(False, f'damaged IPS accepted: {bad!r}')
        except ValueError:
            pass
    bid, recs = xp.parse_pchtxt('@nsobid-ABCDEF00\n@flag offset_shift 0x100\n// note\n@disabled\n10 FFFFFFFF\n'
                                '@enabled\n20 1F2003D5 // nop\n30 "hi\\n"\n@stop\n40 00\n')
    check(bid == 'abcdef00' and recs == [(0x120, bytes.fromhex('1F2003D5')), (0x130, b'hi\n')], f'pchtxt: {bid} {recs}')
    for bad in ('@enabled\nzz 00\n', '@enabled\n10 ABC\n'):
        try:
            xp.parse_pchtxt(bad)
            check(False, f'damaged pchtxt accepted: {bad!r}')
        except ValueError:
            pass
    check(xp.same_build('abcd0000', 'ABCD') and not xp.same_build('', '') and not xp.same_build('abce', 'abcd'), 'build ids')

    # gathering from a mods folder
    t = pathlib.Path(tempfile.mkdtemp(prefix='uit_xp_'))
    md = t / 'mods'
    B = 'aabbccdd' + '11' * 12
    (md / 'High/exefs').mkdir(parents=True)
    (md / 'High/exefs' / f'{B.upper()}.ips').write_bytes(ips([(0x100 + 0x1000, b'\x11\x11')]))
    (md / 'Low/exefs').mkdir(parents=True)
    (md / 'Low/exefs/low.pchtxt').write_text(f'@nsobid-{B}\n@enabled\n1101 2222\n')
    (md / 'Other/exefs').mkdir(parents=True)
    (md / 'Other/exefs/0123.ips').write_bytes(ips([(0x200, b'\x33')]))
    (md / 'Off/atmosphere/exefs_patches/x').mkdir(parents=True)
    (md / 'Off/atmosphere/exefs_patches/x' / f'{B}.ips').write_bytes(ips([(0x300, b'\x44')]))
    (md / 'Far/exefs').mkdir(parents=True)
    (md / 'Far/exefs/far.pchtxt').write_text(f'@nsobid-{B}\n@enabled\n100000 00\n')
    (md / 'Clash/exefs').mkdir(parents=True)
    (md / 'Clash/exefs/c.pchtxt').write_text(f'@nsobid-{B}\n@flag offset_shift 0x100\n@enabled\n1800 00000000\n')
    (md / 'Broken/sub').mkdir(parents=True)
    (md / 'Broken/sub' / f'{B}.ips').write_bytes(b'PATCH\x00')
    (md / 'Rom/romfs').mkdir(parents=True)
    (md / 'Rom/romfs' / f'{B}.ips').write_bytes(ips([(0x400, b'\x55')]))   # inside romfs: a game file, not a patch
    order = [('High', True), ('Low', True), ('Other', True), ('Off', False), ('Far', True), ('Clash', True), ('Broken', True), ('Rom', True)]
    image, status = xp.gather(B, 0x2000, md, order, builtin={0x1800})
    st = {(s[0], s[2]) for s in status}
    check(image == {0x1000: (0x11, 'High'), 0x1001: (0x11, 'High'), 0x1002: (0x22, 'Low')}, f'higher wins: {image}')
    check(('Other', 'other-version') in st and ('Far', 'bad') in st and ('Clash', 'bad') in st and ('Broken', 'bad') in st,
          f'left out: {status}')
    check(not any(s[0] in ('Off', 'Rom') for s in status), f'an off mod / a romfs file: not read: {status}')
    check(any('patches itself' in s[3] for s in status if s[0] == 'Clash'), 'the clash says why')
    text = xp.list_text(B, image)
    check(text.splitlines()[0] == f'# uit-exefs-patches 1 {B}' and '1000 1111 High' in text and '1002 22 Low' in text, text)
    lst = t / 'list.txt'
    lst.write_text(text)
    check(xp.read_list(lst, B) == [(0x1000, b'\x11\x11'), (0x1002, b'\x22')], 'list read back')
    check(xp.read_list(lst, 'ffff') == [], 'a list for another build: nothing')
    check(xp.list_text(B, {}).count('\n') == 1, 'an empty list is the header')
    check({a for a in xp.builtin_sites()} and all(a < 0x10000000 for a in xp.builtin_sites()), 'UIT patch sites in main')

    # the lifter's NSO reader applies the list (and only for its own build)
    try:
        import nso as nsomod
    except ImportError:
        print('(NSO cases skipped: no lz4)')
    else:
        p = t / 'main'
        nso(p, bytes.fromhex(B))
        os.environ['TOTK_EXEFS_PATCHES'] = str(lst)
        n = nsomod.Nso(str(p))
        check(n.build_id == B and n.image[0x1000:0x1003] == b'\x11\x11\x22' and n.exefs_patches == [(0x1000, b'\x11\x11'), (0x1002, b'\x22')],
              f'patched before reading: {n.image[0x1000:0x1004].hex()} {n.exefs_patches}')
        n = nsomod.Nso(str(p), patches=False)
        check(n.image[0x1000:0x1004] == bytes.fromhex('1F2003D5') and not n.exefs_patches, 'patches=False: the game as it is')
        nso(p, bytes.fromhex('ee' * 16))
        n = nsomod.Nso(str(p))
        check(not n.exefs_patches, 'another build: the list is not used')
        del os.environ['TOTK_EXEFS_PATCHES']
    print('exefs patches:', 'all ok' if not fails else f'{fails} failure(s)')
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())

"""[UIT 0531] Synthetic game packages for the tests of the game-package route (tools/tests/test_game_package.py and
tools/test_installer.py): made-up keys, 0xC00-byte NCA headers encrypted with them by tools/aes128.py, tickets, PFS0 / HFS0
tables, NSP and XCI containers. Nothing here comes from a game, a console or a key dump; every value is derived from a
label hashed here."""
import hashlib
import pathlib
import struct
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import aes128  # noqa: E402
import game_package as gp  # noqa: E402

HK = hashlib.sha256(b'header').digest()                 # made-up 32-byte header key
KAK = hashlib.sha256(b'kak').digest()[:16]              # made-up key area key (application, generation 0)
TK_KEK = hashlib.sha256(b'titlekek').digest()[:16]
TITLE_KEY = hashlib.sha256(b'title').digest()[:16]      # the made-up common title key
RIGHTS = hashlib.sha256(b'rights').digest()[:16]
SECRETS = {HK.hex(), KAK.hex(), TK_KEK.hex(), TITLE_KEY.hex(), aes128.ecb_encrypt(TK_KEK, TITLE_KEY).hex()}
BASE, UPD = int(gp.TITLE_BASE, 16), int(gp.TITLE_UPDATE, 16)
KEYS_TEXT = f'header_key = {HK.hex()}\nkey_area_key_application_00 = {KAK.hex()}\ntitlekek_00 = {TK_KEK.hex()}\n# a comment\n'


def nca(title, ctype, bktr=False, rights=False, size=0xC00, gen=1, header_key=HK):
    h = bytearray(size if size >= 0xC00 else 0xC00)
    h[0x200:0x204] = b'NCA3'
    h[0x205] = ctype
    h[0x206] = gen
    h[0x207] = 0
    struct.pack_into('<Q', h, 0x208, len(h))
    struct.pack_into('<Q', h, 0x210, title)
    if rights:
        h[0x230:0x240] = RIGHTS
    if bktr:
        h[0x400 + 4] = 4
    return aes128.xts_encrypt(header_key, bytes(h[:0xC00])) + bytes(h[0xC00:])


def ticket(personalized=False):
    t = bytearray(0x140 + 0x180)
    struct.pack_into('<I', t, 0, 0x10004)
    body = 0x140
    t[body + 0x40:body + 0x50] = aes128.ecb_encrypt(TK_KEK, TITLE_KEY)
    t[body + 0x141] = 1 if personalized else 0
    t[body + 0x160:body + 0x170] = RIGHTS
    return bytes(t)


def pfs0(entries):
    names = b''
    table = b''
    off = 0
    for n, d in entries:
        table += struct.pack('<QQII', off, len(d), len(names), 0)
        names += n.encode() + b'\0'
        off += len(d)
    names += b'\0' * (-len(names) % 16)
    return b'PFS0' + struct.pack('<II', len(entries), len(names)) + b'\0\0\0\0' + table + names + b''.join(d for _, d in entries)


def hfs0(entries):
    names, table, off = b'', b'', 0
    for n, d in entries:
        table += struct.pack('<QQII', off, len(d), len(names), 0x200) + bytes(8) + bytes(32)
        names += n.encode() + b'\0'
        off += len(d)
    names += b'\0' * (-len(names) % 16)
    return b'HFS0' + struct.pack('<II', len(entries), len(names)) + b'\0\0\0\0' + table + names + b''.join(d for _, d in entries)


def xci(entries):
    secure = hfs0(entries)
    root = hfs0([('secure', secure)])
    head = bytearray(0x200)
    head[0x100:0x104] = b'HEAD'
    struct.pack_into('<Q', head, 0x130, 0x200)
    return bytes(head) + root


def base_entries(**kw):
    return [('prog.nca', nca(BASE, 0, **kw)), ('meta.cnmt.nca', nca(BASE, 1)), ('x.tik', ticket())]


def upd_entries(**kw):
    return [('prog.nca', nca(BASE, 0, bktr=True, **kw)), ('meta.cnmt.nca', nca(UPD, 1)), ('x.tik', ticket())]

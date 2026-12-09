#!/usr/bin/env python3
"""[UIT 0531] The game-package route (tools/game_package.py, setup.py --base/--update/--keys) with synthetic inputs only.

No game file, key or firmware is used or needed: the packages are small NSP/XCI files this test builds (PFS0/HFS0 tables,
tickets, and 0xC00-byte NCA headers encrypted with made-up keys by tools/aes128.py), the keys are random bytes made here,
and hactool is a stand-in script that writes made-up files. Checks:
  1. AES-128 / XTS against FIPS-197 and IEEE 1619 vectors;
  2. the key and input errors: unreadable keys, no header_key, wrong keys, keys too old, a missing or personalized
     ticket, a file that is no package, an NSZ / XCZ, a missing file, an XCI as the update;
  3. totk-pc-recomp #261: the update chosen as the base game, the base game chosen as the update, a combined package,
     another game, another title's update;
  4. the free-space message (and what is needed with the RomFS already packed);
  5. the extraction with the stand-in hactool: ExeFS first and the 1.4.3 check before the base is copied, the merge call,
     the copies and the keys' private folder removed afterwards, a hash failure named as a damaged file, the folder kept
     and reused for the same inputs;
  6. only a folder with the marker is ever removed; the player's own files are refused inside it and stay;
  7. no key (header key, key area key, title key) in any log, in the extraction folder, in setup's output or in the
     report zip (tools/report.py), even when the stand-in hactool prints one;
  8. setup.py's step_lift stamp is the same for the same exefs whichever route produced it, and the translation is not
     redone when the route changes.
"""
import contextlib
import hashlib
import io
import json
import os
import pathlib
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import zipfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import aes128  # noqa: E402
import game_package as gp  # noqa: E402

FAILS = []
COUNT = [0]


def check(cond, what):
    COUNT[0] += 1
    if not cond:
        FAILS.append(what)
        print('FAIL  ' + what)


def raises(what_id, fn, *a, **kw):
    try:
        fn(*a, **kw)
    except gp.PackageError as e:
        return e.what == what_id, f'{e.what}: {e}'
    return False, 'no error'


def expect(what_id, fn, label, *a, **kw):
    ok, got = raises(what_id, fn, *a, **kw)
    check(ok, f'{label}: wanted {what_id}, got {got}')
    return got


# ---------------------------------------------------------------- 1. the cipher
k = bytes(range(16))
check(aes128.AES128(k).encrypt_block(bytes.fromhex('00112233445566778899aabbccddeeff')).hex() == '69c4e0d86a7b0430d8cdb78070b4c55a',
      'AES-128 FIPS-197 C.1 encrypt')
check(aes128.AES128(k).decrypt_block(bytes.fromhex('69c4e0d86a7b0430d8cdb78070b4c55a')).hex() == '00112233445566778899aabbccddeeff',
      'AES-128 FIPS-197 C.1 decrypt')
check(aes128.xts_encrypt(bytes(32), bytes(32), 0, 32, False).hex() == '917cf69ebd68b2ec9b9fe9a3eadda692cd43d2f59598ed858c02c2652fbf922e',
      'XTS IEEE 1619 vector 1')
check(aes128.xts_encrypt(bytes.fromhex('11' * 16 + '22' * 16), bytes.fromhex('44' * 32), 0x3333333333, 32, False).hex() ==
      'c454185e6a16936e39334038acef838bfb186fff7480adc4289382ecd6d394f0', 'XTS IEEE 1619 vector 2')

# ---------------------------------------------------------------- synthetic packages
TMP = pathlib.Path(tempfile.mkdtemp(prefix='uit-gp-test-'))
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


def write(name, data):
    p = TMP / name
    p.write_bytes(data)
    return p


def base_entries(**kw):
    return [('prog.nca', nca(BASE, 0, **kw)), ('meta.cnmt.nca', nca(BASE, 1)), ('x.tik', ticket())]


def upd_entries(**kw):
    return [('prog.nca', nca(BASE, 0, bktr=True, **kw)), ('meta.cnmt.nca', nca(UPD, 1)), ('x.tik', ticket())]


keys = write('prod.keys', KEYS_TEXT.encode())
base_nsp = write('base.nsp', pfs0(base_entries()))
base_xci = write('base.xci', xci(base_entries()))
upd_nsp = write('upd.nsp', pfs0(upd_entries()))
upd_xci = write('upd.xci', xci(upd_entries()))

# ---------------------------------------------------------------- 2. keys and inputs
plan = gp.inspect(base_nsp, upd_nsp, keys)
check(plan.base_nca['size'] == 0xC00 and plan.update_nca['size'] == 0xC00, 'a good NSP pair is understood')
check(plan.base_nca['title_id'] == gp.TITLE_BASE, 'the base Program NCA is the base title')
plan_x = gp.inspect(base_xci, upd_nsp, keys)
check(plan_x.base_nca['size'] == 0xC00, 'an XCI base game is understood')

bad = write('bad.keys', b'header_key = zz\n')
msg = expect('keys_unreadable', gp.inspect, 'a key that is not hex', base_nsp, upd_nsp, bad)
check('zz' not in msg.split(':', 1)[1].replace('line 1', ''), 'the message does not repeat the value')
expect('keys_unreadable', gp.inspect, 'a binary keys file', base_nsp, upd_nsp, write('bin.keys', b'\xff\xfe\x00\x01'))
expect('keys_no_header_key', gp.inspect, 'no header_key', base_nsp, upd_nsp, write('nohdr.keys', f'titlekek_00 = {TK_KEK.hex()}\n'.encode()))
other = write('other.keys', ('header_key = ' + hashlib.sha256(b'another').hexdigest() + '\n').encode())
expect('keys_wrong', gp.inspect, 'keys of another console', base_nsp, upd_nsp, other)
old = write('old.keys', f'header_key = {HK.hex()}\ntitlekek_00 = {TK_KEK.hex()}\n'.encode())
expect('keys_too_old', gp.inspect, 'no key area key', base_nsp, upd_nsp, old)
newer = write('base_gen5.nsp', pfs0([('prog.nca', nca(BASE, 0, gen=6)), ('meta.cnmt.nca', nca(BASE, 1))]))
expect('keys_too_old', gp.inspect, 'a newer master key than the keys have', newer, upd_nsp, keys)
expect('ticket_missing', gp.inspect, 'rights without a ticket', base_nsp,
       write('upd_noticket.nsp', pfs0(upd_entries(rights=True)[:2])), keys)
expect('ticket_personalized', gp.inspect, 'a personalized ticket', base_nsp,
       write('upd_pers.nsp', pfs0(upd_entries()[:2] + [('x.tik', ticket(True))])), keys)
expect('not_game_file', gp.inspect, 'a file that is no package', write('junk.nsp', b'not a package at all' * 20), upd_nsp, keys)
expect('not_game_file', gp.inspect, 'a cut-off package', write('cut.nsp', base_nsp.read_bytes()[:200]), upd_nsp, keys)
expect('compressed', gp.inspect, 'an NSZ base', write('base.nsz', b'x'), upd_nsp, keys)
expect('compressed', gp.inspect, 'an XCZ base', write('base.xcz', b'x'), upd_nsp, keys)
expect('compressed', gp.inspect, 'an NSZ update', base_nsp, write('upd.nsz', b'x'), keys)
expect('input_missing', gp.inspect, 'a base that is gone', TMP / 'gone.nsp', upd_nsp, keys)
expect('update_not_nsp', gp.inspect, 'an XCI as the update', base_nsp, upd_xci, keys)

# ---------------------------------------------------------------- 3. #261
expect('update_as_base', gp.inspect, 'the update as the base game', upd_nsp, upd_nsp, keys)
expect('base_as_update', gp.inspect, 'the base game as the update', base_nsp, base_nsp, keys)
combined = write('combined.nsp', pfs0([('prog.nca', nca(BASE, 0)), ('upd.nca', nca(BASE, 0, bktr=True)),
                                       ('meta.cnmt.nca', nca(BASE, 1)), ('meta2.cnmt.nca', nca(UPD, 1)), ('x.tik', ticket())]))
expect('combined', gp.inspect, 'a base with its update in one package', combined, upd_nsp, keys)
game2 = write('game2.nsp', pfs0([('prog.nca', nca(0x0100000000001000, 0)), ('x.tik', ticket())]))
expect('not_totk', gp.inspect, 'another game as the base', game2, upd_nsp, keys)
expect('not_totk', gp.inspect, 'another game as the update', base_nsp, game2, keys)
dlc = write('dlc.nsp', pfs0([('data.nca', nca(0x0100F2C0115B7001, 2)), ('x.tik', ticket())]))
expect('not_totk', gp.inspect, 'DLC as the base', dlc, upd_nsp, keys)

# ---------------------------------------------------------------- 4. free space
need = gp.space_needed(plan)
check(need == gp.ROMFS_NEED + gp.BUILD_NEED, 'space: the RomFS plus the build when the Program NCAs are small')
check(gp.space_needed(plan, packed=True) == gp.ROMFS_NEED + plan.copy_bytes(), 'space: only the copies when the RomFS is packed')
msg = expect('disk_space', gp.check_space, 'not enough room', plan, TMP, False, 10 * 10**9)
check(f'about {need / 1e9:.0f} GB' in msg and '10 GB is free' in msg, 'the space message says how much is needed and free: ' + msg)
check(gp.check_space(plan, TMP, False, need)[0] == need, 'exactly enough room is accepted')
check(gp.check_space(plan, TMP / 'not' / 'made' / 'yet', False, need + 1)[1] == need + 1, 'a folder not made yet is measured at its parent')

# ---------------------------------------------------------------- 5. extraction with a stand-in hactool
MAIN = b'synthetic main module of the stand-in game'
MAIN_SHA = hashlib.sha256(MAIN).hexdigest()
FAKE = TMP / 'fake-hactool.py'
FAKE.write_text(r'''#!/usr/bin/env python3
import json, os, pathlib, sys
a = sys.argv[1:]
log = pathlib.Path(os.environ['FAKE_LOG'])
mode = os.environ.get('FAKE_MODE', '')
get = lambda p: next((x.split('=', 1)[1] for x in a if x.startswith(p + '=')), None)
keyfile = a[a.index('-k') + 1]
rec = dict(args=[x for x in a if not x.startswith('-k')], suppress='--suppresskeys' in a, keys_exist=os.path.isfile(keyfile),
           keyfile=keyfile, titlekeys=os.environ.get('MNG_TITLE_KEYS'), home=os.environ.get('HOME'),
           keytext=open(keyfile).read(), inputs=[os.path.getsize(x.split('=', 1)[-1]) for x in a if x.endswith('.nca')])
with open(log, 'a') as f:
    f.write(json.dumps(rec) + '\n')
print('Titlekey (Decrypted):   ' + os.environ.get('FAKE_PRINT_KEY', ''))
if get('--exefsdir'):
    d = pathlib.Path(get('--exefsdir')); d.mkdir(parents=True, exist_ok=True)
    (d / 'main').write_bytes(os.environ.get('FAKE_MAIN', '').encode())
    (d / 'main.npdm').write_bytes(b'npdm')
if get('--romfsdir'):
    if mode == 'hashfail':
        print('    Level 2 (FAIL): abc'); sys.exit(0)
    if mode == 'crash':
        sys.exit(3)
    d = pathlib.Path(get('--romfsdir')); (d / 'Pack').mkdir(parents=True, exist_ok=True)
    (d / 'Pack' / 'ZsDic.pack.zs').write_bytes(b'dic')
''')
FAKE.chmod(FAKE.stat().st_mode | stat.S_IEXEC)
os.environ['FAKE_MAIN'] = MAIN.decode()
FAKE_LOG = TMP / 'fake.log'
os.environ['FAKE_LOG'] = str(FAKE_LOG)
os.environ['FAKE_PRINT_KEY'] = TITLE_KEY.hex()    # the stand-in "leaks" a key into its own output
temp_before = {p.name for p in pathlib.Path(tempfile.gettempdir()).glob('uit-keys-*')}


def calls():
    return [json.loads(l) for l in FAKE_LOG.read_text().splitlines()] if FAKE_LOG.is_file() else []


out = TMP / 'run1' / 'game-package'
logs = TMP / 'run1' / 'logs'
lines = []
try:
    res = gp.extract(plan, FAKE, out, logs, MAIN_SHA, say=lines.append)
except gp.PackageError:
    print((logs / "game-package-romfs.log").read_text()); raise
c = calls()
check(len(c) == 2, f'two hactool runs (ExeFS, then the merge), got {len(c)}')
check(any(x.startswith('--basefake') or x == '--basefake' for x in c[0]['args']) and any(x.startswith('--exefsdir=') for x in c[0]['args']),
      'the first run takes the ExeFS of the update (--basefake, --exefsdir)')
check(any(x.startswith('--basenca=') for x in c[1]['args']) and any(x.startswith('--romfsdir=') for x in c[1]['args']),
      'the second run merges (--basenca, --romfsdir)')
check(all(x['suppress'] and x['keys_exist'] for x in c), 'hactool runs with --suppresskeys and the cleaned key file')
check(all(x['home'] == str(pathlib.Path(x['keyfile']).parent) for x in c), "hactool's home (its default key folder) is the private folder")
check('# a comment' not in c[0]['keytext'] and 'header_key' in c[0]['keytext'], 'hactool gets the name = value lines only')
check(c[1]['inputs'] == [0xC00, 0xC00], 'the Program NCAs were copied out whole')
check(not (out / gp.WORK).exists(), 'the copied NCAs are gone afterwards')
check(not pathlib.Path(c[0]['keyfile']).parent.exists(), "the keys' private folder is gone afterwards")
check({p.name for p in pathlib.Path(tempfile.gettempdir()).glob('uit-keys-*')} == temp_before, 'no uit-keys-* folder is left in the system temp')
check((out / 'exefs' / 'main').read_bytes() == MAIN and (out / 'romfs' / 'Pack' / 'ZsDic.pack.zs').is_file(), 'exefs and romfs are written')
mark = json.loads((out / gp.MARK).read_text())
check(mark['done'] is True and set(mark['source']) == {'base', 'update'}, 'the marker says what the folder was made from')
check(gp.done_already(out, plan) and not gp.done_already(out, plan_x), 'the folder is reused for the same inputs only')
gp.extract(plan, FAKE, out, logs, MAIN_SHA, say=lines.append)
check(len(calls()) == 2, 'the same inputs again: hactool is not run again')

# the wrong update version: main differs; nothing of the base game is copied
FAKE_LOG.unlink()
expect('update_not_143', gp.extract, 'an update that is not 1.4.3', plan, FAKE, TMP / 'run2' / 'gp', TMP / 'run2' / 'logs', '0' * 64, say=lines.append)
check(len(calls()) == 1 and not (TMP / 'run2' / 'gp' / gp.WORK).exists(), 'a wrong version stops after the ExeFS run and cleans up')
check({p.name for p in pathlib.Path(tempfile.gettempdir()).glob('uit-keys-*')} == temp_before, 'a failed run also removes the private folder')

os.environ['FAKE_MODE'] = 'hashfail'
expect('input_damaged', gp.extract, 'a hash check that fails', plan, FAKE, TMP / 'run3' / 'gp', TMP / 'run3' / 'logs', MAIN_SHA, say=lines.append)
check(not gp.done_already(TMP / 'run3' / 'gp', plan), 'a failed extraction is not taken as done')
os.environ['FAKE_MODE'] = 'crash'
expect('extract_failed', gp.extract, 'hactool that crashes', plan, FAKE, TMP / 'run4' / 'gp', TMP / 'run4' / 'logs', MAIN_SHA, say=lines.append)
os.environ['FAKE_MODE'] = ''

# ---------------------------------------------------------------- 6. deletion
check(gp.ours(out) and gp.remove(out) and not out.exists(), 'a folder with the marker is removed')
check(base_nsp.is_file() and upd_nsp.is_file() and keys.is_file(), "the player's NSP and keys are still there")
plain = TMP / 'someones-folder'
(plain / 'sub').mkdir(parents=True)
(plain / 'sub' / 'file').write_text('keep')
check(not gp.ours(plain) and gp.remove(plain) is False and (plain / 'sub' / 'file').is_file(), 'a folder without the marker is never removed')
inside = TMP / 'run5' / 'gp'
inside.mkdir(parents=True)
mine = inside / 'base.nsp'
mine.write_bytes(base_nsp.read_bytes())
plan_in = gp.inspect(mine, upd_nsp, keys)
expect('input_inside', gp.extract, "the player's package inside the folder it would clear", plan_in, FAKE, inside, TMP / 'run5' / 'logs', MAIN_SHA, say=lines.append)
check(mine.is_file(), 'and it was not touched')
check(gp.remove(TMP / 'nothing-here') is False, 'removing a folder that is not there is a no-op')

# ---------------------------------------------------------------- 7. no keys anywhere
text_files = [p for p in (TMP / 'run1').rglob('*') if p.is_file()]
blob = '\n'.join(p.read_text(errors='replace') for p in text_files) + '\n'.join(lines)
check(text_files and not any(s in blob for s in SECRETS), 'no key (header, key area, title key) in the logs or the output of the run')
check('<hex removed>' in (logs / 'game-package-exefs.log').read_text(), 'a key the stand-in hactool printed was removed from its log')
check(not any(s in KEYS_TEXT.replace(HK.hex(), '') for s in [HK.hex()]), 'self-check of the test: the header key is a real needle')

# ---------------------------------------------------------------- 8. setup.py: the same exefs, the same stamp
os.environ['UIT_HACTOOL'] = str(FAKE)
import setup as S  # noqa: E402

S_DATA = TMP / 'sdata'
S.DATA = S_DATA
S.STATE = S_DATA / 'setup.json'
S.EXEFS = {'main': MAIN_SHA}
S.ROOT_LOGS = None
calls_run = []
S.run = lambda cmd, what: calls_run.append(what) or 0
S.say = lambda *a, **k: None


def lift_stamp(dump, data):
    S.DATA = data
    st = {}
    r = S.step_lift(dump, st, 1)
    return st.get('lift'), r, st


folders = TMP / 'folders'
(folders / 'exefs').mkdir(parents=True)
(folders / 'exefs' / 'main').write_bytes(MAIN)
(folders / 'exefs' / 'main.npdm').write_bytes(b'npdm')
via = TMP / 'viapkg'
FAKE_LOG.unlink(missing_ok=True)
gp.extract(plan, FAKE, via / 'game-package', via / 'logs', MAIN_SHA, say=lambda *a: None)
(TMP / 'dA').mkdir()
(TMP / 'dB').mkdir()
sa, ra, state_a = lift_stamp(folders, TMP / 'dA')
sb, rb, state_b = lift_stamp(via / 'game-package', TMP / 'dB')
check(sa and sa == sb, f'step_lift stamp: identical for the same exefs from folders and from packages ({sa} / {sb})')
check(ra == 'done' and rb == 'done', 'both translate once on a fresh build')
# a player who switches routes: the state of route A, the dump of route B -> up to date
(TMP / 'dA' / 'generated' / 'main').mkdir(parents=True)
S.DATA = TMP / 'dA'
r = S.step_lift(via / 'game-package', dict(state_a), 1)
check(r == 'up to date', 'switching routes: the translation is not redone (' + r + ')')
check((TMP / 'dA' / 'exefs' / 'main').read_bytes() == MAIN, 'the code modules are taken into data\\exefs by the same copy')

# setup.py's own words and arguments
out_buf = io.StringIO()
S.say = lambda *a, **k: out_buf.write(' '.join(str(x) for x in a) + '\n')
S.GAME_PACKAGE = (base_nsp, upd_nsp, keys)
S.ROOT_BACKUP = S.ROOT
fake_root = TMP / 'fakeroot'
(fake_root / 'logs').mkdir(parents=True)
S.ROOT = fake_root
S.DATA = fake_root / 'data'
S.PACKAGE_DIR = 'game-package'
dump = fake_root / 'game-package'
S.EXEFS = {'main': MAIN_SHA}
S.from_package(dump, {})
text = out_buf.getvalue()
check('base.nsp' in text and 'free space' in text and not any(s in text for s in SECRETS), "setup's own lines name the files and the space, never a key")
check((dump / 'exefs' / 'main').is_file(), 'setup.from_package writes the dump folder')
text_logs = '\n'.join(p.read_text(errors='replace') for p in (fake_root / 'logs').rglob('*') if p.is_file())
check(not any(s in text_logs for s in SECRETS), 'no key in setup\'s logs folder')
check(not [p for p in fake_root.rglob('*') if p.is_file() and p.read_bytes().find(HK) >= 0 or p.is_file() and p.read_bytes().find(HK.hex().encode()) >= 0],
      'no file under the build folder holds a key')
# step_finish removes only our folder, and only when the RomFS is packed
S.GAME_PACKAGE = None
S.ROOT = ROOT
S.DATA = TMP / 'dA'
check(gp.ours(dump), 'the folder setup made carries the marker')
# step_finish: our folder goes when the RomFS is packed, never before; the player's own folders and files stay
S.ROOT = fake_root
S.DATA = fake_root / 'data'
(S.DATA / 'romfs').mkdir(parents=True)
(fake_root / 'build').mkdir(exist_ok=True)
S.old_exes_note = lambda *a, **k: None
S.step_finish(dump, {}, 1)
check(dump.is_dir(), 'step_finish: the extraction stays while the RomFS is not packed')
(S.DATA / 'romfs' / 'romfs.bin').write_bytes(b'x')
(S.DATA / 'romfs' / 'runtime-index.bin').write_bytes(b'x')
S.step_finish(dump, {'romfs': S.ROMFS_CONTENT}, 1)
check(not dump.exists(), 'step_finish: the extraction is removed once the RomFS is packed')
check(base_nsp.is_file() and upd_nsp.is_file() and keys.is_file(), "step_finish: the player's NSP and keys are untouched")
own_dump = TMP / 'own-dump'
(own_dump / 'exefs').mkdir(parents=True)
(own_dump / 'romfs').mkdir()
(own_dump / 'exefs' / 'main').write_bytes(b'x')
S.step_finish(own_dump, {'romfs': S.ROMFS_CONTENT}, 1)
check((own_dump / 'exefs' / 'main').is_file(), 'step_finish: extracted folders of the player\'s own are left as they were (the folders route)')

# ---------------------------------------------------------------- the report zip
rep_root = TMP / 'reproot'
(rep_root / 'tools').mkdir(parents=True)
(rep_root / 'logs').mkdir()
shutil.copy2(ROOT / 'tools' / 'report.py', rep_root / 'tools' / 'report.py')
shutil.copytree(logs, rep_root / 'logs', dirs_exist_ok=True)
shutil.copytree(via / 'game-package', rep_root / 'game-package')
(rep_root / 'data').mkdir()
(rep_root / 'data' / 'setup.json').write_text(json.dumps({'dump': str(rep_root / 'game-package'), 'lift': sa}))
(rep_root / 'VERSION.txt').write_text('Ultra Instinct Tears 0.0 (commit 0000000)\n')
(rep_root / 'logs' / 'install-build-20260101-000000.log').write_text(text)
r = subprocess.run([sys.executable, str(rep_root / 'tools' / 'report.py'), '--out', str(TMP / 'repout')], capture_output=True, text=True)
zips = list((TMP / 'repout').glob('*.zip'))
check(r.returncode == 0 and len(zips) == 1, 'the report collector runs on the synthetic tree: ' + (r.stdout + r.stderr)[-200:])
if zips:
    with zipfile.ZipFile(zips[0]) as z:
        names = z.namelist()
        allbytes = b''.join(z.read(n) for n in names)
    check(not any('game-package' in n or n.endswith(('.keys', '.nca', '.nsp', '.xci')) for n in names),
          'the report zip holds no game-package files, keys or packages: ' + ', '.join(names))
    check(not any(s.encode() in allbytes for s in SECRETS) and b'Pack/ZsDic' not in allbytes, 'no key in the report zip')

shutil.rmtree(TMP, ignore_errors=True)
print(f'{COUNT[0] - len(FAILS)} of {COUNT[0]} checks passed')
sys.exit(1 if FAILS else 0)

"""[UIT 0531] The game-package route: the player's own base game (1.0.0, NSP or XCI), the 1.4.3 update (NSP) and the
prod.keys dumped from their own Switch, turned into the plain exefs\\ and romfs\\ folders tools/setup.py has always
taken. Nothing else of the build changes: setup.py points its dump at the folder this writes (game-package\\ in the
build folder), and every check after that (EXEFS hashes, the RomFS count, size and content hash) is the same as for
folders the player extracted themselves.

Adapted from totk-pc-recomp (MIT, Copyright (c) 2026 Valiantsin Dzerakh): tools/extract.py merge_update_romfs and the
key and input checks of installer/steps.py (check.keys_wrong, keys_no_header_key, keys_too_old, not_game_file, and the
update-vs-base title id handling of its issue #261); and from MacNativeGames' extraction scripts (MIT, Copyright (c) 2026
MacNativeGames contributors; games/totk/scripts/extract_exefs.py at b75be8cf: the PFS0/HFS0 tables, common tickets, the
NCA header fields and Program NCA choice, and extract_update_romfs.py hactool_prod_keys and copy_range).

What it does, in order:
  1. reads the two packages' tables and NCA headers (aes128.py: headers only) with the keys: wrong keys, keys too old
     for the update, a file that is not a game package, the update chosen as the base game (or the other way round)
     and a compressed NSZ / XCZ are all told before anything is written;
  2. checks the free space up front (space_needed) and says how much is needed;
  3. copies the update's Program NCA out, has hactool extract its ExeFS, and checks main is the one of 1.4.3 (the
     update is identified by the SHA-256 of main, as totk-pc-recomp does) before the 16 GB base is touched;
  4. copies the base Program NCA out (hactool cannot read inside a package on Windows: about 17 GB of temporary
     space) and has hactool merge the update into it and write the RomFS as plain files;
  5. deletes the copied NCAs and the temporary key file. The player's own files are only ever read.

Keys: read from the player's file, never printed, logged, stored in data\\setup.json or copied into the build folder.
hactool gets a cleaned copy (hactool_prod_keys) and the tickets' title keys in a private temporary folder of the
system (tempfile.mkdtemp, removed when hactool is done), and runs with --suppresskeys; its output is logged with every
run of 32 or more hex digits removed.
"""
import hashlib
import json
import os
import pathlib
import re
import shutil
import struct
import subprocess
import tempfile

import aes128

TITLE_BASE = '0100F2C0115B6000'
TITLE_UPDATE = '0100F2C0115B6800'
PACKAGES = ('.nsp', '.xci')
COMPRESSED = ('.nsz', '.xcz')
MARK = '.uit-game-package'     # in the folder this writes: what it was made from (paths, sizes, times; no keys)
WORK = '.work'                 # the copied NCAs while hactool runs (removed after)
BUILD_NEED = 32 << 30          # the build itself (launcher/installer.inc kInstNeed: "README: about 32 GB free")
ROMFS_NEED = 17026725026       # setup.py ROMFS_BYTES: the RomFS written as files
SPACE_MARGIN = 2 << 30
LONG_HEX = re.compile(r'[0-9A-Fa-f]{32,}')
UNSIGNED = re.compile(r'\s*(?:Fixed-Key Signature|NPDM Signature|Signature) \(FAIL\):')
HACTOOL_HASH_FAIL = re.compile(r'^\s*(?:Level \d|Superblock Hash|Hash Table) \(FAIL\)', re.M)
_LOCKPICK_KEK_SOURCE = re.compile(r'(?:mariko_)?master_kek_source_[0-9a-f]{2}\Z')


class PackageError(Exception):
    """what: a short id (the tests, the launcher's wording), the message: plain words for the player."""

    def __init__(self, what, message):
        self.what = what
        super().__init__(message)


def fail(what, message):
    raise PackageError(what, message)


# ---------------------------------------------------------------- the keys
def load_keys(path):
    """{name: bytes} of a prod.keys. The values stay in memory; an error names the line, never its value."""
    try:
        text = pathlib.Path(path).read_text(encoding='utf-8', errors='strict')
    except (OSError, UnicodeDecodeError):
        fail('keys_unreadable', f'{pathlib.Path(path).name} could not be read as a keys file. Choose the prod.keys '
                                'you dumped from your own Switch.')
    keys = {}
    for number, line in enumerate(text.splitlines(), 1):
        line = line.split('#', 1)[0].strip()
        if '=' in line:
            name, value = line.split('=', 1)
            try:
                keys[name.strip().lower()] = bytes.fromhex(value.strip())
            except ValueError:
                fail('keys_unreadable', f'{pathlib.Path(path).name} has a line that is not a key (line {number}). '
                                        'Choose the prod.keys you dumped from your own Switch.')
    if 'header_key' not in keys or len(keys['header_key']) != 32:
        fail('keys_no_header_key', f'{pathlib.Path(path).name} has no header_key. Dump the keys from your Switch '
                                   'again (prod.keys) and choose that file.')
    return keys


def hactool_prod_keys(source, target):
    """MacNativeGames' extract_update_romfs.py hactool_prod_keys: the name = value lines only (hactool reads the rest of
    a line as the value), a Lockpick trailing NUL on (mariko_)master_kek_source dropped. Written owner-only."""
    lines = []
    for number, line in enumerate(pathlib.Path(source).read_text(encoding='utf-8').splitlines(), 1):
        body = line.split('#', 1)[0]
        if '=' not in body:
            continue
        name, value = (part.strip() for part in body.split('=', 1))
        if _LOCKPICK_KEK_SOURCE.fullmatch(name.lower()) is not None:
            if re.fullmatch(r'[0-9a-fA-F]+', value) is None:
                fail('keys_unreadable', f'the keys file has a line that is not a key (line {number})')
            if len(value) == 34 and value[-2:].lower() == '00':
                value = value[:32]
            if len(value) != 32:
                fail('keys_unreadable', f'{name.lower()} in the keys file must be 16 bytes (line {number})')
        lines.append(f'{name} = {value}')
    fd = os.open(target, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, 'w', encoding='utf-8') as f:
        f.write('\n'.join(lines) + ('\n' if lines else ''))


# ---------------------------------------------------------------- the package tables (MacNativeGames extract_exefs.py)
def _read_at(f, offset, length):
    if not (0 <= offset and 0 <= length <= 512 * 1024 * 1024):
        raise ValueError('invalid read')
    f.seek(offset)
    data = f.read(length)
    if len(data) != length:
        raise ValueError('the file ends early')
    return data


def partition_entries(f, offset, bound, magic=b'PFS0', stride=24):
    if bound < 16:
        raise ValueError('truncated partition header')
    hdr = _read_at(f, offset, 16)
    if hdr[:4] != magic:
        raise ValueError(f'expected {magic.decode()}')
    count, strings_size = struct.unpack_from('<II', hdr, 4)
    if count > 4096 or strings_size > 1024 * 1024:
        raise ValueError('invalid partition table')
    size = 16 + count * stride + strings_size
    if size > bound:
        raise ValueError('partition table out of bounds')
    raw = _read_at(f, offset, size)
    strings = raw[16 + count * stride:]
    entries, names = [], set()
    for i in range(count):
        off, length, nameoff = struct.unpack_from('<QQI', raw, 16 + i * stride)
        end = strings.find(b'\0', nameoff) if nameoff < len(strings) else -1
        if end < 0:
            raise ValueError('invalid partition file name')
        name = strings[nameoff:end].decode('utf-8', 'replace')
        if name in ('', '.', '..') or '/' in name or '\\' in name or name in names:
            raise ValueError('unsafe partition file name')
        names.add(name)
        if size + off + length > bound:
            raise ValueError('partition entry out of bounds')
        entries.append((name, offset + size + off, length))
    return entries


def container_entries(f, size):
    """('nsp' | 'xci', [(name, offset, size)]): an NSP's PFS0, or an XCI's secure partition."""
    if _read_at(f, 0, 4) == b'PFS0':
        return 'nsp', partition_entries(f, 0, size)
    if size < 0x138 or _read_at(f, 0x100, 4) != b'HEAD':
        raise ValueError('not an NSP or XCI')
    root = struct.unpack('<Q', _read_at(f, 0x130, 8))[0]
    parts = partition_entries(f, root, size - root, b'HFS0', 64)
    secure = [e for e in parts if e[0] == 'secure']
    if len(secure) != 1:
        raise ValueError('no secure partition')
    return 'xci', partition_entries(f, secure[0][1], secure[0][2], b'HFS0', 64)


def common_tickets(f, entries):
    """{rights id: encrypted title key} of the package's common tickets (MacNativeGames common_tickets)."""
    tickets = {}
    bodies = {0x10000: 0x240, 0x10001: 0x140, 0x10002: 0x80, 0x10003: 0x240, 0x10004: 0x140, 0x10005: 0x80}
    for name, offset, size in entries:
        if not name.lower().endswith('.tik'):
            continue
        sig = struct.unpack('<I', _read_at(f, offset, 4))[0]
        if sig not in bodies or size < bodies[sig] + 0x180:
            raise ValueError('unsupported ticket')
        data = _read_at(f, offset + bodies[sig], 0x180)
        if data[0x141] != 0:
            raise ValueError('personalized ticket')
        rights, key = data[0x160:0x170], data[0x40:0x50]
        if tickets.get(rights, key) != key:
            raise ValueError('conflicting tickets')
        tickets[rights] = key
    return tickets


def read_nca_header(f, offset, size, keys):
    if size < 0xC00:
        raise ValueError('truncated NCA')
    hdr = aes128.xts_decrypt(keys['header_key'], _read_at(f, offset, 0xC00))
    if hdr[0x200:0x204] != b'NCA3':
        raise KeyError('NCA3')
    if struct.unpack_from('<Q', hdr, 0x208)[0] != size:
        raise ValueError('NCA size does not match its package entry')
    return hdr


def nca_records(f, entries, keys):
    out = []
    for name, offset, length in entries:
        if name.lower().endswith('.nca'):
            hdr = read_nca_header(f, offset, length, keys)
            out.append(dict(name=name, offset=offset, size=length, content_type=hdr[0x205],
                            title_id=f'{struct.unpack_from("<Q", hdr, 0x210)[0]:016X}',
                            bktr=any(hdr[0x400 + i * 512 + 4] == 4 for i in range(4)), header=hdr))
    return out


def key_check(hdr, keys, tickets):
    """The keys this NCA needs are in the file (MacNativeGames nca_ctr_key, without using the result)."""
    generation = max(max(hdr[0x206], hdr[0x220]) - 1, 0)
    rights = hdr[0x230:0x240]
    if rights != bytes(16):
        if rights not in tickets:
            return 'ticket'
        name = f'titlekek_{generation:02x}'
    else:
        if hdr[0x207] >= 3:
            return 'area'
        name = f'key_area_key_{("application", "ocean", "system")[hdr[0x207]]}_{generation:02x}'
    return None if name in keys and len(keys[name]) == 16 else f'gen{generation}'


# ---------------------------------------------------------------- the two inputs
def _open(path, role, keys):
    """(kind, tickets, records) of one package; the plain-words errors of totk-pc-recomp's installer checks."""
    path = pathlib.Path(path)
    shown = path.name
    what = 'the base game' if role == 'base' else 'the update'
    low = path.name.lower()
    if low.endswith(COMPRESSED):
        fail('compressed', f'{shown} is compressed (NSZ or XCZ). This installer reads NSP and XCI files only. Turn it back '
                           'into an NSP or XCI with the tool that compressed it, then choose that file.')
    if not path.is_file():
        fail('input_missing', f'{shown} was not found. Choose {what} again.')
    try:
        with path.open('rb') as f:
            kind, entries = container_entries(f, path.stat().st_size)
            tickets = common_tickets(f, entries)
            records = nca_records(f, entries, keys)
    except KeyError:
        fail('keys_wrong', f'{shown} could not be opened with these keys. Choose the prod.keys dumped from the same '
                           'Switch the game was dumped from, and check that you chose the right file.')
    except ValueError as e:
        if 'personalized' in str(e):
            fail('ticket_personalized', f'{shown} has a personalized ticket, tied to one console account. Dump it again '
                                        'with a common ticket (the default of the dumping tools).')
        fail('not_game_file', f'{shown} is not an NSP or XCI game package that can be read ({e}). Choose {what} again.')
    except OSError as e:
        fail('input_unreadable', f'{shown} could not be read ({e.strerror or e}).')
    if role == 'update' and kind != 'nsp':
        fail('update_not_nsp', f'{shown} is a game card image (XCI). The update is an NSP file of its own.')
    return kind, tickets, records


def _program(records, role, shown):
    totk = [r for r in records if r['title_id'] in (TITLE_BASE, TITLE_UPDATE)]
    if not totk:
        fail('not_totk', f'{shown} is not Tears of the Kingdom. Choose your own copy of the game.')
    meta = [r for r in records if r['content_type'] == 1]
    programs = [r for r in records if r['content_type'] == 0]
    is_update = any(r['title_id'] == TITLE_UPDATE for r in meta) or any(r['bktr'] for r in programs)
    # totk-pc-recomp #261: an update (or a package with both) chosen as the base game, and the base game as the update
    if role == 'base':
        if len(programs) > 1 or (is_update and any(not r['bktr'] for r in programs)):
            fail('combined', f'{shown} holds the base game together with an update. Choose a package with only the base '
                             'game (version 1.0.0), and the 1.4.3 update as its own NSP.')
        if is_update:
            fail('update_as_base', f'{shown} is an update, not the base game. Choose the base game (version 1.0.0) '
                                   'as the first file and this update as the second.')
        if len(programs) != 1 or programs[0]['title_id'] != TITLE_BASE:
            fail('not_totk', f'{shown} is not the base game of Tears of the Kingdom. Choose your own copy of the game.')
        return programs[0]
    if not is_update:
        fail('base_as_update', f'{shown} is the base game, not an update. Choose it as the first file, and the 1.4.3 '
                               'update NSP as the second.')
    bktr = [r for r in programs if r['bktr']]
    if len(bktr) != 1 or bktr[0]['title_id'] != TITLE_BASE or \
            any(r['title_id'] not in (TITLE_BASE, TITLE_UPDATE) for r in records):
        fail('not_totk', f'{shown} is not an update of Tears of the Kingdom. Choose the 1.4.3 update NSP.')
    return bktr[0]   # the update's Program NCA keeps the base title id; its Meta NCA has the update's


class Plan:
    """What extract() will do: both Program NCAs (name, offset, size), the tickets, the inputs (paths, sizes)."""

    def __init__(self, base, update, keys_path, base_nca, update_nca, tickets):
        self.base, self.update, self.keys_path = pathlib.Path(base), pathlib.Path(update), pathlib.Path(keys_path)
        self.base_nca, self.update_nca, self.tickets = base_nca, update_nca, tickets

    def copy_bytes(self):
        return self.base_nca['size'] + self.update_nca['size']

    def source(self):
        """what the folder is made from (the mark): names, sizes and times of the two packages; nothing of the keys"""
        return {r: {'path': str(p.resolve()), 'size': p.stat().st_size, 'mtime': p.stat().st_mtime_ns}
                for r, p in (('base', self.base), ('update', self.update))}


def inspect(base, update, keys_path):
    """Open both packages with the keys, as the extraction will; a PackageError tells what is wrong in plain words."""
    keys = load_keys(keys_path)
    try:
        roles = []
        for role, path in (('base', base), ('update', update)):
            kind, tickets, records = _open(path, role, keys)
            nca = _program(records, role, pathlib.Path(path).name)
            why = key_check(nca['header'], keys, tickets)
            if why == 'ticket':
                fail('ticket_missing', f'{pathlib.Path(path).name} has no ticket for its game data. Dump it again with its '
                                       'ticket (the default of the dumping tools).')
            if why:
                fail('keys_too_old', f'These keys are older than {"the base game" if role == "base" else "the update"} '
                                     f'({pathlib.Path(path).name} needs master key {why[3:]}). Dump the keys again '
                                     'from your Switch with its newest system update installed.')
            roles.append((nca, tickets))
        tickets = dict(roles[0][1])
        for r, k in roles[1][1].items():
            tickets.setdefault(r, k)
        strip = lambda r: {k: v for k, v in r.items() if k != 'header'}   # noqa: E731
        return Plan(base, update, keys_path, strip(roles[0][0]), strip(roles[1][0]), tickets)
    finally:
        keys.clear()


def space_needed(plan, packed=False):
    """Bytes needed free in the build folder's drive. The peak is whichever comes first: the merge (the RomFS written as
    files, plus the two copied Program NCAs, removed when hactool is done), the packing of the RomFS (the files and the
    packed image together; setup.py removes the files as soon as it is packed) or the build itself (BUILD_NEED). With the
    RomFS already packed only the merge counts. SPACE_MARGIN covers the ExeFS and the logs."""
    merge = ROMFS_NEED + plan.copy_bytes()
    if packed:
        return merge + SPACE_MARGIN
    return max(merge, 2 * ROMFS_NEED, BUILD_NEED) + SPACE_MARGIN


def gb(n):
    return f'{n / 2**30:.0f} GB'   # as launcher/installer.inc counts: 1 GB = 2^30 bytes


def check_space(plan, folder, packed=False, free=None):
    need = space_needed(plan, packed)
    free = shutil.disk_usage(_existing(folder)).free if free is None else free
    if free < need:
        fail('disk_space', f'Not enough free space: taking the game out of its package needs about {gb(need)} free on the '
                           f'drive of {folder} ({gb(ROMFS_NEED)} for the game files, which are removed when the install is '
                           f'done, and room to copy the game data or to build). {gb(free)} is free.')
    return need, free


def _existing(p):
    p = pathlib.Path(p).resolve()
    while not p.exists() and p != p.parent:
        p = p.parent
    return p


# ---------------------------------------------------------------- the extraction
def copy_range(source, offset, size, target, progress=None):
    with open(source, 'rb') as src, open(target, 'wb') as dst:
        src.seek(offset)
        done = 0
        while done < size:
            data = src.read(min(size - done, 8 << 20))
            if not data:
                fail('input_damaged', f'{pathlib.Path(source).name} ends early: it was not copied completely. Copy it again.')
            dst.write(data)
            done += len(data)
            if progress:
                progress(done, size)


def scrub(text):
    return LONG_HEX.sub('<hex removed>', text)


def run_hactool(command, env):
    """(exit code, output without long hex). No console window on Windows."""
    flags = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
    r = subprocess.run([str(c) for c in command], env=env, capture_output=True, encoding='utf-8', errors='replace',
                       stdin=subprocess.DEVNULL, creationflags=flags)
    return r.returncode, scrub(r.stdout + r.stderr)


def done_already(out, plan, romfs=True):
    """The folder was made from these same packages and finished. romfs=False: its RomFS files may be gone (setup.py removes
    them once they are packed), the ExeFS is enough."""
    try:
        mark = json.loads((out / MARK).read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return False
    return mark.get('done') is True and mark.get('source') == plan.source() and \
        (out / 'exefs' / 'main').is_file() and (not romfs or (out / 'romfs').is_dir())


def sha256(path):
    with open(path, 'rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def extract(plan, hactool, out, logs, main_sha256, say=print, romfs=True):
    """Write out/exefs and out/romfs from the plan (inspect()). main_sha256: the ExeFS main of 1.4.3 (setup.py EXEFS).
    romfs=False: the RomFS is already packed, so a finished folder without its RomFS files counts as done."""
    out, logs = pathlib.Path(out), pathlib.Path(logs)
    if done_already(out, plan, romfs):
        say('  the game files taken out of the packages earlier are still there: using them')
        return out
    for p in (plan.base, plan.update, plan.keys_path):   # the player's files are never inside what this removes
        if p.resolve().is_relative_to(out.resolve()):
            fail('input_inside', f'{p.name} is inside {out}, the folder the installer writes and removes. Move it '
                                 'somewhere else first.')
    if out.exists():
        shutil.rmtree(out)
    work = out / WORK
    work.mkdir(parents=True)
    (out / MARK).write_text(json.dumps({'done': False, 'source': plan.source()}, indent=1), encoding='utf-8')
    logs.mkdir(parents=True, exist_ok=True)
    private = pathlib.Path(tempfile.mkdtemp(prefix='uit-keys-'))   # the system's temporary folder, owner-only
    try:
        keys = private / 'hactool.keys'
        hactool_prod_keys(plan.keys_path, keys)
        title_keys = private / 'title.keys'
        fd = os.open(title_keys, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, 'w') as f:
            for rights, key in plan.tickets.items():
                f.write(f'{rights.hex()} = {key.hex()}\n')
        # hactool also looks for keys in ~/.switch (utils.c open_key_file): pointed at the private folder, so only the
        # cleaned copy given with -k is read
        env = dict(os.environ, MNG_TITLE_KEYS=str(title_keys), HOME=str(private), USERPROFILE=str(private),
                   XDG_CONFIG_HOME=str(private))
        base = ['-k', str(keys), '--disablekeywarns', '--suppresskeys']

        def pct(what):
            last = [-1]

            def p(done, total):
                n = done * 10 // max(total, 1)
                if n != last[0]:
                    last[0] = n
                    say(f'  {what}: {done / 2**30:.1f} of {total / 2**30:.1f} GiB')
            return p

        say(f'  copying the update\'s game code out of {plan.update.name}')
        update_nca = work / 'update.nca'
        copy_range(plan.update, plan.update_nca['offset'], plan.update_nca['size'], update_nca, pct('update'))
        # --basefake: the base game is not needed for the code (hactool reads 0xCC for it; nothing of the RomFS is written)
        code, log = run_hactool([hactool, *base, '-x', '--basefake', f'--exefsdir={out / "exefs"}', update_nca], env)
        (logs / 'game-package-exefs.log').write_text(log, encoding='utf-8')
        main = out / 'exefs' / 'main'
        if not main.is_file():
            fail('extract_failed', 'hactool could not take the code out of the update; see logs\\game-package-exefs.log')
        if sha256(main) != main_sha256:
            fail('update_not_143', f'{plan.update.name} is an update of Tears of the Kingdom, but not version 1.4.3. '
                                   'Choose the 1.4.3 update.')
        say('  the update is 1.4.3 (its code matches)')
        say(f'  copying the base game data out of {plan.base.name} (about {gb(plan.base_nca["size"])}, removed afterwards)')
        base_nca = work / 'base.nca'
        copy_range(plan.base, plan.base_nca['offset'], plan.base_nca['size'], base_nca, pct('base game'))
        say('  merging the update into the base game and writing the game files (hactool)')
        code, log = run_hactool([hactool, *base, '-y', '-x', f'--basenca={base_nca}', f'--romfsdir={out / "romfs"}',
                                 update_nca], env)
        (logs / 'game-package-romfs.log').write_text(log, encoding='utf-8')
        checked = '\n'.join(line for line in log.splitlines() if not UNSIGNED.match(line))
        if HACTOOL_HASH_FAIL.search(checked):
            fail('input_damaged', f'The game data fails its hash check: {plan.base.name} or {plan.update.name} is damaged '
                                  'or was not copied completely. Copy them again; see logs\\game-package-romfs.log')
        if code or not (out / 'romfs').is_dir():
            fail('extract_failed', f'hactool could not merge the update (exit code {code}); see logs\\game-package-romfs.log')
    finally:
        shutil.rmtree(private, ignore_errors=True)
        shutil.rmtree(work, ignore_errors=True)
    (out / MARK).write_text(json.dumps({'done': True, 'source': plan.source()}, indent=1), encoding='utf-8')
    return out


def ours(folder):
    """A folder this module wrote (it carries the mark): the only kind remove() deletes."""
    return (pathlib.Path(folder) / MARK).is_file()


def remove(folder):
    folder = pathlib.Path(folder)
    if ours(folder):
        shutil.rmtree(folder, ignore_errors=True)
        return not folder.exists()
    return False

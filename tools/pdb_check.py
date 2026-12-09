#!/usr/bin/env python3
"""[UIT 0533] Does a PDB belong to an executable? The game's CPU profiler (src/host/profiler.c) names functions through
the PDB; without the matching one dbghelp falls back to the executable's export table, and every address takes the
name of the nearest export below it (libopus is linked with its exports: build 19's report had "opus_custom_mode_destroy"
at 34%). The executable's CodeView record (RSDS: GUID, age, the PDB path the link wrote) is read from its debug
directory, the PDB's GUID and age from its info stream (MSF 7.00, stream 1). Only the headers are read.

usage: python tools/pdb_check.py EXE [PDB]   (PDB: default build/<exe stem>.pdb next to the game folder's build folder)
Exit 0 when they match; 1 with the reason otherwise.
"""
import pathlib
import struct
import sys

MSF_MAGIC = b'Microsoft C/C++ MSF 7.00\r\n\x1aDS\x00\x00\x00'


class Problem(Exception):
    pass


def exe_codeview(exe):
    """(guid bytes, age, pdb path) from the PE debug directory, or raise Problem."""
    b = pathlib.Path(exe).read_bytes()
    if b[:2] != b'MZ':
        raise Problem(f'{pathlib.Path(exe).name} is not a Windows executable')
    pe = struct.unpack_from('<I', b, 0x3C)[0]
    if b[pe:pe + 4] != b'PE\0\0':
        raise Problem(f'{pathlib.Path(exe).name} has no PE header')
    nsec, opt_size = struct.unpack_from('<H', b, pe + 6)[0], struct.unpack_from('<H', b, pe + 20)[0]
    opt = pe + 24
    magic = struct.unpack_from('<H', b, opt)[0]
    dd = opt + (112 if magic == 0x20B else 96)
    dbg_rva, dbg_size = struct.unpack_from('<II', b, dd + 6 * 8)
    if not dbg_rva:
        raise Problem(f'{pathlib.Path(exe).name} has no debug directory (linked without a PDB)')
    sec = opt + opt_size

    def off(rva):
        for i in range(nsec):
            vsize, va, rsize, raw = struct.unpack_from('<IIII', b, sec + i * 40 + 8)
            if va <= rva < va + max(vsize, rsize):
                return raw + rva - va
        raise Problem('the debug directory is outside every section')
    d = off(dbg_rva)
    for k in range(dbg_size // 28):
        typ, size, _, ptr = struct.unpack_from('<IIII', b, d + k * 28 + 12)
        if typ == 2 and b[ptr:ptr + 4] == b'RSDS':   # IMAGE_DEBUG_TYPE_CODEVIEW
            guid, age = b[ptr + 4:ptr + 20], struct.unpack_from('<I', b, ptr + 20)[0]
            path = b[ptr + 24:ptr + size].split(b'\0', 1)[0].decode('utf-8', 'replace')
            return guid, age, path
    raise Problem(f'{pathlib.Path(exe).name} has no CodeView (PDB) record')


def pdb_signature(pdb):
    """(guid bytes, age) from the PDB info stream, or raise Problem."""
    p = pathlib.Path(pdb)
    if not p.is_file():
        raise Problem(f'{p.name} is missing')
    with open(p, 'rb') as f:
        head = f.read(56)
        if head[:32] != MSF_MAGIC:
            raise Problem(f'{p.name} is not a PDB (MSF 7.00)')
        bs, _, nblocks, dir_bytes, _, map_addr = struct.unpack_from('<IIIIII', head, 32)
        if bs not in (512, 1024, 2048, 4096, 8192, 16384, 32768) or not dir_bytes:
            raise Problem(f'{p.name}: a damaged MSF header')

        def block(n):
            if n >= nblocks:
                raise Problem(f'{p.name}: a block past the end (damaged or cut short)')
            f.seek(n * bs)
            d = f.read(bs)
            if len(d) != bs:
                raise Problem(f'{p.name} is cut short')
            return d
        ndir = (dir_bytes + bs - 1) // bs
        dmap = block(map_addr)
        dirb = b''.join(block(struct.unpack_from('<I', dmap, 4 * i)[0]) for i in range(ndir))[:dir_bytes]
        nstreams = struct.unpack_from('<I', dirb, 0)[0]
        if nstreams < 2:
            raise Problem(f'{p.name} has no info stream')
        sizes = struct.unpack_from(f'<{nstreams}I', dirb, 4)
        pos = 4 + 4 * nstreams
        pos += sum((s + bs - 1) // bs for s in sizes[:1] if s != 0xFFFFFFFF) * 4
        info_size = sizes[1]
        if info_size < 28 or info_size == 0xFFFFFFFF:
            raise Problem(f'{p.name}: the info stream is too short')
        first = struct.unpack_from('<I', dirb, pos)[0]
        info = block(first)
        _, _, age = struct.unpack_from('<III', info, 0)
        return info[12:28], age


def check(exe, pdb=None):
    """None when the PDB matches the executable, else the reason (one line)."""
    exe = pathlib.Path(exe)
    try:
        guid, age, linked = exe_codeview(exe)
        pdb = pathlib.Path(pdb) if pdb else exe.parent / 'build' / (exe.stem + '.pdb')
        pguid, page = pdb_signature(pdb)
    except (Problem, OSError, struct.error) as e:
        return str(e)
    if pguid != guid:
        return (f'{pdb.name} is from another link than {exe.name} (GUID {pguid.hex()} vs {guid.hex()}; '
                f'the link wrote {linked})')
    if page != age:
        return f'{pdb.name} age {page} differs from {exe.name} age {age}'
    return None


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    r = check(sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else None)
    print(r or 'the PDB matches the executable')
    return 1 if r else 0


if __name__ == '__main__':
    sys.exit(main())

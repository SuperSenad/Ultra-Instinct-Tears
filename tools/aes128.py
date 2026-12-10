"""[UIT 0531] AES-128 in plain Python (FIPS-197), for the few small blocks the game-package route decrypts itself:
the 0xC00-byte NCA headers (AES-XTS, Nintendo's big-endian sector tweak), the NCA key area and a common ticket's title
key (AES-ECB). No game data goes through it: hactool (third_party/hactool) decrypts the game itself. It exists so that
tools/setup.py needs no new Python package (the builder's Python has lz4 and capstone only).
Checked against the FIPS-197 appendix C.1 and IEEE 1619-2007 XTS-AES vectors (tools/tests/test_game_package.py).
"""

def _xtime(a):
    a <<= 1
    return (a ^ 0x11B) if a & 0x100 else a


def _mul(a, b):
    r = 0
    while b:
        if b & 1:
            r ^= a
        a = _xtime(a)
        b >>= 1
    return r


def _make_sbox():
    inv = [0] * 256
    for a in range(1, 256):
        for b in range(1, 256):
            if _mul(a, b) == 1:
                inv[a] = b
                break
    sbox = []
    for a in range(256):
        x = inv[a]
        s = x
        for _ in range(4):
            x = ((x << 1) | (x >> 7)) & 0xFF
            s ^= x
        sbox.append(s ^ 0x63)
    return sbox


SBOX = _make_sbox()
INV_SBOX = [0] * 256
for _i, _v in enumerate(SBOX):
    INV_SBOX[_v] = _i
del _i, _v


class AES128:
    def __init__(self, key):
        key = bytes(key)
        if len(key) != 16:
            raise ValueError('AES-128 needs a 16-byte key')
        w = [list(key[i:i + 4]) for i in range(0, 16, 4)]
        rcon = 1
        for i in range(4, 44):
            t = list(w[i - 1])
            if i % 4 == 0:
                t = [SBOX[b] for b in t[1:] + t[:1]]
                t[0] ^= rcon
                rcon = _xtime(rcon) & 0xFF
            w.append([a ^ b for a, b in zip(w[i - 4], t)])
        self.rk = [sum(w[r * 4:r * 4 + 4], []) for r in range(11)]

    @staticmethod
    def _add(s, k):
        return [a ^ b for a, b in zip(s, k)]

    def encrypt_block(self, block):
        s = self._add(list(block), self.rk[0])
        for r in range(1, 11):
            s = [SBOX[b] for b in s]
            s = [s[(i + 4 * (i % 4)) % 16] for i in range(16)]   # ShiftRows (column-major state)
            if r != 10:
                m = []
                for c in range(4):
                    a = s[c * 4:c * 4 + 4]
                    m += [_mul(a[0], 2) ^ _mul(a[1], 3) ^ a[2] ^ a[3],
                          a[0] ^ _mul(a[1], 2) ^ _mul(a[2], 3) ^ a[3],
                          a[0] ^ a[1] ^ _mul(a[2], 2) ^ _mul(a[3], 3),
                          _mul(a[0], 3) ^ a[1] ^ a[2] ^ _mul(a[3], 2)]
                s = m
            s = self._add(s, self.rk[r])
        return bytes(s)

    def decrypt_block(self, block):
        s = self._add(list(block), self.rk[10])
        for r in range(9, -1, -1):
            s = [s[(i - 4 * (i % 4)) % 16] for i in range(16)]   # InvShiftRows
            s = [INV_SBOX[b] for b in s]
            s = self._add(s, self.rk[r])
            if r:
                m = []
                for c in range(4):
                    a = s[c * 4:c * 4 + 4]
                    m += [_mul(a[0], 14) ^ _mul(a[1], 11) ^ _mul(a[2], 13) ^ _mul(a[3], 9),
                          _mul(a[0], 9) ^ _mul(a[1], 14) ^ _mul(a[2], 11) ^ _mul(a[3], 13),
                          _mul(a[0], 13) ^ _mul(a[1], 9) ^ _mul(a[2], 14) ^ _mul(a[3], 11),
                          _mul(a[0], 11) ^ _mul(a[1], 13) ^ _mul(a[2], 9) ^ _mul(a[3], 14)]
                s = m
        return bytes(s)


def ecb_decrypt(key, data):
    if len(data) % 16:
        raise ValueError('ECB data must be whole blocks')
    a = AES128(key)
    return b''.join(a.decrypt_block(data[i:i + 16]) for i in range(0, len(data), 16))


def ecb_encrypt(key, data):
    if len(data) % 16:
        raise ValueError('ECB data must be whole blocks')
    a = AES128(key)
    return b''.join(a.encrypt_block(data[i:i + 16]) for i in range(0, len(data), 16))


def _xts(key, data, sector, sector_size, big_endian, decrypt):
    if len(key) != 32 or len(data) % sector_size or sector_size % 16:
        raise ValueError('XTS needs a 32-byte key and whole sectors')
    k1, k2 = AES128(key[:16]), AES128(key[16:])
    out = bytearray()
    for n in range(len(data) // sector_size):
        tweak = (sector + n).to_bytes(16, 'big' if big_endian else 'little')
        t = int.from_bytes(k2.encrypt_block(tweak), 'little')
        chunk = data[n * sector_size:(n + 1) * sector_size]
        for i in range(0, sector_size, 16):
            tb = t.to_bytes(16, 'little')
            x = bytes(a ^ b for a, b in zip(chunk[i:i + 16], tb))
            y = k1.decrypt_block(x) if decrypt else k1.encrypt_block(x)
            out += bytes(a ^ b for a, b in zip(y, tb))
            t <<= 1
            if t >> 128:
                t = (t & ((1 << 128) - 1)) ^ 0x87
    return bytes(out)


def xts_decrypt(key, data, sector=0, sector_size=0x200, big_endian=True):
    """Nintendo's NCA header form by default: 0x200-byte sectors, the sector number as a big-endian tweak."""
    return _xts(key, data, sector, sector_size, big_endian, True)


def xts_encrypt(key, data, sector=0, sector_size=0x200, big_endian=True):
    return _xts(key, data, sector, sector_size, big_endian, False)

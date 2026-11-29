"""[UIT 0452] Box test of the button font edit of src/host/prompts.c on made-up fonts (no game data).

    python tools/tests/test_prompts.py /tmp/t/prompts        (the harness built from tools/tests/test_prompts.c; needs fontTools)

Builds OpenType CFF fonts like the game's button font with fontTools (round icons with letters at U+E040.., other
glyphs around them, a nominal width that is not 0, cmap format 4 or 12), wraps each as a .bfotf inside a SARC like a
Font/*.bfarc, runs the harness's "font" mode for each style and checks the result with fontTools:
  - the archive and the font keep their sizes and every byte outside the button font's CharStrings data, offsets,
    hmtx and checksums;
  - every glyph still decodes; the glyphs not asked for draw exactly as before;
  - Xbox: A/B and X/Y trade the game's own outlines and advances; L R ZL ZR Plus Minus are our icons;
  - PlayStation: the face buttons are our symbols, inside the glyph's advance;
  - fonts whose glyphs leave too little room keep their face buttons (or everything) as they are, when the archive may
    not grow;
  - [UIT 0458] with room to grow (the harness's room argument, as fs.c grants it after raising the size table entry):
    a font like the game's (small glyphs that share their outlines through subroutines, the sizes the game's log
    shows: 248 bytes for the four face buttons, Plus 15, Minus 9) gets every glyph for each style, xbox, ps4 and ps5:
    A B X Y L R ZL ZR Plus Minus and the d-pad. The font is written again (CharStrings, Top DICT offsets, tables
    and checksums), the archive's other members keep their bytes and alignment, the .bfotf keeps its key, every
    other glyph draws exactly as before, and an archive that would grow by more than its room is changed in place;
  - padded charstrings ("glyphs" mode) draw exactly what the unpadded ones draw.
"""
import io
import os
import random
import struct
import subprocess
import sys
import tempfile
import types

from fontTools.fontBuilder import FontBuilder
from fontTools.misc.psCharStrings import T2CharString
from fontTools.pens.boundsPen import BoundsPen
from fontTools.pens.recordingPen import RecordingPen
from fontTools.pens.t2CharStringPen import T2CharStringPen
from fontTools.ttLib import TTFont
from fontTools.ttLib.tables._c_m_a_p import CmapSubtable

HARNESS = sys.argv[1] if len(sys.argv) > 1 else '/tmp/t/prompts'
fails = 0


def check(cond, what):
    global fails
    if not cond:
        fails += 1
        print('FAIL', what)


CPS = [0xE040, 0xE041, 0xE042, 0xE043, 0xE044, 0xE045, 0xE046, 0xE047, 0xE048, 0xE049, 0xE04A, 0xE04B, 0xE04C, 0xE04D,
       0xE060, 0xE061, 0xE062, 0xE063, 0xE064, 0xE065]
OTHERS = [0xE044, 0xE045, 0xE046, 0xE047, 0xE04B, 0xE04C, 0xE049, 0xE060, 0xE061, 0xE062, 0xE063, 0xE064, 0xE065]
ALL = len(CPS[:4]) + len(OTHERS)   # 17: every glyph each style changes
NOMINAL = 300


def circle(pen, cx, cy, r, ccw=True):
    k = 0.5523 * r
    pts = [((cx + r, cy + k), (cx + k, cy + r), (cx, cy + r)), ((cx - k, cy + r), (cx - r, cy + k), (cx - r, cy)),
           ((cx - r, cy - k), (cx - k, cy - r), (cx, cy - r)), ((cx + k, cy - r), (cx + r, cy - k), (cx + r, cy))]
    if ccw:
        pen.moveTo((cx + r, cy))
        for a, b, c in pts:
            pen.curveTo(a, b, c)
    else:
        pen.moveTo((cx + r, cy))
        for a, b, c in reversed(pts):
            pass
        rev = [(cx + r, cy - k), (cx + k, cy - r), (cx, cy - r), (cx - k, cy - r), (cx - r, cy - k), (cx - r, cy),
               (cx - r, cy + k), (cx - k, cy + r), (cx, cy + r), (cx + k, cy + r), (cx + r, cy + k), (cx + r, cy)]
        for i in range(0, 12, 3):
            pen.curveTo(rev[i], rev[i + 1], rev[i + 2])
    pen.closePath()


def make_font(roomy, fmt12=False, seed=1):
    rnd = random.Random(seed)
    order = ['.notdef', 'space', 'A', 'B'] + [f'uni{cp:04X}' for cp in CPS] + ['Z', 'zz.alt']
    fb = FontBuilder(1000, isTTF=False)
    fb.setupGlyphOrder(order)
    cmap = {0x20: 'space', 0x41: 'A', 0x42: 'B', 0x5A: 'Z'}
    cmap.update({cp: f'uni{cp:04X}' for cp in CPS})
    fb.setupCharacterMap(cmap)
    cs, metrics = {}, {}
    for name in order:
        adv = 640 if name.startswith('uni') else 500
        if name in ('uniE046', 'uniE047'):
            adv = 760
        pen = T2CharStringPen(adv - NOMINAL, None)
        if name == 'space':
            pass
        elif name.startswith('uni') and roomy:
            circle(pen, adv / 2, 302.5, 282.5)
            # a "letter": a jagged polygon hole with many points (the game's glyphs have letter outlines)
            n = 18 + rnd.randrange(10)
            pts = []
            for i in range(n):
                ang = -2 * 3.14159 * i / n
                rr = 120 + rnd.randrange(60)
                pts.append((round(adv / 2 + rr * __import__('math').cos(ang)), round(302 + rr * __import__('math').sin(ang))))
            pen.moveTo(pts[0])
            for p in pts[1:]:
                pen.lineTo(p)
            pen.closePath()
            circle(pen, adv / 2, 302.5, 40 + rnd.randrange(30))
        else:
            pen.moveTo((50, 0)); pen.lineTo((adv - 50, 0)); pen.lineTo((adv - 50, 300 + rnd.randrange(300))); pen.lineTo((50, 600)); pen.closePath()
        cs[name] = pen.getCharString()
        metrics[name] = (adv, 50)
    fb.setupCFF('TestButtons', {'FullName': 'Test Buttons'}, cs, {'nominalWidthX': NOMINAL, 'defaultWidthX': 500})
    fb.setupHorizontalMetrics(metrics)
    fb.setupHorizontalHeader(ascent=800, descent=-200)
    fb.setupNameTable({'familyName': 'Test Buttons', 'styleName': 'Regular'})
    fb.setupOS2()
    fb.setupPost()
    if fmt12:
        st = CmapSubtable.newSubtable(12)
        st.platformID, st.platEncID, st.language = 3, 10, 0
        st.cmap = dict(cmap)
        fb.font['cmap'].tables = [st]
    buf = io.BytesIO()
    fb.font.save(buf)
    data = buf.getvalue()
    if len(data) % 4:
        data += b'\0' * (-len(data) % 4)
    return data


def xor(data, key):
    return bytes(b ^ key[i % 4] for i, b in enumerate(data))


def bfotf(otf, key=b'\x5a\xc3\x11\x7e'):
    return b'\x01\x02\x03\x04' + xor(struct.pack('>I', len(otf)) + otf, key)


def unbfotf(blob):
    key = xor(blob[4:8], struct.pack('>I', len(blob) - 8))
    return xor(blob[8:], key)


def sarc(members):
    names, data, entries = b'', b'', []
    for name, body in members:
        noff = len(names) // 4
        names += name.encode() + b'\0'
        names += b'\0' * (-len(names) % 4)
        data += b'\0' * (-len(data) % 8)
        entries.append((noff, len(data), len(data) + len(body)))
        data += body
    head = bytearray(0x14 + 12 + 16 * len(members) + 8)
    head[0:4] = b'SARC'
    struct.pack_into('<H', head, 4, 0x14)
    head[6:8] = b'\xff\xfe'
    head[0x14:0x18] = b'SFAT'
    struct.pack_into('<HHI', head, 0x18, 12, len(members), 0x65)
    for i, (noff, lo, hi) in enumerate(entries):
        struct.pack_into('<IIII', head, 0x20 + 16 * i, i, 0x01000000 | noff, lo, hi)
    sf = 0x20 + 16 * len(members)
    head[sf:sf + 4] = b'SFNT'
    struct.pack_into('<H', head, sf + 4, 8)
    out = bytes(head) + names
    out += b'\0' * (-len(out) % 64)
    start = len(out)
    out += data
    out = bytearray(out)
    struct.pack_into('<II', out, 8, len(out), start)
    return bytes(out), start, entries


def outlines(font):
    gs = font.getGlyphSet()
    out = {}
    for g in font.getGlyphOrder():
        rec = RecordingPen()
        gs[g].draw(rec)
        out[g] = [v for v in rec.value if v[0] != 'endPath']
    return out


def drawn(rec):
    """the recording without moves that draw nothing (the padding moves)"""
    out, cur = [], []
    for op, args in rec:
        if op == 'moveTo':
            if any(o not in ('moveTo',) for o, _ in cur):
                out += cur
            cur = [(op, args)]
        else:
            cur.append((op, args))
    if any(o not in ('moveTo', 'closePath') for o, _ in cur):
        out += cur
    return out


def game_like_font():
    """A font like the game's button font as its log describes it: the glyphs are small because their outlines are
    shared through local subroutines (a disc, a frame), so the four face buttons have about 248 bytes, ZL 88, ZR 106,
    L 61, R 79, Plus 15 and Minus 9. Another glyph ('A') calls the same subroutines, and the Private DICT and the
    subroutines come after the CharStrings, as in a font written by the usual tools."""
    from fontTools.cffLib import SubrsIndex
    order = ['.notdef', 'space', 'A'] + [f'uni{cp:04X}' for cp in CPS] + ['Z']
    fb = FontBuilder(1000, isTTF=False)
    fb.setupGlyphOrder(order)
    cmap = {0x20: 'space', 0x41: 'A', 0x5A: 'Z'}
    cmap.update({cp: f'uni{cp:04X}' for cp in CPS})
    fb.setupCharacterMap(cmap)
    # subroutine 0: a disc (four curves), 1: a wide frame, 2: a small square hole; all end with return
    def rec(draw):
        pen = T2CharStringPen(0, None)
        draw(pen)
        prog = pen.getCharString().program
        assert prog[0] == 0 and prog[-1] == 'endchar'
        return prog[1:-1] + ['return']   # no width, no endchar
    disc = rec(lambda pen: circle(pen, 320, 302.5, 282.5))
    def frame(pen):
        pen.moveTo((40, 100)); pen.lineTo((700, 100)); pen.lineTo((700, 505)); pen.lineTo((40, 505)); pen.closePath()
    def hole(pen):
        pen.moveTo((250, 230)); pen.lineTo((250, 370)); pen.lineTo((390, 370)); pen.lineTo((390, 230)); pen.closePath()
    subrs_progs = [disc, rec(frame), rec(hole)]
    bias = 107
    sizes = {0xE040: 62, 0xE041: 62, 0xE042: 62, 0xE043: 62, 0xE044: 61, 0xE045: 79, 0xE046: 88, 0xE047: 106,
             0xE04B: 15, 0xE04C: 9}
    cs, metrics = {}, {}
    rnd = random.Random(5)
    for name in order:
        adv = 640
        cp = int(name[3:], 16) if name.startswith('uni') else None
        if cp in (0xE044, 0xE045, 0xE046, 0xE047):
            adv = 760
        if name in ('.notdef', 'space', 'Z'):
            pen = T2CharStringPen(adv - NOMINAL, None)
            if name == 'Z':
                pen.moveTo((50, 0)); pen.lineTo((450, 0)); pen.lineTo((450, 600)); pen.closePath()
            c = pen.getCharString()
        else:
            calls = [0 - bias, 'callsubr'] if cp not in (0xE044, 0xE045, 0xE046, 0xE047) else [1 - bias, 'callsubr']
            prog = [adv - NOMINAL] + calls
            target = sizes.get(cp, 40) if cp else 30
            # an inline letter-like hole: line steps until the charstring has about the target size
            body = [rnd.randrange(-60, 60), rnd.randrange(-60, 60), 'rmoveto']
            while len(T2CharString(program=prog + body + [1, 1, 'rlineto', 'endchar']).compile() or b'') < target - 3:
                body += [rnd.choice([3, -3, 120, -120, 300]), rnd.choice([2, -2, 110, -110]), 'rlineto']
                cs_try = T2CharString(program=prog + body + ['endchar'])
                cs_try.compile()
                if len(cs_try.bytecode) >= target - 1:
                    break
            if cp in (0xE04B, 0xE04C):   # Plus and Minus: a subroutine and almost nothing else
                body = [2 - bias, 'callsubr'] if cp == 0xE04B else []
            c = T2CharString(program=prog + body + ['endchar'])
        cs[name] = c
        metrics[name] = (adv, 40)
    fb.setupCFF('GameLike', {'FullName': 'Game Like Buttons'}, cs, {'nominalWidthX': NOMINAL, 'defaultWidthX': 500})
    cff = fb.font['CFF '].cff
    top = cff.topDictIndex[0]
    subrs = SubrsIndex()
    for prog in subrs_progs:
        subrs.append(T2CharString(program=prog))
    top.Private.Subrs = subrs
    for name in order:
        top.CharStrings[name].private = top.Private
    fb.setupHorizontalMetrics(metrics)
    fb.setupHorizontalHeader(ascent=800, descent=-200)
    fb.setupNameTable({'familyName': 'Game Like', 'styleName': 'Regular'})
    fb.setupOS2()
    fb.setupPost()
    buf = io.BytesIO()
    fb.font.save(buf)
    data = buf.getvalue()
    data += b'\0' * (-len(data) % 4)
    return data


def cs_sizes(otf):
    f = TTFont(io.BytesIO(otf))
    top = f['CFF '].cff.topDictIndex[0]
    cmap = f.getBestCmap()
    out = {}
    for cp in CPS:
        c = top.CharStrings[cmap[cp]]
        c.compile()
        out[cp] = len(c.bytecode)
    return out


def members_of(arc):
    """(name, lo, hi) of each SARC member, absolute offsets"""
    start = struct.unpack_from('<I', arc, 12)[0]
    count = struct.unpack_from('<H', arc, 0x1a)[0]
    names_at = 0x20 + 16 * count + 8
    out = []
    for i in range(count):
        _, attr, lo, hi = struct.unpack_from('<IIII', arc, 0x20 + 16 * i)
        na = names_at + (attr & 0xffffff) * 4
        name = arc[na:arc.index(b'\0', na)].decode()
        out.append((name, start + lo, start + hi))
    return out


def run(style, otf, room=None, after=None):
    """the harness's font edit of otf (as scft/External.bfotf in an archive); room: how much the archive may grow.
    after: a member placed after the font (bytes), to see the alignment kept"""
    blob = bfotf(otf)
    mem = [('scft/Other.bfotf', b'OTHERFONT' * 7), ('scft/External.bfotf', blob)]
    if after is not None:
        mem.append(('scft/Zlast.bfotf', after))
    arc, start, entries = sarc(mem)
    with tempfile.TemporaryDirectory() as td:
        i, o = os.path.join(td, 'in'), os.path.join(td, 'out')
        open(i, 'wb').write(arc)
        args = [HARNESS, 'font', style, i, o] + ([str(room)] if room is not None else [])
        r = subprocess.run(args, capture_output=True, text=True)
        out = open(o, 'rb').read()
    res = int(r.stdout.split('result ')[1].split()[0])
    grown = int(r.stdout.split('grown ')[1].split()[0])
    m0, m1 = members_of(arc), members_of(out)
    check([m[0] for m in m0] == [m[0] for m in m1], f'{style}: the same members')
    check(out[:0x14][:8] == arc[:8] and out[12:16] == arc[12:16], f'{style}: SARC header kept')
    check(struct.unpack_from('<I', out, 8)[0] == len(out), f'{style}: SARC size field')
    for (name, lo, hi), (_, nlo, nhi) in zip(m0, m1):
        align = min(lo & -lo, 0x2000)
        check(nlo % align == 0, f'{style}: {name} keeps its alignment {align:#x} ({nlo:#x})')
        if name != 'scft/External.bfotf':
            check(out[nlo:nhi] == arc[lo:hi], f'{style}: {name} unchanged')
    if not grown:
        check(len(out) == len(arc), f'{style}: archive size kept')
        lo, hi = start + entries[1][1], start + entries[1][2]
        check(out[:lo] == arc[:lo] and out[hi:] == arc[hi:], f'{style}: only the button font changed')
    else:
        check(len(out) == grown and len(out) > len(arc) and len(out) <= len(arc) + room, f'{style}: grown within its room')
    _, lo, hi = [m for m in m1 if m[0] == 'scft/External.bfotf'][0]
    nb = out[lo:hi]
    check(nb[:4] == blob[:4], f'{style}: bfotf header kept')
    key0 = xor(blob[4:8], struct.pack('>I', len(blob) - 8))
    key1 = xor(nb[4:8], struct.pack('>I', len(nb) - 8))
    check(key0 == key1, f'{style}: bfotf key kept')
    new = unbfotf(nb)
    check(new[:4] == b'OTTO', f'{style}: decodes')
    return res, new, r.stderr, grown


def compare(style, otf, res, new, expect_faces, expect_others, grown=False):
    f0, f1 = TTFont(io.BytesIO(otf)), TTFont(io.BytesIO(new))
    o0, o1 = outlines(f0), outlines(f1)   # decodes every glyph
    cmap = f0.getBestCmap()
    face = [cmap[cp] for cp in CPS[:4]]
    others = [cmap[cp] for cp in OTHERS]
    changed = set()
    if expect_faces:
        changed |= set(face)
    if expect_others:
        changed |= set(others)
    check(f0.getGlyphOrder() == f1.getGlyphOrder(), f'{style}: glyph order kept')
    for g in f0.getGlyphOrder():
        if g not in changed:
            check(drawn(o0[g]) == drawn(o1[g]), f'{style}: {g} untouched')
        else:
            check(drawn(o0[g]) != drawn(o1[g]) or (style == 'xbox' and g in face), f'{style}: {g} changed')
    hm0, hm1 = f0['hmtx'].metrics, f1['hmtx'].metrics
    for g in f0.getGlyphOrder():
        if g not in changed:
            check(hm0[g] == hm1[g], f'{style}: {g} metrics kept')
    if expect_faces and style == 'xbox':
        for a, b in ((0, 1), (1, 0), (2, 3), (3, 2)):
            check(drawn(o1[face[a]]) == drawn(o0[face[b]]), f'xbox: {face[a]} draws the old {face[b]}')
            check(hm1[face[a]] == hm0[face[b]], f'xbox: {face[a]} metrics of {face[b]}')
    gs = f1.getGlyphSet()
    for g in changed:
        b = BoundsPen(gs)
        gs[g].draw(b)
        adv = hm1[g][0]
        check(b.bounds is not None, f'{style}: {g} draws something')
        if b.bounds:
            x0, y0, x1, y1 = b.bounds
            if not (style == 'xbox' and g in face):   # Xbox face buttons: the game's own outlines
                check(x0 >= 15 and x1 <= adv - 15 and y0 >= 15 and y1 <= 590, f'{style}: {g} inside its advance {b.bounds} {adv}')
                check(abs(hm1[g][1] - round(x0)) <= 1, f'{style}: {g} lsb {hm1[g][1]} vs {x0}')
    if expect_faces and style != 'xbox':
        check(drawn(o1[face[0]]) != drawn(o0[face[0]]), f'{style}: face changed')
    for t in ('maxp', 'cmap', 'OS/2', 'name', 'post', 'hhea'):
        check(f0.reader[t] == f1.reader[t], f'{style}: table {t} kept')
    # the font is still whole: fontTools writes it again
    buf = io.BytesIO()
    f1.save(buf)
    # checksums: head.checkSumAdjustment makes the whole font sum to 0xB1B0AFBA; each table's own
    total = sum(struct.unpack('>%dI' % (len(new) // 4), new)) & 0xffffffff
    check(total == 0xB1B0AFBA, f'{style}: font checksum {total:#x}')
    nt = struct.unpack_from('>H', new, 4)[0]
    for i in range(nt):
        tag, cs, at, ln = struct.unpack_from('>4sIII', new, 12 + 16 * i)
        body = new[at:at + ln] + b'\0' * (-ln % 4)
        if tag == b'head':
            body = body[:8] + b'\0\0\0\0' + body[12:]
        check(at % 4 == 0, f'{style}: {tag} on 4 bytes')
        check(sum(struct.unpack('>%dI' % (len(body) // 4), body)) & 0xffffffff == cs, f'{style}: {tag} checksum')


def main():
    roomy, roomy12, tight = make_font(True), make_font(True, fmt12=True, seed=7), make_font(False)
    game = game_like_font()
    sizes = cs_sizes(game)
    face_budget = sum(sizes[cp] for cp in CPS[:4])
    check(230 <= face_budget <= 260 and sizes[0xE04B] <= 20 and sizes[0xE04C] <= 12, f'game-like font sizes {sizes}')
    for style in ('xbox', 'ps4', 'ps5'):
        res, new, err, grown = run(style, roomy)
        check(res == ALL and not grown, f'{style}: {ALL} glyphs changed in place (got {res}): {err}')
        compare(style, roomy, res, new, True, True)
        res, new, err, grown = run(style, roomy12, room=16384)
        check(res == ALL and not grown, f'{style} format 12: {ALL} glyphs in place, room not needed (got {res}): {err}')
        compare(style, roomy12, res, new, True, True)
        res, new, err, grown = run(style, tight)
        if style == 'xbox':   # the face buttons trade places exactly; the drawn icons do not fit
            check(res == 4, f'xbox tight: 4 glyphs (got {res}): {err}')
            compare(style, tight, res, new, True, False)
        else:
            check(res == 0 and new == tight, f'{style} tight: unchanged (got {res}): {err}')
        # [UIT 0458] the same font with room: every glyph
        res, new, err, grown = run(style, tight, room=16384, after=b'LAST' * 300)
        check(res == ALL and grown, f'{style} tight with room: {ALL} glyphs, grown (got {res}, {grown}): {err}')
        compare(style, tight, res, new, True, True, grown=True)
        # the game's log: no room in place for the face buttons, ZL ZR L R Plus Minus
        res, new, err, grown = run(style, game)
        if style == 'xbox':
            check(4 <= res < ALL and not grown, f'xbox game-like, no room: the face buttons trade places, not every icon fits (got {res}): {err}')
        else:
            check('face buttons\' new glyphs need' in err and 'no room for the new PLUS glyph' in err, f'{style} game-like: the log\'s lines: {err}')
            check(res < ALL and not grown, f'{style} game-like, no room: not all (got {res})')
        res, new, err, grown = run(style, game, room=16384, after=b'LAST' * 300)
        check(res == ALL and grown, f'{style} game-like with room: {ALL} glyphs (got {res}, grown {grown}): {err}')
        check('written again with room for' in err and 'font archive:' in err, f'{style} game-like: says it grew: {err}')
        compare(style, game, res, new, True, True, grown=True)
        # room too small: in place, as without room
        res2, new2, err2, grown2 = run(style, game, room=8)
        check(not grown2 and 'more than the 8' in err2, f'{style} game-like, room too small: in place ({err2})')
    # padding draws the same
    with tempfile.TemporaryDirectory() as td:
        subprocess.run([HARNESS, 'glyphs', td, '700', str(NOMINAL)], check=True)
        names = sorted({f.split('.')[0] for f in os.listdir(td)})
        for n in names:
            base = open(os.path.join(td, f'{n}.0.cs'), 'rb').read()
            ref = None
            for pad in range(10):
                b = open(os.path.join(td, f'{n}.{pad}.cs'), 'rb').read()
                check(len(b) == len(base) + pad, f'{n}: padded by {pad}')
                cs = T2CharString(bytecode=b, private=types.SimpleNamespace(nominalWidthX=NOMINAL, defaultWidthX=500, Subrs=[]), globalSubrs=[])
                rec = RecordingPen()
                cs.draw(rec)
                cs.decompile()
                check(cs.program[0] == 700 - NOMINAL, f'{n}: width operand')
                d = drawn(rec.value)
                if ref is None:
                    ref = d
                check(d == ref, f'{n}: pad {pad} draws the same')
    print('test_prompts.py:', f'{fails} FAILED' if fails else 'all ok')
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())

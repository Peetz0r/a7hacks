"""picpatch.h: the camera's pictures with their lettering drawn again (lettering.json), and which of them take the
accent colour. What goes in is only what we drew: the pixels that differ from the original (after the one change
made everywhere, fully transparent pixels getting colour 0), in the camera's order, drawn in Sony's colours. The
camera unpacks the original from the file, puts our pixels in (the font switch), turns the colours (the accent
colour, any hue: hue.py) and packs it again with the same encoder (native/helper/uxclz.c). With Sony's colours the
result is known here (its length and hash are checked before writing); in another colour it is only checked to
fit the room the original had, and if it doesn't, the camera merges the least used shades (camera() below is
what it does, step by step)."""
import os, sys, subprocess, collections
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import uxc, render, hue
from render import clean, redraw
from tile import tile, MOR
from lz import decode
from camera import PICTURES, fnv, DataFile, uxclz, credit

def fixed(p, lines):
    q = clean(p)
    for l in lines: q = redraw(q, dict(light=l['light'], boxes=l['boxes'], mbox=l.get('mbox'), span=l.get('span'), grid=l.get('grid')))
    return q
def to_raw(q):
    h, w = q.shape; aw, ah = (w + 7) & ~7, (h + 7) & ~7
    full = np.zeros((ah, aw), np.uint16); full[:h, :w] = q
    return tile(full)
def encode(raw, how='e'): return subprocess.run([uxclz(), how], input=raw, capture_output=True, check=True).stdout
def runs(old, new):
    """the pixels of new that differ from old (u16 each): u16 skip, u16 count, count pixels; ends with 0, 0"""
    a = np.frombuffer(old, '<u2'); b = np.frombuffer(new, '<u2')
    diff = np.nonzero(a != b)[0]; out = bytearray(); pos = 0; i = 0
    while i < len(diff):
        j = i
        while j + 1 < len(diff) and diff[j + 1] - diff[j] <= 3 and j + 1 - i < 65535: j += 1   # short gaps: keep going
        start, end = int(diff[i]), int(diff[j]) + 1
        skip = start - pos
        while skip > 65535: out += (65535).to_bytes(2, 'little') + (0).to_bytes(2, 'little'); skip -= 65535
        out += skip.to_bytes(2, 'little') + (end - start).to_bytes(2, 'little') + b[start:end].astype('<u2').tobytes()
        pos = end; i = j + 1
    return bytes(out + b'\0\0\0\0')
HOW = {'q': 1, 'm': 2, 'e': 0}         # uxclz.c's LZ_QUICK, LZ_MEDIUM, LZ_CHEAPEST
def pack(raw, room):
    """the quick way where it fits (the camera is slow), else the medium way, else the cheapest: (bytes, how)"""
    for m in 'qme':
        enc = encode(raw, m)
        if len(enc) <= room: return enc, HOW[m]
    return enc, HOW['e']

def fontonly(r, p, L):
    """picture r (pixels p) with lettering L in Sony's colours, the most grey levels (8, 6, 4) that fit the room:
    (packed, how, our pixels as runs, size unpacked), or None"""
    base = to_raw(clean(p))
    for lv in (8, 6, 4):
        render.LEVELS = lv
        raw = to_raw(fixed(p, L))
        enc, how = pack(raw, r['len'])
        if len(enc) <= r['len']: return enc, how, runs(base, raw), len(base)
    return None

# _raw's top bits: the picture takes the accent; it is a warning; it is the level; it has our lettering
ACCENT, WARNING, LEVEL, LETTERED = 1 << 31, 1 << 30, 1 << 29, 1 << 28
SIZE = (1 << 28) - 1

def entry(r, p, L, files):
    """picture r (pixels p, lettering L or None) as patches() lists it, or None if we leave it alone:
    [start, length, hash of the original (packed), hash of it unpacked, size unpacked | flags, width | height << 16,
    our pixels (runs, hex; '' if none), font only: packed length | how << 30, its hash, record id, resource id]"""
    acc = bool(hue.wants(p))
    fo = fontonly(r, p, L) if L else None
    if not acc and not fo: return None
    start = r['ro'] + 4 + r['off']; old = files[r['fn']][start:start + r['len']]
    aw, ah = (r['w'] + 7) & ~7, (r['h'] + 7) & ~7
    flags = (ACCENT if acc else 0) | (WARNING if acc and r['res'] in hue.WARNINGS else 0) | \
            (LEVEL if acc and hue.level(r['res'], r['w'], r['h']) else 0) | (LETTERED if fo else 0)
    return [start, r['len'], fnv(old), fnv(decode(old, aw * ah * 2)), aw * ah * 2 | flags, r['w'] | r['h'] << 16,
            fo[2].hex() if fo else '', (len(fo[0]) | fo[1] << 30) if fo else 0, fnv(fo[0]) if fo else 0, r['id'], r['res']]

def files():
    return {fn: open(os.path.join(uxc.APP, fn), 'rb').read() for fn in PICTURES}

def patches(cat, want):
    """per file of PICTURES, the entries (entry()) of the pictures we change"""
    stats = collections.Counter(); done = {}; out = {fn: [] for fn in PICTURES}; fs = files()
    for r in cat:
        if r['len'] > 0xffffff: continue
        h = r['h_']
        if h not in done: done[h] = entry(r, r['pic'], want.get(h), fs)
        e = done[h]
        if e is None: continue
        e = list(e); start = r['ro'] + 4 + r['off']
        e[0], e[1], e[9], e[10] = start, r['len'], r['id'], r['res']     # its own place (same pixels, same room?)
        if r['len'] != done[h][1]:
            e = entry(r, r['pic'], want.get(h), fs)                       # another room: its own fit
            if e is None: continue
        out[r['fn']].append(e)
        stats['pictures'] += 1; stats['with lettering'] += bool(e[4] & LETTERED); stats['accent'] += bool(e[4] & ACCENT)
        stats['colour only'] += bool(e[4] & ACCENT) and not e[4] & LETTERED
    return out, stats

# ---- what the camera does with a picture (native/helper/picbuild.c picbuild, step by step the same) ----
def _tiled(raw): return np.frombuffer(raw, '<u2').copy()
def _apply_runs(px, rn):
    pos = 0; i = 0
    while True:
        skip, cnt = int.from_bytes(rn[i:i + 2], 'little'), int.from_bytes(rn[i + 2:i + 4], 'little'); i += 4
        if not skip and not cnt: return
        pos += skip
        px[pos:pos + cnt] = np.frombuffer(rn[i:i + 2 * cnt], '<u2'); i += 2 * cnt; pos += cnt
def _nib(v): return np.array([(v >> 12) & 15, (v >> 8) & 15, (v >> 4) & 15, v & 15], np.int32)
def merges(px):
    """the picture with its least used colours merged into the nearest of the others, one more each time:
    yields the pictures with n - 1, n - 2, ... 2 colours (n <= 256). The colours in order of use (most first, then
    by value); each one dropped goes to the nearest kept one (the sum of the squared differences of R, G, B and
    alpha), on a tie the one used most."""
    c = collections.Counter(px.tolist())
    if len(c) > 256: return
    order = sorted(c, key=lambda v: (-c[v], v))
    N = np.array([_nib(v) for v in order])
    for k in range(len(order) - 1, 1, -1):
        to = {}
        for j in range(k, len(order)):
            d = ((N[:k] - N[j]) ** 2).sum(1)
            to[order[j]] = order[int(np.argmin(d))]
        out = px.copy()
        for v, w in to.items(): out[px == v] = w
        yield out
def _padding(w, h):
    """the positions (in the tiles' order) of the pixels outside the picture"""
    aw, ah = (w + 7) & ~7, (h + 7) & ~7; pos = []
    for t in range((ah // 8) * (aw // 8)):
        ty, tx = divmod(t, aw // 8)
        for i, (x, y) in enumerate(MOR):
            if tx * 8 + x >= w or ty * 8 + y >= h: pos.append(t * 64 + i)
    return np.array(pos, int)
MERGE_MAX = 16384                      # pictures bigger than this (unpacked) aren't merged: none needed it
def camera(orig, x, font, tables):
    """the picture as the camera makes it: orig, Sony's packed data; x, its entry from patches(); font: the font
    switch; tables: hue.table()s (accent, warning, level), or None for the accent switch off.
    -> (packed, how, what): what is 'font only', 'exact', 'merged N', 'padding', 'kept font only'; or None (stays
    Sony's)"""
    raw, wh = x[4] & SIZE, x[5]
    px = _tiled(decode(orig, raw))
    px[(px & 15) == 0] = 0
    lettered = bool(x[4] & LETTERED) and font
    if lettered: _apply_runs(px, bytes.fromhex(x[6]))
    t = None
    if tables is not None and x[4] & ACCENT:
        t = tables[1] if x[4] & WARNING else tables[2] if x[4] & LEVEL else tables[0]
        if t is not None and (t == np.arange(4096)).all(): t = None
    if t is None:
        if not lettered: return None
        enc = encode(px.astype('<u2').tobytes(), 'qme'[[1, 2, 0].index(x[7] >> 30)])
        return (enc, x[7] >> 30, 'font only') if len(enc) == x[7] & 0x3fffffff and fnv(enc) == x[8] else None
    px = np.where(px & 15, (t[px >> 4].astype(np.uint32) << 4) | (px & 15), 0).astype(np.uint16)
    room = x[1]
    enc, how = pack(px.astype('<u2').tobytes(), room)
    if len(enc) <= room: return enc, how, 'exact'
    if raw <= MERGE_MAX:
        for n, m in enumerate(merges(px), 1):
            enc = encode(m.astype('<u2').tobytes(), 'e')
            if len(enc) <= room: return enc, 0, 'merged %d' % n
    pad = _padding(wh & 0xffff, wh >> 16) if raw <= MERGE_MAX else []
    if len(pad):
        b = px.copy(); b[pad] = 0x000f
        enc = encode(b.astype('<u2').tobytes(), 'e')
        if len(enc) <= room: return enc, 0, 'padding'
    if lettered:
        r = camera(orig, x, True, None)
        return (r[0], r[1], 'kept font only') if r else None
    return None

PREFIX = {'image_cmn_43.uxc': 'PC', 'image_EVF.uxc': 'PE', 'image_DSLR_Only_43.uxc': 'PD', 'image_DSC_Only_43.uxc': 'PS'}
ORDER = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'order.txt')

def header(path, pics, font):
    """writes picpatch.h from patches()' lists: per file and picture, where its data is and how long, hashes of the
    original (packed and unpacked), its size unpacked with the flags, width and height, our pixels (runs: u16 skip,
    u16 count, the pixels; ending with 0, 0; packed with the same LZ77 as the pictures, and shared between pictures
    that are the same) and the font only way's packed length and hash. Then the order to do them in (order.txt)
    and the orange entries of the text colours. No pixels of Sony's, no colours: the camera makes those."""
    def packruns(b): return subprocess.run([uxclz(), 'e'], input=b, capture_output=True, check=True).stdout
    data = DataFile('picpatch'); arr = data.arr        # the arrays: into the data file (picpatch.c)
    out = ['/* Generated by generate/gen.py pictures: the camera\'s pictures with lettering in them, with the lettering',
           '   drawn again in %s.' % credit(font),
           '   Only the pixels we drew are here; the rest of each picture comes from the camera\'s own file, and its colours',
           '   from the accent colour chosen on the camera. */']
    maxraw = 0; maxcount = 0; maxruns = 0; ident = 0x811c9dc5
    allpics = []                                 # (file number, index, picture, its record in the file), for the order
    for k, fn in enumerate(PICTURES):
        pre = PREFIX[fn]; lo = pre.lower()
        P = sorted(pics[fn], key=lambda x: x[0])
        orig = open(os.path.join(uxc.APP, fn), 'rb').read()
        pool = b''; run = []; rlen = []; seen = {}
        for x in P:
            rb = bytes.fromhex(x[6]); maxruns = max(maxruns, len(rb)); rlen.append(len(rb))
            if rb and rb not in seen: seen[rb] = len(pool); pool += packruns(rb)
            run.append(seen.get(rb, 0))
        ids = sorted({x[9] for x in P})
        recs = {r['id']: r for r in uxc.records(fn)[1]}
        allpics += [(k, i, x, recs[x[9]]) for i, x in enumerate(P)]
        maxraw = max([maxraw] + [x[4] & SIZE for x in P]); maxcount = max(maxcount, len(P))
        cols = [('_off', [x[0] for x in P], 12), ('_len', [x[1] for x in P], 12), ('_old', [x[2] for x in P], 8),
                ('_ohash', [x[3] for x in P], 8), ('_raw', [x[4] for x in P], 12), ('_wh', [x[5] for x in P], 12),
                ('_run', run, 12), ('_rlen', rlen, 12), ('_fnlen', [x[7] for x in P], 12), ('_fnew', [x[8] for x in P], 8)]
        for _, v, _ in cols: ident = fnv(b''.join(int(a).to_bytes(4, 'little') for a in v) + ident.to_bytes(4, 'little'))
        out += ['/* %s: %d pictures, %d bytes of our pixels */' % (fn, len(P), len(pool)),
                '#define %s_SIZE %du' % (pre, len(orig)), '#define %s_COUNT %d' % (pre, len(P)),
                arr(lo + '_head', 'u8', list(orig[:16]))] + [arr(lo + n, 'u32', v, per) for n, v, per in cols] + \
               [arr(lo + '_runs', 'u8', list(pool), 32),
                '#define %s_NRID %d' % (pre, len(ids)), arr(lo + '_rid', 'u32', ids, 8),
                arr(lo + '_rix', 'u32', [next(j for j, x in enumerate(P) if x[9] == v) for v in ids], 12)]   # id -> picture
        print('  %s: %d pictures, %d bytes of our pixels' % (fn, len(P), len(pool)))
    # the order to do them in (order.txt): the first ones, the rest as they are in the files, the last ones
    def matches(rule, x, r):
        w = rule.split()
        if w[0] == 'id': return x[10] == int(w[1], 16)
        if w[0] == 'size': return '%dx%d' % (r['w'], r['h']) == w[1]
        if w[0] == 'stretch': return r['flags'] >> 24 == 0xe8
        if w[0] == 'level': return bool(x[4] & LEVEL)
        raise SystemExit('order.txt: what is ' + rule)
    rules = [l.split('#')[0].strip() for l in open(ORDER)]
    rules = [l.split(None, 1) for l in rules if l]
    def rank(t):
        """(group, rule): the "first" ones that take the accent (a change of colour shows at once), then the other
        "first" ones, then the level's, then everything not named, then the "last" ones"""
        for n, (where, rule) in enumerate(rules):
            if matches(rule, t[2], t[3]):
                if where != 'first': return (4, n)
                return (2, n) if rule == 'level' else (0, n) if t[2][4] & ACCENT else (1, n)
        return (3, 0)
    ranked = sorted(allpics, key=lambda t: (rank(t), t[0], t[1]))
    nfirst = sum(1 for t in ranked if rank(t)[0] <= 2)
    out += ['/* the order the pictures are done in (generate/pics/order.txt): file << 16 | picture; the first PIC_NFIRST are',
            '   the ones seen most, the last ones those hardly ever seen */',
            '#define PIC_NORD %d' % len(ranked), '#define PIC_NFIRST %d' % nfirst,
            arr('pic_ord', 'u32', [t[0] << 16 | t[1] for t in ranked], 12)]
    # the text accent: Sony's orange entries of color_cmn.uxc and style_cmn.uxc (the UI reads them as it needs a
    # colour); the camera turns them like the pictures, only where the file is the one we know (its size and hash,
    # with Sony's entries in place)
    for name, pre, f in (('color_cmn.uxc', 'COL', hue.colours), ('style_cmn.uxc', 'STY', hue.styles)):
        raw = open(os.path.join(uxc.APP, name), 'rb').read(); e = f(raw); lo = pre.lower()
        out += ['/* %s: Sony\'s orange entries, RGBA bytes as u32 (little endian) */' % name,
                '#define %s_SIZE %du' % (pre, len(raw)), '#define %s_HASH 0x%08xu' % (pre, fnv(raw)), '#define %s_N %d' % (pre, len(e)),
                arr(lo + '_off', 'u32', [o for o, a in e] or [0], 8),
                arr(lo + '_old', 'u32', [int.from_bytes(a, 'little') for o, a in e] or [0], 8)]
    out += ['/* the record of what the font patcher wrote is only good for this header */',
            '#define PIC_ID 0x%08xu' % ident,
            '#define PIC_MAXRAW %du' % maxraw, '#define PIC_MAXCOUNT %d' % max(1, maxcount), '#define PIC_MAXRUNS %du' % maxruns]
    out[4:4] = data.finish(path, 'pictures')
    with open(path, 'w') as f: f.write('\n'.join(out) + '\n')

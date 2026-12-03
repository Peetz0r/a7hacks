"""picpatch.h: the camera's pictures with their lettering drawn again (lettering.json) and the accent colour
turned (hue.py). What goes into the patch is only what we drew: the pixels that differ from the original (after
the one change made everywhere, fully transparent pixels getting colour 0), in the order the camera stores
them. The camera unpacks the original from the file, applies the same change and our pixels, and packs it
with the same encoder (native/uxclz.c): we check here that the result fits in the room the original had, and
record its length and a hash, which the camera checks before writing anything. Each picture three ways, for
A7HACKS.INI's font and accentcolor switches: both, font only (Sony's colours), accent only (Sony's lettering)."""
import os, sys, subprocess, collections
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import uxc, render, hue
from render import clean, redraw
from tile import tile
from lz import decode
from camera import PICTURES, fnv, c_array, uxclz, credit

def fixed(p, lines):
    q = clean(p)
    for l in lines: q = redraw(q, dict(light=l['light'], boxes=l['boxes'], mbox=l.get('mbox'), span=l.get('span')))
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
def build(r, p, L, hus, stats=None):
    """one way of the picture r (its pixels p): lettering L (or none) redrawn, the accent colour as each of hus
    allows (1: through hue.py's table, 0: Sony's colours), the first that fits the room the original had:
    (packed, our pixels as runs, levels, size unpacked, how packed, colour flags); None if none fits"""
    res = None
    for hu in hus:
        red = bool(hu) and r['res'] in hue.REDS          # a warning: red instead of green
        blue = bool(hu) and hue.blue(r['res'], r['w'], r['h'])   # the level: blue instead of green
        tint = (lambda q, red=red, blue=blue: hue.apply(q, red, blue)) if hu else (lambda q: q)
        base = to_raw(tint(clean(p)))
        for lv in ((8, 6, 4) if L else (0,)):
            render.LEVELS = lv or 8
            q = tint(fixed(p, L) if L else clean(p)); raw = to_raw(q)
            enc = encode(raw, 'q'); slow = 0                # the quick way where it fits (the camera is slow),
            if len(enc) > r['len']: enc = encode(raw, 'm'); slow = 2   # else the medium way, else the cheapest
            if len(enc) > r['len']: enc = encode(raw, 'e'); slow = 1
            res = (enc, raw, lv, slow, base, hu, red, blue)
            if len(enc) <= r['len']: break
        if len(res[0]) <= r['len']: break
        if hu and stats is not None: stats['hue dropped (no room)'] += 1
    enc, raw, lv, slow, base, hu, red, blue = res
    if len(enc) > r['len']: return None
    return (enc, runs(base, raw), lv, len(base), slow, hu | (2 if hu and red else 0) | (4 if hu and blue else 0))
def nl(enc, slow): return len(enc) | (slow & 1) << 31 | (slow >> 1) << 30
def hf(hu): return (hu & 1) << 31 | (hu >> 1 & 1) << 30 | (hu >> 2 & 1) << 29

def patches(cat, want):
    """per file of PICTURES, a list per picture changed: [start, length, hash of the original, packed length
    (and flags), hash of the new data, size unpacked (and colour flags), our pixels (runs, hex), record id,
    resource id, the font only way, the accent only way]"""
    stats = collections.Counter(); done = {}; out = {fn: [] for fn in PICTURES}
    files = {fn: open(os.path.join(uxc.APP, fn), 'rb').read() for fn in PICTURES}
    huew = {}                                      # does the picture take the accent colour (hue.py)?
    for r in cat:
        if r['h_'] not in huew: huew[r['h_']] = bool(hue.wants(r['pic']))
        if r['h_'] not in want and not huew[r['h_']]: continue
        if r['len'] > 0xffffff: continue
        if r['h_'] not in done:
            p = r['pic']; L = want.get(r['h_']); hw = huew[r['h_']]
            fa = build(r, p, L, [1, 0] if hw and L else [hw], stats)      # font and accent: what it always was
            # font only (Sony's colours) and accent only (Sony's lettering): their own only where the picture has
            # both, else the same as the one above, or not changed at all
            f_ = build(r, p, L, [0]) if L and hw else fa if L else None
            a_ = build(r, p, None, [1]) if L and hw else fa if hw else None
            done[r['h_']] = (fa, f_, a_)
        fa, f_, a_ = done[r['h_']]
        if fa is None: stats['toobig'] += 1; continue
        enc, rn, lv, rawlen, slow, hu = fa
        f = files[r['fn']]; start = r['ro'] + 4 + r['off']
        old = f[start:start + r['len']]
        # raw: top bit = the camera applies the accent colour table first; the next one: the warning (red) table
        # instead; the one after: the level's (blue). Then the font only way (packed length, hash, our pixels) and
        # the accent only way (packed length, hash, colour flags; no pixels of ours), each null where the picture
        # stays Sony's that way
        out[r['fn']].append([start, r['len'], fnv(old), nl(enc, slow), fnv(enc), rawlen | hf(hu), rn.hex(), r['id'], r['res'],
                             [nl(f_[0], f_[4]), fnv(f_[0]), f_[1].hex()] if f_ else None,
                             [nl(a_[0], a_[4]), fnv(a_[0]), hf(a_[5])] if a_ else None])
        stats['font only' if f_ else 'font only: Sony\'s'] += 1; stats['accent only' if a_ else 'accent only: Sony\'s'] += 1
        stats['ok'] += 1; stats['levels%d' % lv] += 1; stats['slow'] += slow & 1; stats['medium'] += slow >> 1; stats['hue'] += hu & 1; stats['red'] += hu >> 1 & 1; stats['blue'] += hu >> 2 & 1
        stats['lettering' if r['h_'] in want else 'colour only'] += 1
    return out, stats

PREFIX = {'image_cmn_43.uxc': 'PC', 'image_EVF.uxc': 'PE', 'image_DSLR_Only_43.uxc': 'PD', 'image_DSC_Only_43.uxc': 'PS'}
ORDER = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'order.txt')

def header(path, pics, font):
    """writes picpatch.h from patches()' lists: per file where each picture's data is and how long, a hash of the
    original data, the new data's length and hash, its size unpacked, and our pixels (runs: u16 skip, u16 count,
    the pixels; ending with 0, 0; packed with the same LZ77 as the pictures, and shared between pictures that are
    the same); the same again for the font only and the accent only ways. Then the order to do them in
    (order.txt), the colour tables and the text colours. No pixels of Sony's: only the ones we drew."""
    def pack(b): return subprocess.run([uxclz(), 'e'], input=b, capture_output=True, check=True).stdout
    arr = c_array
    out = ['/* Generated by generate/gen.py pictures: the camera\'s pictures with lettering in them, with the lettering',
           '   drawn again in %s.' % credit(font),
           '   Only the pixels we drew are here; the rest of each picture comes from the camera\'s own file. */']
    maxraw = 0; maxcount = 0; maxruns = 0
    allpics = []                                 # (file number, index, picture, its record in the file), for the order
    for k, fn in enumerate(PICTURES):
        pre = PREFIX[fn]; lo = pre.lower()
        P = sorted(pics[fn], key=lambda x: x[:9])
        orig = open(os.path.join(uxc.APP, fn), 'rb').read()
        runs_ = b''; run = []; rlen = []; seen = {}
        for x in P:
            r = bytes.fromhex(x[6]); maxruns = max(maxruns, len(r)); rlen.append(len(r))
            if r not in seen: seen[r] = len(runs_); runs_ += pack(r)
            run.append(seen[r])
        # the font only way: its own pixels (shared with the others where they are the same); the accent only way
        # has none (the empty runs, as the pictures that only change colour)
        frun = []; frlen = []
        for x in P:
            r = bytes.fromhex(x[9][2]) if x[9] else b'\0\0\0\0'; maxruns = max(maxruns, len(r)); frlen.append(len(r))
            if r not in seen: seen[r] = len(runs_); runs_ += pack(r)
            frun.append(seen[r])
        e = b'\0\0\0\0'
        if e not in seen: seen[e] = len(runs_); runs_ += pack(e)
        ids = sorted({x[7] for x in P})
        recs = {r['id']: r for r in uxc.records(fn)[1]}
        allpics += [(k, i, x, recs[x[7]]) for i, x in enumerate(P)]
        # each picture as Sony unpacked it: a hash, so that a copy the UI still holds is overwritten only when it
        # is exactly that
        ohash = [fnv(decode(orig[x[0]:x[0] + x[1]], x[5] & 0x1fffffff)) for x in P]
        maxraw = max([maxraw] + [x[5] & 0x1fffffff for x in P]); maxcount = max(maxcount, len(P))
        out += ['/* %s: %d pictures, %d bytes of our pixels */' % (fn, len(P), len(runs_)),
                '#define %s_SIZE %du' % (pre, len(orig)), '#define %s_COUNT %d' % (pre, len(P)),
                arr(lo + '_head', 'u8', list(orig[:16])),
                arr(lo + '_off', 'u32', [x[0] for x in P], 12), arr(lo + '_len', 'u32', [x[1] for x in P], 12),
                arr(lo + '_old', 'u32', [x[2] for x in P], 8), arr(lo + '_nlen', 'u32', [x[3] for x in P], 12),
                arr(lo + '_new', 'u32', [x[4] for x in P], 8), arr(lo + '_raw', 'u32', [x[5] for x in P], 12),
                arr(lo + '_ohash', 'u32', ohash, 8),
                arr(lo + '_run', 'u32', run, 12), arr(lo + '_rlen', 'u32', rlen, 12), arr(lo + '_runs', 'u8', list(runs_), 32),
                '/* the font only way (Sony\'s colours; _fnlen 0: the picture stays Sony\'s that way) and the accent only way',
                '   (Sony\'s lettering, no pixels of ours: _ERUN, the empty runs; _anlen 0: stays Sony\'s) */',
                arr(lo + '_fnlen', 'u32', [x[9][0] if x[9] else 0 for x in P], 12),
                arr(lo + '_fnew', 'u32', [x[9][1] if x[9] else 0 for x in P], 8),
                arr(lo + '_frun', 'u32', frun, 12), arr(lo + '_frlen', 'u32', frlen, 12),
                arr(lo + '_anlen', 'u32', [x[10][0] if x[10] else 0 for x in P], 12),
                arr(lo + '_anew', 'u32', [x[10][1] if x[10] else 0 for x in P], 8),
                arr(lo + '_araw', 'u32', [(x[5] & 0x1fffffff) | (x[10][2] if x[10] else 0) for x in P], 12),
                '#define %s_ERUN %du' % (pre, seen[e]),
                '#define %s_NRID %d' % (pre, len(ids)), arr(lo + '_rid', 'u32', ids, 8),
                arr(lo + '_rix', 'u32', [next(j for j, x in enumerate(P) if x[7] == v) for v in ids], 12)]   # id -> picture
        print('  %s: %d pictures, %d bytes of our pixels' % (fn, len(P), len(runs_)))
    # the order to do them in (order.txt): the first ones, the rest as they are in the files, the last ones
    def matches(rule, x, r):
        w = rule.split()
        if w[0] == 'id': return x[8] == int(w[1], 16)
        if w[0] == 'size': return '%dx%d' % (r['w'], r['h']) == w[1]
        if w[0] == 'stretch': return r['flags'] >> 24 == 0xe8
        if w[0] == 'level': return bool(x[5] >> 29 & 1)
        raise SystemExit('order.txt: what is ' + rule)
    rules = [l.split('#')[0].strip() for l in open(ORDER)]
    rules = [l.split(None, 1) for l in rules if l]
    def rank(t):
        for n, (where, rule) in enumerate(rules):
            if matches(rule, t[2], t[3]): return (0, n) if where == 'first' else (2, n)
        return (1, 0)
    ranked = sorted(allpics, key=lambda t: (rank(t), t[0], t[1]))
    nfirst = sum(1 for t in ranked if rank(t)[0] == 0)
    out += ['/* the order the pictures are done in (generate/pics/order.txt): file << 16 | picture; the first PIC_NFIRST are',
            '   the ones seen most, the last ones those hardly ever seen */',
            '#define PIC_NORD %d' % len(ranked), '#define PIC_NFIRST %d' % nfirst,
            arr('pic_ord', 'u32', [t[0] << 16 | t[1] for t in ranked], 12)]
    out += ['/* the accent colour: Sony\'s orange turned %d degrees; RGB444 -> RGB444, for pictures marked in _raw */' % hue.HUE,
            arr('pic_hue', 'u16', [int(v) for v in hue.LUT], 16),
            '/* the warning colour (the empty battery): the warm hues turned to red; for pictures marked in _raw (bit 30) */',
            arr('pic_red', 'u16', [int(v) for v in hue.REDLUT], 16),
            '/* the level\'s marks: the warm hues turned %d degrees (blue); for pictures marked in _raw (bit 29) */' % hue.BLUE,
            arr('pic_blue', 'u16', [int(v) for v in hue.BLUELUT], 16)]
    # the text accent: entries of color_cmn.uxc (the UI reads it as it needs a colour), only where the file is
    # the one we know (its size and hash, with our entries back as they were)
    col = open(os.path.join(uxc.APP, 'color_cmn.uxc'), 'rb').read()
    ce = hue.colours(col)
    out += ['/* the text accent colours: color_cmn.uxc entries, RGBA bytes as u32 (little endian) */',
            '#define COL_SIZE %du' % len(col), '#define COL_HASH 0x%08xu' % fnv(col), '#define COL_N %d' % len(ce),
            arr('col_off', 'u32', [o for o, a, b in ce] or [0], 8),
            arr('col_old', 'u32', [int.from_bytes(a, 'little') for o, a, b in ce] or [0], 8),
            arr('col_new', 'u32', [int.from_bytes(b, 'little') for o, a, b in ce] or [0], 8)]
    sty = open(os.path.join(uxc.APP, 'style_cmn.uxc'), 'rb').read()
    se = hue.styles(sty)
    out += ['/* the text styles\' colours: style_cmn.uxc entries, the same way */',
            '#define STY_SIZE %du' % len(sty), '#define STY_HASH 0x%08xu' % fnv(sty), '#define STY_N %d' % len(se),
            arr('sty_off', 'u32', [o for o, a, b in se] or [0], 8),
            arr('sty_old', 'u32', [int.from_bytes(a, 'little') for o, a, b in se] or [0], 8),
            arr('sty_new', 'u32', [int.from_bytes(b, 'little') for o, a, b in se] or [0], 8)]
    out += ['#define PIC_MAXRAW %du' % maxraw, '#define PIC_MAXCOUNT %d' % max(1, maxcount), '#define PIC_MAXRUNS %du' % maxruns]
    with open(path, 'w') as f: f.write('\n'.join(out) + '\n')

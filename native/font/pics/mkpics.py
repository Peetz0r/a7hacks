"""Builds the picture patches. For every picture whose lettering was found and confirmed: the picture with
Comic Relief lettering. What goes into the patch is only what we drew: the pixels that differ from the
original (after the one change made everywhere, fully transparent pixels getting colour 0), in the order the
camera stores them. The camera unpacks the original from the file, applies the same change and our pixels,
and packs it with the same encoder (uxclz.c): mkpics checks that the result fits in the room the original
had, and records its length and a hash, which the camera checks before writing anything."""
import sys as _sys
_HELP = """usage: python3 mkpics.py        (step 4 of 5, see README)
Redraws the confirmed lettering in Comic Relief Bold and writes image_*.uxc.pics.json: per picture only the
pixels we drew, the length and hash of the new picture as packed by uxclz, and a hash of the original; and the
same for the picture with only the lettering (Sony's colours) and with only the accent colour (Sony's lettering).
Reads scan2.pkl, cat.pkl and overrides.pkl and the camera's pictures ($UXCAPP: the folder with its
image_*.uxc); also writes texts.pkl. Env UXCLZ (default: uxclz next to this script); HUE, RED, BLUE: see hue.py.

This help text was written by an LLM"""
if __name__ == '__main__' and _sys.argv[1:] in (['--help'], ['-h']):
    print(_HELP)
    _sys.exit(0)
import sys, pickle, json, subprocess, collections, os; sys.path.insert(0, '.')
import numpy as np
from uxc import *; from ocr import *; from render import *
import render, hue
from ocr import finalize2, confirmed_lines
from tile import tile
FILES = ['image_cmn_43.uxc', 'image_EVF.uxc', 'image_DSLR_Only_43.uxc', 'image_DSC_Only_43.uxc']
UXCLZ = os.environ.get('UXCLZ', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'uxclz'))
def fnv(b):
    h = 0x811c9dc5
    for c in b: h = ((h ^ c) * 0x01000193) & 0xffffffff
    return h
def fixed(p, lines):
    q = clean(p)
    for l in lines: q = redraw(q, dict(light=l['light'], boxes=l['boxes'], mbox=l.get('mbox'), span=l.get('span')))
    return q
def to_raw(q):
    h, w = q.shape; aw, ah = (w + 7) & ~7, (h + 7) & ~7
    full = np.zeros((ah, aw), np.uint16); full[:h, :w] = q
    return tile(full)
def encode(raw, how='e'): return subprocess.run([UXCLZ, how], input=raw, capture_output=True, check=True).stdout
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
if __name__ == '__main__':
    S = pickle.load(open('scan2.pkl', 'rb'))
    cat = pickle.load(open('cat.pkl', 'rb')); byh = {}
    for r in cat: byh.setdefault(r['h_'], r)
    want = {}
    OV = pickle.load(open('overrides.pkl', 'rb')) if os.path.exists('overrides.pkl') else {}   # read by a person / the vocabulary
    for s in S:
        if s['fn'] not in FILES: continue
        L = confirmed_lines(s['lines'], byh[s['h_']]['pic'], OV.get(s['h_'], ()))
        if L: want[s['h_']] = L
    for h, L in OV.items():                       # pictures the scan found nothing in, whose lettering is known
        if h not in want and h in byh and any(l.get('settled') == 'known' for l in L): want[h] = list(L)
    stats = collections.Counter(); done = {}; out = {fn: [] for fn in FILES}; texts = {}
    files = {fn: open(APP + fn, 'rb').read() for fn in FILES}
    huew = {}                                      # does the picture take the accent colour (hue.py)?
    for r in cat:
        if r['fn'] not in FILES: continue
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
            texts[r['h_']] = [l['text'] for l in L] if L else []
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
        if lv == 4: print('4 levels:', r['fn'], hex(r['res']))
    for fn in FILES:
        json.dump({'size': len(files[fn]), 'head': files[fn][:16].hex(), 'pics': sorted(out[fn], key=lambda x: x[:9])}, open(fn + '.pics.json', 'w'))
        print(fn, len(out[fn]), 'pictures', sum(len(x[6]) // 2 for x in out[fn]), 'bytes of our pixels')
    print(stats)
    pickle.dump(texts, open('texts.pkl', 'wb'))

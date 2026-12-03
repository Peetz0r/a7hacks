"""Finds the lettering in the camera's pictures, for a new lettering.json (gen.py find). Three readings have to
agree before a line counts as found:
  the shapes   ocr.py splits each picture into light (or dark) shapes and matches each against Univers and two
               condensed sans fonts; shapes in a row make a line
  Tesseract    reads each line again, from just the shapes matched; where both agree (up to look-alikes such
               as O and 0), the line is confirmed (ocr.finalize2)
  rules        settle lines the two don't agree on, from what is known about the camera's lettering: a word
               confirmed elsewhere in the pictures (the vocabulary), OFF/AUTO/USB beside an icon, ISO values,
               the D-R/DRO/HDR/ISO boxes, the creative style badges and Sony's warning sign (badges.py)
A line next to lettering that wasn't confirmed is left out (half a label in another font is worse than none).
This takes a few minutes, and what Tesseract reads differs a little between its versions: so the result is a
proposal, compared with the list, not the list itself."""
import os, sys, subprocess, collections, difflib
import numpy as np
from PIL import Image
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
from ocr import lines, accept, split, components, finalize2, confirmed_lines
import badges
from camera import tmpdir

def scan(cat, log=print):
    """the lines the shapes make, per distinct picture: [dict(fn, res, h_, lines)]"""
    seen = set(); res = []
    for k, r in enumerate(cat):
        if r['h_'] in seen: continue
        seen.add(r['h_'])
        p = r['pic']
        if p.shape[0] * p.shape[1] > 400 * 300: continue
        try: L = [l for l in lines(p) if accept(l)]
        except Exception: L = []
        if L:
            res.append(dict(fn=r['fn'], res=r['res'], h_=r['h_'], lines=[dict(text=l['text'], score=float(l['score']), light=l['light'], H=l['H'],
                boxes=[(c['x0'], c['y0'], c['x1'], c['y1'], c['ch'], float(c['score'])) for c in l['chars']]) for l in L]))
        if k % 1000 == 0: log('  shapes: %d of %d pictures' % (k, len(cat)))
    return res

WL = '0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz+-/%'
def tesseract(S, byh, log=print):
    """has Tesseract read every line, from just the shapes matched: sets each line's 'tess' and 'sim'"""
    def norm(s): return s.upper().replace('0', 'O').replace('1', 'I').replace('L', 'I').replace('J', 'I')
    def sim(a, b): return difflib.SequenceMatcher(None, norm(a), norm(b)).ratio()
    def job(arg):
        k, li, p, l = arg
        comps = components(p, l['light'])
        boxes = {(b[0], b[1], b[2], b[3]) for b in l['boxes']}
        m = np.zeros(p.shape, bool)
        for c in comps:
            if (c['x0'], c['y0'], c['x1'], c['y1']) in boxes: m[c['y0']:c['y1'], c['x0']:c['x1']] |= c['mask']
        ys, xs = np.nonzero(m); m = m[ys.min():ys.max() + 1, xs.min():xs.max() + 1]
        H = m.shape[0]; sc = max(2, int(48 / max(H, 1)))
        im = Image.fromarray(np.where(m, 0, 255).astype(np.uint8)).resize((m.shape[1] * sc, m.shape[0] * sc), Image.NEAREST)
        pad = Image.new('L', (im.size[0] + 40, im.size[1] + 40), 255); pad.paste(im, (20, 20))
        fn = os.path.join(tmpdir(), '%d_%d.png' % (k, li)); pad.save(fn)
        r = subprocess.run(['tesseract', fn, '-', '--psm', '7', '-c', 'tessedit_char_whitelist=' + WL], capture_output=True, text=True)
        os.remove(fn)
        return k, li, r.stdout.strip().replace(' ', '')
    jobs = [(k, li, byh[s['h_']]['pic'], l) for k, s in enumerate(S) for li, l in enumerate(s['lines'])]
    with ThreadPoolExecutor(8) as ex:
        for n, (k, li, t) in enumerate(ex.map(job, jobs)):
            l = S[k]['lines'][li]; l['tess'] = t; l['sim'] = sim(t, l['text'])
            if n % 1000 == 0: log('  Tesseract: %d of %d lines' % (n, len(jobs)))

LOOK = str.maketrans({'0': 'O', '1': 'I', 'l': 'I', 'i': 'I', 'J': 'I', 'j': 'I', '5': 'S', '8': 'B', '2': 'Z', '|': 'I'})
def norm(s): return s.upper().translate(LOOK)
WORDS = ('OFF', 'AUTO', 'USB')
ISOVALUES = set('50 64 80 100 125 160 200 250 320 400 500 640 800 1000 1250 1600 2000 2500 3200 4000 5000 6400 8000 10000 12800 16000 20000 25600 32000 40000 51200 64000 80000 102400 128000 160000 204800 256000 320000 409600'.split())

def settle(S, byh):
    """lines the shapes and Tesseract don't agree on, settled by the rules: {picture hash: [lines]}"""
    sl = {s['h_']: s for s in S}
    out = collections.defaultdict(list); stats = collections.Counter()
    # the vocabulary: words confirmed somewhere (in the spelling seen most), for lines read alike elsewhere
    forms = collections.defaultdict(collections.Counter)
    groups = collections.defaultdict(list)                  # unconfirmed lines read alike: (shapes, Tesseract)
    for s in S:
        p = byh[s['h_']]['pic']
        for l in s['lines']:
            f = finalize2(l, p)
            if f: forms[f['text'].upper()][f['text']] += 1
            elif l.get('tess'): groups[(l['text'], l['tess'])].append(s['h_'])
    for (text, tess), hs in groups.items():
        # words only (a number "confirmed elsewhere" says nothing about this one, and loses its decimal point);
        # only a word that really is in the vocabulary; where the shapes' word isn't but Tesseract's is (the
        # shapes took R for B, H or P, K for R), Tesseract's
        if sum(c.isalpha() for c in tess) < 2: continue
        w = tess if tess.upper() in forms else None
        if w is None: continue
        f = forms[w.upper()]; w = w if w in f else f.most_common(1)[0][0]
        for h in dict.fromkeys(hs):
            for l in sl[h]['lines']:
                if l['text'] != text or l.get('tess') != tess: continue
                ours = ''.join(b[4] for b in l['boxes']); chars = w.replace(' ', '')
                # through the usual rules (case from positions, decimal points), and only if it differs from what
                # the shapes looked like in one character at most
                diff = [(x, y) for x, y in zip(chars, ours) if norm(x) != norm(y)]
                if len(chars) != len(ours) or len(diff) > 1 or any(x.isdigit() or y.isdigit() for x, y in diff):
                    stats['vocabulary no fit'] += 1; continue
                f2 = finalize2(dict(l, tess=chars), byh[h]['pic'], force=True)
                if not f2: stats['vocabulary no fit'] += 1; continue
                out[h].append(dict(f2, settled='vocabulary', orig=l['text'])); stats['vocabulary'] += 1

    # OFF and AUTO beside an icon or a badge (the microphone, D-R, ...): whole words on their own, so what's next
    # to them (or read into the line) doesn't hold them back. The line's last shapes, as tall as each other, read
    # the word.
    for h, s_ in sl.items():
        have = {(l.get('tess'), l.get('orig')) for l in out.get(h, [])}
        for l in s_['lines']:
            bx = l['boxes']; t = (l.get('tess') or '').upper()
            if not l['light'] or (l.get('tess'), l['text']) in have: continue
            done = False
            for w in WORDS:
                n = len(w)
                # the word at the end of the line (an icon read into its start) or at its start (a bar read as '-')
                for ws, txt in ((bx[-n:], l['text'][-n:]), (bx[:n], l['text'][:n])):
                    if len(bx) < n or txt.upper().replace('0', 'O').replace('D', 'O') != w.replace('0', 'O'): continue
                    if not (w[:2] in t or w[-2:] in t): continue
                    hs = [b[3] - b[1] for b in ws]
                    if max(hs) > 1.2 * min(hs) or any(ws[i + 1][0] - ws[i][2] > 0.5 * hs[0] for i in range(n - 1)): continue
                    boxes = [tuple(b[:4]) + (ch, 1.0) for b, ch in zip(ws, w)]
                    out[h].append(dict(l, boxes=boxes, text=w, settled='word', orig=l['text'], free=True)); stats['word ' + w] += 1
                    done = True; break
                if done: break

    # whole numbers Tesseract reads where the shapes lost a digit (ISO values: '100' read as '00'), and an ISO
    # beside a number that the scan missed altogether
    isov = lambda t: (t or '').replace('O', '0').replace('o', '0') in ISOVALUES
    for h, s_ in sl.items():
        have = {(l.get('tess'), l.get('orig')) for l in out.get(h, [])}
        for l in s_['lines']:
            if (l.get('tess'), l['text']) in have: continue
            if not isov(l.get('tess')): continue          # ISO values only (not 5.6 read as 56, nor the 250 of 1/250)
            n = badges.number_line(byh[h]['pic'], l)
            if n: out[h].append(n); stats['number'] += 1
        if any(isov(l.get('tess')) or isov(l['text']) for l in s_['lines'] + out.get(h, [])) and not any('ISO' in (l.get('tess') or '') + l['text'] for l in s_['lines']):
            il = badges.iso_line(byh[h]['pic'], s_['lines'] + out[h])
            if il: out[h].append(il); stats['word ISO'] += 1

    # the D-R / DRO / HDR / ISO boxes (and the HI beside an ISO box)
    for h, s_ in sl.items():
        hl = badges.hi_line(byh[h]['pic'], s_['lines'])
        if hl and not any(l.get('text') == 'HI' for l in out.get(h, [])): out[h].append(hl); stats['word HI'] += 1
        for L in badges.box_lines(byh[h]['pic'], s_['lines']):
            out[h].append(L); stats['box ' + L['text']] += 1
    # the creative style badges: made from their shapes, in place of anything else for that picture
    for h, s_ in sl.items():
        L = badges.lines_for(byh[h]['pic'], s_['lines'])
        if L: out[h] = L; stats['badge'] += 1
    # Sony's warning sign (a box with a '!' cut out), wherever it is
    for h, r in byh.items():
        L = badges.warn_lines(r['pic'], out.get(h, []))
        if L: out[h] = out.get(h, []) + L; stats['warning sign'] += len(L)
    return dict(out), stats

def find(cat, log=print):
    """{picture hash: its lines} for every picture in cat with lettering found"""
    byh = {}
    for r in cat: byh.setdefault(r['h_'], r)
    log('reading the shapes ...'); S = scan(cat, log)
    log('having Tesseract read %d lines ...' % sum(len(s['lines']) for s in S)); tesseract(S, byh, log)
    log('settling the rest ...'); OV, stats = settle(S, byh)
    log('  %s' % ', '.join('%s %d' % kv for kv in sorted(stats.items())))
    want = {}
    for s in S:
        L = confirmed_lines(s['lines'], byh[s['h_']]['pic'], OV.get(s['h_'], ()))
        if L: want[s['h_']] = L
    for h, L in OV.items():                       # pictures the scan found nothing in (the warning signs)
        if h not in want and h in byh and any(l.get('settled') == 'known' for l in L): want[h] = list(L)
    return want

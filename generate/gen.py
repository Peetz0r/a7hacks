"""Makes the two headers the font patcher (../native/helper/font.c, pics.c) is built from, and their data (for the data
file, ../native/data/), from a copy of the camera's /usr/share/app. See docs/Generate.md."""
import argparse, os, sys, shutil, time, logging
logging.getLogger("fontTools").setLevel(logging.ERROR)    # its warnings about Sony's font headers
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, 'icons'), os.path.join(HERE, 'pics')]
import camera
from camera import Camera, LTT, ICONS, PICTURES, COLOURS

HELP = """usage: python3 gen.py COMMAND [options]

  fonts      fontpatch.h and its data, fontpatch.c: the camera's UI font (Univers) and the lettering in its icon
             font, in another font; the same for Android's fonts (its Univers is the same; Roboto Bold; its older
             icon font)
  pictures   picpatch.h and its data, picpatch.c: the lettering in the camera's pictures (pics/lettering.json)
             drawn again in the bold font (the edit box's character sheets in the regular one), and which pictures
             take the accent colour (its hue is chosen on the camera)
  sheets     before/after sheets for checking by eye: the icons changed, and some pictures as the camera makes
             them with --hue (--all: every picture, and the icon font's groups of shapes, for corrections in
             icons/fixshapes.json)
  find       looks for lettering in the pictures anew (takes minutes, needs Tesseract): writes what it finds
             that differs from pics/lettering.json to lettering.found.json, with before/after sheets
  review     goes through lettering.found.json in the browser, picture by picture; each decision goes
             straight into pics/lettering.json (--port: default 8765)
  toast      toastfont.h: the glyphs of the helper's own on-screen text (the clock, messages) in the bold font,
             in two sizes (LCD, EVF);
             needs no copy of the camera

options (all commands):
  --camera DIR    the copy of the camera's /usr/share/app (default: camera)
  --android DIR   the copy of the camera's /android/system/fonts (default: android; fonts only)
  --out DIR       where to write (default: the current folder)
  --font FILE     the font for the UI (default: Comic Relief Regular, the app's own copy)
  --bold FILE     the font for the icons and pictures (default: Comic Relief Bold)
options (sheets): --hue DEGREES  the accent colour to show: Sony's orange turned that far (default 75: green;
                0: Sony's colours); the warnings and the level follow pics/hue.py's rules, as on the camera
options (pictures, sheets, find, review): --lettering FILE  another list than pics/lettering.json

This help text was written by an LLM"""

def options(argv):
    p = argparse.ArgumentParser(add_help=False)
    p.add_argument('command', nargs='?', choices=['fonts', 'pictures', 'sheets', 'find', 'review', 'toast'])
    p.add_argument('-h', '--help', action='store_true')
    p.add_argument('--camera', default='camera'); p.add_argument('--out', default='.')
    p.add_argument('--android', default='android')
    p.add_argument('--font', default=os.path.join(camera.FONTS, 'ComicRelief-Regular.ttf'))
    p.add_argument('--bold', default=os.path.join(camera.FONTS, 'ComicRelief-Bold.ttf'))
    p.add_argument('--hue', type=int, default=75)
    p.add_argument('--lettering', default=None); p.add_argument('--all', action='store_true')
    p.add_argument('--port', type=int, default=8765)
    a = p.parse_args(argv)
    if a.help or not a.command: print(HELP); sys.exit(0)
    for f in (a.font, a.bold):
        if not os.path.exists(f): sys.exit('no font %s' % f)
    os.makedirs(a.out, exist_ok=True)
    return a

def out(a, name): return os.path.join(a.out, name)

def icon_letters(cam, bold):
    """the icon font's lettering in bold: (patches, the patched font, {icon: letters}, report, shapes, groups)"""
    import shapes, classify, runs, letters
    S, G = shapes.find(cam.path(ICONS))
    classify.classify(S, cam.univers())
    runs.mark(S)
    return letters.replace(S, cam.path(ICONS), bold) + (S, G)

def moved(patches, frm, to):
    """patches [(offset, old, new)] of whole glyphs of the TrueType font frm, moved to the same glyphs (by
    codepoint, else by name) in the font to; only where the old bytes there are the same. (moved patches, the
    index in patches (sorted) of each, how many not)"""
    import io, bisect
    from fontTools.ttLib import TTFont
    A, B = TTFont(io.BytesIO(frm)), TTFont(io.BytesIO(to))
    def table(raw, tag):
        import struct
        for i in range(struct.unpack('>H', raw[4:6])[0]):
            t, _, o, _ = struct.unpack('>4sIII', raw[12 + 16 * i:28 + 16 * i])
            if t == tag: return o
    ga, gb = table(frm, b'glyf'), table(to, b'glyf')
    oa, ob = A.getGlyphOrder(), B.getGlyphOrder()
    la, lb = A['loca'], B['loca']
    starts = [ga + la[i] for i in range(len(oa))]
    rev = {g: c for c, g in A.getBestCmap().items()}; cb = B.getBestCmap(); ib = {g: i for i, g in enumerate(ob)}
    out, idx, miss = [], [], 0
    for k, (off, old, new) in enumerate(sorted(patches)):
        i = bisect.bisect_right(starts, off) - 1; g = oa[i]
        h = cb.get(rev[g]) if g in rev else (g if g in ib else None)
        if h is None: miss += 1; continue
        o2 = gb + lb[ib[h]] + (off - starts[i])
        if to[o2:o2 + len(old)] != old or o2 + len(old) > gb + lb[ib[h] + 1]: miss += 1; continue
        out.append((o2, old, new)); idx.append(k)
    return out, idx, miss

ANDROID = ['UniversOTS-SJ.ttf', 'Roboto-Bold.ttf', 'Sony_DI_Icons.ttf']

def fonts(a):
    import univers, fontheader
    cam = Camera(a.camera, need=[LTT, ICONS])
    miss = [n for n in ANDROID if not os.path.exists(os.path.join(a.android, n))]
    if miss: sys.exit('not in %s: %s\n(copy them from the camera\'s /android/system/fonts)' % (a.android, ', '.join(miss)))
    adroid = Camera(a.android)
    if adroid.read(ANDROID[0]) != cam.read(LTT)[camera.UNIVERS_AT:camera.UNIVERS_AT + camera.UNIVERS_LEN]:
        sys.exit('Android\'s Univers isn\'t the one inside %s: the patcher counts on that (FP_AT)' % LTT)
    print('the UI font (Univers) ...')
    up, _, report, s = univers.make(cam.read(LTT), a.font)
    for l in univers.describe(report, s): print('  ' + l)
    print('the lettering in the icons ...')
    ip, _, done, report, _, _ = icon_letters(cam, a.bold)
    print('  %d icons changed (%s)' % (len(done), ', '.join('%s %d' % kv for kv in sorted(report.items()))))
    print('Android\'s Roboto Bold (its glyph table shared out anew) ...')
    rp, _, report, s = univers.make(adroid.read(ANDROID[1]), a.bold, serif=1.0, at=0, length=None, relayout=True)
    for l in univers.describe(report, s): print('  ' + l)
    print('  glyph table: %d of %d bytes; dropped (unused) %d' % (report['bytes'] + (len(report.get('dropped', [])),)))
    aip, aidx, miss = moved(ip, cam.read(ICONS), adroid.read(ANDROID[2]))
    print('Android\'s (older) icon font: %d of the %d icons changed, %d not in it' % (len(aip), len(ip), miss))
    print(out(a, 'fontpatch.h') + ':')
    fontheader.header(out(a, 'fontpatch.h'), [('FP', up, cam.read(LTT), LTT), ('IP', ip, cam.read(ICONS), ICONS),
                                             ('RP', rp, adroid.read(ANDROID[1]), 'Android ' + ANDROID[1]),
                                             ('AIP', aip, adroid.read(ANDROID[2]), 'Android ' + ANDROID[2], ('IP', aidx))],
                      camera.credit(a.font, a.bold))

def pictures_setup(a, need=()):
    import uxc, hue, render, lettering
    cam = Camera(a.camera, need=PICTURES + list(need))
    uxc.APP = cam.folder
    hue.setup(a.hue)
    render.use_font(a.bold, a.font)
    print('reading the pictures ...')
    cat = uxc.catalogue(PICTURES)
    return cam, cat, lettering.load(a.lettering or lettering.PATH)

def pictures(a):
    import pictures as P, lettering
    cam, cat, L = pictures_setup(a, COLOURS)
    print('drawing the lettering again (a minute or so) ...')
    pics, stats = P.patches(cat, lettering.by_hash(L, cat))
    print('  %d pictures: %d with lettering, %d only take the accent colour; lettering without room: %d' % (
        stats['pictures'], stats['with lettering'], stats['colour only'], stats['lettering: no room']))
    print(out(a, 'picpatch.h') + ':')
    P.header(out(a, 'picpatch.h'), pics, a.bold)

def sheets(a):
    import sheets as SH, lettering
    cam = Camera(a.camera, need=[LTT, ICONS])
    print('the icons ...')
    _, new, done, _, S, G = icon_letters(cam, a.bold)
    newp = os.path.join(camera.tmpdir(), 'icons.ttf')
    with open(newp, 'wb') as f: f.write(new)
    for n in SH.changed(cam.path(ICONS), newp, done, out(a, 'icons')): print('  ' + n)
    if a.all:
        for n in SH.groups(S, G, cam.path(ICONS), out(a, 'shapes')): print('  ' + n)
    import pictures as P, hue
    cam, cat, L = pictures_setup(a)
    want = lettering.by_hash(L, cat); fs = P.files()
    tables = None if not hue.norm(a.hue) else tuple(hue.table(w) for w in hue.ways(a.hue))
    rs = [r for r in cat if r['len'] <= 0xffffff and (a.all or (r['fn'], r['res']) in SH.SAMPLE)]
    rs = list({r['h_']: r for r in reversed(rs)}.values())[::-1]       # each picture once
    print('the pictures (%d), the accent turned %d degrees ...' % (len(rs), a.hue))
    tiles = []
    for r in rs:
        e = P.entry(r, r['pic'], want.get(r['h_']), fs)
        if e is None: continue
        res = P.camera(fs[r['fn']][e[0]:e[0] + e[1]], e, True, tables)
        tiles.append(SH.tile2(r, res, e))
    for n in SH.pages(tiles, out(a, 'pictures')): print('  ' + n)

def find(a):
    import lettering, ocr, render, find as F, sheets as SH, pictures as P, review
    import numpy as np
    if not shutil.which('tesseract'): sys.exit('find needs Tesseract (Fedora: sudo dnf install tesseract)')
    cam, cat, L = pictures_setup(a, [LTT])
    ocr.use_univers(cam.univers())
    t = time.time()
    want = F.find(cat)
    byh = {}
    for r in cat: byh.setdefault(r['h_'], r)
    found = {lettering.key(byh[h]): lettering.entry(Ls) for h, Ls in want.items()}
    order = {lettering.key(r): (PICTURES.index(r['fn']), r['res']) for r in cat}
    new = [k for k in found if k not in L]
    # differing: in what is drawn, not only in the data (a span that is the free room anyway draws the same)
    cur = lettering.by_hash(L, cat); byk = {lettering.key(r): r for r in reversed(cat)}
    def drawn(k, lines):
        render.LEVELS = 8
        return P.fixed(byk[k]['pic'], lines) if lines else byk[k]['pic']
    differ = [k for k in found if k in L and found[k] != L[k] and
              not np.array_equal(drawn(k, cur.get(byk[k]['h_'])), drawn(k, want[byk[k]['h_']]))]
    gone = [k for k in L if L[k] and k not in found]
    keys = sorted(new + differ, key=lambda k: order[k])
    print('found lettering in %d pictures (%.0f s): %d the same as the list, %d differ, %d not in it; %d in the '
          'list not found' % (len(found), time.time() - t, len(found) - len(new) - len(differ), len(differ), len(new), len(gone)))
    lettering.dump({k: found[k] for k in keys}, out(a, 'lettering.found.json'), about=(
        'What gen.py find found that differs from the list (pics/lettering.json): pictures it has other lines '
        'for, or that aren\'t in the list. A proposal: copy the lines you agree with into the list.'))
    print(out(a, 'lettering.found.json') + ' (%d pictures)' % len(keys))
    st = review.reviewed(out(a, 'review.json'))
    old = sum(1 for k in keys if k in st and st[k]['found'] == review.fingerprint(found[k]))
    if old: print('  (%d of them decided already in a review: see review.json)' % old)
    # the sheets: Sony's, as the list has it, as found
    tiles = [SH.tile(byk[k], [None, cur.get(byk[k]['h_']), want[byk[k]['h_']]]) for k in keys]
    for n in SH.pages(tiles, out(a, 'found')): print('  ' + n)
    if gone: print('in the list but not found (%d): %s' % (len(gone), ', '.join(gone[:10]) + (', ...' if len(gone) > 10 else '')))

def review(a):
    import review as RV, lettering
    path = out(a, 'lettering.found.json')
    if not os.path.exists(path): sys.exit('no %s: run gen.py find first' % path)
    cam, cat, _ = pictures_setup(a)
    RV.serve(RV.Review(cat, path, a.lettering or lettering.PATH), a.port)

def toast(a):
    import toast as T
    path = out(a, 'toastfont.h')
    n, px = T.header(path, a.bold)
    print('%s: %d glyphs per size, %d bytes of pixels' % (path, n, px))

if __name__ == '__main__':
    a = options(sys.argv[1:])
    {'fonts': fonts, 'pictures': pictures, 'sheets': sheets, 'find': find, 'review': review, 'toast': toast}[a.command](a)

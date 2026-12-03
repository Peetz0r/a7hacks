"""Sheets for checking by eye: pictures as Sony drew them and with their lettering drawn again (and, for a
proposal from gen.py find, also as the list has it); every icon changed, before and after; and (for corrections
in icons/fixshapes.json) the icon font's groups of shapes that look alike."""
import os, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageChops
from fontTools.ttLib import TTFont
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, 'pics')]
import render
from pictures import fixed
from camera import sysfont

# a few pictures that show most kinds of lettering (gen.py sheets, without --all)
SAMPLE = [('image_cmn_43.uxc', x) for x in (0x205c679, 0x205df40, 0x205df2e, 0x205df8f, 0x205dfd2, 0x205cb20, 0x205cb26,
          0x205cb30, 0x205cb38, 0x205c365, 0x205c550, 0x205da60, 0x205c5d5, 0x205df57, 0x205c461, 0x205c1c8, 0x205c0be,
          0x205c130, 0x205c4d1, 0x205c4b3, 0x205dccf, 0x205d9a5, 0x205c5cf, 0x205c74f)]

def show(p, sc, bg=(40, 50, 90)):
    """a picture (RGBA4444) over a dark blue, sc times as big"""
    a = (p & 15).astype(float) / 15; ch = [((p >> k) & 15).astype(float) * 17 for k in (12, 8, 4)]
    v = np.stack([c * a + bg[i] * (1 - a) for i, c in enumerate(ch)], -1)
    return Image.fromarray(v.astype('uint8'), 'RGB').resize((p.shape[1] * sc, p.shape[0] * sc), Image.NEAREST)

def tile(r, versions, sc=2):
    """the picture r (from uxc.catalogue) once per version (its lines, or None: as Sony drew it), side by side,
    with its id and the lines' texts above"""
    render.LEVELS = 8
    p = r['pic']; ims = [show(fixed(p, L) if L else p, sc) for L in versions]
    w, h = ims[0].size
    t = Image.new('RGB', (len(ims) * (w + 16) - 16, h + 14), (40, 40, 40))
    for i, im in enumerate(ims): t.paste(im, (i * (w + 16), 14))
    texts = ['/'.join(l['text'] or '?' for l in L) if L else '-' for L in versions[1:]]
    ImageDraw.Draw(t).text((2, 1), '%s %x  %s' % (r['fn'].split('.')[0], r['res'], '  |  '.join(texts)), fill=(230, 230, 230))
    return t

def tile2(r, res, e, sc=2):
    """the picture r as Sony drew it and as the camera makes it (res: pictures.camera()'s result, None: Sony's)"""
    import uxc, lz
    from tile import untile
    p = r['pic']; aw, ah = (r['w'] + 7) & ~7, (r['h'] + 7) & ~7
    q = untile(lz.decode(res[0], aw * ah * 2), aw, ah)[:r['h'], :r['w']] if res else p
    a, b = show(p, sc), show(q, sc)
    t = Image.new('RGB', (a.size[0] * 2 + 16, a.size[1] + 14), (40, 40, 40)); t.paste(a, (0, 14)); t.paste(b, (a.size[0] + 16, 14))
    ImageDraw.Draw(t).text((2, 1), '%s %x  %s' % (r['fn'].split('.')[0], r['res'], res[2] if res else "Sony's"), fill=(230, 230, 230))
    return t

def pages(tiles, out, cols=2, per=60):
    """the tiles on pages of per: out-1.png, out-2.png, ...; returns their names"""
    names = []
    for k in range(0, len(tiles), per):
        ts = tiles[k:k + per]
        W = max(t.size[0] for t in ts); rows = (len(ts) + cols - 1) // cols
        hs = [max(t.size[1] for t in ts[i * cols:(i + 1) * cols]) for i in range(rows)]
        sh = Image.new('RGB', (W * cols + 10 * cols, sum(hs) + 4 * rows), (25, 25, 25)); y = 0
        for i in range(rows):
            for j, t in enumerate(ts[i * cols:(i + 1) * cols]): sh.paste(t, (j * (W + 10), y))
            y += hs[i] + 4
        names.append('%s-%d.png' % (out, k // per + 1)); sh.save(names[-1])
    return names

def changed(icons_path, new_path, done, out):
    """every icon in done ({glyph: its letters}) as in icons_path and in new_path: out-1.png, out-2.png, ..."""
    f = TTFont(icons_path); rev = {v: k for k, v in f.getBestCmap().items()}
    names = sorted([n for n in done if n in rev], key=lambda n: rev[n])
    size = 34; fo = ImageFont.truetype(icons_path, size); fn = ImageFont.truetype(new_path, size)
    sm = ImageFont.truetype(sysfont('DejaVuSans.ttf'), 10)
    cols, cw, ch = 5, 186, 58; per = cols * 22; files = []
    for p in range(0, len(names), per):
        sub = names[p:p + per]; rows = (len(sub) + cols - 1) // cols
        im = Image.new('L', (cols * cw, rows * ch), 0); d = ImageDraw.Draw(im)
        for k, n in enumerate(sub):
            x = (k % cols) * cw; y = (k // cols) * ch; t = chr(rev[n])
            d.text((x + 3, y + 2), t, font=fo, fill=255); d.text((x + cw // 2, y + 2), t, font=fn, fill=255)
            d.text((x + 3, y + 45), '%04X %s' % (rev[n], done[n]), font=sm, fill=170)
            d.line([x + cw - 1, y, x + cw - 1, y + ch], fill=70)
        files.append('%s-%d.png' % (out, p // per + 1)); im.save(files[-1])
    return files

def groups(shapes, groups_, icons_path, out):
    """the groups of shapes with more than one member, largest first, each labelled 'group·members' (a shape is
    'glyph:contour' in fixshapes.json): out-1.png, out-2.png, ..."""
    f = TTFont(icons_path); glyf = f['glyf']
    sm = ImageFont.truetype(sysfont('DejaVuSans.ttf'), 11)
    def contours(gname):
        coords, ends, _ = glyf[gname].getCoordinates(glyf); cs, s = [], 0
        for e in ends: cs.append([tuple(p) for p in coords[s:e + 1]]); s = e + 1
        return cs
    def draw_shape(s, cw, ch):
        cs = contours(s['glyph']); polys = [cs[s['ci']]] + [cs[k] for k in s['kids']]
        x0, y0, x1, y1 = s['bb']; sc = min((cw - 8) / max(1, x1 - x0), (ch - 8) / max(1, y1 - y0), 0.06)
        im = Image.new('1', (cw, ch), 0)
        for p in polys:
            m = Image.new('1', (cw, ch), 0)
            ImageDraw.Draw(m).polygon([(4 + (x - x0) * sc, ch - 4 - (y - y0) * sc) for x, y in p], fill=1)
            im = ImageChops.logical_xor(im, m)
        return im
    multi = sorted([gi for gi in range(len(groups_)) if len(groups_[gi]) >= 2], key=lambda g: -len(groups_[g]))
    files = []; cols, cw, ch = 20, 60, 78
    for k in range(0, len(multi), 200):
        ids = multi[k:k + 200]; rows = (len(ids) + cols - 1) // cols
        im = Image.new('L', (cols * cw, rows * (ch + 14)), 255); d = ImageDraw.Draw(im)
        for i, gi in enumerate(ids):
            s = shapes[groups_[gi][0]]; x = (i % cols) * cw; y = (i // cols) * (ch + 14)
            im.paste(0 if s['sign'] > 0 else 140, (x, y), draw_shape(s, cw, ch))
            d.text((x + 2, y + ch), '%d·%d' % (gi, len(groups_[gi])), font=sm, fill=0)
            d.rectangle([x, y, x + cw - 1, y + ch + 13], outline=200)
        files.append('%s-%d.png' % (out, k // 200 + 1)); im.save(files[-1])
    return files

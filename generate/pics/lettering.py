"""lettering.json: what the lettering in each picture says and where its letters are. pictures.py draws it
again from this list; find.py proposes changes to it. The file describes its own format."""
import json, os

PATH = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'lettering.json')
ABOUT = ("The lettering in the camera's pictures (ILCE-7M2 firmware 4.01) that the generator (generate/gen.py "
         "pictures) draws again in another font: what each line says and where its letters are. Found by "
         "gen.py find, then checked and corrected by hand; only texts and positions, no pixels of Sony's.")
FORMAT = {
    'pictures': "per picture, keyed 'file resource' (the picture's file in /usr/share/app and its resource id in "
                "hex): its lines. A picture with the same pixels elsewhere in these files gets the same lines. An "
                "empty list: the picture is left alone.",
    'text': "what the line says (for reading; the characters drawn are those of boxes)",
    'light': "true: light lettering on dark, false: dark on light",
    'boxes': "[x0, y0, x1, y1, character] per character, in the picture's pixels (x1, y1 not included)",
    'mbox': "(optional) the shapes to erase as [x0, y0, x1, y1], where they aren't the boxes (an i's dot, "
            "two letters that touch)",
    'span': "(optional) [x0, x1]: the columns the new lettering may take, where it isn't the free room "
            "around the line",
}

def key(r): return '%s %x' % (r['fn'], r['res'])

def load(path=PATH):
    """{key: lines} as in the file"""
    with open(path) as f: return json.load(f)['pictures']

def by_hash(pictures, cat):
    """{picture hash: its lines, as render.py takes them}, for every picture in cat with lines in pictures"""
    want = {}
    for r in cat:
        L = pictures.get(key(r))
        if L: want.setdefault(r['h_'], [dict(l, boxes=[tuple(b) for b in l['boxes']],
                                             mbox=[tuple(m) for m in l['mbox']] if 'mbox' in l else None,
                                             span=tuple(l['span']) if 'span' in l else None) for l in L])
    return want

def entry(L):
    """lines as found (render.py's form, with the finder's extras) -> as stored"""
    return [dict(text=l.get('text'), light=l['light'], boxes=[list(b[:5]) for b in l['boxes']],
                 **{k: [list(m) for m in l[k]] if k == 'mbox' else list(l[k]) for k in ('mbox', 'span') if l.get(k) is not None})
            for l in L]

def dump(pictures, path, about=ABOUT):
    """the file, one picture per line (a diff shows which pictures changed)"""
    def j(x): return json.dumps(x, ensure_ascii=False, separators=(', ', ': '))
    with open(path, 'w') as f:
        f.write('{\n"about": %s,\n"format": {\n%s\n},\n"pictures": {\n' % (
            j(about), ',\n'.join('  %s: %s' % (j(k), j(v)) for k, v in FORMAT.items())))
        f.write(',\n'.join('%s: %s' % (j(k), j(v)) for k, v in pictures.items()))
        f.write('\n}\n}\n')

def order(k):
    """where key k goes in the list: by file (as in camera.PICTURES), then resource id"""
    from camera import PICTURES
    fn, res = k.split()
    return (PICTURES.index(fn), int(res, 16))

def save(pictures, path=PATH):
    """the list, in its order"""
    dump(dict(sorted(pictures.items(), key=lambda kv: order(kv[0]))), path)

LOOK = str.maketrans({'0': 'O', '1': 'I', 'l': 'I', 'i': 'I', 'J': 'I', 'j': 'I', '5': 'S', '8': 'B', '2': 'Z', '|': 'I'})
def fit(text, lines):
    """text a person typed for a picture (its lines separated by ' / ') put onto the shapes of lines (stored
    form): each line's characters onto that line's boxes, where they line up with what the shapes looked like
    (look-alikes such as O and 0 count as the same; boxes left over are no letters and stay as they are).
    (lines, None or a note on the shapes left over) or (None, why not)"""
    import difflib
    def norm(s): return s.upper().translate(LOOK)
    want = [t.strip() for t in text.split(' / ')]
    if len(want) != len(lines):
        return None, '%d lines typed, the picture has %d (separate them with " / ")' % (len(want), len(lines))
    out = []; left = []
    for t, l in zip(want, lines):
        chars = t.replace(' ', ''); ours = ''.join(b[4] for b in l['boxes'])
        if len(chars) > len(ours): return None, '"%s" has more characters than shapes were found (%d)' % (t, len(ours))
        if len(chars) == len(ours): idx = list(range(len(chars)))
        else:
            sm = difflib.SequenceMatcher(None, norm(ours), norm(chars), autojunk=False); idx = [None] * len(chars)
            for blk in sm.get_matching_blocks():
                for k in range(blk.size): idx[blk.b + k] = blk.a + k
            if None in idx: return None, '"%s" doesn\'t line up with the shapes found ("%s")' % (t, ours)
        n = dict(l, text=t, boxes=[list(l['boxes'][i][:4]) + [c] for c, i in zip(chars, idx)])
        if len(idx) != len(ours):
            n.pop('mbox', None)                             # shapes left over: not erased either
            left += [ours[i] for i in range(len(ours)) if i not in idx]
        out.append(n)
    return out, ('shapes left as Sony drew them: ' + ' '.join(left)) if left else None

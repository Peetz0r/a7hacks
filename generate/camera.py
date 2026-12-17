"""What the generators share: the camera's own files (a copy of its /usr/share/app), the system's fonts, the
hash the patcher checks, writing C arrays, the packer (../uxclz.c), and the credit line for the fonts used."""
import os, sys, glob, re, math, subprocess, tempfile, atexit, shutil

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, '..'))
FONTS = os.path.join(REPO, 'app/src/main/assets/fonts')

# the camera's files the generators read, from its /usr/share/app
LTT = 'UniversOTS-SJ_wIcon.ltt'                  # the UI font: Univers, embedded at UNIVERS_AT
UNIVERS_AT, UNIVERS_LEN = 53808, 377056
ICONS = 'Sony_DI_Icons.ttf'                     # the icon font
PICTURES = ['image_cmn_43.uxc', 'image_EVF.uxc', 'image_DSLR_Only_43.uxc', 'image_DSC_Only_43.uxc']
COLOURS = ['color_cmn.uxc', 'style_cmn.uxc']    # the text colours and styles

class Camera:
    """the folder with the camera's files"""
    def __init__(self, folder, need=()):
        self.folder = folder
        missing = [n for n in need if not os.path.exists(os.path.join(folder, n))]
        if missing:
            sys.exit('not in %s: %s\n(copy them from the camera\'s /usr/share/app; see docs/Generate.md)'
                     % (folder, ', '.join(missing)))
        self._univers = None
    def path(self, name): return os.path.join(self.folder, name)
    def read(self, name):
        with open(self.path(name), 'rb') as f: return f.read()
    def univers(self):
        """the camera's Univers as a .ttf file of its own (a temporary one, gone when we are)"""
        if self._univers is None:
            self._univers = os.path.join(tmpdir(), 'univers.ttf')
            with open(self._univers, 'wb') as f: f.write(self.read(LTT)[UNIVERS_AT:UNIVERS_AT + UNIVERS_LEN])
        return self._univers

_tmp = None
def tmpdir():
    global _tmp
    if _tmp is None:
        _tmp = tempfile.mkdtemp(prefix='a7gen-'); atexit.register(shutil.rmtree, _tmp, True)
    return _tmp

def sysfont(name):
    """a font of the system's by its file name, wherever the distribution keeps it (Debian, Fedora, ...)"""
    return (glob.glob('/usr/share/fonts/**/' + name, recursive=True) or [name])[0]

def fnv(b):
    """FNV-1a, 32 bits: the hash the patcher checks Sony's bytes (and ours) by"""
    h = 0x811c9dc5
    for c in b: h = ((h ^ c) * 0x01000193) & 0xffffffff
    return h

def c_array(name, typ, vals, per=16):
    out = ['static const %s %s[] = {' % (typ, name)]
    for i in range(0, len(vals), per): out.append('    ' + ','.join(str(v) for v in vals[i:i + per]) + ',')
    if not vals: out.append('    0,')
    out.append('};'); return '\n'.join(out)

_uxclz = None
def uxclz():
    """the packer (../uxclz.c, the camera's LZ77), built once per run"""
    global _uxclz
    if _uxclz is None:
        _uxclz = os.path.join(tmpdir(), 'uxclz')
        subprocess.run(['cc', '-O2', '-DUXCLZ_MAIN', '-x', 'c', '-o', _uxclz, os.path.join(REPO, 'native/helper/uxclz.c')], check=True)
    return _uxclz

def credit(*paths):
    """who made the fonts and their licence, from their name tables: 'Comic Relief (SIL Open Font License 1.1,
    Copyright 2013 The Comic Relief Project Authors)'"""
    from fontTools.ttLib import TTFont
    out = []
    for p in paths:
        n = TTFont(p)['name']
        lic = n.getDebugName(13) or ''
        m = re.search(r'(SIL Open Font License), Version (\d+(?:\.\d+)*)', lic)
        lic = '%s %s' % m.groups() if m else (n.getDebugName(14) or 'licence: see the font')
        c = '%s (%s, %s)' % (n.getDebugName(1), lic, re.sub(r'\s*\(https?://[^)]*\)', '', n.getDebugName(0) or ''))
        if c not in out: out.append(c)
    return '; '.join(out)

def rdp(pts, tol):
    """a closed outline (points) simplified by Ramer-Douglas-Peucker: points dropped as long as the outline moves
    no more than tol; split at the point farthest from the first one"""
    if len(pts) < 3: return pts
    def seg(p, a, b):
        dx, dy = b[0] - a[0], b[1] - a[1]
        if dx == dy == 0: return math.hypot(p[0] - a[0], p[1] - a[1])
        t = max(0, min(1, ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / (dx * dx + dy * dy)))
        return math.hypot(p[0] - a[0] - t * dx, p[1] - a[1] - t * dy)
    def rec(a, b):
        idx, dmax = None, 0
        for i in range(a + 1, b):
            dd = seg(pts[i], pts[a], pts[b % len(pts)])
            if dd > dmax: idx, dmax = i, dd
        if dmax > tol: return rec(a, idx) + rec(idx, b)
        return [a]
    far = max(range(len(pts)), key=lambda i: math.hypot(pts[i][0] - pts[0][0], pts[i][1] - pts[0][1]))
    return [pts[i] for i in rec(0, far) + rec(far, len(pts))]

"""The accent colour. Sony's orange accent is turned around the colour wheel by the hue the user chooses (on the
camera: A7HACKS.INI's accentcolor; here: gen.py sheets --hue), in degrees: only the warm colours (red through
orange to amber), so greys, blues and shading stay as they were. The camera makes the tables itself
(native/helper/picbuild.c, the same integer arithmetic as here), so picpatch.h holds no colours: only which pictures take
the accent (wants), and which of those are warnings or the level, which follow rules of their own:

  warnings (the empty battery, ERROR, ...)  the accent for a hue of -60 .. 0 (around Sony's orange and red),
                                           else WARNING_HUE: pulled 30 degrees towards red
  the level's marks (tilted)              LEVEL_HUE (Sony's own orange) for a hue of +45 .. +120 (around
                                           green, which is Sony's "level"), else the accent

A hue of 0 is Sony's own colours."""
import numpy as np
WARM = (340, 70)                       # hues counted as warm: 340..360 and 0..70 degrees
WARNING_HUE = -30                      # the warnings' own colour: the warm hues pulled this far (towards red, not
                                       # past it: 340..360 stays as it is, and nothing goes below 0)
WARNING_WITH_ACCENT = (-60, 0)         # for these accent hues the warnings take the accent instead
LEVEL_HUE = 0                          # the level's own colour: a turn (0: Sony's orange)
LEVEL_OWN = (45, 120)                  # for these accent hues the level takes LEVEL_HUE, else the accent

def norm(h):
    """a hue as -179 .. 180"""
    h %= 360
    return h - 360 if h > 180 else h

def turn(r, g, b, m, how):
    """one colour (channels 0..m) with its hue changed, if it is warm: how = ('turn', degrees) or ('pull', degrees
    towards red). Integers only, the same as native/helper/picbuild.c: with d = max - min, a hue is a whole number of
    1/(60 d) of a sector, so a turn by whole degrees is exact; only the final channel is rounded (half up)."""
    mx, mn = max(r, g, b), min(r, g, b); d = mx - mn
    if d == 0: return r, g, b
    if mx == r: h = (g - b) % (6 * d)
    elif mx == g: h = 2 * d + b - r
    else: h = 4 * d + r - g
    h *= 60                                            # 0 .. 360 d: degrees times d
    if not (h >= WARM[0] * d or h < WARM[1] * d): return r, g, b
    kind, deg = how
    if kind == 'turn': h = (h + deg * d) % (360 * d)
    elif h < WARM[0] * d: h = max(0, h + deg * d)      # pull: deg is negative; 340..360 is red already
    sec, rem = divmod(h, 60 * d)
    x = (rem + 30) // 60                               # d * (the part of the sector), rounded
    v, p, q, t = mx, mn, mx - x, mn + x
    return ((v, t, p), (q, v, p), (p, v, t), (p, q, v), (t, p, v), (v, p, q))[sec]

def table(how):
    """RGB444 -> RGB444 for every 12-bit colour (None: no change)"""
    t = np.arange(4096, dtype=np.uint16)
    if how is None: return t
    for c in range(4096):
        r, g, b = turn(c >> 8 & 15, c >> 4 & 15, c & 15, 15, how)
        t[c] = r << 8 | g << 4 | b
    return t

def ways(hue):
    """how the accent, the warnings and the level change for an accent hue: (how, how, how), None for no change"""
    hue = norm(hue)
    if not hue: return None, None, None
    acc = ('turn', hue)
    warn = acc if WARNING_WITH_ACCENT[0] <= hue <= WARNING_WITH_ACCENT[1] else ('pull', WARNING_HUE)
    level = (('turn', LEVEL_HUE) if LEVEL_HUE else None) if LEVEL_OWN[0] <= hue <= LEVEL_OWN[1] else acc
    return acc, warn, level

HUE = 75
def setup(hue=75):
    """the three tables for an accent hue (for drawing here what the camera will show)"""
    global HUE, LUT, WARNLUT, LEVELLUT
    HUE = hue
    LUT, WARNLUT, LEVELLUT = (table(w) for w in ways(hue))
setup()

# Pictures that warn (the empty battery): Sony made them orange, next to a red that would have clashed.
WARNINGS = {                                   # resource ids (image_cmn_43 0x205..., image_EVF 0x20e...):
    0x205c01b, 0x20e8011,                      # the empty battery
    0x205c037, 0x20e801d,                      # camera shake ERROR
    0x205c09d, 0x20e8048, 0x205c09e, 0x20e8049,  # memory card ERROR, FULL
    0x205c181, 0x20e807c,                      # --E-
    0x205c200, 0x20e808f,                      # Wi-Fi warning
    0x205c384, 0x20e8117,                      # GPS ERROR
    0x205c48c, 0x20e814a,                      # NO CARD
    0x205d756, 0x20e8775,                      # FINDER ERROR
}

# The level's marks: orange when tilted, Sony's green when level. The level is drawn from pictures, one per angle:
# in image_cmn_43 (0x205....) the pitch marks (84x36, and 36x84 upright), the middle ones, alone or with the
# lines (310x80), and the roll line with its marks, with or without the brackets (276x106, and 106x276 for the
# camera held upright); all the pictures of those sizes there are level pictures. And a single mark (it has a
# white twin, 0x205c19c).
LEVEL_IDS = {0x205c19b}
LEVEL_SIZES = {(84, 36), (36, 84), (310, 80), (276, 106), (106, 276)}
def level(res, w, h):
    return res in LEVEL_IDS or (res >> 16 == 0x205 and (w, h) in LEVEL_SIZES)

def apply(p, warning=False, lvl=False):
    """the picture (uint16 RGBA4444) through the accent's table (warning: the warnings', lvl: the level's), alpha
    kept"""
    t = WARNLUT if warning else LEVELLUT if lvl else LUT
    return ((t[p >> 4].astype(np.uint32) << 4) | (p & 15)).astype(np.uint16)

def hsv(p):
    a = p & 15; R = ((p >> 12) & 15).astype(float); G = ((p >> 8) & 15).astype(float); B = ((p >> 4) & 15).astype(float)
    mx = np.maximum(np.maximum(R, G), B); mn = np.minimum(np.minimum(R, G), B); d = mx - mn
    h = np.zeros_like(mx); nz = d > 0
    rr = nz & (mx == R); gg = nz & (mx == G) & ~rr; bb = nz & ~rr & ~gg
    h[rr] = ((G - B)[rr] / d[rr]) % 6; h[gg] = (B - R)[gg] / d[gg] + 2; h[bb] = (R - G)[bb] / d[bb] + 4
    return h * 60, np.where(mx > 0, d / np.maximum(mx, 1), 0), mx, a

def wants(p):
    """does this picture use the orange accent (and isn't a photo, nor red for a reason)?"""
    h, s, v, a = hsv(p)
    m = (a >= 8) & (s >= 0.35) & (v >= 6)
    n = int(m.sum())
    if n < 6: return False
    hm = h[m]
    orange = ((hm >= 15) & (hm < 55)).mean()
    other = ((hm >= WARM[1]) & (hm < WARM[0])).mean()
    if orange < 0.25: return False                     # red ones (or not warm at all)
    # a photo (the sample pictures, the lens backgrounds): many colours (not a thin gradient like a scroll
    # bar), or a fair number with many muted warm tones (skin, wood, sunsets)
    nc = len(np.unique(p[a >= 8] >> 4))
    mv = (a >= 8) & (v >= 3)
    muted = ((s > 0) & (s < 0.35) & mv).sum() / max(1, mv.sum())
    if nc >= 120 and min(p.shape) > 48: return False
    if nc >= 100 and muted >= 0.3: return False
    if other >= 0.2 and nc >= 64: return False
    if muted >= 0.25 and nc >= 60: return False        # skin tone swatches
    if np.median(hm) >= 45: return False               # yellow things (the self-timer count), not the orange accent
    return True

def _orange8(r, g, b):
    """is an 8-bit colour Sony's orange accent (not the red, nor the green and blue that are there already)?"""
    mx, mn = max(r, g, b), min(r, g, b)
    if mx == 0 or (mx - mn) * 10 <= 3 * mx or mx != r: return False
    h = 60 * (g - b) / (mx - mn)
    return 15 <= h < 55

def colours(raw):
    """the text accent colours: the entries of color_cmn.uxc (id 3a0940nn, then R, G, B, A) that are Sony's orange
    -> [(file offset of R, its RGBA bytes)]; the camera turns them like the pictures (turn, 8 bits a channel)"""
    import struct
    out = []
    i = 0x4c
    while i + 8 <= len(raw):
        cid = struct.unpack('<I', raw[i:i + 4])[0]
        if cid >> 8 == 0x3a0940 and _orange8(*raw[i + 4:i + 7]): out.append((i + 4, bytes(raw[i + 4:i + 8])))
        i += 8
    return out

def styles(raw):
    """the text styles' colours: style_cmn.uxc. A style is a u32 id 2607a0nn, then u32 kind; kind 8 (text with an
    outline) has its RGBA at +12. The orange ones -> [(offset, RGBA bytes)]"""
    import struct
    out = []
    for i in range(0x10, len(raw) - 16, 4):
        cid, kind = struct.unpack('<II', raw[i:i + 8])
        if cid >> 8 == 0x2607a0 and kind == 8 and _orange8(*raw[i + 12:i + 15]): out.append((i + 12, bytes(raw[i + 12:i + 16])))
    return out

# How the fonts and pictures are changed

The camera's own interface (Sony's menus, live view and playback) shows lettering in three different ways.
α7-hacks changes all three to another font (Comic Relief), and turns Sony's orange accent colour any other
colour (green by default, chosen in the app). Android's side (the app launcher, its menus and the apps) gets
the same font too (see "Android's fonts"). This page explains how. To make the files
yourself, with your own font, see [Generate.md](Generate.md).

## Text, icons and pictures

Everything below follows from one fact: the camera draws its lettering in three ways, from three kinds of file.

| | **Text** | **Icons** | **Pictures** |
|---|---|---|---|
| Examples | menu items, the settings' names, messages | AWB, MF, ISO, PP1 and other small symbols with letters in them | the focal lengths in the SteadyShot list, the menu's page numbers, the creative style names, the drive mode numbers |
| Where (in `/usr/share/app`) | `UniversOTS-SJ_wIcon.ltt` | `Sony_DI_Icons.ttf` | `image_*.uxc` |
| What it is | a font: the characters as outlines | a font too: each icon is one "character", drawn as outlines | bitmaps: fixed pixels, packed |
| How many | 1406 characters; 376 outlines replaced (the accented letters are built from those, and follow) | 1366 icons; 789 with new lettering | 8971 pictures in the four files; lettering redrawn in 3636, and 5301 changed in all (with the colour) |
| How the letters are found | not needed: every character *is* a letter | the outlines are split into shapes, and the shapes that look like letters (and stand in a row) count | from the pixels: shapes compared with fonts, read again by Tesseract, checked by hand; the result is a list |
| How they are changed | each character's outline replaced by Comic Relief Regular's | the letter shapes inside an icon replaced by Comic Relief Bold's, the rest of the icon kept | the old letters erased and new ones drawn in Comic Relief Bold (the text box's character sheets in Regular), in pixels, and the accent colour turned |
| Goes into | `native/helper/fontpatch.h` (+ `native/data/fontpatch.c`) | `native/helper/fontpatch.h` (+ `native/data/fontpatch.c`) | `native/helper/picpatch.h` (+ `native/data/picpatch.c`) |

Icons and pictures can look alike on screen (both are small symbols with letters in them), but on the inside
they have nothing in common:

* An **icon** is vector data. Its letters are outlines, so they can be found exactly: a closed shape with the
  outline of an "A" is an A at any size. Swapping it means swapping a few outlines inside the icon, and the
  font engine draws the result at whatever size it needs. This is quick (seconds) and gives the same result
  every time, so nothing has to be stored apart from a short list of corrections.
* A **picture** is pixels. Its letters are just light (or dark) spots that a person reads as letters. Finding
  them is text recognition, which is slow, never quite certain, and differs between versions of Tesseract. So
  it was done once, checked by hand, and the result is kept in a list (`generate/pics/lettering.json`). Drawing
  the new letters means erasing the old ones pixel by pixel (their fill, their dark edge, their soft shadow) and
  drawing new ones with the same look.

That is why the generator has two separate halves: `gen.py fonts` for text and icons, and `gen.py pictures` for
pictures. The colours aren't made by the generator at all: the camera makes them, from the hue chosen in the
app.

## The rule behind it all: same place, same size

The helper changes these files **only in the camera's memory**, never on its flash. The camera's interface keeps
using the files as it always did, and can't know they were changed. That only works if every change fits
exactly where the original was:

* a new character's outline must fit in the bytes the Univers outline had,
* an icon must fit in its own bytes,
* a new picture, packed, must fit in the room the original picture had in its file.

Whatever doesn't fit stays as Sony made it. (One exception, Android's bold font, is explained under "Android's
fonts".) The helper also checks, before it writes anything, that the bytes
it replaces are exactly the ones the headers were made from (by a hash). On another firmware, or another
camera, it finds something else and leaves it alone.

## Text: the UI font

`UniversOTS-SJ_wIcon.ltt` is a container of Sony's. Inside it, from byte 53808, is a normal TrueType font of
377,056 bytes: Univers, with Latin, Greek and Cyrillic. In a TrueType font each character's outline is a run of
bytes in the `glyf` table, and the `loca` table says where each one starts and ends. Those places can't move.

For every character that both fonts have, `generate/univers.py` takes Comic Relief Regular's outline, scales it
to Univers's capital height, and fits it into that character's bytes:

* It keeps the character's width (so text is laid out the same) and puts it at the same left edge.
* If the outline is too big, it is made simpler step by step: round dots (on i, j, the colon, ...) are drawn
  with fewer points, points are snapped to a grid, and finally the outline is simplified (the
  Ramer–Douglas–Peucker method: points are dropped as long as the outline moves no more than a given distance).
* What's left over in the byte range is filled with zeros.
* The capital I and its variants are the exception: their left edge moves, so for those the width table
  (`hmtx`) is changed too.

All 376 characters fit; `gen.py fonts` prints which needed simplifying, and which were squeezed narrower.

## Icons: the lettering inside the icon font

`Sony_DI_Icons.ttf` is a TrueType font whose characters are icons. Many contain lettering (AWB, MF, ISO, PP1,
1080/60p, ...), drawn as plain outlines next to the frames and symbols. Four steps in `generate/icons/` find
and replace them:

1. **Shapes** (`shapes.py`): every icon is split into shapes: an outline, together with the outlines right
   inside it (the hole of an O belongs to the O). Shapes that look alike are grouped.
2. **Compare** (`classify.py`): each shape is compared, regardless of size, with the letters and digits of the
   camera's Univers and of three narrow sans fonts (DejaVu Sans Condensed Bold, Liberation Sans Narrow Bold,
   Carlito Bold). The best match and its score are kept.
3. **Lines** (`runs.py`): a shape only counts as a letter when it stands in a row with other letters of about
   its height, or is unmistakable on its own. That keeps arrows and frames out.
4. **Replace** (`letters.py`): each letter is replaced by Comic Relief Bold's, fitted into the box the old one
   took up. When the icon no longer fits its bytes, the new letters are simplified step by step, as for the UI
   font.

`generate/icons/fixshapes.json` holds corrections made by eye: a shape (as `"icon:outline number"`) that is
a different letter, or `null` for one that isn't a letter at all. `gen.py sheets --all` draws the groups of
look-alike shapes, which helps when making corrections.

789 icons get new lettering. Left as they are: icons whose letters are very narrow (video formats like
1080/60p), where Comic Relief squeezed that far looks worse; icons that don't fit their bytes even simplified;
and plain bars (I, 1, the stem of an i), which in Comic Relief would look like an exclamation mark.

## Android's fonts

Android has fonts of its own, in `/android/system/fonts`. Which one is used for what is in
`/android/system/etc/system_fonts.xml`: the first family, used by every app that doesn't bring its own font,
is `UniversOTS-SJ.ttf` for normal text and `Roboto-Bold.ttf` for bold. Android's icon font is
`Sony_DI_Icons.ttf` (the launcher uses at least its MENU icon).

* **Univers** is the very same font as the one inside the camera's `.ltt`, byte for byte (it's checked when the
  header is made). So it needs no new outlines: the UI font's ranges are used again, 53808 bytes earlier.
* **Roboto Bold** stores its outlines much more tightly than Univers, so Comic Relief Bold's letters don't fit
  one by one: 115 of 272 would stay Roboto, among them most capitals. Here, and only here, the script shares
  Roboto Bold's whole `glyf` table out anew: the table stays where it is and as long as it is, but where each
  letter starts changes (a new `loca`), and `maxp` (the most points in one letter) is raised where needed.
  Letters Android never uses get no room (small capitals and the like, 137 of them); accented letters keep
  Roboto's own bytes (they are built from the plain letters, which become Comic). Then letters are simplified,
  rare ones first and ASCII letters and digits last, until everything fits: all 272 do, in 53180 of the table's
  53188 bytes. The capital I gets shorter serifs here than in the UI font, so it doesn't touch the J. While the
  helper writes the table and the new `loca` one after the other, the font is briefly a mix of old and new; an
  app drawing bold text at that moment could show it wrong until it starts again.
* **The icon font** is an older version of the camera's (2013 against 2014): 1317 icons against 1366, and every
  icon it has is in the camera's, the same outlines and widths. Only their places in the file differ. So 770
  of the 789 icons with new lettering get the same new bytes, at their own places; the other 19 are newer icons
  this version doesn't have.

## Pictures

### The picture files

The `image_*.uxc` files hold thousands of small pictures. Four of them are used: `image_cmn_43.uxc` (most of
the interface), `image_EVF.uxc` (the viewfinder's own versions), `image_DSLR_Only_43.uxc` and
`image_DSC_Only_43.uxc`.

* A file starts with `uxd\x07`, followed by tables of 20-byte records: an id (`0x1a......`), flags
  (`0xe0000000`: a packed picture; `0xe8000000`: a stretchable one, like the menus' highlight bars, with five
  more words before its length and offset), width and height (16 bits each), length and offset. A picture's
  data starts at the record's own position plus 4 plus the offset.
* The data is packed with Sony's LZ77, the same one their firmware updates use: blocks of up to 4096 bytes, each
  starting with `0xf0`, then groups of a flag byte and eight items (a literal byte, or a two-byte reference back
  into what was unpacked: a length of 3 to 16, 32 or 64, and a distance of up to 4095), ending with a
  reference of distance 0.
* Unpacked (on the camera by a hardware unit, `/dev/ldec`) it is the picture exactly as the graphics chip wants
  it: 16 bits per pixel, RGBA4444 (4 bits each for red, green, blue and opacity), width and height rounded up to
  a multiple of 8, in 8×8 tiles, the pixels in each tile in Morton order (a zigzag that keeps neighbours close).

`generate/pics/uxc.py`, `lz.py` and `tile.py` read all this; `native/helper/uxclz.c` is the packer, the same code in
the helper and in the generator, so both produce the same bytes.

### Finding the lettering

Sony drew the lettering in pictures in a bold, condensed face that is **not** in the camera (the camera's
Univers is wider and lighter). So it can't be matched against a font exactly. Instead, `gen.py find`
(`generate/pics/find.py`) needs three readings to agree:

1. **The shapes** (`ocr.py`): the picture is split into light (and dark) spots; each is compared with the
   letters of the camera's Univers and two condensed fonts, and spots in a row make a line.
2. **Tesseract** reads each line again, from just those spots. Where both readings agree (up to look-alikes such
   as O and 0), the line is confirmed.
3. **Rules** settle lines where the two disagree, from what is known about the camera's lettering: a word
   confirmed elsewhere, OFF/AUTO/USB beside an icon, ISO values, the D-R/DRO/HDR/ISO boxes, the creative style
   badges (Std., Vivid, ...), Sony's warning sign (a box with a "!" cut out) (`badges.py`).

A line next to lettering that wasn't confirmed is left out: half a label in another font looks worse than none.

What came out, checked and corrected by hand, is `generate/pics/lettering.json`: for each picture, what each
line says and where each letter is (texts and positions only, nothing of Sony's). The file describes its own
format at the top. Drawing the pictures only needs this list and the camera's files, so changing the colour or
the font needs no text recognition at all. `gen.py find` is only for improving the list: it writes what it
would do differently, and `gen.py review` lets you decide picture by picture (see
[Generate.md](Generate.md)). The list always wins.

### Drawing the lettering again

`generate/pics/render.py` measures each old line: the grey of its fill, its dark edge, its soft shadow. It
erases the letters (filling in from the background around them) and draws the new line over the same place:

* at the same height (capitals and small letters each matched to the old ones),
* at its natural width where there is room around it, squeezed (down to 62%, then smaller) where there isn't,
* with the same fill, edge and shadow.

Sony's warning sign becomes a rounded box of the same size with the new font's "!" cut out.

Two pictures are not labels but **character sheets**: `image_cmn_43.uxc` `205d49a` (light letters) and `205d4d2`
(dark letters) hold every ASCII character from `!` to `~`, plus `¥`, each in its own 22×42-pixel cell of a 16×6
grid. The camera's text box (Edit Device Name, and other places where text is typed) builds what it shows by
cutting characters out of these sheets, one cell each. In `lettering.json` they are a `grid` instead of lines:
all their shapes are erased at once, and every cell is drawn again in Comic Relief **Regular** (text, like the
UI font, not a label), at Sony's cap height and baseline, centred in its cell and only narrowed where a
character is wider than the cell. Every character is drawn, the plain bars (`1`, `I`, `l`, `|`) too.

### The accent colour

Sony's orange accent (selected items, highlights) is in nearly 3000 pictures. Its colour isn't in the headers at
all: the user picks a hue in the app (`accentcolor` in `A7HACKS.INI`), and the camera turns the pictures itself.
The header only marks which pictures take the accent (not photos, not things that are red for a reason, not the
gold auto-mode icons), and which of those are warnings or the level.

From the hue the helper makes one table from every 12-bit colour to its new one, in which the warm colours (red
through orange to amber) are turned around the colour wheel by that many degrees and all others stay. It is
integer arithmetic only, the same in the helper (`native/helper/picbuild.c`), the app's preview (`AccentHue.java`) and
the generator's sheets (`generate/pics/hue.py`): with *d* the difference between a colour's largest and smallest
channel, its hue is a whole number of 1/(60·*d*) of a sector, so a turn by whole degrees is exact and only the
new channel values are rounded.

Two groups follow rules of their own, so that they keep meaning what they mean:

* **warnings** such as the empty battery take the accent for a hue of −60° to 0° (around Sony's orange and red),
  and are pulled 30° towards red for any other (`WARNING_HUE`), so they stand out from the accent,
* **the electronic level's marks** are Sony's own orange for a hue of +45° to +120° (`LEVEL_HUE`), so that
  "tilted" never looks like Sony's green "level", and the accent for any other.

A picture in another colour packs differently, so it has to fit again in the room the original had. Almost all
do. For the few that don't (at most 10 at any hue, all small and almost all orange: the white balance shift's
letters, a menu tab marker, ...), the helper merges the least used shades of the picture into their nearest
neighbours, one at a time, until it fits; the difference can hardly be seen even enlarged. Should that not be
enough, it tries black in the unseen part of the picture's last tiles, then our lettering in Sony's colours,
then leaves the picture as Sony made it. Every picture fits at every hue tried (all 72, every 5°).

The same orange also appears in text drawn by the interface itself. Its colours are in two small files,
`color_cmn.uxc` and `style_cmn.uxc`, whose orange entries are turned the same way.

### The font and the colour, each on or off

The `font` and `accentcolor` switches in `A7HACKS.INI` are independent. The header has our lettering in Sony's
colours (exact: its packed length and hash are known); with the accent on, the helper turns the colours after
putting the lettering in. Switches and hue can change at any time: the helper makes the pictures concerned
again, or puts Sony's back, from Sony's originals, which it reads from flash (see "On the camera").

## What the headers hold

The headers hold only what is ours, and hashes to recognise what is Sony's. Their arrays are in `native/data/`
(`fontpatch.c`, `picpatch.c`), built into the data file `liba7data.so`, which both helper binaries map at fixed
addresses (`native/helper/data.c`); the headers only say where each array is.

**`native/helper/fontpatch.h`**: for the UI font (`FP`), the icon font (`IP`), Android's Roboto Bold (`RP`) and
Android's icon font (`AIP`): the file's size and first 16 bytes, and for every byte range that changes: where it
is, how long, a hash of the original bytes (FNV-1a, 32 bits), and the new bytes (without the zeros at the end).
`AIP` has no new bytes of its own: for each range, the number of the `IP` range with the same new bytes. Android's
Univers uses `FP` (53808 bytes earlier), so it has no part of its own.

**`native/helper/picpatch.h`**, for each of the four picture files (`PC`, `PE`, `PD`, `PS`) and each picture changed:

* where its data is in the file and how long it is, a hash of the original data, and a hash of the original
  picture unpacked,
* its size unpacked and its width and height, and flags: it takes the accent, it is a warning or the level, it
  has our lettering,
* **our pixels**: only the ones we drew, in Sony's colours, as runs (skip so many pixels, then so many of ours),
  themselves packed with the same LZ77 and shared between pictures that are the same,
* the length and hash of the picture with our lettering in Sony's colours (and which way of packing gets
  exactly those bytes).

Then the order to do the pictures in (`generate/pics/order.txt`: the ones seen most first), and where Sony's
orange entries of `color_cmn.uxc` and `style_cmn.uxc` are. No colours: the camera makes those.

## On the camera

The helper (`liba7hacks.so --font-patcher`, see `native/helper/font.c` and `native/helper/pics.c`) does this at every
start:

* **Fonts:** it maps each font file and locks it in memory, so the kernel can't drop its pages and read them
  from flash again. It finds where those pages are in physical memory, checks every range against its hash, and
  writes the new bytes there. The interface's font engine also keeps images of characters it has already drawn
  (the camera starts from a memory snapshot in which that cache is full of Univers), so the helper marks them
  stale and they are drawn again from the file.
* **Pictures:** for each picture, it unpacks the original from the file in memory, sets fully transparent pixels
  to colour 0, puts our pixels in, turns the colours through the table if marked, and packs it again. In Sony's
  colours, it is written only if it has exactly the length and hash the generator computed; in another colour,
  only if it fits the room the original had (merging shades if needed, see above). What it wrote, and which
  way, it keeps in a small file in RAM (`/android/dev/a7hacks.pw`), so that a patcher started again knows its
  own pictures. Some views made their own copy of a picture before the boot snapshot and never read the file
  again. Those copies are found in graphics memory and updated too, but only where they hold exactly Sony's
  picture, or the version of ours the file had before.
* **Another way:** when the switches or the hue change, a picture that is ours another way has no original in
  RAM to start from. But our changes live only in the file's cached pages: the partition's own block device has
  a cache of its own, which never saw them. So the helper asks the file system where the picture's blocks are
  (`FIBMAP`), reads Sony's original from the block device, checks it against its hash in the header, and makes
  the picture again from that (or writes it back, if this way leaves the picture alone). All 5301 read back in
  about 2 seconds.
* **Colours:** the orange entries of `color_cmn.uxc` and `style_cmn.uxc`, turned like the pictures, if the files
  are exactly the known ones.
* **Android's fonts:** written the same way as the camera's, each only if it is exactly the known file. Every
  Android app keeps its fonts mapped in memory, which has two effects. Our bytes reach all apps at once; but
  their pages can't be dropped to bring Sony's back, so switching off reads Sony's originals from flash (as for
  the pictures, with `FIBMAP`) and writes them back. And apps keep images of the letters they have drawn, so
  after a change either way the helper stops the launcher and the on-screen keyboard; Android starts them again
  at once, now drawing with the font as it is. Other apps get it when they next start. This mostly happens at
  the camera's start, or when the font switch changes in our app, when neither is on screen.

Nothing reaches the flash: a reboot brings everything back as Sony made it, and so does switching off.

## The code

Everything that makes the headers is in `generate/`. `native/helper/` holds only what goes into the helper, and
`native/data/` the headers' data.

| File | What it does |
|---|---|
| `gen.py` | the one command: `fonts`, `pictures`, `sheets`, `find`, `review`; `moved`: the icon patches moved to Android's icon font |
| `camera.py` | what the rest shares: the camera's files, system fonts, the hash, C arrays (and `DataFile`: the headers' data), the packer, the outline simplifier |
| `univers.py` | the UI font, and Android's Roboto Bold (`relay`: its glyph table shared out anew) |
| `icons/shapes.py`, `classify.py`, `runs.py`, `letters.py` | the icons, in four steps; `fixshapes.json`: corrections by eye |
| `fontheader.py` | writes `fontpatch.h` (and its data, `fontpatch.c`) |
| `pics/uxc.py`, `lz.py`, `tile.py` | reading the picture files |
| `pics/lettering.json`, `lettering.py` | the list of lettering, and reading and writing it |
| `pics/render.py` | erasing and drawing lettering |
| `pics/hue.py` | the colour turn and its rules (the same as `native/helper/picbuild.c`), and which pictures take the accent |
| `pics/pictures.py` | the patches for each picture, `picpatch.h` (and `picpatch.c`), and `camera()`: step by step what the camera does with a picture |
| `pics/order.txt` | the order the camera does the pictures in |
| `pics/find.py`, `ocr.py`, `badges.py` | finding lettering anew |
| `sheets.py` | before/after sheets |
| `review.py` | the review page |

This entire document was written by an LLM

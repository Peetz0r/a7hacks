# Generating the font and picture headers yourself

This guide is for you if you want the camera to show **another accent colour** (instead of green) and/or
**another font** (instead of Comic Relief). It walks you through making the two generated files the helper is
built from:

| File | What's in it | Made by |
|---|---|---|
| `native/fontpatch.h` | The new letter shapes for the camera's UI font (Univers) and for the lettering inside its icon font | `native/font/build.py`, `native/font/icons/*.py`, `native/font/mkheader.py` |
| `native/picpatch.h` | The lettering redrawn in about 5000 of the camera's pictures, the accent colour tables, and the text colours | `native/font/pics/*.py` |

If you only want another **colour**, you only need `picpatch.h`. If you only want another **font**, you need
both: the UI text is in `fontpatch.h`, and the lettering inside pictures is in `picpatch.h`.

## Why you have to make them yourself

The headers never contain Sony's data. They hold only our own pixels and outlines, plus *hashes* of Sony's
originals. To make them, the scripts need the camera's own files (its fonts and picture files), and those files
are not in this repository and must never be added to it. So you copy them from your own camera.

The hashes also mean the result only works on **an α7 II (ILCE-7M2) with firmware 4.01**. On anything else
the helper finds bytes it doesn't expect and leaves them alone.

## Before you start

You need:

* An α7 II on firmware 4.01, with this app already installed and working (see the Readme).
* A Linux computer. These steps were written on Fedora; on other distributions, install the same things under
  their names there.
* About 2 GB of free disk space, and some patience: a few steps take minutes.

Install the tools (Fedora):

```sh
sudo dnf install python3 python3-numpy python3-scipy python3-pillow python3-fonttools \
    tesseract liberation-narrow-fonts dejavu-sans-fonts google-carlito-fonts gcc
```

What they're for: Python with numpy, scipy and Pillow runs the scripts; fontTools reads and writes fonts;
Tesseract reads the lettering in the pictures as a second opinion; Liberation Sans Narrow Bold, DejaVu Sans
Condensed Bold and Carlito Bold are reference fonts for recognising letters; gcc builds a small packer program.

Don't skip the reference fonts. The scripts still run without them, but they recognise fewer letters, and
fewer icons get the new lettering (without them, 359 icons instead of 789).

## Step 1: make a work folder

Make a folder **outside** the repository. Everything Sony's goes in here, so nothing of theirs can end up in a
commit by accident.

```sh
mkdir -p ~/a7work/camera
cd ~/a7work
export REPO=~/a7hacks            # change this to where your clone of this repository is
```

Every command below runs in `~/a7work` and uses `$REPO`. If you open a new terminal, `cd ~/a7work` and set
`REPO` again (and the other `export` lines further down).

## Step 2: copy the camera's files

Connect the camera over USB and start a service shell session with `tools/camsh.py` (see
`python3 $REPO/tools/camsh.py --help`; it needs [Sony-PMCA-RE](https://github.com/ma1co/Sony-PMCA-RE) and its
Python dependencies). Leave `serve` running in one terminal, then in another:

```sh
for f in UniversOTS-SJ_wIcon.ltt Sony_DI_Icons.ttf color_cmn.uxc style_cmn.uxc \
         image_cmn_43.uxc image_EVF.uxc image_DSLR_Only_43.uxc image_DSC_Only_43.uxc; do
    python3 $REPO/tools/camsh.py pull /usr/share/app/$f camera/$f
done
```

This copies about 40 MB. It only reads from the camera.

The picture scripts also want Univers as a normal `.ttf` file. It sits inside `UniversOTS-SJ_wIcon.ltt`, from
byte 53808 on, 377056 bytes long. Cut it out:

```sh
tail -c +53809 camera/UniversOTS-SJ_wIcon.ltt | head -c 377056 > camera/univers.ttf
```

Then tell the scripts where everything is:

```sh
export UXCAPP=~/a7work/camera                     # the folder with the camera's picture files
export UNIVERS=~/a7work/camera/univers.ttf        # the camera's Univers, as a .ttf
export UXCLZ=~/a7work/uxclz                       # the packer, built in step 3
```

## Step 3: build the packer

The pictures are packed with Sony's LZ77. The repository has a packer for it in C:

```sh
cc -O2 -DUXCLZ_MAIN -x c -o uxclz $REPO/native/uxclz.c
```

## Step 4: choose your colour

The accent colour isn't picked as an RGB value. Instead, Sony's orange is **turned around the colour wheel**
by a number of degrees, `HUE`. Only warm colours (red through orange to amber) are turned; greys, blues and
everything else stay as they are, so shading and shadows keep working.

Sony's orange sits at about 30°. Add `HUE` to that to get your colour:

| You want | `HUE` | Lands at about |
|---|---|---|
| Sony's own orange (no change) | `0` | 30° |
| Green (this project's default) | `75` | 105° |
| Cyan | `150` | 180° |
| Blue | `190` | 220° |
| Purple | `240` | 270° |
| Pink | `290` | 320° |

Two more settings go with it:

* `BLUE` (default `195`): the turn for the electronic level's marks. They get a colour of their own so that
  "tilted" never looks like Sony's green "level". If your accent is blue, pick something else here, for
  example `BLUE=240` for purple.
* `RED` (default `30`): warnings such as the empty battery, pulled this many degrees towards red, so they stand
  out from the accent.

Set them in your terminal:

```sh
export HUE=190 BLUE=240 RED=30
```

**Important:** the same values must be set for `mkpics.py` *and* `mkpicheader.py` in step 7. Keep them in the
same terminal, or set them again.

A tip: the camera's panel shows only 4 bits per colour channel, so two close colours can look the same on the
camera. Look at the result on the camera itself, not only on your computer screen.

## Step 5: choose your font (skip this if you only change the colour)

Your font must:

* be a TrueType file (`.ttf`),
* have a licence that allows changing it and passing it on (the SIL Open Font License, like Comic Relief, is
  fine),
* have the letters, digits and punctuation the camera uses, and ideally a regular and a bold weight.

The font is used in three places:

1. **The UI text** (menus and labels): the font file you give `build.py` in step 6. The project uses the
   regular weight here.
2. **The lettering in icons** (AWB, MF, ISO, ...): the `COMIC` setting in step 6. The project uses bold.
3. **The lettering in pictures**: `native/font/pics/render.py` has the font in one line near the top:

   ```python
   COMIC = os.path.join(os.path.dirname(os.path.abspath(__file__)), '../../../app/src/main/assets/fonts/ComicRelief-Bold.ttf')
   ```

   Change that path to your bold font (a full path like `'/home/you/fonts/MyFont-Bold.ttf'` is fine).

Things to know:

* Every new letter has to fit in the exact bytes the Univers letter used. When a letter doesn't fit,
  `build.py` keeps Univers's letter and lists it after `kept:`. A font with simple shapes fits best.
* Lettering in pictures is drawn at the same height as Sony's. Where it is too wide, it is squeezed. A wide
  font gets squeezed a lot.
* The generated headers say in their first lines that they contain Comic Relief, with its licence. If you use
  another font, change that text in `native/font/mkheader.py` and `native/font/pics/mkpicheader.py` (the
  `out = [...]` lines), and add your font's licence to the repository next to `app/src/main/assets/fonts`.

## Step 6: make `fontpatch.h` (the UI font and the icons)

Skip this if you only change the colour.

Copy the two font files and the hand-made corrections for the icons into the work folder, and point the icon
scripts at them:

```sh
cp camera/UniversOTS-SJ_wIcon.ltt camera/Sony_DI_Icons.ttf .
cp $REPO/native/font/icons/fixshapes.json .
export ICONS=Sony_DI_Icons.ttf LTT=UniversOTS-SJ_wIcon.ltt
export COMIC=$REPO/app/src/main/assets/fonts/ComicRelief-Bold.ttf    # or your bold font
```

The UI font (replace the first path with your regular font):

```sh
python3 $REPO/native/font/build.py $REPO/app/src/main/assets/fonts/ComicRelief-Regular.ttf comic UniversOTS-SJ_wIcon.ltt
```

This writes `comic.ttf` (open it in a font viewer to check it), and `comic.patch.json`. It prints which
letters it kept from Univers.

The icons, one script after the other:

```sh
python3 $REPO/native/font/icons/shapes.py     # splits every icon into shapes
python3 $REPO/native/font/icons/classify.py   # compares each shape with letters of a few fonts
python3 $REPO/native/font/icons/runs.py       # keeps only shapes that stand in a line of text
python3 $REPO/native/font/icons/icons.py      # draws the new letters: icons.ttf and icons.patch.json
python3 $REPO/native/font/icons/pages.py      # optional: page*.png, before/after sheets to check by eye
```

Then the header:

```sh
python3 $REPO/native/font/mkheader.py fontpatch.h \
    FP comic.patch.json UniversOTS-SJ_wIcon.ltt \
    IP icons.patch.json Sony_DI_Icons.ttf
```

## Step 7: make `picpatch.h` (pictures and colours)

> **Known gap.** The picture scripts read three files that no script in this repository makes yet:
> `cat.pkl` (every picture of the camera's picture files, unpacked), and `human.pkl` and
> `human_groups.pkl` (readings a person settled on a review page; `answers.json` holds the answers, these two
> link them to the pictures). All three hold Sony's pixels, so they can't be shipped either. Until a script
> for them is added, this step can only be run by someone who already has these files. Without `human.pkl`,
> you can leave out `overrides.py`: `mkpics.py` then works without its result, but some lettering (for
> example the menu's page numbers) stays in Univers.

With `cat.pkl` (and the human files) in the work folder, run the five steps in order. Each one reads the
previous one's result from the current folder.

```sh
python3 $REPO/native/font/pics/scan.py        # finds lettering in every picture (a few minutes)
python3 $REPO/native/font/pics/confirm.py     # has Tesseract read each line too
python3 $REPO/native/font/pics/overrides.py   # settles lines another way (needs human.pkl)
python3 $REPO/native/font/pics/mkpics.py      # redraws the lettering, applies HUE (about a minute)
python3 $REPO/native/font/pics/mkpicheader.py picpatch.h \
    PC image_cmn_43.uxc.pics.json  PE image_EVF.uxc.pics.json \
    PD image_DSLR_Only_43.uxc.pics.json  PS image_DSC_Only_43.uxc.pics.json
```

If you changed only the colour, `scan.py`, `confirm.py` and `overrides.py` give the same result as before: you
can keep their files (`scan.pkl`, `scan2.pkl`, `overrides.pkl`) and rerun just the last two steps for each
colour you try.

To check the result by eye before going to the camera:

```sh
python3 $REPO/native/font/pics/qa.py          # writes qa1.png: before/after of a fixed set of pictures
```

## Step 8: check your setup first (recommended)

Before you change anything, it's worth doing steps 6 and 7 once with nothing changed (no `HUE`, `BLUE` or
`RED` set, Comic Relief everywhere). The result must be the same, byte for byte, as the files in the
repository:

```sh
cmp fontpatch.h $REPO/native/fontpatch.h && echo "fontpatch.h: same"
cmp picpatch.h  $REPO/native/picpatch.h  && echo "picpatch.h: same"
```

If they're the same, your camera files and tools are right, and any difference after that comes from your
own choices. If `fontpatch.h` differs, check that all three reference fonts from "Before you start" are
installed: `classify.py` quietly leaves out any it can't find.

## Step 9: build and install

Copy your new header(s) into the repository:

```sh
cp fontpatch.h $REPO/native/fontpatch.h     # if you made it
cp picpatch.h  $REPO/native/picpatch.h      # if you made it
```

Build the app (this also builds the helper with your headers) and install it, as described in the Readme:

```sh
cd $REPO
./gradlew assembleDebug
pmca-console install -f app/build/outputs/apk/debug/app-debug.apk
```

Then do a **cold boot**: take the battery out *and* unplug USB, wait a few seconds, and put them back. The
patcher only replaces Sony's exact originals, so pictures that an older build already changed stay as they
were until the camera starts fresh.

After the camera starts, the font comes in within seconds. The pictures follow in the background, which takes
up to about half a minute. Make sure `font = on` and `accentcolor = on` are set in `A7HACKS.INI` on the card
(see the Readme).

## When something goes wrong

* **`set UXCAPP to the folder with the camera's image_*.uxc`**: the `export UXCAPP=...` line from step 2 is
  missing in this terminal.
* **`No module named 'fontTools'`** (or numpy, scipy, PIL): a Python package from "Before you start" is missing.
* **`tesseract` not found**: install Tesseract (`confirm.py` needs it).
* **`FileNotFoundError: ... cat.pkl`** or **`human.pkl`**: see the known gap in step 7.
* **The colour looks different from what you expected**: check that `HUE` was set for both `mkpics.py` and
  `mkpicheader.py`, then look at `qa1.png`.
* **The headers build but nothing changes on the camera**: check the firmware version (4.01), and do a real
  cold boot (battery out *and* USB unplugged).
* **Some letters are still Univers**: they didn't fit (see `build.py`'s `kept:` line), or the scripts couldn't
  read that lettering for sure. Leaving it alone is on purpose: half a label in another font looks worse than
  none.

More detail on how each script works is in `native/font/pics/README` and `native/font/icons/README`, and every
script prints its own help with `--help`.

This text was written by an LLM

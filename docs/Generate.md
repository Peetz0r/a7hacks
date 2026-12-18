# Generating the font and picture headers yourself

This guide is for you if you want the camera to show **another font** (instead of Comic Relief). It walks you
through making the two generated headers the helper is built from, each with its data (the arrays, in a `.c`
file of their own: they go into the data file `liba7data.so`, which the helper maps instead of carrying them):

| File | What's in it | Made by |
|---|---|---|
| `native/helper/fontpatch.h`, `native/data/fontpatch.c` | The new letter shapes for the camera's UI font (Univers) and for the lettering inside its icon font, and the same for Android's fonts (the launcher and its menus) | `gen.py fonts` |
| `native/helper/picpatch.h`, `native/data/picpatch.c` | The lettering redrawn in about 3600 of the camera's pictures, which pictures take the accent colour, and where the text colours are | `gen.py pictures` |

Both are made by one script, `generate/gen.py`. How they work is explained in
[FontsAndPictures.md](FontsAndPictures.md).

You need both: the UI text is in `fontpatch.h`, and the lettering inside pictures is in `picpatch.h`.

## Another colour: no generating needed

The accent colour is chosen on the camera: in the app's Settings, "Accent color" with its slider, or in
`A7HACKS.INI` on the card (any whole number from −999 to 999). It takes effect within half a minute of
Apply, no restart needed. Sony's orange isn't replaced by an RGB value:
it is **turned around the colour wheel** by a number of degrees. Only warm colours (red through orange to amber)
are turned; greys, blues and everything else stay as they are, so shading and shadows keep working.

Sony's orange sits at about 30°. Add the turn to that to get your colour:

| You want | `accentcolor =` | Lands at about |
|---|---|---|
| Sony's own orange (no change) | `off` (or `0`) | 30° |
| Green (this project's default) | `75` | 105° |
| Cyan | `150` | 180° |
| Blue | `-170` | 220° |
| Purple | `-120` | 270° |
| Pink | `-70` | 320° |

Two kinds of picture follow rules of their own, so that they keep meaning what they mean:

* **Warnings** such as the empty battery take the accent for a turn of −60 to 0 (around Sony's orange and red),
  and are pulled towards red for any other.
* **The electronic level's marks** are Sony's own orange for a turn of +45 to +120 (around green, so that
  "tilted" never looks like Sony's green "level"), and the accent for any other.

A tip: the camera's panel shows only 4 bits per colour channel, so two close colours can look the same on the
camera. Look at the result on the camera itself, not only on your computer screen. To see what a colour does to
the pictures before going to the camera, `gen.py sheets --hue 150` draws them (see step 5).

## Why you have to make them yourself

The headers never contain Sony's data. They hold only our own pixels and outlines, plus *hashes* of Sony's
originals. To make them, the script needs the camera's own files (its fonts and picture files), and those files
are not in this repository and must never be added to it. So you copy them from your own camera.

The hashes also mean the result only works on **an α7 II (ILCE-7M2) with firmware 4.01**. On anything else
the helper finds bytes it doesn't expect and leaves them alone.

## Before you start

You need:

* An α7 II on firmware 4.01, with this app already installed and working (see the Readme).
* A Linux computer. These steps were written on Fedora; on other distributions, install the same things under
  their names there.
* About 1 GB of free memory, and a few minutes: the pictures take about two.

Install the tools (Fedora):

```sh
sudo dnf install python3 python3-numpy python3-scipy python3-pillow python3-fonttools \
    liberation-narrow-fonts dejavu-sans-fonts google-carlito-fonts gcc
```

What they're for: Python with numpy, scipy and Pillow runs the script; fontTools reads and writes fonts;
Liberation Sans Narrow Bold, DejaVu Sans Condensed Bold and Carlito Bold are reference fonts for recognising
the letters in the icon font; gcc builds a small packer program (the script does that by itself).

Don't skip the reference fonts. The script still runs without them, but it recognises fewer letters, and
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
`REPO` again.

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

Then Android's fonts, which live elsewhere on the camera:

```sh
mkdir -p android
for f in UniversOTS-SJ.ttf Roboto-Bold.ttf Sony_DI_Icons.ttf; do
    python3 $REPO/tools/camsh.py pull /android/system/fonts/$f android/$f
done
```

This copies about 41 MB into `~/a7work/camera` and `~/a7work/android`, where the script looks for them. It
only reads from the camera.

## Step 3: check your setup

Make both headers once with nothing changed:

```sh
python3 $REPO/generate/gen.py fonts
python3 $REPO/generate/gen.py pictures
```

They, and their data, must be the same, byte for byte, as the ones in the repository:

```sh
cmp fontpatch.h $REPO/native/helper/fontpatch.h && cmp fontpatch.c $REPO/native/data/fontpatch.c && echo "fonts: same"
cmp picpatch.h  $REPO/native/helper/picpatch.h  && cmp picpatch.c  $REPO/native/data/picpatch.c  && echo "pictures: same"
```

If they're the same, your camera files and tools are right, and any difference after this comes from your own
choices. If `fontpatch.h` differs, check that all three reference fonts from "Before you start" are installed:
the script quietly leaves out any it can't find.

## Step 4: choose your font

Your font must:

* be a TrueType file (`.ttf`),
* have a licence that allows changing it and passing it on (the SIL Open Font License, like Comic Relief, is
  fine),
* have the letters, digits and punctuation the camera uses, and ideally a regular and a bold weight.

You give it to the script as two files: `--font` for the UI text (menus and labels; the project uses the
regular weight) and `--bold` for the lettering in icons and pictures (AWB, MF, ISO, ...; the project uses
bold). Give both to both commands in step 5.

Things to know:

* Every new letter has to fit in the exact bytes the Univers letter used. When a letter doesn't fit, the
  script keeps Univers's letter and lists it after `kept:`. A font with simple shapes fits best.
* Android uses the same Univers file for its normal text, so that needs nothing extra. Its bold text is Roboto
  Bold, whose letters are too small to hold another font's one by one. There the script shares Roboto Bold's
  whole letter table out anew: everything Android doesn't use (small capitals and the like) gets no room, and
  letters are simplified, rare ones first, until all of them fit. If your bold font doesn't fit even then,
  `gen.py fonts` stops and says so.
* Android's icon font is an older copy of the camera's, missing its newest icons. The icons that are in it
  get the same new lettering; the line `Android's (older) icon font: ...` says how many.
* Lettering in pictures is drawn at the same height as Sony's. Where it is too wide, it is squeezed. A wide
  font gets squeezed a lot.
* The headers name the font and its licence in their first lines, taken from the font file itself. Add your
  font's licence to the repository next to `app/src/main/assets/fonts`.

## Step 5: make the headers

With your font:

```sh
python3 $REPO/generate/gen.py fonts    --font ~/fonts/MyFont-Regular.ttf --bold ~/fonts/MyFont-Bold.ttf
python3 $REPO/generate/gen.py pictures --font ~/fonts/MyFont-Regular.ttf --bold ~/fonts/MyFont-Bold.ttf
```

To look at the result before going to the camera:

```sh
python3 $REPO/generate/gen.py sheets --font ~/fonts/MyFont-Regular.ttf --bold ~/fonts/MyFont-Bold.ttf --hue 75
```

This draws `icons-*.png` (every changed icon, before and after) and `pictures-*.png` (a few pictures, before
and after, in the accent colour `--hue` gives them, exactly as the camera will make them; `--all` for every
one, which makes a lot of pages).

Where the lettering is in each picture, and what it says, was worked out once and is in
`generate/pics/lettering.json` (texts and positions only, nothing of Sony's). You don't need to touch it to
change the colour or the font; see the end of this guide if you want to improve it.

## Step 6: build and install

Copy your new header(s) and their data into the repository (always both: the helper only uses data with the ID
its header has):

```sh
cp fontpatch.h $REPO/native/helper/ && cp fontpatch.c $REPO/native/data/     # if you made them
cp picpatch.h  $REPO/native/helper/ && cp picpatch.c  $REPO/native/data/     # if you made them
```

Build the app (this also builds the helper with your headers, and its data file) and install it, as described in the Readme:

```sh
cd $REPO
./gradlew assembleDebug
pmca-console install -f app/build/outputs/apk/debug/app-debug.apk
```

No restart is needed: the app starts the new helper by itself, which reads Sony's originals of the pictures
from flash where an older build changed them, and makes them again.

The font comes in within seconds. The pictures follow in the background, which takes
up to about half a minute. Make sure `font = on` is set in `A7HACKS.INI` on the card (and `accentcolor` to a
hue, if you want the accent; see the Readme).

## Improving the lettering list (optional)

`gen.py find` looks for the lettering in every picture again, from scratch, and compares what it finds with
the list. It needs Tesseract (`sudo dnf install tesseract`) and takes about five minutes:

```sh
python3 $REPO/generate/gen.py find
```

It writes only the pictures where it would draw something else than the list does, to
`lettering.found.json`, and before/after sheets of them (`found-*.png`: Sony's, as the list has it, as found).
The list always wins: `find` never changes it. To go through the differences, picture by picture:

```sh
python3 $REPO/generate/gen.py review
```

This opens a page in your browser (served on your own computer only). For each picture, press:

| Key | What it does |
|---|---|
| `1` | keep the list's version |
| `2` | take what `find` found |
| `0` | leave Sony's lettering in this picture |
| `t` | type what it really says (lines separated by ` / `), `Enter` to see it drawn, then `3` to take it |

When you type fewer characters than shapes were found (an icon read as a letter, say), the page says in amber
which shapes stay as Sony drew them. Check the drawing then: half a label in another font looks worse than none.
| `←` `→` | previous / next picture; `n`: the next one not decided yet |

Every decision goes straight into `generate/pics/lettering.json`, so `git diff` shows what you changed. The
decisions are also kept in `review.json` next to `lettering.found.json`: you can stop and carry on later, and
after a new `find` the page starts at the proposals you haven't decided on yet. Stop the page with `Ctrl+C` in
the terminal.

## When something goes wrong

* **`not in camera: ...`** or **`not in android: ...`**: the script looks for the camera's files in `camera`
  and `android` in the current folder. Run it from `~/a7work`, or give the folders with `--camera` and
  `--android`.
* **`No module named 'fontTools'`** (or numpy, scipy, PIL): a Python package from "Before you start" is missing.
* **The colour looks different from what you expected**: look at the sheets (`gen.py sheets --hue` with your
  turn), and remember the panel's 4 bits per colour.
* **The headers build but nothing changes on the camera**: check the firmware version (4.01), and the app's
  log; a cold boot (battery out *and* USB unplugged) starts everything from Sony's files.
* **Some letters are still Univers**: they didn't fit (see the `kept:` line of `gen.py fonts`), or that
  lettering isn't in `lettering.json` because it couldn't be read for sure. Leaving it alone is on purpose:
  half a label in another font looks worse than none.

How it all works is in [FontsAndPictures.md](FontsAndPictures.md), and `gen.py --help` lists every
command and option.

This entire document was written by an LLM

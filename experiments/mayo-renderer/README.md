# Mayo renderer core (experimental, GPL-3.0-only)

This is the first real step of replacing `cutefish-toolkit` + Skia with
[Mayonnaise](https://github.com/egely1337/mayonnaise) for Reef. It is **not** a
mock of CotEditor: it is a drawing core that implements the operations
`mayo::Painter` lacks and hands the finished RGBA buffer to Mayonnaise, which
owns the SDL3 window, input and GPU texture upload.

Licensing: this directory links Mayonnaise (GPL-3.0) and is GPL-3.0-only. It is
separate from the BSD-3-Clause reconstruction in the repository root.

## What works

- affine transforms, save/restore, global alpha
- rectangle, path and rounded-rectangle clipping (supersampled mask)
- filled and stroked arbitrary paths (line/quadratic/cubic/close), non-zero and even-odd
- solid, linear and radial gradients
- single-line FreeType text through fontconfig (family, weight, slant, size)
- RGBA8 image blits with opacity
- 4x supersampling and downsample (antialiasing)
- a Mayo window that presents the result through `mayo::ImageData`
- a headless test that renders the same scene and checks it is fully composited

## Build

```sh
cmake -S experiments/mayo-renderer -B experiments/mayo-renderer/build \
      -DMAYONNAISE_SOURCE_DIR=/path/to/mayonnaise
cmake --build experiments/mayo-renderer/build -j
```

Run the window:

```sh
./experiments/mayo-renderer/build/mayo-renderer-demo
# or capture it without a person at the screen:
MAYO_SCREENSHOT=/tmp/mayo-renderer.png \
  ./experiments/mayo-renderer/build/mayo-renderer-demo
```

Headless test:

```sh
./experiments/mayo-renderer/build/mayo-canvas-test
# writes /tmp/mayo-renderer-test.ppm
```

## CotEditor runtime (verified, toolkit path)

CotEditor 7.2.0 runs through `run-coteditor.sh` using the rebuilt `reef`
loader in the staged root and the published `cutefish-toolkit` binary. The
window was verified in KWin as `reef-coteditor-test.css |
com.coteditor.CotEditor | reef`; CSS highlighting, line numbers, the
inspector and the status bar render, and opening a file from the command line
works.

```sh
# app + file
experiments/mayo-renderer/run-coteditor.sh \
  /tmp/coteditor-dmg/CotEditor.app /tmp/reef-coteditor-test.css

# or let the script extract the default DMG
experiments/mayo-renderer/run-coteditor.sh
```

This path does **not** use the Mayonnaise renderer above yet. It uses the
toolkit/Skia binary because that is the working AppKit host. The host was
built against Cutefish's current toolkit (9cb9896), which removed
`ui::View::setGlass`; a no-op shim keeps the host loadable, so per-view glass
panes are not drawn. Building the toolkit at `7e25ddc` removes that shim.

## What is still missing for the runtime

The host (`src/appkit-host`, 157 functions) still calls `ui::Canvas2D` and
`ui::TextLayout`. To run a Mach-O app with this core instead:

1. **Text layout**: wrapped lines, styles, tab stops, letter spacing and
   `cursorToX`/`xToCursor` (currently single-line FreeType glyphs, no shaping).
2. **Canvas2D parity**: `beginGroup`/`endGroup`, `blurBackdrop`,
   `clipToBitmap`, `drawDmaBufImage`, `setComposite`, line dashes/miter limits,
   bitmap snapshots and PDF output.
3. **Images/codecs**: DMA-BUF import, PNG/JPEG/TIFF/WebP/HEIC/JPEG XL decode,
   and the toolkit's icon/thumbnail caches.
4. **Host port**: replace `ui::Window`/`ui::View`/`ui::Menu` and the 157 host
   functions with Mayonnaise windows/widgets and this canvas. Until this is
   done, `run-coteditor.sh` stays on the toolkit path.
5. **Event loop**: pump Mayonnaise/SDL3 from Reef's loader and translate SDL
   input into the Mach-O app's event queue.

Until those are done, the runtime still uses the published `cutefish-toolkit`
binary (which contains Skia statically). Nothing in this directory claims
otherwise.

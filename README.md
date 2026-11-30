# tao — reef-src mirror

Source of the ELF programs and libraries of Reef, reconstructed function by function. Linux only. BSD-3-Clause (see NOTICE).

> **Ownership and provenance:** I do not own Reef. Reef is a separate project and is not owned by the maintainer of this repository; no ownership of Reef is claimed here. This repository mirrors the work kept in `~/Music/reef-src-main`.
>
> **Special thanks:** **Alecs (Alexandru Bălan)**, creator of **pearOS**, for providing the clean-room Reef code used here, and **egely (@egely1337)**, creator of **Mayonnaise**, for the UI toolkit used by this port.

## CotEditor running under the Reef runtime

![CotEditor running through the native Mayonnaise host](artifacts/coteditor-mayo.png)

*CotEditor 7.2.0 running through Mayonnaise (`MAYO_RENDERER=gl`): real Mayo windows, menus, controls and glyphs.*

**Total of the 12 ELF files: 37.1 % of the code bytes (1421109 of 3828323) and 76.1 % of the functions (3850 of 5060) are the
same as in the published binaries** (2026-11-26). `tools/total.py` computes it; every CI run prints it at the end of the match
list. Functions that are written but not the
same yet do not count.
**Mach-O files rebuilt: 78 of 199 files; 12.2 % of the code bytes (2629923 of 21566632) and 8.3 % of the functions (12310 of 147887) are the
same as in the published files** (2026-11-27). `tools/check-macho.py` computes it (build, compare, behaviour tests); see `docs/MACHO.md`.

**Written: 100.0 % of the functions (5060 of 5060)**: every file; what was tested against the original is in the table. Now the
functions that are written but not the same yet are tuned. The other files of the package (199 Mach-O files, resources) are kept unchanged in `upstream/cutefish-reef`.

| target | matched |
|---|---|
| `login` | 1/1 functions, 1269/1269 bytes; differential tests in `tests/small.py` |
| `reef-authhelper` | 2/2 functions, 1960/1960 bytes; differential tests in `tests/small.py` |
| `reef-open` | 74/78 functions, 48.4 % of bytes; open: `main`, `readSignature` and their cold parts |
| `reef-unsupported` | 105/107 functions, 60.2 % of bytes; open: `main` and its cold part |
| `libreef-webkit-host.so` | 213/260 functions, 45.2 % of bytes; all 100 table entries written, the same output as the original in `tests/webkit.py` (JSON, input, data, find, screens); views, downloads and dialogs not run yet |
| `reef-install-package` | 175/210 functions, 38.9 % of bytes; everything written, the same output as the original in `tests/package.py` (listing and command line installation); the window and the D-Bus helper not run yet |
| `reef` (loader) | 610/979 functions, 31.4 % of bytes; all written (the Mach broker last); the same output as the original in `tests/mach.py` (files, ports, processes, signals, sockets, threads) and `tests/loader.py` |
| `reef-hdiutil` | 97/196 functions, 15.5 % of bytes; all written (LZFSE from `upstream/`, its 21 functions match); the same images and output as the original in `tests/hdiutil.py` (46 cases: HFS+, ISO 9660, Joliet, UDF, the seven UDIF formats, verify, errors) |
| `reef-diagnose` | 309/401 functions, 38.9 % of bytes; all written; the same reports as the original in `tests/diagnose.py` (20 cases on made up machines), see `docs/DIAGNOSE.md` |
| `libreef-appkit-host.so` | 1478/1768 functions, 57.4 % of bytes; all 317 table entries written; the same behaviour as the original in `tests/appkit` (drawing, windows, planes, input, menus, OpenGL without a display) and in the tests of the units (fonts, text, PDF, video, sound, cameras, D-Bus, icons, dialogs, drags; see `docs/APPKIT-HOST.md`) |
| `libreef-metal-translator.so` | 511/712 functions, 23.9 % of bytes; all written; the same GLSL, reflection and errors as the original in `tests/metal/run.sh` (323 Metal sources, also from the cache), see `docs/METAL.md` |
| `libreef-metal-msl.so` | 275/346 functions, 23.1 % of bytes; all written; the same modules and errors as the original in `tests/metal/msl.sh` (93 sources; 1530 by hand), see `docs/METAL.md` |

Behaviour: `tests/small.py` 25 cases (login, authhelper), `tests/mach.py` 6 Mac programs on the loader (Mach ports through the broker included), `tests/hdiutil.py` 46 cases, `tests/diagnose.py` 20 cases, `tests/dialogs.py` 1444 cases (the two dialogs, 2026-11-25),
`tests/package.py` 540 cases (packages made there, good and broken: what is listed and the installed tree): no difference.
The dialogs run without a display: `tests/uishim.cpp` prints what they would show. Of the reef-open cases 393 ended in a
verified developer (CotEditor, also with harmless damage) and 922 in a refusal. Not covered: a Mac App Store signature,
colours, real windows. CI has no signed applications, so it runs only the part without them.

    docker build -t reef-build docker
    docker run --rm -v $PWD:/w:ro -v ORIGINAL/usr:/o:ro -v TOOLKIT:/t:ro -v TOOLKIT_LIBS:/l:ro reef-build sh /w/tools/build-match.sh /o /w /t /l

`docs/TOOLCHAIN.md` has the evidence for the compiler and flags; `tools/compare.py -v` lists what differs.
Run `tests/small.py` in the container after `build-match.sh` (build is in /tmp/b): 25 cases, original against ours.
`reef-authhelper` and `login` are security sensitive: run them in a container, never install them setuid.

## Package
`tools/make-deb.sh BUILD_DIR OUT_DIR [COMMIT]` makes `open-reef`: the files of the original package kept unchanged in
`upstream/cutefish-reef` (Mac frameworks, Swift libraries, resources, licences; `upstream/PROVENANCE.md`), with its 12 ELF
files built from this repository (CMake, as in `tools/build-match.sh`). It conflicts with, replaces and provides the original
package, so it installs in its place. CI publishes it in the release `open-reef-latest` after every push to main, and in a
release of its own for every tag `v*`. On Ubuntu 24.04 it needs the steps of `docs/UBUNTU.md`.
# tao

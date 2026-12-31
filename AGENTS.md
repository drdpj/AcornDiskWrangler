# AGENTS.md - working on Acorn Disk Wrangler

Read this before changing code: what the program is, where things are, the rules that must not be broken, how
the window works and how to build and test. Three companion documents hold the detail you only need for some work:

* **[docs/disc-formats.md](docs/disc-formats.md)** - the facts about each disc, tape and archive format, how sure we are of
  each, side order, and how they were checked. Read it before touching `adfs`, `arcfs`, `cfs`, `diskformat`, `newdisc`,
  `zipvolume` or the `riscos*` files.
* **[docs/gui.md](docs/gui.md)** - how the window works, its layout rules and the traps in testing GUI code. Read it
  before changing `mainwindow*`, a dialog, a pane or a GUI test.
* **[docs/testing.md](docs/testing.md)** - every test, what it needs, the test data and the independent checks.

## What this is
A Qt 6 / Qt 5.15 (C++17) desktop tool for the discs, tapes and archives of Acorn's machines. One disc per window; files
can be dragged between windows. It opens:

* **8-bit discs:** ADFS old-map hard discs and S/M/L floppies, DFS (.ssd/.dsd), and Acorn Atom DOS discs (series atom:
  DFS's catalogue as the Atom's DOS keeps it, `dw::dfs::Layout::atom`);
* **DOS discs:** PC FAT floppies, Acorn DOS Plus 800K, the Acorn 640K ADFS/DOS hybrid, and the FAT16 DOS Plus partition in
  `$.DOS.DRIVE_C` on an ADFS hard disc;
* **Archimedes floppies:** ADFS D, E and F (series arc-1 and arc-2);
* **tapes** (series cfs-1 and cfs-2): BBC Micro and Electron cassettes in UEF files, whose files can be copied onto discs
  and the computer, and which can be made and changed (files added, replaced, renamed, removed and moved, saved as the
  BBC's MOS saves them);
* **archives**, read only: zip files, for the load and exec addresses they keep (series acorn-zip), and RISC OS's Spark and
  ArcFS archives (series acorn-archives).

Its sibling is CP/M Disk Wrangler (github.com/drdpj/CPMDiskWrangler): the two look and behave alike and share some
files (see Build).

* **Licence and headers.** GPLv3-or-later. Every source file starts with the header naming
  `Copyright (C) 2026 Daniel Jameson` (`#` comments for Python); put it on any new file. The notice also appears in
  Help > About (`MainWindow::about`) and the Windows version info (`QMAKE_TARGET_COPYRIGHT` in the `.pro`,
  `LegalCopyright` in the `.rc`); build files (`.pro`, `CMakeLists.txt`, `.desktop`, `.rc`, the SVG) carry a short form.
* **Other people's work.** Anything taken from or closely modelled on someone else's work goes in
  `THIRD-PARTY-NOTICES.md` with its terms (and in About if it ships in the program); material only consulted for facts
  goes in its "Consulted" table. Disc Image Manager is not used as a source or reference (the owner's wish).
* **Never commit third-party disc images** (or Acorn's DOSBOOT): the tests read them from outside the repo.
* **`core/` is the git submodule DiskWranglerCore**, shared with CP/M and FLEX Disk Wrangler (clone with `--recurse-submodules`, or
  `git submodule update --init`). Never edit files under `core/` from here: change DiskWranglerCore, tag it, and move the
  submodule to the tag. The retro-files specification is `core/docs/retro-files-format.md`.

## Source map
**[docs/source-map.md](docs/source-map.md)** has one row per source file (program in `src/`, tests in `tests/`, and the
parts of `core/` this program leans on): what it holds and how the pieces fit. Don't read it whole: `grep -n` it for
the file or topic you need, then read that row.

## The rules that must not be broken
1. **Nothing is written to the image except by `Image::commit()`.** All edits (ADFS, DOS, DFS)
   are *staged* in the container (`Image::linear()`, `writeSectors`/`writeFileBytes`): a raw file in 128-byte
   blocks, the other containers per sector. Reads overlay staged data on the file, so every layer sees its own
   pending changes. A raw file is read as needed, never loaded whole (a hard disc is 512 MB). A staged write that
   fails (a bad sector in an ImageDisk file) fails the whole change, and its transaction (rule 4) undoes it.
2. **Validate before writing.** `commit()` runs `validate()` (ADFS map + tree) and the *extra
   validator* (set by `Adfs::OpenedDisc`: the DOS Plus and DFS volumes the pending changes touch, by
   `Disc::validateTouched`, with "DOS partition: " / "DFS drive N: " in front of their errors). Any error vetoes the whole save. It also refuses if sectors 0-1 on
   disk changed since the image was opened. Then a complete new copy is written beside the file, opened again as
   an `Image` and checked (`validate()`, and the *reopen validator* - DOS and DFS attached to the copy and checked);
   only then is the `.bak` made (a hard link where the system allows) and the copy renamed over the original
   (DiskWranglerCore's `Container::SaveOptions`). There is no in-place write: a save needs room for a second copy,
   and on Windows it is refused while an emulator holds the file ("in use by another program").
3. **Never save a truncated image - and never grow a complete one.** `Image::fullSize()` is the true disc
   size; a short file reads as zeros to that size (`needsPadding()`), Save is enabled for pad-only, and
   the saved copy is `fullSize` long. For ADFS, padding only happens up to a
   *standard floppy size* (160K/320K/640K); never trust an ADFS map's size claim to grow a file (see the
   hybrid gotcha in docs/disc-formats.md). A save with nothing changed must leave the file byte-identical.
4. **Every mutating operation is atomic.** The window changes a disc through `Disc::transact` (the
   window kit does this for Delete, Rename, Properties, disc attributes, New directory and every import, one
   transaction per file and per folder made). The transaction is the only rollback: since step 6b `Adfs::Image`, the
   core's DFS catalogue (`dw::dfs::Disc`) and FAT volume (`dw::fat::Volume`) keep no snapshot of their own, so a change
   that fails half way leaves what it staged (and a free space map, catalogue or FAT changed in memory) until the
   transaction puts the staging back and every mount reloads. So each class's `reload()` must be faithful: after a
   change that succeeded it reads back exactly what the change left in memory (`voltest` and the core's `moduletest`
   check it after every kind of change). Never change a disc outside a transaction in the program; `acorndw` needs
   none, as its first error abandons the run unsaved. A failed add (disc full, directory full, a replace that doesn't
   fit) must leave no trace.
5. **A disc that fails validation on open is read-only.** The ADFS half of the 640K hybrid is
   locked (`Image::setAdfsLocked`) so ADFS edits cannot corrupt the FAT. Don't weaken this.
6. ADFS-only operations go through `Image::checkAdfs()`; raw containers (`openRaw`) never
   parse or write an ADFS map. `m_map.total` is reused as a bounds limit for raw images.

## The window
**Read [docs/gui.md](docs/gui.md) before changing `mainwindow*`, a dialog, a pane or a GUI test.** It holds the
GUI architecture (the window kit, tapes, the disc map, panes, opening, saving, changes, DFS sides, Atom discs,
importing, copying, Copy / Paste, dragging out, menus, title and status bar), the layout conventions and the traps
in testing GUI code. The rules most often needed:
- `MainWindow` is DiskWranglerCore's `dw::ui::DiscWindow` (read the header comment of
  `core/diskwrangler/ui/discwindow.h`); this program fills the kit's hooks, and each change is one `Disc::transact`.
- Every refresh rebuilds the tree items: never hold a `QTreeWidgetItem*` across an operation.
- Columns come from `paneLayout()`; numbers via `dw::setNumCell()`; never parse cell text (values are in item roles).
- Menus, button bar and context menu keep the same order as CP/M and FLEX Disk Wrangler (owner's rule).

## Build
```
qmake acorndiskwrangler.pro && make          # or: cmake -S . -B build && cmake --build build
```
The `.pro`, `CMakeLists.txt`, `.rc`, `.desktop` and `icons/` stay at the top level (the CI scripts look for `./*.pro`);
the program's sources are in `src/`. A new source file goes in the `.pro`, in `CMakeLists.txt`, and in any
`tests/*.pro` that builds `mainwindow.cpp` (they also `include(../core/diskwranglercore.pri)`).

* **Qt 6 and Qt 5.15 must both keep building.** qmake uses whichever `qmake` you run; CMake prefers Qt 6 and
  `-DUSE_QT5=ON` forces 5. Where they differ the code uses `#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)`:
  `DropTree::mimeData` (list by reference in 6) and `dropPos()` (QDropEvent::position() in 6); the drag data's own
  (`retrieveData`, QMetaType in 6) is in the core's `dw::DragOutMime`.
* **Version.** `version.pri` (qmake) and `version.cmake` (CMake) compile in `git describe --tags --always --dirty` as
  APP_VERSION, shown in Help > About; "unknown" without git, or set it with `qmake APP_VERSION=...` /
  `-DAPP_VERSION=...`. It is read when qmake/CMake runs, so re-run them after a new commit or tag.
* **Releases.** `.github/workflows/build.yml` builds Windows, macOS and Linux packages linked to Qt's *shared*
  libraries (keep it that way: the LGPL lets users replace them). Each is built twice so that the licences of every
  shipped library (`core/ci/collect-licences.sh` -> `licences-bundled.qrc`) are compiled in (Help > Licences,
  `core/diskwrangler/ui/licences.cpp`). Linux also gets a `.deb` against the system's Qt (`core/ci/make-deb.sh`; built on Ubuntu 22.04, it
  installs on 22.04+ and Debian 12+); Windows, for a tag or Run workflow only, an Inno Setup installer
  (`core/ci/installer.iss`; each program's AppId in it is fixed for good). A tag `vX.Y.Z` publishes a GitHub release
  whose notes are `release-notes/<tag>.md` when that file exists. The details for people are in `core/docs/building.md`;
  a 32-bit Windows 7 build (not tried yet) in `core/docs/building-windows-32bit.md`.
* **Code checks.** `bash core/ci/lint.sh` (the workflow's `lint` job): no compiler warnings, nothing from clazy level 1, and
  no function over 100 lines (one that is still a single thing says why, and is marked NOLINT). A hint that doesn't fit
  is silenced on its line, with the reason.
* **Still identical copies in all three programs (Acorn, CP/M, FLEX) - change all three:** `.github/workflows/build.yml`, `src/licences.qrc`,
  `licences/`, `version.pri` and `version.cmake`. (The CI scripts, the building and retro-files documents, the settings
  helper, the button bar, the Finder-open filter, the licences viewer and `settingstest` are in the core.)

## Test
```
tests/run_all.sh <build dir> <real images dir>
```
builds every test with the `qmake` on PATH and runs them all with the right data and the independent checks; it ends
"ALL PASSED" (the real images are the owner's `scsi0.dat`, `M512_1.ADL`, `M512_3.IMG`). Each test is also its own
project in `tests/`: `mkdir b && cd b && qmake ../tests/X.pro && make`; GUI tests run with
`QT_QPA_PLATFORM=offscreen`. [docs/testing.md](docs/testing.md) lists them all with their arguments. The ones a UI
change most often needs: `guitest2` (menus, buttons, title, status bar, drops, Copy / Paste), `dragtest` (drag data
and retro-files), `screenshot` (look at the result). Several tests need the owner's real hard disc image, which is
not in the repo: if you don't have it, say so rather than loosening the tests.

## Working practices (learned the hard way)
- **Check what already exists before editing.** Twice, a patch was applied on top of work that
  was already present and produced duplicate declarations. `grep` for the symbol first; apply
  multi-file patches atomically (assert every target text occurs exactly once, write only if
  all assertions pass).
- Keep the staging model; don't add "quick" direct writes. Keep user-facing limits conservative
  (e.g. 10-char ADFS disc name) unless verified.
- After any change run the whole suite and the independent checks ([docs/testing.md](docs/testing.md)). When a test fails, find out whether the code or the test is wrong, and say so.
- State plainly what is unverified (zero-length ADFS files, BASIC
  tokens) in any summary to the owner.
- **Read code in ranges, not whole files.** Find the place with `grep -n` (`docs/source-map.md` says which file),
  then read about 40 lines around it; the large files (`mainwindow*.cpp`, the core's `ui/`) cost a session dearly
  when read whole.
- **Test against real discs as soon as you can**: synthetic images only prove the code agrees with itself (see the
  lesson at the end of [docs/disc-formats.md](docs/disc-formats.md)).

## Known gaps / ideas
ADFS E+/F+ and Archimedes hard discs (arc-3; plan `design/plan/archimedes.md`); Watford DDFS (double density); compacting a fragmented ADFS/DFS disc; Cut (a move
off a disc) is deliberately not offered.

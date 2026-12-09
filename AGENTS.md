# AGENTS.md - working on Acorn Disk Wrangler

Read this before changing code: what the program is, where things are, the rules that must not be broken, how
the window works and how to build and test. Three companion documents hold the detail you only need for some work:

* **[docs/disc-formats.md](docs/disc-formats.md)** - the facts about each disc format, how sure we are of each, side
  order, and how they were checked. Read it before touching `adfs`, `dfs`, `dosfs`, `diskformat` or `newdisc`.
* **[docs/gui.md](docs/gui.md)** - how the window works, its layout rules and the traps in testing GUI code. Read it
  before changing `mainwindow*`, a dialog, a pane or a GUI test.
* **[docs/testing.md](docs/testing.md)** - every test, what it needs, the test data and the independent checks.

## What this is
A Qt 6 / Qt 5.15 (C++17) desktop tool for editing Acorn 8-bit disc images: ADFS old-map hard discs and S/M/L
floppies, DFS (.ssd/.dsd), PC FAT floppies, Acorn DOS Plus 800K, the Acorn 640K ADFS/DOS hybrid, and the FAT16 DOS
Plus partition in `$.DOS.DRIVE_C` on an ADFS hard disc, Acorn Atom DOS discs (series atom: DFS's catalogue as the Atom's
DOS keeps it, `dw::dfs::Layout::atom`); and (series cfs-1 and cfs-2) BBC Micro and Electron cassette
tapes in UEF files, whose files can be copied onto discs and the computer, and which can be made and changed (files
added, replaced, renamed, removed and moved, saved as the BBC's MOS saves them). One disc per window; files can be dragged between windows.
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

## Source map (program in `src/`, tests in `tests/`)
| File | Role |
|---|---|
| `adfs.h/.cpp` | `Adfs::Image`: the opened disc used by **every** format - a DiskWranglerCore `Container` (raw, ImageDisk, DSK, TeleDisk) seen through a `Linear` with the side order - plus the ADFS old-map filesystem (`FsMap`, `Dir`, `Entry`), validation, commit |
| `core/diskwrangler/device/` | DiskWranglerCore's device layer: `Container` (the image file, staged writes, the checked save), `Linear` (the disc in its own numbering, slices), `SideOrder` (was `Adfs::SideLayout`) |
| `core/diskwrangler/fs/fat/` | DiskWranglerCore's FAT module (was `dosfs.cpp`): `dw::fat::Volume`: FAT12/FAT16 on a `Linear` - an `Image`'s, a whole floppy or the DRIVE_C file in it (BPB, table-driven `Format`, Acorn layouts); browse/add/mkdir/delete/rename/label/check; `fatprobe` (detection), `fatvolume` (the `dw::fs::Volume` adapter) |
| `core/diskwrangler/fs/dfs/` | DiskWranglerCore's DFS module (was `dfs.cpp`): `dw::dfs::Disc`: one side of a DFS disc on an `Image`'s `Linear` (catalogue in sectors 0-1, plus 2-3 on a Watford 62-file disc); a .dsd = two `Disc`s. Also `.inf` sidecars (`inf.h`), addresses, the directory-letter mapping for copies to ADFS (`placeLetter`), Acorn Z80 CP/M's catalogue, `dfsprobe` (detection), `dfsvolume` (the adapter) |
| `diskformat.h/.cpp` | detection by tiers (`core/diskwrangler/fs/detection.h`): a tape first, by its contents (`detectTape`: UEF -> `Tape`, Certain with good blocks, Likely with none; TZX / CDT / TAP -> `ForeignTape`, refused), then probes for ADFS and Torch CP/N here, FAT and DFS from the core; `detectCandidates(path, force)` -> `dw::fs::Verdict` (open, ask which, or hand to CP/M Disk Wrangler), each candidate's data a `DiskInfo` (kind, full size, DFS layout, side layout + whether the side order was confirmed); `detectDisk` = the best one's. Decides how a file is opened. `tests/legacydetect.cpp` is the detection before step 4, for `agreetest` |
| `cfs.h/.cpp` | `Acorn::Cfs`: the cassette filing system, as MOS 1.20 reads it (docs/disc-formats.md "Tapes"): the core's tape pieces (`core/diskwrangler/tape/records.h`) -> bytes as the serial ULA hands them over (8N1 only; carrier and gaps) -> blocks (&2A, header, CRC-16 &1021) -> files and "unrecognised data"; and back (cfs-2): `encodeBlock`, `encodeFile`, `saveChunks` (a file as `*SAVE` writes it, `Cfs::Mos`'s timings) and `Cfs::Edit` (a tape's chunks with a file added, replaced, removed or moved, each file owning its own chunks, the base frequency and baud rate kept). QtCore only |
| `cfsvolume.h/.cpp` | `Acorn::CfsVolume`: a tape as a `dw::fs::Volume` (`fsId` "cfs"): files in tape order (`Caps::ordered`), each named uniquely (`GAME`, `GAME (2)`) and labelled with its own name (`Entry::label`), `#n` in `parsePath`, '/' a name character; load, exec, protected (retro-files access "E"; an item with E and no R arrives protected), blocks, position. Writes through `Cfs::Edit` (`write` appends or replaces in place, `remove`, `rename`, `setAttrs`, and `move` for the window's reordering); damaged files and unrecognised data are never changed. Unrecognised data and damaged files carry their chunks (`toRetro`, namespace `uef`; `rawChunks`) and a tape adds them as they are (`Cfs::Edit::itemChunks`, `appendChunks`); anywhere else it is a file of its bytes. `placeIncoming` takes a DFS file's `$.` off |
| `adfsvolume.h/.cpp` | DiskWranglerCore's filesystem interface: `AdfsVolume` (an `Image` as a `dw::fs::Volume`) and `Adfs::OpenedDisc` (an opened disc as a `dw::fs::Disc`: ADFS + DOS, DFS drives 0 and 2, or FAT; or a tape: `DiskInfo::Tape`, the `Disc` staged on a `dw::tape::TapeFile` with one "tape" mount in group "Tape", `isTape()`, `cfs()`, read-only only when its end is damaged, it holds data but no BBC file, or the file can't be written; `save` is `Disc::commitWith` over `TapeFile::commit`, read back and compared file for file, `saveTapeAs(path, gz)`). `OpenedDisc` is the window's document (`dw::app::Document`) and `acorndw`'s opened image alike, so both save through the same checks: the volumes a change touches, the side order (`setConvertSides`), Save As into another kind (`writeCopy`, also `acorndw convert`) |
| `newdisc.h/.cpp` | `NewDisc::create()`: blank images of every format (File > New image); pure QtCore, checks its own output with `detectDisk`. The 640K DOS Plus disc needs a `bootSource` (an existing 640K disc to copy the boot track from, or a DOSBOOT file): DOSBOOT is Acorn's code and must never be put in the repo |
| `mainwindow.h/.cpp` | the main window on DiskWranglerCore's window kit (`MainWindow` derives from `dw::ui::DiscWindow`; see [docs/gui.md](docs/gui.md)): `DropTree` (the kit's `VolumePane` plus drag and drop), the panes and their rows (`paneLayout`, `decorateRow`), opening, Save / Save As / Revert, side order, boot option, disc name, Check, New directory, Delete, Extract, ADFS Properties |
| `mainwindow_dos.cpp` | the DOS pane: its selection, DOS Properties, Rename and the viewer |
| `mainwindow_dfs.cpp` | the DFS pane (both sides in one tree), DFS Properties and the letter mover, copying out (`exportForCopy`, `exportRefs`), **every import** on the kit's import session (`importAll`, `importHooks`, `askReplace`, `importSummary`), drops between windows, Copy / Paste |
| `mainwindow_p.h` | shared private header: item roles, `Pane`, `DragRef`, `fmtSectors` |
| `hostpolicy.h/.cpp` | QtCore only, shared with `acorndw`: the `.inf` reader, `acornHostRead` (how the core's one host reader, `dw::xfer::readHost`, reads files for this program: `.inf` sidecars by Tools > Read .inf files / `--sidecars`; Acorn Atom `.atm` files and, with Tools > Read AtomInPC headers / `--atominpc`, AtomInPC files by their header: the hook marks the item, `takeAtomHeaderErrors` and `applyAtomHeaders` act once the data is read; and always, a file read without an `.inf` whose name ends as RISC OS HostFS writes it, `,ttt` or `,llllllll-eeeeeeee`: `parseHostFsName`; a plain name in a HostFS folder, or in a batch with HostFS names, is Text: the hook marks, `applyHostFsText` decides, called on every batch `readHost` returns), and `RetroFiles::AcornPolicy`, how items become host files (Extract, drags; `HostNames`: plain, `.inf` sidecars, or HostFS names, `hostFsName`, from Tools > Write RISC OS HostFS names / `get --sidecars=hostfs`) |
| `dragout.h/.cpp` | the retro-files drag format's Acorn side (spec in `core/docs/retro-files-format.md`; the format itself is the core's `dw::xfer` and `dw::DragOutMime`): `RetroFiles::dragSpec` (how this program's drags are written out), and the drag folders' prefix and clean-up) |
| `cli/` | `acorndw`, the console program: `AcornCli::Backend` (how an image is opened, made and converted, and how host files become items); the commands are DiskWranglerCore's `diskwrangler/cli` |
| `man/acorndw.1` (top level) | `acorndw`'s manual page (man(7) macros), installed by the `.deb`. `core/ci/check-manpage.sh` (in `tests/run_all.sh` and the Linux workflow) fails until every command has its `.SS` and every option `acorndw` takes, and only those, is in it: give a new option or command its place here |
| `tools/inf2hostfs.py` (top level) | not part of the program: a stand-alone Python 3 script that renames files with `.inf` sidecars to RPCEmu / Arculator HostFS names (`Name,ttt`, `Name,llllllll-eeeeeeee`; the convention is in `core/docs/retro-files-format.md`); described in the README; the program itself reads and writes the same names (`hostpolicy`). No tests run it |
| `viewtext.*` | text / hex / BBC BASIC detokeniser (pure QtCore, no GUI) |
| `viewer.*` | the read-only viewer window |
| `main.cpp` | the window kit's start-up (`core/diskwrangler/ui/startup.h`): settings' names, icon, stale drag folders, the Finder's filter, each command-line image in its own window |
| `core/diskwrangler/app/appsettings.h` | where settings live: the system's place, or `<program>.ini` beside the program (portable; for an AppImage, beside the `.AppImage` file - `$APPIMAGE` - not in its temporary mount; a program installed on Linux, or by the Windows installer - `installedHere()`: Inno Setup's `unins000.dat` beside it -, has no portable mode, so File > Create local config file isn't shown). Use `AppSettings` instead of `QSettings` in program code (tests may use `QSettings` to clear the system store). Header only; in DiskWranglerCore |
| `core/diskwrangler/ui/buttonbar.h` | the main window's button bar: real QPushButtons kept in step with their QActions (a QToolBar's own buttons draw as flat text on macOS). Header only; in DiskWranglerCore |
| `core/diskwrangler/app/fileopen.h` | macOS opens files from the Finder (double-click, Open With, the Dock icon) by sending the running program a `QFileOpenEvent`, never a command-line argument: `FileOpen::FileOpenFilter<MainWindow>` (installed on the application in `main.cpp`) opens the image like File > Open - in an empty window, the active one first, else a new window; one already open just comes forward. Windows and Linux never send it. `guitest2` / CP/M Disk Wrangler's `guitest` send it. Header only; in DiskWranglerCore |
| `core/diskwrangler/ui/licences.*` | Help > Licences: the texts compiled in from `src/licences.qrc` (this program's own, kept here) and `licences-bundled.qrc` in a release build. In DiskWranglerCore |
| `icon.*` | the application icon (a 5.25" floppy), drawn with QPainter; `icons/` (at the top level) holds PNG exports (`tests/mkicon <dir>` regenerates them) and a matching `acorndiskwrangler.svg` - keep the SVG in step if the geometry changes |
| `acorndiskwrangler.desktop` (top level) | Linux/BSD: name and icon for docks and menus (GNOME ignores the window icon and shows a gear without it). Installed with the hicolor PNGs + SVG by `make install` (qmake `INSTALLS`, CMake `install()`); matched to the windows by `StartupWMClass` (X11 `WM_CLASS` is `acorndiskwrangler`) and `QGuiApplication::setDesktopFileName` (Wayland). Check with `desktop-file-validate` |
| `icons/acorndiskwrangler.icns` | macOS: the .app's icon (qmake `ICON`, CMake `MACOSX_BUNDLE_ICON_FILE`). Made by `tests/make_icns.py` from `mkicon`'s PNGs, 32-1024 px, every size an exact rendering. Not tested on a Mac |
| `acorndiskwrangler.rc` (top level), `icons/acorndiskwrangler.ico` | Windows only: the .exe icon in Explorer/taskbar. CMake compiles `acorndiskwrangler.rc`; qmake uses `RC_ICONS` in the `.pro` (it generates its own .rc, so the two are independent). Regenerate the .ico from the PNGs with Pillow if the design changes. Not testable on Linux |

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
- **Read code in ranges, not whole files.** Find the place with `grep -n` (the source map above says which file),
  then read about 40 lines around it; the large files (`mainwindow*.cpp`, the core's `ui/`) cost a session dearly
  when read whole.
- **Test against real discs as soon as you can**: synthetic images only prove the code agrees with itself (see the
  lesson at the end of [docs/disc-formats.md](docs/disc-formats.md)).

## Known gaps / ideas
ADFS D/E; Watford DDFS (double density); compacting a fragmented ADFS/DFS disc; Cut (a move
off a disc) is deliberately not offered.

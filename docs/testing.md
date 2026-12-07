# Testing - Acorn Disk Wrangler

Each test is its own qmake project in `tests/`, built against the sources in `src/` and the shared code in the `core/` submodule
(`git submodule update --init` if it is empty):

    mkdir b && cd b && qmake ../tests/X.pro && make

Run GUI tests with `QT_QPA_PLATFORM=offscreen`. Tests modify the images they are given, so always pass **copies**.

To build and run them all, with the right data and the independent checks:

    tests/run_all.sh <build dir> <real images dir> [<real tapes dir>]

The real images folder holds the owner's `scsi0.dat`, `M512_1.ADL` and `M512_3.IMG` (not in the repo). It builds with
the `qmake` on PATH (for Qt 6 on a system where `qmake` is Qt 5, put `qmake6` first on PATH as `qmake`), runs every
test below in turn, prints a `pass` or `FAIL` line for each and ends `ALL PASSED` or `FAILED: <list>`; the logs, the
screenshots (`<build dir>/shots`) and the made test data stay in the build dir. It matches CP/M Disk Wrangler's
`tests/run_all.sh`; add a new test there as well as here.
The format facts the tests check are in [disc-formats.md](disc-formats.md).

## The tests
| Test | Args | Needs |
|---|---|---|
| `viewtest` | none | nothing |
| `settingstest` (`core/tests/settingstest.pro`) | none | nothing (offscreen): where settings live on Linux - an installed program has no portable mode; an AppImage keeps `acorndiskwrangler.ini`-style files beside the `.AppImage` file. In DiskWranglerCore, shared with CP/M Disk Wrangler |
| `devicetest` (`core/tests/devicetest.pro`) | none | nothing: DiskWranglerCore's device layer - raw files read as needed and staged in blocks, the physical view, ImageDisk / DSK Save As and the stored view, `Linear` with side orders and slices, and the checked save (temporary copy, read-back, verify veto, `.bak` as a hard link, padding, permissions). Shared with CP/M Disk Wrangler |
| `containertest` | `<workdir> <raw image> <kind> ...` (kind `adfs`, `ssd`, `dsd`, `hybrid`, `dos800`, `pc`; interleaved images) | Acorn discs in ImageDisk, extended and standard DSK, and TeleDisk files: each raw image is copied into each; detection, every file, the main window's panes and Tools > Side order, read-only TeleDisk, and the same change made to the raw image and to each copy must give the same disc (byte for byte on ADFS and DFS). `run_all.sh` gives it the ADFS L and M, blank DSD and SSD, PC 720K and 1.44M, the hybrid and 800K test images and the real Master 512 discs; offscreen |
| `saveastest` | `<workdir> <acorndw> <DOS Plus 640K disc> [<folder of .td0 files>]` | File > Save As (deliberate change 8): every New-disc preset (double-sided ones in both side orders), with a change staged, saved as raw, ImageDisk, standard and extended DSK must give the bytes `acorndw convert` gives for the same change; the window then shows the copy, the original is untouched and the copy detects as the same kind of disc; an ImageDisk copy saved as each other kind; TeleDisk files offered only the writable kinds; a hard disc keeps the old dialog; another kind over the image's own file is refused. Needs the `acorndw` binary and a 640K disc for DOSBOOT (`run_all.sh` gives `M512_1.ADL` and the TeleDisk files `containertest` wrote); offscreen |
| `volumetest`, `moduletest` (`core/tests/`) | none | nothing: DiskWranglerCore's filesystem layer (`Volume`, `Disc` transactions and the checked save, detection by tiers) and its DFS and FAT modules (adapters, probes, `.inf` lines, addresses, the directory-letter mapping). Shared with CP/M Disk Wrangler |
| `agreetest` | image paths | detection by tiers (`src/diskformat.cpp`) against the detection before it (`tests/legacydetect.cpp`), field by field, with the side order detected and forced both ways; also that none of the images makes the program ask, and that an Acorn Z80 CP/M and a Torch CP/N disc (made by the test) go to CP/M Disk Wrangler. `run_all.sh` gives it every test image, the real discs, and the Watford, side-order and container tests' output |
| `voltest` | `<workdir> <ADFS L> <hybrid> <DSD> <PC 720K> <Acorn 800K> <hard disc>` | every kind of disc through the core's `Volume` and `Disc` (`src/adfsvolume.h`): mounts, listing against `Adfs::Image`, a failed transaction leaving the disc as it was, DFS letters placed on ADFS, the checked save and reading back; and (step 6b) `Adfs::Image::reload()` giving back exactly the free space map every kind of change leaves in memory, and the transaction alone undoing a replace that doesn't fit and a write that fails on an unreadable ImageDisk track. Copies the images into the work dir (delete the hard disc copy) |
| `mkimg` | `<outdir>` | writes blank ADFS S/M/L, a truncated L, a fake ADFS D/E, a junk file |
| `detecttest` | image paths | prints the detected kind, side order and whether the order could be told, for each (eyeball it) |
| `floptest` | `plainl <blank ADFS L>` (must not detect as hybrid) / `bpb <img>` / `table <img> <idx 0-3>` / `acorn800 <out>` / `hybrid640 <out>` / `real800 <copy of a real 800K disc>` / `real640 <copy of a real hybrid disc> [<dir of files from extract_hd_dos.py>]` | PC images via `mkfs.fat -C x.img 360\|720\|1200\|1440`; the Acorn modes create their own |
| `dfstest` | `<img> ssd\|dsd <sectors-per-side>` | DFS images (see below) |
| `watfordtest` | `<outdir>` [`<copy of a real Watford 62-file .dsd>`] | new 62-file discs of every size filled to 62 (the 63rd refused), fewer than 32 files, where a new file goes and which entry moves when a catalogue is full (Watford's DFS 1.44 save routine), only a changed catalogue's cycle number counting on, the guard entry, an ordinary disc whose first file starts with &AA. With the real disc: a save with no changes is byte-identical, renames change only the cycle bytes, an add keeps every other file, and drive 2's first-catalogue size is set as Watford's DFS would. Then run `tests/acorncheck.py` on its output |
| `atom_real.sh` | `<acorndw> <ATOM dir> <work dir>` | **the owner's real Atom data** (`testdata/ATOM`: `System BASIC.ssd`, an 80-track disc from an Acorn System, and the AtomInPC files `FORM40`, `FORMAT`, `INFALL`; series `atom`). Reads the disc as Atom DOS and gets every file, puts the AtomInPC files on a copy with `--atominpc`, and checks both with its own reader of the Atom's catalogue (data, load, exec, the space directory, first-fit placement, descending order, sector 1 bytes 4 and 6 kept). Ends `ALL OK`; `run_all.sh` runs it and stops if the data is missing |
| `selftest` | `<hard-disc img> [<copy with a disc name in its map>]` | **the owner's real `scsi0.dat`**; make the 2nd arg with `make_testdata.py mapname <copy>` |
| `dostest` | `<hard-disc img>` | **the real `scsi0.dat`** (has `$.DOS.DRIVE_C`) |
| `screenshot` | `<outdir> <dsd> [<image> ...]` | saves `dfs.png` (the DSD with host files dropped), `dialog_<slot>.png` for each dialog the DSD's window opens (newImageDialog, editProperties, viewSelected, bootOptionDialog, checkImage, about, clearUnused; exits 1 if one opens none), and each tab of every further image as `<image>_<tab>.png` and `<image>_<tab>_narrow.png`; the disc map window as `map_dfs.png` and `<image>_map.png`; renders PNGs of each pane for eyeballing (see GUI layout conventions in AGENTS.md); host files from `make_testdata.py host` |
| `guitest` | `<hard-disc img>` | **the real `scsi0.dat`**; run with `QT_QPA_PLATFORM=offscreen` |
| `guitest2` | `<dir>` [`<copy of a real 640K hybrid>`] containing `a.dsd b.adl c.img d.dat e.ssd f.hybrid g.a800 h.uef` | copies of a blank DSD, ADFS L, PC 720K, **the real hard disc**, a truncated SSD, the hybrid and Acorn800 images; host files in `/tmp/drop/proj` (`make_testdata.py host`); offscreen. Also checks the menu and button order, the title and status bar, and Copy / Paste with the real keys (`QTest`, so the `.pro` has `QT += testlib`). The disc map (series map-acorn): every disc's map in its own tracks, the hard disc's DOS Plus partition shown as DOS's, the selection both ways, the sector's details and bytes, Clear unused space from the map's button (every free sector E5 after), the hybrid's ADFS side skipped, no map for a tape |
| `sidetest` | `<outdir>` [`<copy of a real 640K hybrid>` [`<copy of a real 800K disc>` [`<copies of real ADFS L discs, named t2_il_<name>.adl in <outdir>>` ...]]] | nothing else (a made-up DOSBOOT is used without the real hybrid; with it, new 640K discs are compared with it): makes every format with `NewDisc` in both side orders, fills, detects, converts both ways, reads in the wrong order, drives MainWindow (offscreen). The real discs are converted and back (must stay byte-identical). Then run `tests/sidecheck.py <outdir>`: an independent reader (own de-interleave, own ADFS/DFS parser, `fsck.fat` + `mtools` for FAT, with the Acorn formats wrapped in a BPB) |
| `dragtest` | `<outdir>` | nothing else: makes its own discs. Drives the drag data as Explorer / another instance / another tool would: lazy writing, names, .inf, dates, JSON, direct copy in-process, JSON path cross-process with attributes kept (ADFS, DFS, DOS), DFS directory letters -> ADFS subdirectories (drop on a directory row, reuse, a letter ADFS can't have -> `X_NAME` with a warning, JSON path; via the host with `.inf`, a lower-case letter keeping its case, the flatten setting), single-letter ADFS directories -> DFS letters (Yes/No/Yes to all via JSON/Cancel), disc images dropped (empty window, floppy, hard disc Open/Copy/Cancel/two images), self-drop refused, a foreign (cpm) list, unsafe lists refused, read-only image, stale cleanup. Then run `tests/retrofilescheck.py <outdir>/drag-*` (independent check against the spec) |
| `xdragtest` | `<outdir>`, run as `xvfb-run -a -s "-screen 0 1280x800x24" xdragtest <outdir>` | Linux/X11 only, needs Xvfb, xdotool and libxcb (built with `-lxcb`). Since 6c-2 also two drops on a target written on xcb (`core/tests/xdndtarget.h`) that asks as GTK 4 (Nautilus) and GNOME's XWayland bridge do - TARGETS, a portal format nobody offers, then text/uri-list, taking only an answer for the target asked - and on one that never asks: the files, the refusal and "Dragged out" / "Nothing was dragged out" are checked. Real drags with the real pointer to a stand-in Explorer in another process: dropped (files arrive, message), passed over and let go back in the window (no message), refused (message not reliable on X11 - printed only) |
| `cfstest` | [`<folder of real UEF tapes>`] (`--dump FILE`, `--write-samples DIR`, `--moved FILE`) | the cassette filing system (`src/cfs.*`, `src/cfsvolume.*`): hand-made tapes for every rule of disc-formats.md "Tapes" (the MOS's own saves, a protected and an empty file, the same name twice and in another case, bad header and data CRCs, a missing block, a file starting at block 1, a short block, a file with no last block, a block cut short by the end of the tape or by silence, 300 baud, `&0104` 8N1 and 8E1 and the extra wave, `&0102` bits, a block split across chunks with carrier between, the Atom's `&0105`, names of 11 bytes, control and Latin-1 characters, a tape of nothing readable); the volume (unique names, labels, `#n`, attributes, retro-files); detection (UEF certain or likely, an empty one certain, TZX named and refused); the document (one tape mount, writable, Save As, never converted into a disc). Writing (cfs-2): blocks and files as `*SAVE` makes them (this test's own CRC; the block counts and flags of 0, 256, 513 and protected files; the chunks and carrier lengths of a save), New image's tape, files added, renamed (one chunk changes), given attributes, replaced with another number of blocks, removed and moved through the document's transactions, a failed change leaving nothing, the save read back with its `.bak`, Save As uncompressed; damaged files and unrecognised data refused, a tape of no BBC files read-only; unrecognised data copied to another tape staying data (its bytes, and 300 baud and 1210 Hz kept), never in place of anything, and chunks that don't unpack arriving as a file; every damaged file copied to another tape reading the same, problem for problem; the base frequency and baud rate kept through a remove, a move and an add; a file that opened the tape with no carrier given the leader when moved; a name already on the tape (another file added under its own name, an identical one a clash, the window's `Add` and `--replace`'s `Replace`). Then every real tape opened and every file read. `--write-samples` adds the tapes it wrote (`written.uef`, `moved.uef`) for `cfs_check.py`; `--moved` writes the moved tape for the jsbeeb check. `run_all.sh` gives it the real tapes, then runs `cfs_check.py` |
| `cfs_check.py` | `<cfstest> <tapes or folders> ...` (`--dump FILE`, `--get FILE N OUT`) | an independent reader of the cassette filing system, from MOS 1.20's rules and the UEF specification (its own UEF parsing, Python's gzip; no code shared with the program or the core): every tape dumped by both, row for row (files with name, addresses, length, blocks, flag, chunks, a hash of the data, the problems; unrecognised data). Must end `N of N tapes read the same by both readers` (19 since cfs-2: 8 hand-made or written by this program, 11 real). Checked to catch mistakes: with its CRC polynomial changed (&1023), lone bytes counted as data, or the next block number off by one, 1, 5 and 3 of the 17 tapes agree |
| `acorncheck.py` | images ... [`--sequential` images ...] | independent ADFS/DFS checker, see "Verify independently" below |
| `acorncheck.py --map` | `<image> <map.json>` [`--sequential`] | an ADFS disc's map (`acorndw map --json`) against acorncheck's own reading: the map, every directory and file by its path, free runs (blank or holding data by its own look at the bytes), lost sectors, each cell placed in the file by its cylinder and side; the DOS Plus partition in `$.DOS.DRIVE_C` must be shown as DOS's, not as the file. Golden case 70 runs it before and after `wipe`; on the real hard disc it agrees on all 1,976,432 ADFS sectors |
| `boottest` | `<outdir>` [`<copy of a hard disc image>`] | ADFS S/M/L and the hard disc: options 0-3 set, saved, re-read, only byte &FD (+ checksums) changed; DFS sides independent; refusals; MainWindow per pane; a 640K disc with an earlier version's sector-1 check byte (00) is corrected. `tests/acorncheck.py` re-checks the checksums independently |

`selftest`, `dostest`, `guitest` and `guitest2` assert details of the owner's image (12 root
entries, 69 DOS root entries, `BeebSCSI`, `!Config`, ...). That image is **not** in the repo; if
you don't have it, those tests cannot run - say so rather than loosening them. It is 512 MB: delete the copies
afterwards (the sandbox disk filled up once).

## The console program (`acorndw`)
| Test | What it checks |
|---|---|
| `clitest` (`core/tests/clitest.pro`) | DiskWranglerCore's command-line layer on a small FAT backend: usage errors, the JSON envelope, exit codes, `script`, `--dry-run`, saving |
| `convtest` (`tests/convtest.pro`) | `acorndw convert` to and from every container (raw, ImageDisk, DSK, extended DSK; TeleDisk in only), every floppy preset, side order, and the two real discs when given; the raw file must come back byte for byte |
| `tests/cli/run_cli.sh [--update] <acorndw> <work dir> [<real data dir>]` | the golden-image cases in `tests/cli/cases/<NN-name>/`: `setup` makes the image, `cmds` is one `$TOOL ...` per line, `host/` holds the files to put. Standard output (`N.json`), exit code (`N.exit`), a hash of the images afterwards and of the files written to the host are compared with `expected/`. Run with `SOURCE_DATE_EPOCH` fixed and `TZ=UTC`, so the output is repeatable. Exit 10 (the save fails) runs as `nobody` because root ignores `chmod`. A case marked `# needs-real` runs only when the real data folder is given; `# needs-env NAME` only when `$NAME` is set (`run_all.sh` sets `TD0_DIR` to the folder `containertest` filled). `--update` rewrites `expected/`: **review the diff by hand** before committing it. `tests/cli/cases` is made by a generator that is not in the repo; add a case by copying a folder and its `expected/` |
| `core/ci/check-manpage.sh <acorndw> man/acorndw.1` | `acorndw`'s manual page against the program (core v1.5.0; in `run_all.sh` and the Linux workflow): groff formats it with no warnings and `lexgrog` reads its NAME, every command `--help` lists has a `.SS` of its own, every option (global, and each command's from `COMMAND --help`) is in it, and it names no option `acorndw` doesn't take |
| `ldd acorndw` | must show neither QtGui nor QtWidgets (`run_all.sh` checks) |

## Test data
`tests/make_testdata.py all <dir>` makes the synthetic images (stdlib only; see its docstring): blank, truncated and
sequential-side DFS images, the PC floppies (via `mkfs.fat`, with a few files on them), the host files `guitest2`
drops (in `/tmp/drop/proj`), and `mapname <copy>` makes the map-name variant for `selftest`. ADFS floppies come from
`tests/mkimg <dir>`, the Acorn 800K / hybrid images from `floptest acorn800|hybrid640 <out>`.

For `guitest2`'s folder: `a.dsd` = `blank40.dsd` (it checks for 204,800 bytes), `b.adl` = `adfs_l.adl`, `c.img` =
an **empty** 720K floppy (`mkfs.fat -C c.img 720`: the test makes a `SUB` directory, which `make_testdata.py`'s
`pc720.img` already has), `d.dat` = a copy of the real hard disc, `e.ssd` = `trunc40.ssd`, `f.hybrid` = the
`hybrid640` output, `g.a800` = the `acorn800` output and `h.uef` = `make_testdata.py tape`'s `t.uef` (a tape window:
its rows, drags onto `b.adl` and `e.ssd`, Copy and Paste; then a host file dropped on it and a DFS file dragged to
it, added at the end, a name already there asked about, rows dragged within it, Rename, Properties, Delete of two
files of one name, Save and the file read back).

`tests/make_testdata.py tape <dir>` writes `t.uef`, a BBC tape as MOS 1.20 saves it (GAME, a protected LOADER, GAME
again, an empty file; uncompressed so its bytes don't depend on zlib), for `guitest2` and the golden cases 65-66
(case 68 makes its own tapes with `acorndw new`, gzip, so it compares listings, never the tape's bytes). The
real tapes are `testdata/UEF` (11 UEFs from The Stairway to Hell): `run_all.sh`'s third argument, by default the
folder `UEF` beside the real images.

## Verify independently, not just with our own code
For FAT use `fsck.fat -n` and `mtools` (`MTOOLSRC=/dev/null mdir -i img ::`); for ADFS and DFS run `tests/acorncheck.py` on real discs (b-em's `discs/`,
the owner's) and on everything the tests wrote. It is written only from Acorn's ADFS ROM (map checksum routine,
floppy sector numbering), b-em's image layouts and the RISC OS Open old-map description - not from this program -
and walks every directory and checks BBC BASIC programs read intact, so a wrong side order fails on any disc with
data beyond the first track. Our own reader agreeing with our own writer proves little: the map checksum started
at 0 instead of Acorn's &FF through all the earlier testing, which only matters for an all-zero sector 1 (new 640K DOS Plus
discs made from a DOSBOOT file got 00 where ADFS expects FF), and only acorncheck found it.
At the owner's request, Disc Image Manager is not used as a source or reference.

`boottest` leaves `boot_hyb_old.adl` with a deliberately wrong map check byte (&12), so acorncheck reports that one
file as failed; every other file it writes must pass.

## The real MOS (series cfs-2)
`design/test-scripts/jsbeeb/cfs-jsbeeb.mjs ACORNDW CFSTEST WORKDIR` (in the plan's folder, not this repo: it needs
jsbeeb, GPL, and its BBC ROMs, which aren't ours to ship) checks tapes against MOS 1.20 in jsbeeb's headless BBC B:
a tape `acorndw` made with every kind of change loads (`*CAT`, `CHAIN ""`, `*RUN` of a protected file, "Locked" for
its `*LOAD`); what the MOS `*SAVE`s, caught as it is sent to the cassette, reads back byte for byte; a tape whose files
were moved loads in its new order. About 10 minutes; not part of `run_all.sh`. Run it when the cassette filing
system's reading or writing changes.

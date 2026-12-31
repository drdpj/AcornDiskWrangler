[![Latest release](https://img.shields.io/github/v/release/drdpj/AcornDiskWrangler?label=release)](https://github.com/drdpj/AcornDiskWrangler/releases/latest)

# Acorn Disk Wrangler

View and edit disc images from Acorn's machines: the BBC Micro, Master and Master 512, the Acorn Atom, and the
Archimedes and Risc PC's floppies. It opens ADFS hard discs and floppies, DFS floppies, Acorn Atom DOS floppies, RISC
OS's ADFS D, E and F floppies, Acorn DOS Plus discs, PC floppies and the DOS Plus partition inside an ADFS hard disc. It
also opens cassette tapes, and reads zip files and RISC OS's Spark and ArcFS archives.

You can add, extract, rename and delete files, set attributes and boot options, read BASIC programs and text, and make
new blank discs. Files drag between discs, to and from your desktop, and to and from
[CP/M Disk Wrangler](https://github.com/drdpj/CPMDiskWrangler) and other tools that speak
[retro-files](https://github.com/drdpj/DiskWranglerCore/blob/main/docs/retro-files-format.md).

## Download
Get the latest build from the [Releases page](https://github.com/drdpj/AcornDiskWrangler/releases/latest).
None of the builds are signed, so your system may warn you the first time you run it.

* **Windows** (10 or later, 64-bit): run the `...-setup.exe` installer (it installs into Program Files; without
  administrator rights, choose to install it just for you), or unzip the `.zip` anywhere and run
  `acorndiskwrangler.exe`. If Windows warns you, choose **More info**, then **Run anyway**.
* **macOS** (12 or later, Intel or Apple Silicon): open the `.dmg` and drag the app to Applications. The first time,
  right-click it and choose **Open**.
* **Linux** (x86_64):
  * **Ubuntu 22.04+ or Debian 12+:** `sudo apt install ./acorndiskwrangler-<version>-linux-amd64.deb` (the `./`
    matters). It uses the system's Qt and adds the program to the applications menu. Remove it with
    `sudo apt remove acorndiskwrangler`.
  * **Any other distribution:** make the `.AppImage` executable (`chmod +x`) and run it. It doesn't add itself to
    the applications menu, so docks show a generic icon unless a tool such as Gear Lever or AppImageLauncher
    integrates it.

Help > About shows the version; Help > Licences shows the licences of the program and everything shipped with it.

## What it opens
What a file is, is worked out from its contents, then its name and size.

### Discs
| Disc | Files | Notes |
|---|---|---|
| ADFS hard disc (old map) | BeebSCSI `scsi0.dat` and similar | Extract a zipped image from its zip first. A DOS Plus partition (`$.DOS.DRIVE_C`) opens in a second tab. |
| ADFS S / M / L floppy (160K, 320K, 640K) | `.ads` `.adm` `.adl` | |
| DFS, single- or double-sided, 40 or 80 track | `.ssd` `.dsd` | The two sides of a `.dsd` are separate discs, shown in one tree as **Drive 0** and **Drive 2**. |
| Acorn Atom DOS, single- or double-sided, 40 or 80 track | `.ssd` `.dsd` | Read as the Atom's DOS keeps it: files in its default directory (a space) are listed by name alone, others as `Q.NAME`, 16-bit load and exec addresses, no boot option. A disc with such a file is recognised by itself; a blank one looks like a blank DFS disc, so use Tools > *Read as Acorn Atom DOS* (new Atom discs open that way). |
| Archimedes / Risc PC floppy: ADFS D and E (800K), F (1.6M) | `.adf` | RISC OS's discs, read and changed as RISC OS 3.11 changes them: file types and date stamps, load and exec addresses, the access letters L W R and the public w r, the disc name and boot option. Discs written here pass RISC OS's own `*CheckMap` and `*Verify` (checked in Arculator and RPCEmu). |
| Acorn DOS Plus 800K | `.img` | |
| Acorn 640K ADFS/DOS Plus hybrid (Master 512 boot disc) | `.adl` | The ADFS side is read-only; the DOS side can be edited. |
| PC floppy 360K, 720K, 1.2M, 1.44M | `.img` and others | FAT12. |

Any floppy above can also be in an **ImageDisk** (`.imd`), **DSK** or extended DSK (`.dsk`) or **TeleDisk**
(`.td0`) file instead of a plain sector dump: it opens the same way and saves back in the same kind of file
(TeleDisk files can only be read).

If an ImageDisk file from another program isn't recognised, try
[`fix_imd_header.py`](https://github.com/drdpj/DiskWranglerCore/blob/main/tools/fix_imd_header.py), a small Python
script in DiskWranglerCore. It repairs the two faults seen so far: a first line that doesn't start `IMD`, and empty
junk tracks at the end of the file.

**File > Save As** writes any floppy as an ImageDisk, DSK, extended DSK or raw sector copy, whatever kind it was
opened as (a TeleDisk file included); the file type chosen in the dialog decides the kind, not the name you type.
A hard disc is saved as a same-kind copy.

**File > New disc image** makes a blank disc of any of these types except a hard disc (ADFS D, E and F as RISC OS
3.11's `*Format` makes them), or an empty tape. A new DOS Plus 640K disc needs Acorn's DOSBOOT boot code, which isn't
included: point it at an existing Master 512 disc image or a DOSBOOT file.

### Cassette tapes
A BBC Micro or Electron tape image (`.uef`, compressed or not) opens in a window with one tab, **Tape**: its files in the
order they are on the tape (two files may share a name; both show it), with their load and exec addresses, length, number
of blocks, **P** for a protected file and any problem (a bad CRC, a missing block).

* **Copying off a tape** works as from a disc: drag the files onto a disc window or out to the computer, or Copy, Paste
  and Extract them. Load and exec go with them; a disc copy drops the protected flag; a second `GAME` arrives on the
  computer as `GAME (2)`, its `.inf` saying `GAME`. Onto a disc, a name already there is a clash as always.
* **Adding to a tape:** files dropped on it (from the computer, a disc or another tape), Add files and Paste go on its
  end, saved as the BBC Micro saves them (the MOS's leader, its gaps between blocks, 256-byte blocks), even when a file of
  that name is there already (a tape can hold many). Only a file identical to one there (the same name, addresses and
  contents) is asked about: add another copy, or skip it.
* **Changing a tape:** drag rows up and down to change the order (`CHAIN ""` loads the next file on the tape). Rename,
  Properties (load, exec, protected) and Delete work as on a disc, changing only that file on the tape. Save writes the
  tape back as it came (compressed or not); Save As offers both.
* **Unrecognised data**, listed as that, is what a game's own loader wrote in its own format. It and damaged files are kept as
  they are. Dragged to another tape, they go on its end exactly as they were, errors and all; dragged anywhere else they
  become files of their bytes, to look at.

A ZX Spectrum or Amstrad CPC tape (TZX, CDT, TAP) is named, not opened.

### Zip files and archives
Zip files, and the archives RISC OS's own archivers made (!Spark and SparkFS; ArcFS), open in a window with one tab, named
**Zip**, **Spark** or **ArcFS**. It shows their folders and files with the load and exec addresses, attributes and file
types they had, so that dragged (or copied and pasted) onto a disc they are what they were. A name longer than the disc
allows is cut.

They can only be read: nothing in one is changed. Drop one on the menu bar or the button bar to open it; dropped on the
files of an open disc, the zip or archive itself is added to the disc as a file. One inside another is a file too, to
copy out.

* **Zip files** (`.zip`): the addresses are read from the information RISC OS's own zip programs keep with each file, from
  `.inf` files in the zip (`GAME.inf` beside `GAME`; they aren't listed), or from RISC OS HostFS names (`Prog,ffb`).
  Files with none of these are plain files. A RISC OS name with a `/` in it, stored in the zip with a `.`, is shown with
  its `/` again.
* **Spark and ArcFS archives** are recognised whatever they are called; both kinds are often `.arc`.
* **Passwords:** if some files in a Spark or ArcFS archive don't unpack, you are asked for a password. An archive doesn't
  say that it has one, so a damaged one asks too. **Cancel** opens it without, with those files marked.

## Using it
* **One disc per window.** File > Open uses a new window if this one already has a disc. Dropping a disc image on
  a window opens it too; on a hard disc you're asked whether to open it or copy it on as a file. Anything dropped on
  the menu bar or the button bar is opened, in a new window if this one already has a disc. (A zip or an archive
  dropped on a disc's files is added to the disc; see [Zip files and archives](#zip-files-and-archives).)
* **Copy files** by dragging them between windows, between the tabs of one window, or between the two sides of a
  DFS disc (drop them on the other drive's row), or with Copy and Paste (Ctrl+C / Ctrl+V, Cmd+C / Cmd+V on a Mac).
  Names, load/exec addresses and attributes are converted to suit the destination: a DFS file `P.GAME` dropped into
  `$` on an ADFS disc becomes `$.P.GAME` (the letter keeps its case), and an ADFS directory with a one-letter name
  can become a DFS directory letter. With Tools > *DFS directories become ADFS directories* off, DFS files are
  flattened instead (`P.GAME` becomes `$.GAME`). DFS files extracted to the host and added back to ADFS land the
  same way, as their `.inf` keeps the letter.
* **Add files** by dropping files or folders from your file manager onto the tree (onto a directory row to put
  them there), or by pasting files copied there. On ADFS and DFS discs `.inf` sidecar files are read, so load/exec
  addresses and attributes come through (Tools > *Read .inf sidecar files when adding*, on by default). Acorn Atom
  `.atm` files are read by their header (name, load and exec); AtomInPC files (a 16-byte header) are read by theirs
  when they go onto an Atom disc and Tools > *Read AtomInPC headers when adding to an Atom disc* is on. A file
  with no `.inf` whose name ends as RPCEmu's and Arculator's HostFS writes it (`Name,ffb`,
  `Name,00001900-00008023`) gets its type and date, or its addresses, from the name, which loses the suffix (see
  [Files for RPCEmu and Arculator](#files-for-rpcemu-and-arculator)). The window and `acorndw put` read host files the
  same way, so a file or folder added in one is read just as in the other; a file that can't be read or is too large is
  reported and the rest are still added.
* **Discs that belong to CP/M Disk Wrangler.** If you open a disc the other program owns and it can't be found,
  the message has a **Locate...** button: pick the program once and it is remembered for next time.
* **Extract files** by dragging them out, by copying and pasting them into another program, or with Extract
  (Ctrl+E), which asks before it overwrites a file. A tool that supports retro-files receives their addresses and
  attributes too. `.inf` sidecars are written if Tools > *Write .inf sidecar files when extracting* is on; with
  Tools > *Write RISC OS HostFS names when extracting* on instead, the files are named as HostFS names them, with no
  `.inf`.
* **View** (double-click or F3) shows text, hex, or a listing of a BBC BASIC program; the text can be copied or
  saved.
* **Rename** (F2) files, directories and the disc itself. **Properties** (Alt+Enter) sets access attributes and
  load/exec addresses, for one file or many; on a DFS disc, giving several files a directory letter moves them all
  into that directory. On an Archimedes disc it also sets the public w and r, and a typed file's file type and date
  stamp instead of its addresses. **New directory** (F7) works on ADFS (8-bit and Archimedes) and DOS discs.
* **Boot option** (Edit menu): what SHIFT+BREAK does - nothing, `*LOAD`, `*RUN` or `*EXEC !BOOT` - for ADFS discs
  and each side of a DFS disc; on an Archimedes disc, RISC OS's `*Opt 4` (`!Boot` loaded, run or `*Exec`ed).
* **Disc map** (Tools menu): what every sector of the disc holds, a row per track and a square per sector - the
  free space map, directories, files, free space (blank, or still holding old data), sectors marked used that no
  file owns, and the deleted files a DOS partition still has. Files selected in the window are picked out on the
  map; click a square to select its file and see that sector's details and bytes beside the map (the arrow keys move
  on). A hard disc is drawn as a strip, each square a run of sectors, with a list of its runs under it (one row per
  stretch of one kind and file). The DOS Plus partition on a hard disc is shown as DOS sees it. Tapes have no map.
* **Clear unused space** (Tools menu, or the map's button): fills every free sector with one byte (E5 unless you
  say otherwise) and erases what deleted files left in the directories, so nothing of them is left on the disc.
  Files are never touched, nor the ADFS side of the 640K hybrid disc; the change is made when you save.
* **Show deleted files** (View menu) lists the deleted files on a DOS (FAT) disc or partition greyed among the others,
  and **Undelete** (Edit menu, the context menu, or the map's button on a deleted file's sector) puts one back while
  every cluster it needs is still free: DOS lost the name's first letter, so you give it. A file any of whose space
  has been used again is refused, naming the clusters; nothing is half-restored. Like every change, it is made when
  you save, and Revert undoes it. ADFS, DFS and tapes keep nothing to undelete a file from. To look at a deleted file
  first, choose it by itself and use **Extract**: it is copied out, and the disc isn't changed.
* **Side order** (Tools menu): a double-sided image stores its sides in one of two orders. The order is detected
  when the image opens; if files look scrambled, *Read as* the other order. *Convert* rewrites the image in the
  other order, for emulators that expect it.
* **Save** (Ctrl+S). Nothing is written until you save, and the whole disc is checked first: if anything doesn't
  add up, or another program changed the file meanwhile, it won't save. A disc that fails the check when opened is
  read-only. Saving writes a complete new copy of the image beside it, checks that copy, and only then puts it in
  the old file's place, so the original is never left half-written; this needs free space for a second copy, a
  large hard disc image takes a second or two longer, and on Windows the save is refused while another program
  (an emulator) has the image open. A `.bak` copy of the previous file is kept unless you turn that off (Tools).

### Settings, and carrying the program with you
Settings (the Tools options and the last folders used) live in the usual place for your system: the registry on
Windows (`HKEY_CURRENT_USER\Software\acorndiskwrangler\acorndiskwrangler`),
`~/Library/Preferences/com.acorndiskwrangler.acorndiskwrangler.plist` on macOS and
`~/.config/acorndiskwrangler/acorndiskwrangler.conf` on Linux.

To keep them with the program instead - on a USB stick, say - choose **File > Create local config file**. It writes
`acorndiskwrangler.ini` beside the program (beside the `.exe`, the `.app` or the `.AppImage`) with a copy of the
current settings, and uses it from then on; an empty file of that name does the same. Delete it to go back to the
system's settings. Help > About says which is in use. Copies installed by the Windows installer or the `.deb` always
use the system's settings, so they don't offer this.

## Drag and drop between disc tools
An ordinary drag between programs carries only a file's name and contents, but a file on a retro disc has more that
matters: an Acorn file's load and execution addresses (without them a program may not run), its access bits and DFS
directory letter, DOS attributes, a CP/M user number, a FLEX file's protection, a UniFLEX file's owner and access.
The Disk Wranglers implement
**[retro-files](https://github.com/drdpj/DiskWranglerCore/blob/main/docs/retro-files-format.md)**
(`application/x-retro-files+json`), an open format that carries these too:

* **Nothing is lost between disc tools.** Drag a file between Acorn Disk Wrangler, CP/M Disk Wrangler and FLEX Disk
  Wrangler, between two copies of one, or to any other tool that adopts the format, and its attributes go with it.
  The receiving program converts what the destination can hold (an Acorn file's lock becomes CP/M's read-only flag,
  for example) instead of guessing from a bare file.
* **Nothing else breaks.** The same drag carries ordinary files, so dropping on your desktop, a file manager or any
  other program works as usual.
* **Any tool can join in.** It is a small, versioned JSON document with attributes grouped by filesystem (`acorn`,
  `fat`, `cpm`, `flex`, `uniflex`, and `uef` for a tape's data as it is): a tool for another kind of disc adds its own
  group and reads the ones it understands. The
  [specification](https://github.com/drdpj/DiskWranglerCore/blob/main/docs/retro-files-format.md) explains the format and why it exists.

## Command line
`acorndw` is the console version of this program: the same detection, the same checks and the same checked save,
with no window, so it works in scripts. It has the form

    acorndw [GLOBAL OPTIONS] COMMAND [OPTIONS] ARGS...

Global options can come before or after the command. An image and a path are always separate arguments (`games.ssd`,
then `$.ELITE`), never `games.ssd:$.ELITE`.

On an Acorn Atom disc the default directory is a space, not `$`: `ELITE` (or `' .ELITE'`) is a file in it, `'$.ELITE'` one
with a real `$` qualifier, `Q.ELITE` one with qualifier Q. Commands that only read take `$.ELITE` for `ELITE` when there is
no real `$` file of that name, and say so; commands that change the disc don't.

**Where it's installed**
* **Windows:** `acorndw.exe` sits beside `acorndiskwrangler.exe`, in the zip or in the installer's folder. Run it from
  there, or add that folder to your PATH.
* **macOS:** inside the app, at `Contents/MacOS/acorndw`. To run it from Terminal, make a link:
  `sudo ln -s "/Applications/Acorn Disk Wrangler.app/Contents/MacOS/acorndw" /usr/local/bin/acorndw`
* **Linux, `.deb`:** `/usr/bin/acorndw`, installed with the program, with its manual page: `man acorndw`.
* **Linux, AppImage:** the AppImage runs the console program when it is started under the name `acorndw`, so make a
  link to it: `ln -s acorndiskwrangler-<version>-linux-x86_64.AppImage acorndw`, then run `./acorndw`.

**Examples.** Run in order in a folder that holds two host files, `HELLO` and `ELITE`:

    acorndw new games.ssd --format=dfs-ss80              # a blank single-sided 80-track DFS disc (adfs-e: RISC OS)
    acorndw put games.ssd HELLO ELITE '$'                # add both files to the root directory, $
    acorndw ls games.ssd                                 # list the disc
    acorndw get games.ssd ELITE out/                     # extract ELITE and ELITE.inf into out/
    acorndw check games.ssd                              # check every filesystem; exit 4 if one fails
    acorndw convert games.ssd games.imd --container=imd  # write the same disc as an ImageDisk file

A tape is read the same way: `acorndw ls game.uef` lists its files in tape order, `acorndw get game.uef '#3' out/`
extracts the third file on the tape (a second file called `GAME` is also `'GAME (2)'`), and
`acorndw copy game.uef games.ssd GAME` puts a tape file onto a disc. `acorndw new tape.uef --format=uef` makes an
empty tape; `put` adds files to its end, and `rm`, `mv` and `attr` change them, as on a disc. A file `put` or `copy`
onto a tape under a name already there is added too; only a file identical to one there is a clash (`--skip` skips
it); `--replace` replaces the first file of that name.

Zip files and Spark and ArcFS archives are read with `ls`, `get`, `copy`, `info` and `check`; `--password=...` gives an
archive's password:

    acorndw ls -R apps.arc                               # what is in the archive, folders and all
    acorndw copy apps.arc riscos.adf '$.!Edit'           # an application out of it onto a disc
    acorndw --password=secret get apps.arc '$.Notes' out/

`acorndw new --list` lists the formats that `--format` takes.

`acorndw map disc.adl` shows what each sector holds, a line per track (a hard disc, or `--runs`: a line per run of
sectors of one kind and file); `acorndw wipe disc.adl` clears unused space
(`--fill=00` for another byte, `--keep-deleted` to leave the directories alone).

`acorndw ls pc.img --deleted` lists a DOS (FAT) volume's deleted files and whether each can come back;
`acorndw undelete pc.img ?AME.COM --as=GAME.COM` puts one back, its first letter given.

`--dry-run` does everything, including every check, and writes nothing. Use it before a `put`, `rm` or `script` on a
disc you care about:

    acorndw --dry-run rm games.ssd '$.HELLO'

`--json` replaces the text with one JSON document on stdout (schema 1), and nothing else is written there. It has
`ok`, `exit`, `command`, `image`, `vol`, `changes`, `warnings` and `error`, plus a `result` that depends on the command.
On failure, `error` gives the code and the name of the kind of failure. Scripts should read `exit` for the outcome and
the envelope for detail. The full schema is in
[docs/cli.md](https://github.com/drdpj/DiskWranglerCore/blob/main/docs/cli.md) in DiskWranglerCore.

    acorndw --json ls games.ssd

**Exit codes**

| Code | Kind | Meaning |
| --- | --- | --- |
| 0 | ok | |
| 1 | failed | The operation failed (disc full, bad name, unreadable file) |
| 2 | usage | Wrong arguments |
| 3 | not-found | The image, a path on it, or a host file isn't there |
| 4 | check | The disc fails its check, so nothing was written |
| 5 | conflict | A name exists and neither `--replace` nor `--skip` was given |
| 6 | unsupported | The filesystem or container can't do that (a move between FAT directories; TeleDisk can't be written) |
| 7 | foreign | The disc belongs to the other Wrangler (`info` names it; the program never launches it) |
| 8 | ambiguous | Two readings are equally likely: say `--fs=ID` |
| 9 | unrecognised | Nothing recognised the disc (`--fs=ID` tries a reading anyway) |
| 10 | save | The checked save failed; the original is untouched |

`acorndw COMMAND --help` lists a command's options. The full reference, with every command and option, is the manual
page (`man acorndw`, from the `.deb`; [man/acorndw.1](man/acorndw.1) here) and
[docs/cli.md](https://github.com/drdpj/DiskWranglerCore/blob/main/docs/cli.md).

## Files for RPCEmu and Arculator
The RISC OS emulators RPCEmu and Arculator share a folder with the computer through their host file system (HostFS),
which keeps a file's type or load and exec addresses in its name, not in an `.inf` file: `Name,ffb` for a typed file
(its date is the host file's time; a Text file, type `FFF`, has no suffix at all), `Name,00001900-00008023` for one
with addresses. A `/` in a RISC OS name is a `.` on the host.

Acorn Disk Wrangler reads and writes these names itself:

* **Adding** a file with no `.inf` whose name ends that way (any case) takes its type and date, or its addresses,
  from the name, and drops the suffix: `BASIC.txt,ffb` becomes `BASIC/txt`, typed BASIC. This is always on. A file
  with no suffix is Text, as HostFS reads it, when it comes from a folder that holds HostFS-named files or is added
  together with such files; otherwise it is a plain file with no addresses, as before.
* **Extracting** (Extract, dragging out, Copy) with Tools > *Write RISC OS HostFS names when extracting* on, or
  `acorndw get --sidecars=hostfs`, writes HostFS names and no `.inf` files. An ADFS file whose load address holds a
  type and a date (1981-2100) is `Name,ttt`, dated by the host file's time; anything else, and every DFS and tape
  file, is `Name,llllllll-eeeeeeee`, its addresses exactly. A clash gets `_2` before the suffix.

For files already extracted with `.inf` files, [tools/inf2hostfs.py](tools/inf2hostfs.py) (Python 3, not part of
the program) renames them the same way, except that it takes any load address that holds a plausible date as a type:

```
python3 tools/inf2hostfs.py -o ~/rpcemu/hostfs/Games extracted-folder   # -n shows the names without writing
```

It copies, keeping folders, and says each file's type and date where the name doesn't show them;
`python3 tools/inf2hostfs.py --help` lists its options. Either way, access (locked) isn't kept, as HostFS has no place
for it, and a typed file's date is only in the host file's time, so copy such files in a way that keeps it.

## Limitations
* Archimedes floppies: RISC OS 4's E+ and F+ formats (long names, big directories), and hard discs of these
  formats, are recognised but not opened. Names are matched by RISC OS 3.11's UK rules. A disc renamed here keeps
  its disc id (RISC OS gives it a new one). Discs written here were checked by RISC OS in emulators (Arculator,
  RPCEmu), not yet on a real machine.
* ADFS (8-bit: S, M, L and hard discs): names of up to 10 characters, at most 47 entries in a directory, and each
  file needs a contiguous run of free space (an Archimedes disc takes 77 entries, and its files may be in pieces). It
  can't compact a fragmented disc (`*COMPACT` on the machine can).
* DFS: at most 31 files per side (62 on a Watford 62-file disc), names of 7 characters plus a directory letter.
  Watford's double-density DDFS isn't supported.
* Atom discs: an `.inf` file names a file in the default directory `$.NAME`, as other tools expect, and one with a real
  `$` qualifier the same way, so a real `$` file extracted and added back goes in the default directory.
* DOS: names are made upper-case 8.3. Only `$.DOS.DRIVE_C` is looked for as a hard disc's DOS partition.
* DFS images saved with their blank end trimmed off open normally and are saved full length.
* Discs with non-standard or copy-protected tracks aren't handled.
* The viewer shows the first 1 MiB of a very large file.
* Tapes: those recorded as sound (WAV, CSW) and the Acorn Atom's aren't read; the Electron's OS hasn't been checked
  against the BBC's (the Electron tapes tried read the same). Tapes written here were checked by loading them on a
  BBC Micro's MOS 1.20 in an emulator (jsbeeb), not on a real cassette recorder. `acorndw` has no command to change
  the order of a tape's files (the window does it).
* Zip files: those packed by very old zip programs (shrink, reduce, implode) or encrypted are listed but can't be read;
  ZIP64 files and zips in several parts aren't opened.
* Spark and ArcFS archives: files packed by the oldest methods of the PC's Arc are listed but can't be read. A file
  stored with a password but no checksum can't be told from a sound one. Passwords were tried on real ArcFS archives, but
  on Spark ones made for the purpose only. PackDir, CFS and Squash files aren't unpacked.
* A new DOS Plus 640K disc hasn't yet been tried on a real Master 512.

## Building from source
You need Qt 6 (or Qt 5.15) with its widgets module, and a C++17 compiler. Clone with the shared core:

    git clone --recurse-submodules https://github.com/drdpj/AcornDiskWrangler.git
    cd AcornDiskWrangler
    qmake acorndiskwrangler.pro && make -j$(nproc)  # or: cmake -S . -B build && cmake --build build -j$(nproc)
    ./acorndiskwrangler [image ...]                 # each image opens in its own window

The console program `acorndw` builds from `acorndw.pro` in a folder of its own (CMake builds it with the program).
On Linux, `make install` (or `qmake PREFIX=$HOME/.local ...`, then `make install`, for just you) adds a menu entry
so docks show the program's icon. [building.md](https://github.com/drdpj/DiskWranglerCore/blob/main/docs/building.md)
(in DiskWranglerCore, which is the `core/` submodule) covers Windows (MSYS2), macOS, Qt 5 (`-DUSE_QT5=ON` for
CMake), and how the release builds are made and carry their licences. The releases are 64-bit; for 32-bit Windows
(Windows 7 SP1 and later), see
[building-windows-32bit.md](https://github.com/drdpj/DiskWranglerCore/blob/main/docs/building-windows-32bit.md).

Working on the code? Start with [AGENTS.md](AGENTS.md): the design rules, the source map, the window and the tests.
The disc formats are described in [docs/disc-formats.md](docs/disc-formats.md).

## Licence
Copyright (C) 2026 Daniel Jameson. Licensed under the GNU General Public License v3.0 or later - see
[LICENSE](LICENSE). Uses Qt under the LGPL v3. Everything else that was used or consulted is listed in
[THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).

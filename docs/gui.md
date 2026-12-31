# The window - Acorn Disk Wrangler

How the window works: the kit it is built on, its panes, opening and saving, changes, importing, copying, dragging,
the layout rules, and the traps in testing GUI code. Moved out of [AGENTS.md](../AGENTS.md) (9 Dec 2026) so that
work which doesn't touch the window needn't read it. Read it before changing `mainwindow*`, a dialog, a pane or a
GUI test.

## GUI architecture
- **The window kit.** `MainWindow` is a `dw::ui::DiscWindow` (DiskWranglerCore, `core/diskwrangler/ui/discwindow.h`:
  read its header comment first) showing an `Adfs::OpenedDisc` (`document()`). The kit makes the panes, the standard
  actions, the rows, the selection, the title and status, and does each change in one `Disc::transact`; this program
  fills its hooks with its own dialogs, texts and rules. The tests reach the window through the kit (`document()` typed
  as `Adfs::OpenedDisc`, `pane(group)`, `openFile`, `DiscWindow::all()`; `tests/windowhelp.h` has the casts); the
  window has no forwards for them.
- **Tapes** (series cfs-1, cfs-2). A tape is the same window and document as a disc: `OpenedDisc` in its tape mode, one pane
  group "Tape" (`PaneTape`, `m_tapeTree`, `tapeActive()`), columns Name Attr (P = protected) Load Exec Length Blocks
  Problem, rows in tape order by each file's own name (`RoleName` holds the unique name, which drags, Copy and the
  host use). "Is a disc open" is `m_doc.isOpen()`, never `m_img.isOpen()` (the ADFS image is closed under a tape).
  Extract, View, Copy and drags out work as on a disc. Writable (cfs-2; `paneEditable(PaneTape)` = the document's
  `readOnlyWhy` is empty): host files dropped, added (`tapeImportPaths`) or pasted, and files dropped from other
  windows, go on the end of the tape through the kit's import with no hooks of this program (`importHooks` returns
  the bare hooks for the tape: the volume's `placeIncoming` and `fromRetro` are the rules); a name already on the tape
  is no clash (`CfsVolume::SameName`: the window's `Add`; `acorndw`'s `AddUnlessIdentical`, or `Replace` for
  `--replace`, set in `Backend::configureTarget`): the file is placed under the unique name it will have (`GAME (2)`)
  and `write` gives it its real name; `importAll` asks first only about files identical to one on the tape
  (`askTapeDuplicates`, `identicalTo`: "Add another copy?", No takes them out); disc images dropped on it
  still open in their own windows. Rows dragged within the tape move (`DropRules::fromItself` for a writable tape;
  the `internalDrop` handler sees `tapeRowsFromHere` and calls `moveTapeRows`, one transaction, before the row
  dropped on, or to the end). Rename (`renameSelected`'s tape branch), Properties (`tapeProperties`: name, P, load,
  exec), Delete (`deleteItems` gives the rows last on the tape first: removing a file renames the `GAME (2)` after
  it). Save is the document's checked save; Save As offers "UEF tape, compressed" and "uncompressed" (the filter
  chosen), `saveTapeAs`. Check lists each file's problems. A copy onto ADFS or DFS keeps load and exec (`fromCfs` in
  the import hooks) and drops the protected flag (owner's rule; `acorndw` does the same in
  `Backend::prepareIncoming`); tape to tape keeps it. A TZX / CDT / TAP file is named and not opened. File > New
  image's "Tape (UEF)" (`NewDisc::Uef`, preset `uef`) makes an empty gzip UEF.
- **Zip files, Spark and ArcFS archives** (series acorn-zip, acorn-archives). `Acorn::ArchiveVolume` for all three, in one
  pane group called "Zip" whatever the kind (`PaneZip`, `m_archiveTree`, `archiveActive()`); `archive()->shortName()` is the
  tab's title. As for a tape, `OpenedDisc` has one mount, but read-only, with nothing to stage (`Disc::staged()` is null). Its
  rows come from their entries alone (`decorateArchiveRow`); a row's `RoleParent` is its folder's `ArchiveVolume::dirId`.
  What a copied file is, ADFS's, DFS's or a plain one, is its item's own `sourceFs` (`Volume::sourceFsOf`), so the import
  needs no rule for archives. A drag to another program names one source for all (`dragSpec`). An archive dropped on a list
  is a file for the disc (`dropImages` passes it by); on the menu bar or button bar the kit opens it. When files don't
  unpack, `openDocument` asks for a password (`askPassword`) until they all do or Cancel is chosen: it is open either way.
- **The disc map** (series map-acorn; core v1.7.0, `core/diskwrangler/fs/usage.h`, `ui/discmap.h`): Tools > *Disc map...*
  and *Clear unused space...* are the kit's `Act::DiscMap` / `Act::ClearUnused` (texts in `actionSpec`, placed after
  Check disc: CP/M and FLEX Disk Wrangler put them in the same place). `AdfsVolume::usage` reports the map (sectors
  0-1), every directory's five sectors, every file's, the free runs and what the map holds as used that nothing owns
  (lost); `eraseDeleted` is `Image::eraseDirSlack` (the bytes after a directory's terminator: Acorn's ADFS leaves the
  old last entry there; this program's own writes zero them). On the 640K hybrid (`AdfsVolume(img, shared)`) ADFS
  reports only its own objects, never the rest as lost (its map claims everything as used and more sectors than the
  file holds), and clears nothing. The DOS Plus partition in `$.DOS.DRIVE_C` is a `Mount::nested` mount, so the map
  shows it as DOS sees it. DFS and FAT are the core's modules. A raw file has no tracks: `OpenedDisc::mapLayout`
  gives the map the disc's own (side order's tracks; DFS 10, ADFS 16 sectors of 256; a PC disc's BPB; sector IDs
  from 0, a PC's from 1); a hard disc is the core's rows of 16, drawn as a strip with its runs listed under it (`map` gives runs too). A tape has
  none (the actions grey: the kit sets them in `updateUi`, after this program's own `updateActions`).
- **Panes.** `paneGroups()` = "ADFS", "DOS", "DFS", "Tape", "Arc" (an Archimedes floppy), "Zip" (any archive), shown as tabs that come and go with the disc (`paneShown`,
  `paneTitle`; with no disc the tab bar is hidden and only the empty ADFS pane shows, to take drops); each mount of
  the document is in one group (`paneOf(mount)` / `mountOf(pane)`, never `if (pane == ...)` in the kit). `refresh()` follows `$.DOS.DRIVE_C` (`OpenedDisc::followDriveC`) and makes every pane again;
  `refreshChanged` after a change remakes every pane for an ADFS change (it may move DRIVE_C) and only its own pane
  for a DOS, DFS or tape change.
- **Every refresh deletes and rebuilds the tree items.** Never hold a `QTreeWidgetItem*` across an operation that
  refreshes (this caused a use-after-free in a test); keep names/sector numbers instead. The rows are made by the
  kit in the volume's `list()` order and written by `decorateRow` from this program's own classes (`Adfs::Image`, the
  FAT volume, the DFS catalogue, each directory read once per refresh: `m_rowDir`, `m_rowNext`), with the program's
  roles `RoleParent/RoleName/RoleIsDir/RoleSector/RoleIsRoot/RoleSide` (`mainwindow_p.h`) beside the kit's. Order
  (`orderRows`: DFS by letter, then name), where to stop (`listChildren`: a directory already shown, a loop on a
  damaged disc, depth ADFS 64 / DOS 32) and an unreadable directory (`listFailed`) are hooks. DFS rows use name
  `"D.NAME"`.
- **Opening** is the kit's open pipeline (`openFile(path, force)`): `detectImage`
  (`detectCandidates`), `openDocument` (ADFS E+/F+ and Archimedes hard discs refused, the DOS / DFS checks), `handOverMessage` (a CP/M disc goes
  to CP/M Disk Wrangler, with the kit's link and Locate...), `afterOpen` (the read-only notices). The document runs
  with `setWindowRules(true)`: an unknown disc opens as ADFS, an unreadable DFS side or DOS partition is left out.
- **Save, Save as, Revert** are this program's overrides calling the document. Save as on a floppy offers ImageDisk,
  extended DSK, DSK and raw (the filter chosen decides the kind, never the name typed): another kind is written by
  `OpenedDisc::writeCopy` (the same code as `acorndw convert`), checked, and opened in the window; the same kind with
  unsaved changes is `Image::moveToCopy()` then `save()` into the copy; with none (or read-only) the file is copied
  and the copy opened. A hard disc (or a disc nothing recognised) gets only a copy of its own kind. `guitest2` and
  `saveastest` check them.
- **Acorn Atom DOS** (series atom): a DFS disc whose catalogue the core reads as the Atom's DOS does (`Disc::atom()`;
  detection's reading `"atom"`, the volume's `fsId` still `"dfs"`). The pane's tab is "Atom DOS" (`paneTitle`). The Atom's
  default directory is a space: a row's `RoleName` is `" .NAME"`, and everything shown goes through `dfsShown`,
  `pathShown` or `dfsDirText` (`NAME`, `Q.NAME`, "the default directory"); Properties has a Qualifier field
  (`addLetterField`, `letterChosen`: for one file an empty field is the default directory, for several "unchanged");
  an incoming file's place is `incomingDfsName`, which asks the core's volume. Load and exec are
  4 hex digits and 16 bits (DFS Properties); no boot option (`m_actBootOpt` greyed); the status bar says "Atom DOS".
  Tools > *Read as Acorn Atom DOS* (`readAsAtom`, checkable) opens the file again with that reading first
  (`detectImage` puts `m_readAs` first; `openNextAs(path, fsId)` asks for the next open of a file, as New image does
  for an Atom preset and Save As for a copy of an Atom disc); it holds for the file in that window until another
  is opened there, and is greyed on a disc with a file in the space directory (no DFS reading). Host files:
  `hostImport` reads `.atm` headers onto every pane but DOS, and AtomInPC headers onto an Atom disc when Tools >
  *Read AtomInPC headers* (`m_optAtomInPc`, setting `atomInPc`, off) is on; ADFS's attributes hook takes such a file's
  load and exec from its `acorn` attributes when it has no `.inf`. Files copied out get `.inf`s as DFS files do.
- Side order (Tools > Side order): *Read as* opens the file again through `openFile(path, 0|1)` (nothing written);
  *Convert* is `OpenedDisc::setConvertSides`, done on Save. The status bar shows "sides ..." with how it was settled.
  New image: `newImageDialog()` -> `NewDisc::create()` (formats from the core's presets registry, `NewDisc::types()`)
  -> opened like File > Open.
- Boot option (Edit > Boot option): `MainWindow::bootOption()/setBootOption()` act on the current pane -
  `Image::setBootOption` (ADFS floppy or hard disc: map sector 1 byte &FD, staged via `stageFsMap`, which
  recomputes both checksums) or `dw::dfs::Disc::setBootOption` (catalogue sector 1 byte 6 bits 4-5, per side).
  DOS panes have none; the locked ADFS side of a 640K DOS Plus disc refuses it. Note: every map save clears
  unused free-list slots past the end-of-list pointer (a real hard disc had a stale entry there) - harmless,
  ADFS ignores them.
- **Changes on the kit's patterns** (the kit checks the mount is writable, does the change in one transaction, refreshes):
  Delete (`deleteItems`, `confirmDelete`, each item on its own, failures listed), New directory, Rename
  (`renameRow`), Properties (`propertiesItems`: the selected rows, folders too; `propertiesEditor` builds the ADFS,
  DOS or DFS dialog and says what changes, `eachOnItsOwn`), Rename disc / volume and Boot option (`volumeEditor`, keys
  `title` / `label` / `boot`), Check disc (`showCheck`: Acorn's report, with "DOS: " / "DFS drive N: " and the padding
  warning). The dialog is the program's; the change, its transaction and the refresh are the kit's. A dialog keeps its
  widgets in the same creation order (`guitest` and the screenshots depend on it).
- Host drops of disc images: an empty window opens every dropped file (the kit's `openDropped`: first here, rest in
  new windows; `.inf` files left out, `dropSkipsFile`), as CP/M Disk Wrangler's does; on a disc (`droppedOnDisc` ->
  `MainWindow::dropImages`, for every pane; CP/M Disk Wrangler imports them instead, a difference kept) files `detectDisk` recognises are opened in new windows (a CP/M disc in CP/M Disk Wrangler),
  except on a hard disc (`isHardDisc()`: ADFS over 640K, any of its panes) where one question asks Open / Copy onto
  this disc / Cancel. The rest are imported. All queued (no dialog or window inside the drop handler). An empty
  window also ignores the retro-files JSON and takes the files, so it can open an image dragged out of another
  window. Add files never opens images.
- **DFS: both sides in one tree** (`m_dfsTree`), a root row per side ("Drive 0", "Drive 2"), the way CP/M Disk
  Wrangler shows a disc with a filesystem on each side (the owner asked for this so files can be dropped from one
  side onto the other). Every DFS row carries `RoleSide`, and `RoleParent` = its side, so a drag's or copy's
  `DragRef::parent` says which side (the tree's own pane is `PaneDfs0`). `dfsSide()` is the side of the selection
  (else the current row) while the DFS tab shows, -1 otherwise; `dfsTargetSide(row)` and `dropPane()` turn a drop
  row into `PaneDfs0/1`. Delete, Properties, View and Extract work across both sides (Extract puts each side in a
  `Drive N` folder when both are involved). A drag within the tree is accepted only on a two-sided disc and only
  from one side to the other (`DropTree::acceptable`, then `onInternalDrop` drops the refs already on the target
  side). The DFS pane keeps its selection, current row and closed sides across a refresh (`PaneLayout::keepCurrent`).
  Naming (owner's rule): "side" is always 0/1 (the disc's physical side, as in side order); "drive" is always
  0/2 (what a BBC Micro calls the two sides of a disc). Never print a side number next to "drive" or the reverse.
  Moving several files into a directory (Properties with more than one file selected: the letter field, blank =
  unchanged) is a rename, `dfsMoveSelected()` (Properties' `dfsProperties` and `planDfsMove`): every new name is checked first, against files not being moved and
  against the other selected files (case-insensitive, as DFS itself is - `d.moo` and `D.MOO`
  are one file; the letter's case as typed is kept). With a clash nothing moves unless the user chooses "Move the
  others". Locked files move too (as for a single-file rename here).
- **Importing** (`mainwindow_import.cpp`, the kit's import session): Add files, Add folder, drops on each pane,
  Paste, retro-files drops and drops from another window all end in `importAll` -> the kit's `importItems` (the
  core's `Importer`, one `Disc::transact` per file, errors collected and the rest added). Host files are read by
  `hostImport` = the core's `readHost` with `acornHostRead` (DOS never reads `.inf` files). This program's rules are
  the session's hooks (`importHooks(mount)`): names (`sanitizeName`, `fat::Volume::fromHost`, DFS names), attributes
  (`.inf` numbers, an item's own, a plain file over a file keeps load, exec and R W L E), and the DFS letter rules.
  DFS -> ADFS: a file whose DFS directory isn't `$` goes into a subdirectory named after the letter (case kept, one
  of either case reused; a *file* of that name in the way is an error), or `X_NAME` for a letter ADFS can't have;
  with Tools > *DFS directories become ADFS directories* off (`dfsLetterDirs`), flattened (`placeDfsLetter`, read at
  each file). ADFS -> DFS: folders are flattened, but a one-character ADFS directory name prompts "keep letter?"
  (Yes / Yes to all / No / No to all / Cancel; the `dirHook`, its "to all" in `m_run.letterPolicy`); on Yes its
  files, including those in its subfolders, go into that DFS directory (case kept). Single-letter *files* are never
  asked about. The question (`askReplace`: "File already exists", No the default, "and is LOCKED") and the summary
  (`importSummary`) are this program's texts. A locked file replaced is written over by the volume itself
  (`unlockBeforeReplace` off, so the DFS cycle number counts once).
- **Copying between discs and windows**: the source side is `exportRefs()` / `exportForCopy` (the kit's
  `exportItems` plus this program's dates); drags carry only `(window id, pane, parent, name)` in a custom MIME
  type, and the target looks up the source window in `DiscWindow::all()` (same process), exports there and
  imports here. The drop is queued (`QTimer::singleShot`) so no modal dialog runs inside the drop handler.
- **Menus, button bar and context menu are laid out like CP/M Disk Wrangler's** (owner's rule: the same order in
  both programs; one program's extra items may sit in between). File: New window (Ctrl+Shift+N), New disc image
  (Ctrl+N), Open | Save, Save as (Ctrl+Shift+S), Revert | Create local config file | Close (Ctrl+W), Quit (all windows). Edit:
  View (F3), Extract to folder (Ctrl+E) | Add files (Ctrl+Shift+F), [Add folder (Ctrl+Shift+D), New directory
  (F7)] | Copy, Paste (the platform's keys: `QKeySequence::Copy/Paste`) | Rename (F2), Properties (Alt+Return),
  Delete (`deleteKeys()`: Delete, plus Cmd+Backspace on macOS), Undelete | the disc's own items. View (core v1.8.0,
  between Edit and Tools): Show deleted files (only a DOS (FAT) volume has any; `decorateDeletedRow` makes its rows no
  file to this program's own selection code; Extract takes one chosen by itself, `extractOneDeleted`, core v1.14.0).
  Tools: Check disc (Ctrl+K)
  first, the program's own tools, then the options with *Keep a .bak copy when saving* last. Buttons: View,
  Extract, Add files, [Add folder, New dir], Rename, Properties, Delete. The context menu is the Edit menu's first
  four groups (Undelete after Delete). `guitest2` and CP/M and FLEX Disk Wrangler's `guitest`s assert these; change the three programs together.
- **Window title and status bar** as CP/M Disk Wrangler's: `<file> * - Acorn Disk Wrangler` (`no disc - ...` when
  empty; `*` = unsaved changes or padding; `title()`). The status bar's left label (`m_status`, stretched) shows the
  disc and its space, then `  -  `-separated extras (side order, `read-only: <readOnlyReason()>`, padding;
  `statusVariants`); with no disc it says to open or drop an image. Short messages use `statusBar()->showMessage`,
  which covers the label for a while. Which actions are enabled is `updateActions`.
- **Copy and Paste** (`copySelected`, `paste` in `mainwindow_copy.cpp`; the clipboard's part is the window kit's
  since step 6c, `publishCopy` / `pasteClipboard`, so the design is CP/M Disk Wrangler's too): Copy
  exports the selection at once (`exportForCopy`) and the kit keeps the `dw::TransferItem`s, so a paste gets what was
  selected then even if the source has changed or closed. The clipboard gets a `dw::DragOutMime` (built from `RetroFiles::dragSpec`) whose
  exporter returns that copy (files written to a drag folder only when another program asks: text/uri-list, the
  retro-files JSON and, `setForClipboard`, GNOME's `x-special/gnome-copied-files`), plus `DW_MIME_CLIP` = `pid:n`.
  Paste (the kit's `pasteClipboard`, given this program's three imports): our own token -> `importAll` from the kept copy (nothing written); else retro-files JSON ->
  `onRetroFilesDrop` (another copy of this program, CP/M Disk Wrangler); else local files from a file manager (URLs
  or GNOME's list) -> the pane's import of host paths, like Add files. It goes where Add files would (current row's
  directory, or the DFS side in use). At exit a clipboard we still own is cleared (its files are deleted with the
  drag folders). Checked across real processes on X11 (Xvfb + xclip: CP/M copy -> Acorn paste, a GNOME-style file
  list -> paste); Windows Explorer and macOS Finder are not tested.
- **Extract** (`extractSelected`) never overwrites a file without asking: the kit's `confirmOverwrite` is given the
  core's `HostPlan` (every name `AcornPolicy` will write: `.inf` files, HostFS names, "Drive 0" / "Drive 2"), and the
  same plan is then written. New disc image asks when the name typed gets its extension added (the kit's
  `withExtension`).
- **Dragging out** (`dragout.h/.cpp`, spec in `core/docs/retro-files-format.md`): `makeMime`
  returns a `dw::DragOutMime` (built from `RetroFiles::dragSpec`) carrying the private formats *and* `text/uri-list` + the retro-files JSON.
  Those two are produced lazily (the core's `dw::DragOutMime`): the selection is exported (`exportRefs`) and written by
  the core's `writeHost` with `AcornPolicy` (same names/.inf as Extract to host; clashing names get `_2`; Windows device names and trailing
  dots made safe in `hostSafeName`) into a `QTemporaryDir` kept until exit (the kit's start-up removes
  ones older than a day). Drops are sorted by the kit's `VolumePane` (step 6c); `DropTree::dropRules` says what a pane
  takes. Rules: (1) `acceptable()`/`dropEvent()` (the kit's) only look at format *names*, never ask
  for a drag's URLs or JSON unless it is about to import them - asking makes the source write its files.
  (2) The private tag is `pid:window:pane` (`setDragSource`); `fromThisProcess()` decides a direct copy, because window ids are
  addresses and another copy of the program can have a window at the same address. (3) A drop from another
  process / tool goes through `onRetroFilesDrop` -> the core's `dw::xfer::readJson` (path-safety checked) ->
  `importAll`, so it behaves exactly like a copy between windows. (4a) The owner's rule for the JSON: **no redundant keys**. A
  DFS item's `name` is `D.NAME` (the letter is part of its identity; no `dfs` namespace), and there is no
  file-type key (RISC OS types live in `load`/`exec`; the spec only explains the encoding). Agreed after
  feedback from oaknut's author (GitHub issue #1): `access` uses the Stardot `.inf` letters, case-sensitive
  (`RWEL` owner, `rwel` public, no `D`); names carry the disc's bytes one character per byte (U+0000-U+00FF,
  what `fromLatin1`/`toLatin1` do), never converted; a load that might be a RISC OS stamp is treated as an
  address when unsure and **never changed on a guess** (so ADFS -> DFS keeps the low 18 bits of a stamped
  file's load/exec instead of zeroing them). Disc-level properties (DFS title, boot option) are out of scope
  for drags. **Windows**: Qt answers a drop target's "can you give me
  files?" (QueryGetData / EnumFormatEtc for `CF_HDROP`) by calling `urls()`, so the files are written when the
  drag first passes over another program or the desktop, not at the drop (checked in qtbase 5.15
  `qwindowsmime.cpp`); in-process drops use the source `QMimeData` directly and write nothing. (4)
  `DropTree::startDrag` sets the drag's picture and runs it with the kit's `execDragOut` (core v1.1.0, series
  6c-2), which reports the outcome when it is known: `dragOutFinished` ("Dragged out N file(s)", or the errors in a
  box) once another program asked for the files and they were written **and** the drop was accepted (the owner saw
  the message after a drag that passed over Explorer and was let go back in the window); `dragOutNothing` ("Nothing
  was dragged out: ...", status bar) when it was let go outside the program and nothing was copied (refused,
  cancelled, or no file asked for within `VolumePane::DragOutWaitMs`). A drop on a window of this program reports
  neither (`QDrag::target()`; its import says what it did). On X11 the target asks for the files **after**
  `exec()` returns, which is why the outcome waits. (5) Never delete the `QDrag` after `exec()`: on X11 the target
  fetches the data after `exec()` returns and Qt deletes the drag itself (`xdragtest` caught this). (6) **Linux,
  X11 and XWayland** (the program runs under XWayland on a GNOME Wayland session): Qt's xcb drag code answers a
  format it lacks with no target and doesn't answer TARGETS, so GTK 4 (Nautilus) and mutter's XWayland bridge
  (every Wayland program on GNOME) waited for ever and got nothing; the kit answers the drag's selection requests
  itself (`core/diskwrangler/ui/xdndsource.h`). `xdragtest` drops on a target that asks as they do. Known X11
  limit: Qt takes a drop's result from the target's last hover reply, so a target that takes the files while the
  drag passes and refuses the drop itself still gets "Dragged out" (`xdragtest` prints it). Not testable here: a
  real drag into Explorer or the Finder (ask the owner).
- To add an operation: if the kit has a pattern for it (a change, a copy-out, an import), fill its hooks; otherwise
  write it to the same shape (the mounts writable, one `Disc::transact`, `refreshChanged`), extend `updateActions`,
  and add a GUI test. To add a new disc format: a filesystem module in DiskWranglerCore (a `dw::fs::Volume`, a probe
  for detection, its presets) is the way for a format other Wranglers may use, as DFS and FAT are; a format only this
  program has goes in `src/` with a `DiskInfo::Kind`, its probe in `diskformat.cpp`, its mount in `OpenedDisc` and a
  pane group (or an existing one) in the window.

## GUI layout conventions
- Every pane's columns come from `paneLayout()` (the kit's `PaneLayout` / `PaneColumn`) - don't configure a header by hand.
  Every column but Name has a width computed from the font (no fixed pixel widths); **Name takes the rest** when a
  pane opens and the difference when the window is resized, so the last column meets the right-hand edge, and a
  minimum width keeps Name readable. Dragging a column's edge works as in a spreadsheet: only that column changes and
  the window's right-hand edge follows (where it can't, the column beside the edge gives way); no column goes
  narrower than its heading, and nothing scrolls sideways (core v1.10.0, `treecolumns.h`; the window is never
  narrower than its menu bar, `DiscWindow`). Columns shared between panes use the same sample text so they line up:
  ADFS = Name Attr Load Exec Length Sector "Type / date"; DFS = the same without "Type / date";
  DOS = Name Attr Size Cluster Modified (numbers, then the date, as in ADFS).
- Numeric columns are right-aligned **and so are their headers**; fill them with `dw::setNumCell()`, which
  adds the same two-space pad as the header so a number never touches the next column. These are
  display strings only; real values live in the item roles - never parse the cell text.
- Root rows use `dw::rootLabel()` (from the `rootLabel(mount)` hook): `$   [title]`, `C:\   [label]`, `Drive 0   [title]`.
- An action that works only on some kinds of disc says so in its tool tip and status tip (New directory: ADFS and
  DOS, not DFS); the button bar shows the tip on a greyed-out button too.
- Toolbar buttons use short `setIconText` labels so the bar fits without the ">>" overflow; menu texts
  stay descriptive. Healthy-but-unusual discs (e.g. the 640K hybrid) must not report "warnings".
- Check any layout change visually: `tests/screenshot <outdir> <dsd> [<image> ...]` renders the DSD
  (with files dropped on it) and every tab of every further image, at 1300px and at the default window
  size (`*_narrow.png`), offscreen, on copies of the images. `run_all.sh` builds it but doesn't run it: run it
  by hand to show the owner a new or changed element before it is finalised.

## Testing GUI code (things that bit us)
- Synthetic drops must send `QDragEnterEvent`, then `QDragMoveEvent`, then `QDropEvent` to the
  tree's **viewport**; a lone drop event is ignored by Qt.
- `QTreeWidget::mimeData` drags need `supportedDropActions() == Copy`, else Qt "moves" (and
  removes) the source items after the drop.
- Closed windows/viewers use `deleteLater`: call `QCoreApplication::sendPostedEvents(nullptr,
  QEvent::DeferredDelete)` before counting children. `scrollToItem` before computing an
  item's rect or the drop lands on the root.
- Modal `QMessageBox`/`QInputDialog` inside a test block forever unless something answers them. In `guitest2`, use
  `whenModal<T>()` (it polls every 50 ms, up to 3 s, for the dialog to appear) or `autoYes()`, built on it: a fixed
  `QTimer::singleShot` delay made the test fail now and then, when a dialog appeared after the timer had fired
  (`dragtest` still uses its own `answer()`). `importSummary` only pops a box when there are errors, so a test that
  provokes errors must handle it.

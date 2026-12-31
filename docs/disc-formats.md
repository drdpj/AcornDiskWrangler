# Disc formats - Acorn Disk Wrangler

The facts the code relies on for each disc, tape and archive format, how sure we are of each, and how they were found.
Read this before changing `src/adfs`, `src/arcfs`, `src/cfs`, `src/diskformat`, `src/newdisc`, `src/zipvolume`,
`src/riscos*` or DiskWranglerCore's DFS and FAT modules (`core/diskwrangler/fs/dfs`, `fs/fat`). The design rules (staged
writes, validation, atomic edits) are in [AGENTS.md](../AGENTS.md); the tests named here are described in
[testing.md](testing.md).

## Format facts (confidence noted)
- **ADFS old map** (verified against a real BeebSCSI image): sectors 0-1 = free space map;
  checksum = ADC-style over bytes 254..0, carry propagated, final carry dropped; root dir at
  sector 2 (5 sectors, "Hugo", 47 x 26-byte entries, 53-byte tail: name, parent, 19-byte
  title, end sequence). Dir sequence numbers are BCD; a new entry's seq = the parent's bumped
  seq. Names: max 10 chars, bit 7 of bytes 0-4 = R W L D E, terminated/padded by CR (junk may
  follow). A directory's own copy of its name, in its tail (bytes 4CC to 4D5), is plain, without those bits
  (this program set them there up to v1.11.1, issue 7; harmless, and a rename clears them). Entries are kept sorted case-insensitively. Files are contiguous; best-fit
  allocation. Zero-length files use no sectors (real ADFS behaviour **unconfirmed**). The disc
  name limit is deliberately 10 chars (title field is 19 bytes, but >10 is unproven safe).
- **DFS** (verified with an independent Python reader): catalogue = sectors 0-1 per side,
  <=31 files, names 7 chars + directory letter (bit 7 = locked), 18-bit load/exec/length,
  10-bit start sector, entries kept in *descending start* order, BCD cycle number. .dsd
  interleaves by track (`phys = ((n/10)*2+side)*10 + n%10`); a sequential-side variant is
  detected too. 204800 bytes is ambiguous (80-track SSD vs 40-track DSD): the catalogue
  sector count and the second catalogue's plausibility decide, then the file suffix.
  The **title** (sector 0 bytes 0-7, sector 1 bytes 0-3) is kept byte for byte, as DFS 2.45 (the Master's DFS, the
  version this program follows where DFS versions differ) keeps it: every catalogue write puts the 12 bytes back as
  read, and only setting the title (Rename disc, `acorndw title`) writes new ones, the characters then zeros, as 2.45's
  `*TITLE` (command table entry &898E) does. Some DFS versions and tools pad a title with spaces; those spaces stay. It
  is shown up to the first NUL, trimmed. (Step 6c, deliberate change 11; before, the first change wrote it back
  zero-padded.)
- **Watford DFS 62-file discs** (`.ssd` or either side of a `.dsd`). Checked against Watford's own ROMs, DFS 1.44
  and DDFS 1.54T (disassembled; their 62-file code is the same), a real disc (Superior Software 8) and
  `tests/acorncheck.py`. Neither ROM is in the repo.
  - **Layout:** a second catalogue in sectors 2-3, laid out like sectors 0-1, so files start at sector 4. Watford
    loads one catalogue at a time into the same buffer (&E00/&F00).
  - **Recognition:** eight &AA bytes at sector 2 bytes 0-7 (where the title would be) are all the ROM checks.
    `watfordCatalogue()` also wants both catalogues plausible and no first-catalogue file below sector 4, so a file
    at sector 2 whose data happens to start with &AA leaves an ordinary disc (Watford's manual warns of this case).
    The exception is a guard entry `!.!!!!!!!` (start 2, length &200; from BeebWiki). Neither ROM makes or knows it,
    so it comes from some other tool. It is hidden in the window, kept on writes, and takes a slot (61 files then).
  - ***FORM ... L** (DFS 1.44 at &9A73): writes a blank first catalogue, then the same buffer with &AA in bytes 0-7
    to sectors 2-3. Sector 3 bytes 0-3 are zero, byte 4 is its own cycle number, and bytes 6-7 hold the true size
    with boot bits 0. The boot option lives in sector 1 only (the real disc: 3 there, 0 in sector 3). Sector 3's
    bytes 0-3 and byte 6's other bits are kept as found.
  - **Saving a file** (DFS 1.44 at &8D0E, DDFS at the same code): the lowest free gap that fits is used. The file
    goes in the first catalogue unless it lies above the second's lowest file. If the chosen catalogue is full, the
    entry at the boundary moves across: the first's highest to the second, or the second's lowest to the first. So
    the first catalogue's files always lie below the second's, and existing files otherwise stay where they are.
    Only the catalogue that changes is written, and only its cycle number goes up. `Disc::placeWatford` and the
    Watford part of `writeCatalogue` do the same.
  - **The first catalogue's size:** every save sets it to the start of the second's lowest entry (the true size
    while the second is empty), so that Acorn DFS finds no room among files it can't see. Drive 0 of the real disc
    shows this (587). Drive 2 claims the full 800 although its second catalogue has files: some other tool, or no
    save since. Our next write there sets it as Watford would. The true size is the larger of the two catalogues'
    claims; detection uses it, which matters for placing side 1 of a sequential `.dsd`.
- **PC FAT**: standard; checked against `fsck.fat` and `mtools`. FAT12/16 chosen by cluster
  count. `dw::fat::Volume::attach` reads the BPB; `attachFormat` uses the table in the core's `fs/fat/fat.cpp`.
- **New DOS Plus 640K discs** copy the real layout: track 0 side 0 = free space map (total 2720, no free runs),
  root "Acorn DOS Boot Disc" with one entry `dosboot` (WR, load/exec &04000000, length of the DOSBOOT file - 2303
  on the real disc - at sector 7), DOSBOOT in sectors 7-15; then the empty FAT at interleaved track 2. From a disc
  image the 4096-byte boot track is copied byte for byte (`sidetest` checks this against `M512_1.ADL`).
- **Acorn 640K ADFS/DOS Plus hybrid** (real Master 512 disc `M512_1.ADL`, 655360 bytes; **file content
  verified**: 39 files are byte-identical to the same files on the hard disc's `DRIVE_C`, and the edited
  image passes `fsck.fat` / `mtools` after de-interleaving). A *valid* ADFS catalogue (title "Acorn DOS
  Boot Disc", one file `dosboot` at sector 7, no free space) shares the disc with a DOS Plus FAT12 volume.
  - **Logical DOS layout** (256-byte sectors): 16 reserved sectors (= ADFS cat 0-6 + DOSBOOT 7-15),
    **FAT at logical 16-17** (1 copy, media FF), **root dir 18-31** (112 entries), data from **logical
    sector 32**, 8-sector (2048-byte) clusters, **316 clusters**, 2560 sectors.
  - **Track interleave (the bug that corrupted every file):** DOS Plus numbers sectors side 0 first
    (cylinders 0-79), then side 1, but the image file is stored cylinder by cylinder (side 0, side 1, ...).
    A track is 16 x 256 = 4096 bytes; **logical track t is at file track 2t (t < 80) or 2(t-80)+1
    (t >= 80)**. This is now done by `Adfs::Image` (`SideOrder::sideFirst`, the same as for ADFS L - see the
    side order notes below); `dw::fat::Volume` only ever sees the disc's own numbering. Detection
    (`diskformat.cpp`) looks for the FAT signature at *file* offset 8192 (= logical sector 16; 4096 in a
    sequential file).
  - **How it was found:** extract the DOS files from the hard disc's `DRIVE_C` (`tests/extract_hd_dos.py`),
    search the hybrid for each cluster's first 64 bytes, compare with the cluster the FAT says. Two earlier
    "verified" versions (16 reserved sectors from a table, then FAT at file offset 8192 read as sector 32)
    both passed every structural check and both read garbage data.
  - **Gotcha:** the ADFS map claims **2720 sectors** while the file holds 2560, so the ADFS map size must
    never be used to pad or size this disc (an earlier version would have grown the file by 40960 bytes).
    `Image::open(path, err, forceFullSize)` handles it; detection is by content (valid map + consistent DOS
    volume), not by the map size.
- **Acorn DOS Plus 800K** (1024-byte sectors, no boot sector, 1 FAT, 192 root entries, media FD): built
  verified against a real GEM disc (`M512_3.IMG`, 819200 bytes, label "M512 Disk 3"): logical layout is
  FAT at sector 0-1, root dir 2-7 (192 entries), data from **sector 8**, **1 sector (1024 bytes) per cluster**,
  792 clusters. The file is **interleaved** (the usual layout), and DOS Plus numbers this format's sectors in that
  same order (sector, side, track), so no remapping is needed - unlike the hybrid. (An earlier version of this
  note called it "sequential", meaning "no remap"; that was misleading.) ISSUE.BAT, GEM
  fonts (`DIBHSS07.FNT` header "Swiss") and the `.RSC` file all read correctly, FAT chain lengths match
  every file size, and after edits `fsck.fat`/`mtools` (via a prepended BPB sector) are clean.
  `floptest real800 <copy of the disc>` checks all of that. The image is not in the repo.
- **Side order of the image FILE** (Acorn double-sided floppies only: ADFS L, DFS .dsd, DOS Plus 800K / 640K.
  The owner's rule: **PC floppies (360K/720K/1.2M/1.44M) are always interleaved** - they get no `SideOrder`, so
  no detection, Read as, Convert or sequential creation; only the Acorn formats can be odd): *interleaved* = cylinder 0 side 0, cylinder 0
  side 1, ...; *sequential* = all of side 0, then all of side 1. Two separate things must not be mixed up,
  and `Adfs::Image` handles both (DiskWranglerCore's `dw::device::SideOrder`, translated by the
  `Linear` it reads and writes through; everything above `Image` sees the disc in its own sector numbering): (1) the file's side order (`sequential`); (2) how the disc
  numbers its sectors (`sideFirst`). **ADFS L and DOS Plus 640K number side 0 first** - the machine reads all
  of side 0, then side 1 - so even an interleaved file is always remapped (verified on real discs: the Master
  Welcome disc, Acorn User Tau85 and ARM Evaluation disc 4, from b-em's `discs/` and oaknut's test data: only
  this mapping gives a valid directory tree, and every BBC BASIC program on them reads intact end to end).
  **DOS Plus 800K (and PC FAT) number sector, side, track**, i.e. the same as an interleaved file (verified on
  the real 800K disc). A DFS .dsd's sides are separate discs, mapped by `dw::dfs::Disc` on top of an interleaved
  view (`sideFirst` false). Geometry (track bytes x cylinders): ADFS L / hybrid 4096 x 80, DFS 2560 x 40|80,
  Acorn 800K 5120 x 80.
  - **Bug fixed with this (owner, please note):** earlier versions read and wrote ADFS L floppies as if ADFS
    numbered sides alternately. Real .adl discs with data beyond the first track failed validation (and so
    opened read-only), and ADFS L discs created blank (tests/mkimg, or by hand) and then filled by those
    versions are self-consistent in the tool but scrambled on a real machine or an emulator.
  - **Detection** (`diskformat.cpp`) reads the disc both ways and keeps the order in which structures *beyond
    track 0* line up (track 0 side 0 is first in both orders, so the boot sector, ADFS map and side-0 DFS
    catalogue prove nothing): DFS - the side-1 catalogue at file sector 10 vs <sectors per side>; hybrid - the
    DOS FAT signature at file offset 8192 vs 4096; ADFS L - `validate()` of the directory tree; FAT - `check()`
    plus correct `.`/`..` in every subdirectory, then the order with **fewer lost clusters** wins (needed for
    1.44M, whose root directory is entirely on side 1 of cylinder 0: read the wrong way it is an empty, "valid"
    directory while the FAT says the disc is full). When both orders pass equally (blank discs; files only in a
    root directory on track 0) `sidesConfirmed` is false and the format's usual order is used: interleaved for
    every Acorn format (ADFS L, DSD, DOS Plus 800K and 640K - b-em's `src/sdf-geo.c` geometry table and MAME's
    Acorn formats agree). That ADFS numbers an L disc's sectors side 0 first comes from Acorn's own floppy driver
    (ADFS 1.30 `floppy.asm` in dominicbeesley/ADFS-multi-target: track = sector / 16, track >= 80 is side 1). The owner's rule: **never** fall back on an order used before for that file - no
    per-file memory. `sidetest` asserts the rule that matters: detection may say it can't tell, but it must
    **never be sure of the wrong order**.
  - **Conversion** (`Image::setConvertOnSave`) is staged like any edit (`dirty()`); `commit()` stages the whole
    disc laid out in the other order (pending edits included) and saves it as a checked copy like any other save.
    Only a raw file has a side order: an ImageDisk, DSK or TeleDisk file records where each track is, so it is
    always read as interleaved and Tools > Side order does nothing for it. Converting and converting back
    must give a byte-identical file (`sidetest`, also on the real discs).
- **A damaged ADFS map** with a valid root directory is still detected as ADFS (and opens read-only) so that it is
  read with the right geometry - an ADFS L floppy needs its side-first numbering even to be inspected
  (`dragtest` caught this: before, such a disc read scrambled beyond the first track).
- **The Archimedes' floppies, ADFS D, E and F** (RISC OS's FileCore; series `arc-1` reading, `arc-2` writing and
  blank discs, plan `design/plan/archimedes.md`). An image is in disc-address order: 1024-byte sectors, 5 (D, E) or 10 (F) a track, the
  sides interleaved. **D**: the old map at 0 (as ADFS L's, in 256-byte units, the same check bytes), the root, a new
  directory, at &400. **E**: the disc record in the map (one zone, at 0, its copy after it), root &203. **F**: a boot
  block at &C00 (its disc record at &DC0 has the disc id and name zeroed; the map's copy has them), four zones, the
  map at the start of zone 2 (&C6800), root &209. New map (PRM, FileCore): each zone a header (ZoneCheck, FreeLink,
  CrossCheck: the four CrossChecks EOR to &FF), zone 0 then the disc record, then allocation bits; a fragment is an
  id (idlen bits), zeros, a 1; the free chain runs from FreeLink by offsets; an object's fragments are gathered from
  zone id / ids-per-zone, wrapping round (object 2, the map's own, from zone nzones/2); an address is id<<8 | sector
  offset (0: the object to itself). New directories: `Hugo` (or `Nick`), 77 entries of 26 bytes (name 10, load, exec,
  length, address 3, attributes: R W, locked in bit 2, D, public R W, and bits 6-7, which RISC OS reports as they
  are; a directory has no R or W), a 41-byte tail and FileCore's check byte (`TestDirCheckByte`: a rotate-and-EOR
  over the used words). Detection needs the map's check bytes right (D: both map sectors and the directory's ends);
  E+ and F+ (RISC OS 4's big directories, disc record `format_version` 1) and hard discs (density 0) are recognised
  and refused with the reason. Checked against RISC OS 3.11's own listing (OS_CRC of every file) of six real discs
  and three made in Arculator (`tests/arctest`, `tests/arccheck.py`).
  **Writing (arc-2)**, as RISC OS 3.11 writes, each point seen in Arculator: a file whose sector-rounded length is
  under the smallest fragment ((idlen+1) << log2bpmb: 2K on E, 1K on F, so never on F) shares an object with the
  small files of its directory (the first with room, else a new one; its address's low byte the sector offset + 1);
  others, and every directory (2048 bytes, one fragment), have their own object; an empty file is address 1 (E, F),
  0 (D). A new object is one fragment where one fits (first fit, leaving none or at least a smallest fragment), else
  fragments largest first; its id the lowest free one of the zone its first fragment is in. Free space is joined and
  the free chain rewritten in order; both map copies are written, each zone's ZoneCheck, CrossCheck kept. D: the old
  map, whole 1024-byte sectors, first fit. Directories: kept in FileCore's order (byte by byte through the territory's
  upper-case table, RISC OS 3.11 UK: a-z, &E0-&FE but &F7 down by &20, &FF to Y, &82 &86 &9B to &81 &85 &9A; a name
  is found by the same folding), at most 77 entries, StartMasSeq and EndMasSeq stepped (BCD), check byte. A new
  directory is `Hugo` on D, `Nick` on E and F, attributes D only, stamped &FFD with the time, its tail named and titled
  with its name; renamed or moved, its tail gets the new name padded with spaces and the new parent, the title stays.
  A new file is WR. Names refuse `" # $ % & * . : @ \ ^ |`, spaces and control characters. The disc name is written
  padded with spaces (E, F: the map's disc record; D: interleaved at &F7-&FB and &1F6-&1FA), the boot option to the
  map's record only (F's boot block keeps its own, as RISC OS leaves it). A blank disc is `*Format`'s byte for byte
  but for the disc id: D the old map and root at &400; E one zone, root &203; F four zones, the boot block, the map
  in zone 2, root &209 (`tests/arctest` compares with `made/blank-?.adf`).
- Watford 62-file DFS is supported (above); Watford's double-density DDFS is not.
- **Acorn Atom DOS discs** (series `atom`, core v1.6.0; checked against the Atom DOS ROM, 4K at &E000, disassembled
  with MAME's `unidasm`, and a real 80-track disc from an Acorn System; neither in the repo, both in the owner's
  `testdata/ATOM`). The catalogue is DFS's (sectors 0-1 of each side; a double-sided disc has one on each side, as a
  BBC .dsd), with these differences, all handled by the core's `dw::dfs::Disc` with `Layout::atom`:
  the default directory (the Atom's "qualifier", set by `*SET`) is a **space** (`File::dir` is `' '`, core
  v1.13.0; rules in "Behaviour that follows from the formats"), and `$` is a qualifier like any other; the lock flag is bit 7 of that byte, as on
  DFS; sector 1 byte 4 is the **13th title character**, not a cycle number (the Atom's `*TITLE`, &E578, fills 13
  bytes with spaces and copies up to 12 characters; `*CAT` prints 13), so it is never counted on and only Rename disc
  sets it, to a space; sector 1 byte 6's low nibble holds the sector count's high bits (`AND #&0F`) and there is
  **no boot option** (the high nibble is kept as found); an entry's byte 6 holds the start sector's high bits in its
  low nibble and the length's in its high nibble, and **load and exec are 16 bits** (a BBC address such as FF1900
  becomes 1900: written as DFS writes it, its high bits would be read as start sector bits). A new file goes in the
  first gap big enough, from the lowest sector up (`*SAVE`, &E61A), as on DFS; 31 files a side. The Atom's own
  FORMAT (BM-Soft's `FORM40`) writes 0 files and 400 sectors and leaves the title as its buffer held it (sector
  IDs), so **a blank Atom disc can't be told from a blank DFS disc**: detection offers "Atom DOS" as the only reading
  when a catalogue holds a file in the space directory, otherwise as a possible reading after DFS. A new Atom disc
  (File > New image, presets `atom-ss40` ... `atom-ds80`) opens as Atom DOS; another blank one is read so with
  Tools > Read as Acorn Atom DOS, or `acorndw --fs=atom`.
  **Atom files on the computer:** a `.atm` file (MAME's quickload, the Atom software archives) has a 22-byte
  header - a 16-byte name, then load, exec and length, 2 bytes each - and is always read by it (onto every pane but
  DOS); an AtomInPC file has a 16-byte header - load and exec (2 bytes each), the data's length (4 bytes; the owner's
  three samples have 0, read as "the rest of the file"), 8 reserved bytes - and is read by it only with Tools > Read
  AtomInPC headers on, onto an Atom disc (`acorndw put --atominpc`). Files copied off an Atom disc get an `.inf`, as
  DFS files do (the owner: "for now").
- **Acorn Z80 CP/M discs** carry a DFS catalogue on side 0 (title "Acorn CP/M", one locked file `$.CPMDISC` from
  sector 2 to the end of the side; seen on a real disc) so that DFS leaves them alone. Detection reports them as
  `AcornCpm` and Open refuses them, pointing at CP/M Disk Wrangler: editing one as DFS, or writing on side 1 (no
  catalogue), would destroy the CP/M files. CP/M Disk Wrangler writes the same catalogue on new Acorn Z80 discs.
- **Torch CP/N discs** (Torch Z80 second processor; 409,600 bytes, cylinder by cylinder) have no DFS catalogue; they
  are recognised by cylinder 0 side 1: the allocation map in sectors 6-7 (every word's top six bits set, tracks 0-1
  in use, words 160-255 FC00 or FFFF) and the formatter's bytes in sectors 8-9
  (all but sector 9's byte 254, which varies). Detection reports `TorchCpn` and Open
  refuses them, pointing at CP/M Disk Wrangler, which reads and writes them (checked on five of the owner's real
  discs, which detected as Unknown here before).
- The BBC BASIC token table and line-number encoding (`viewtext.cpp`) are from memory,
  checked on hand-made programs and one real program; report oddities rather than guess.

## Tapes: the cassette filing system (series cfs-1, cfs-2)
A tape image is a UEF file (gzip or not); DiskWranglerCore's tape module reads its chunks and turns them into tones,
gaps and data (`core/diskwrangler/tape/`); `src/cfs.cpp` reads the BBC Micro's files from the data. Every rule below
was read from **MOS 1.20** (the BBC B's OS, SHA-1 `0d9bcaf6a393c9ce2359ed700ddb53c232c2c45d`, the copy jsbeeb ships;
the ROM is Acorn's and is not in the repo), disassembled with MAME's `unidasm` and watched running in jsbeeb with the
real tapes (17 Nov 2026). The Electron's OS 1.00 has **not** been checked (no copy here yet); one Electron tape
(`JoeBlade2_E`) reads the same way.

- **The CRC** (&F7B0-&F7D3): CRC-16, polynomial &1021, starting at 0 (&FB78 / &FB7C clear &BE / &BF), each byte
  exclusive-ORed into the high byte, eight shifts, most significant bit first (CRC-16/XMODEM: "123456789" gives
  &31C3). The header's CRC is stored **high byte first**, and the MOS reads it through the same routine, so a good
  header leaves 0 (&F76D: `LDA &BE / ORA &BF / STA &C1`); the data's likewise. Checked live: a breakpoint at &F76D
  on Gomoku's first block shows &BE = &BF = 0 and the header at &03B2 as below.
- **A block** (read at &F742-&F778; written at &F7EC-&F87B): the sync byte **&2A**, which must be the first byte after
  carrier (the receive interrupt, &F5B4-&F5D1: state 1 waits for the serial ULA's carrier detect, state 2 takes one
  byte and starts again from state 1 unless it is &2A, so a stray byte such as the dummy &AA is passed over). Then
  the name, read until its &00 but never more than 11 bytes (a name of 11 non-zero bytes keeps the first 10, the
  11th stands for the &00); load (4 bytes), exec (4), block number (2), data length (2), flag (1), 4 spare bytes, the
  header CRC (2): the 19 bytes go to &03BE-&03D0. Numbers little-endian. Then, if the length isn't 0 (&F7DF), the
  data and its CRC. Only the length's **low byte** counts the data (&F601 `CPY &03C8`; 0 with a non-zero high byte
  is 256), so a block holds at most 256 bytes.
- **The flag**: bit 7 the last block (&F225, &F6F7, &F867); bit 0 **protected** (&F1ED-&F1F6: only `*RUN` loads it,
  and sets `*FX200,3`, &F204; any other load, `*LOAD` and BASIC's `CHAIN` among them, stops with "Locked": the flag
  pulled at &F1F1 says whether the load is a `*RUN`. cfs-1 wrote here that `CHAIN` loads it too; jsbeeb showed
  "Locked at line 30" for a `CHAIN` of a protected file, 18 Nov 2026). **Bit 6** ("empty block" in later documents)
  is neither set nor tested anywhere in MOS 1.20. `*SAVE` (&F2C8-&F2F0) gives every block 256 bytes and flag 0 but
  the last, which gets what is left (0 for an empty file: one block, no data) and flag &80; a `BPUT` file (&F478)
  ends with a block of whatever is in the buffer, maybe 0 bytes, and has load and exec &FFFFFFFF.
- **A file** is blocks with the same name numbered from 0. The MOS loads block n at load + 256 x n (&F96A adds 1 to
  the address's second byte after each block), checks each block's number (&F9E3: "Block?") and name (&FA72,
  letters compared without case: "File?"); a bad CRC is "Data?" (&FA8E), the header's too (there is no "Header?" in
  MOS 1.20). Names are at most 10 characters (OSFILE, &F25A-&F274). `*CAT` shows each block's name and number, and at
  a last block the length as block x 256 + its length (&F8FF-&F90E).
- **Framing**: the MOS reads 8N1 (the serial ULA at 1200 baud, or 300 with `*TAPE3`). Data framed otherwise in a UEF
  (`&0104` with parity or another bit count, a negative stop count's extra wave, the Atom's `&0105`) can't be blocks.
  Carrier between a block's bytes is the line idling and doesn't stop it; silence does.
- **What else is on the tape**: after each block's CRC the MOS sends more bytes (&F855, &F858) before the motor
  stops, so a UEF made from a real save has a byte or two after the CRC in the block's chunk; and the dummy byte
  &AA (&FBF9) or noise sits alone between tones. Neither is a file. Data the reader can't take (a protected game's
  own loader format, Psycastria's 257 `&0104` chunks) is shown as "unrecognised data (chunks n-m)", one row between
  two files, read-only, its bytes as they are.
- **Repeated names**: one tape may hold two files of one name (Life of Repton has REPTON3 twice). Each is listed by
  its own name; underneath the second is `REPTON3 (2)` (what `acorndw` and the host file are called; `#7` names it
  too), its `.inf` says `REPTON3`. Names are made unique without case, as the MOS matches them.
- **Checked against**: the 11 real tapes in `testdata/UEF` read by `tests/cfs_check.py` (an independent reader from
  these rules, with its own UEF parsing) and by the program, row for row; Life of Repton's `*CAT` in jsbeeb gave the
  same names, block counts and lengths for the 11 files it was run through (both REPTON3s among them); `CHAIN ""` of
  Gomoku in jsbeeb loaded GOMOKU, which then loaded M/C, as listed.
- **Writing** (series cfs-2), as `*SAVE` does it (&F7EC-&F874, read in the ROM and measured in jsbeeb by catching
  what the MOS sends to the cassette, 18 Nov 2026). "RECORD then RETURN" starts the motor (&85 to the serial ULA);
  RETURN sends the dummy byte &AA (&FBE2-&FBFB). Before block 0: 5 waits of 51 frames, **5.1 s** of carrier (&F7FF,
  &F892-&F8A8; the line idles high while the 6850 sends nothing). After each block's CRC: two more turns of the
  transmit interrupt (&F855, &F858; it sends the last byte again, so a real recording has a byte or two after the CRC,
  cut off by the 6850's reset at &F85B), then 0.2 s (&F85E). Before each later block: 5 waits of &C7 + 1 frames
  (&F804), and &C7 is 6 (&FB2D) unless &03D1 holds another gap (&FB22): with the 0.2 s, **0.9 s**
  between blocks. After the last block: the 0.2 s and another **5.1 s** (&F86D), then the motor stops (&F246). The 4
  spare bytes are 0 (&F7ED-&F7F5). So a file written here is the chunks `&0111` (1 s of carrier, &AA, 5.1 s:
  `Cfs::Mos`), `&0100` per block with `&0110` of 0.9 s between, `&0110` of 5.3 s, and a file added after others has
  `&0116` of 1 s of silence first (the motor stopped; how long is the user's, as is the carrier before RETURN). The
  bytes after a CRC are not written (they are the 6850's leftovers, and the MOS ignores them).
- **Changing a tape** (`Cfs::Edit`): each file owns the chunks from the end of the file before it to its own last
  block (its silence, dummy byte and leader, with the trailer of the file before it); the information chunks a tape
  opens with stay first and what follows the last file stays last. A file is added at the end; replaced, renamed or
  given new attributes where it is (block for block if the number of blocks is the same, keeping the carrier between
  them and each block's other flag bits and spare bytes; otherwise its blocks again, the MOS's 0.9 s between); removed
  or moved with its own chunks, so no other file's chunks change. A file that opened the tape with no carrier before
  it gets the 5.1 s leader when it moves (the MOS needs carrier before &2A). The base frequency (`&0113`) and baud rate
  (`&0117`) each chunk was played at are put back where moved chunks need them. Damaged files and unrecognised data
  are kept as they are (never changed or removed; they move with the order). Unrecognised data or a damaged file
  copied to another tape takes its own chunks (from just after the item before it to its last; with the base
  frequency and baud rate they were played at in front, when not the defaults) and they go on the end of that tape as
  they are: unrecognised data stays unrecognised data, and a damaged file is the same damaged file, problem for
  problem. They travel as the retro-files namespace `uef`, key `chunks`: the UEF chunk records (id and length
  little-endian, then the body) in base64. Anything but a tape ignores the namespace, so on a disc or the computer
  they arrive as files of their bytes (a damaged file with its load and exec, `acorn`, as well). A copy of the
  Psycastria tape made this way (Loader, Psycastria, then its unrecognised data) loads to the game's title in
  jsbeeb, its own loader reading all 206 blocks of the copied data.
- **Checked against MOS 1.20 in jsbeeb** (`design/test-scripts/jsbeeb/cfs-jsbeeb.mjs`, 18 Nov 2026): a tape made by
  `acorndw` with every kind of change loads (`*CAT` as `acorndw ls`; `CHAIN ""` of a BASIC program that `*LOAD`s data
  and `CHAIN`s the next, which `*RUN`s a protected machine-code file; `*LOAD` of it says "Locked"); files the MOS
  `*SAVE`s (BASIC `SAVE`, 1000, 512 and 0 bytes, an `OPENOUT` / `BPUT` file) come back byte for byte with their
  addresses; and a tape whose files were moved loads in its new order, byte for byte.
- **Not yet**: the Electron's OS; the Atom's tapes; tapes recorded at the pulse level (UEF `&0102` is framed into
  bytes here; TZX and WAV aren't Acorn's).

## Zip files (series acorn-zip)
RISC OS's zip programs keep a file's catalogue information in an extra field of its entry, ID 0x4341 ("AC"): `ARC0`, then
the load address, exec address, attributes (OS_File's, in the low byte; the rest can be junk) and a zero word, four bytes each, low byte first. Seen in:
- `CavePlus.ZIP` (203 entries, addresses, folders), `CPMTube.zip` (26, date-stamped types; rubbish above the low byte of the attributes), both made
  by system 13 (Acorn), and `usbfssrc060.zip`, whose field in the central directory gives its length as 24, counting its own four-byte header,
  where 20 bytes follow. Python's `zipfile` refuses that zip; we take what is there.
- `testdata/ZIP` has more (30 Dec 2026): 9 from mdfs.net made by BBCZip and others, whole, and 6 of RISC OS Open's packages.
- Described in J.G. Harston's *Storing Acorn/BBC metadata on other systems* (mdfs.net, `Docs/Comp/BBC/Filing/Metadata`), which agrees with all this and adds:
  - names: `/` parts folders in a zip and `.` does on a disc, so `6502-Z80/BBC` is stored as `6502-Z80.BBC`; likewise `# $ @ & %` stand for `? > = + ;`. They are turned back
    only for an entry with the field, and only that way round: an Acorn name can't hold the first five, while a `+` in a zip may be a `+`;
  - the field may stop early: the exec address is then the load address, and the access WRwr (&33).
- mdfs.net's `DFS.zip` is cut short on the server itself (kept as `DFS-cut-short.bin`), so it isn't opened; `unzip` refuses it too.

The `.inf` and HostFS rules are the ones for files on the computer (`hostpolicy.h`), but a zip's times have no zone and are taken as RISC OS would show them.
An `.atm` file's header isn't read in a zip. Files packed by the methods of old zip programs (shrink, reduce, implode) are listed but can't be read.

## Spark and ArcFS archives (series acorn-archives)
The archives of RISC OS's own archivers, both of file type &DDC, so told apart by their first bytes (`src/riscosarchive.h`). From nspark's manual pages
`spark(5)` and `arcfs(5)`, corrected by 16 real archives from arcarc.nl and nspark's own four (`testdata/ARCHIVES`); nspark, the
independent reader, gets the same files, bytes, addresses and access from all of them (`design/test-scripts/archives-nspark.py`).
- **Spark:** a run of entries: &1A, method, name (13 bytes, zero ended), packed length (4), date, time, CRC (2 each), full length (4, not for method 1), and with bit 7 of
  the method set load, exec and attributes (4 each); the data. What the real ones show that the description doesn't:
  - they end with &1A &80, not &1A 0, and can have a few bytes after that;
  - a folder is an archive stored in the archive with type &DDC, and so can a file be. **The checksum tells them apart:** a stored file's is right, a folder's is never
    worked out (&600B from one program, 0 from others). nspark takes every such file for a folder.
  - PC entries (bit 7 clear) can be mixed in. An archive with nothing else is Arc's own, not Spark's, and isn't opened. We have no real mixed one: made ones only.
- **ArcFS:** `Archive` and a zero, the length of the headers, where the data starts, the versions needed, the format (0 or 10), 96 bytes in all; then a 36-byte header for each object:
  method, name (11), full length, load, exec, attributes, packed length, information word. Method 0 ends a folder, 1 is a deleted object. Beyond the description:
  - the information word's top bit doesn't make a folder: empty files have it too (`ROT13.ARC`). A folder also has &FFFFFFFF for both lengths;
  - the checksum (top half of the attributes) can be 0 for want of one, for a file or for all of them (`STARTUP.ARC`). Such a file is only checked for its length, and `check` says how many;
  - packed data can end in zeros that aren't part of it, which unpack to a few zeros too many;
  - an LZW file's longest code is in the attributes' second byte, where Spark has it as the first byte of the data;
  - format 10 has a second copy of each header before its data. We have no real one marked so, but archives marked 0 have those copies as well.
- **Packing** (the method's low 7 bits): 1 and 2 stored; 3 runs (&90 n); 8 LZW of the runs, 12 bits; 9 LZW, 13 bits; &7F LZW as Unix compress, 16 bits. Real archives here use 2, 3, 8 and &7F; 1 and 9
  are checked by nspark on made ones. 4 to 7 are old Arc's: listed, can't be read.
- **Passwords:** the packed data exclusive-or'd with the password, over and over from its first byte for each file (ArcFS's LZW from its second: the first went with the byte for the longest code, which
  ArcFS keeps elsewhere). In Spark that byte is taken as garbled too, or, as nspark has it, not: whichever gives the right checksum. We have no real garbled Spark archive. Nothing in an archive says that a file
  has a password; it just doesn't unpack to its checksum. So opening one unpacks its files (up to 64 MB of them), and those that fail are marked "damaged, or packed with a password"
  and a password asked for. Files can have different ones. A stored file with no checksum can't be told: it is given as it is.

## Behaviour that follows from the formats
User-visible behaviour the README doesn't spell out:

* **Atom DOS**: Tools > Read as Acorn Atom DOS re-reads a DFS disc as the Atom's DOS keeps it, or back (nothing is
  written). It holds for that file in that window (a re-read, Revert, Save As) until another file is opened there; a
  disc with a file in the Atom's default directory is always Atom DOS. One whose last such file is moved to `$` or
  another qualifier opens as BBC DFS next time, as nothing then marks it as the Atom's.
* **An Atom disc's directories** (series `atom-2`), in the window and `acorndw` alike: a name alone (or `' .NAME'`) is in
  the default directory, `$.NAME` has a real `$` qualifier, `Q.NAME` qualifier Q; the same name in the default
  directory and in `$` is two files. Only when reading, `acorndw` takes `$.NAME` for the default directory's file if
  no real `$` file has the name, and says so. Files leave the disc as `$.NAME` from both (drags, `.inf` files), as other
  tools and other discs' letter rules expect, so **a real `$` file's `.inf` can't be told from a default-directory
  file's: put back, it goes in the default directory**. Between Atom discs, and in a retro-files list, a real `$` is
  kept (family `atom`). From a BBC DFS or ADFS disc, `$` is the default directory.
* **Side order** that can't be told (a blank ADFS L or DOS Plus 800K disc, or one with only a few files in the
  root) falls back to the format's usual order - interleaved for every Acorn format - and the status bar says
  "Sides: interleaved (assumed)". *Read as* applies to this window only; the next open detects again.
* **Saving**: data is written first, directories next, the ADFS free space map last, then the image is read back
  and verified. Save is refused if the map changed on disk since the image was opened.
* **DOS names** that clash after conversion to 8.3 become `NAME~1.EXT`; new DOS files get the host clock's time.
* **New DOS Plus 640K disc**: ADFS free space map of 2720 sectors with none free, root "Acorn DOS Boot Disc"
  holding DOSBOOT, then an empty DOS Plus FAT and root. A DOSBOOT file may be at most 2304 bytes; from a disc
  image the whole boot track is copied exactly.

## Lesson: test against real discs as soon as you can
The 640K hybrid was implemented from a table and passed every synthetic test (they all used the same
wrong assumption), yet the first real disc showed bugs: the FAT offset, a padding rule that would have
corrupted the file, and (found only when the owner opened a file) the track interleave, which made every
file read as garbage although the FAT and directory were perfectly valid. Synthetic images prove
self-consistency only, and **a valid directory/FAT does not prove the data is where you think it is:
always compare file CONTENT with a known-good copy** (`floptest real640 <copy> <dir from
tests/extract_hd_dos.py>`). The same thing happened again with ADFS L: synthetic images were consistent with the
wrong sector numbering, and only real .adl discs (b-em `discs/`, oaknut `tests/`) showed it - check new disc
formats against real images from those repos before trusting them. The real disc is not in
the repo (it contains Acorn's DOS Plus software), so `floptest real640` and `guitest2`'s optional
argument take its path; ask the owner for one if you need to change anything hybrid-related.

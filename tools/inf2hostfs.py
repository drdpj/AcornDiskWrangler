#!/usr/bin/env python3
# Part of Acorn Disk Wrangler - Copyright (C) 2026 Daniel Jameson - GPL v3 or later
#
"""Turn Acorn files with .inf sidecars into RPCEmu / Arculator HostFS files.

HostFS (RPCEmu's src/hostfs.c, which Arculator's is derived from) keeps a file's
RISC OS information in the host file name instead of a sidecar:

  Name,ttt                 typed file: ttt = file type in hex; the date stamp
                           comes from the host file's modification time
  Name,llllllll-eeeeeeee   untyped file: load and exec addresses in hex
  Name                     no suffix: read as Text (&FFF)

and a '/' in a RISC OS name is a '.' on the host (BASIC/txt <-> BASIC.txt).

For every data file that has an .inf beside it this writes Name,ttt or
Name,llllllll-eeeeeeee into the output folder. A load address with the top 12
bits set is only taken as a type and date when the date is plausible
(1981-2100), as Acorn Disk Wrangler does; otherwise (a BBC &FFFF1900 address,
say) the load/exec form keeps both addresses exactly. --raw always uses that
form. Access bits are not carried: HostFS has nowhere to keep them.

Usage:
  inf2hostfs.py -o OUTDIR PATH...       PATH = data files or folders (recursed)
  inf2hostfs.py -o OUTDIR -n PATH...    dry run: show what would be written
"""

import argparse
import datetime as dt
import os
import re
import shlex
import shutil
import sys

# RISC OS time: centiseconds since 1900-01-01. RPCEmu converts host time with
# this offset (the 1900-1970 gap), i.e. it treats the stamp as UTC.
RO_EPOCH_OFFSET_CS = 2208988800 * 100


def ro_time_cs(year):
    return int((dt.datetime(year, 1, 1) - dt.datetime(1900, 1, 1)).total_seconds()) * 100


PLAUSIBLE_LO = ro_time_cs(1981)
PLAUSIBLE_HI = ro_time_cs(2101)


class InfError(Exception):
    pass


def parse_hex(tok):
    t = tok.strip()
    if t.startswith("&"):
        t = t[1:]
    elif t.lower().startswith("0x"):
        t = t[2:]
    if not re.fullmatch(r"[0-9A-Fa-f]{1,8}", t):
        raise InfError(f"not a hex address: {tok!r}")
    return int(t, 16), len(t)


def widen(value, digits):
    """Widen a DFS-style 18-bit (or 6-digit) address with bits 16-17 set to &FFFFxxxx."""
    if digits <= 6 and (value & 0x30000) == 0x30000:
        return 0xFFFF0000 | (value & 0xFFFF)
    return value


def read_inf(path):
    """Return (name, quoted, load, exec) from the first line of an .inf file."""
    with open(path, "rb") as f:
        line = f.readline().decode("latin-1").strip()
    if not line:
        raise InfError("empty .inf")
    try:
        toks = shlex.split(line, posix=True)
        quoted = line.lstrip().startswith('"')
    except ValueError:
        toks, quoted = line.split(), False
    if len(toks) < 3:
        raise InfError(f"too few fields: {line!r}")
    name = toks[0]
    load = widen(*parse_hex(toks[1]))
    exe = widen(*parse_hex(toks[2]))
    return name, quoted, load, exe


def riscos_leaf(inf_name, quoted, host_name):
    """The RISC OS leaf name: drop a DFS '$.', keep other letters as 'A/NAME'."""
    name = inf_name
    if not quoted and len(name) > 2 and name[1] == "." and name[0] != ".":
        if name[0] == "$":
            name = name[2:]
        else:
            name = name[0] + "/" + name[2:]
    elif "." in name and not quoted:
        # A full ADFS path ($.Games.Elite): keep the leaf.
        name = name.rsplit(".", 1)[1] or host_name
    # Remaining '.' (a quoted tape name such as V1.0) can't be in a RISC OS
    # leaf; RISC OS writes it as '/', which HostFS stores as '.'.
    return name.replace(".", "/")


def host_from_leaf(leaf):
    return leaf.replace("/", ".")


def hostfs_name(leaf, load, exe, raw):
    """Return (host file name, mtime in seconds or None)."""
    base = host_from_leaf(leaf)
    if not raw and (load >> 20) == 0xFFF:
        ftype = (load >> 8) & 0xFFF
        stamp = ((load & 0xFF) << 32) | exe
        if PLAUSIBLE_LO <= stamp < PLAUSIBLE_HI:
            mtime = (stamp - RO_EPOCH_OFFSET_CS) / 100.0
            if ftype == 0xFFF:
                return base, mtime
            return f"{base},{ftype:03x}", mtime
    return f"{base},{load:08x}-{exe:08x}", None


def find_inf(path):
    for ext in (".inf", ".INF", ".Inf"):
        if os.path.isfile(path + ext):
            return path + ext
    return None


def is_inf(path):
    return path.lower().endswith(".inf") and os.path.isfile(path[:-4])


def convert_file(src, dest_dir, args, stats):
    inf = find_inf(src)
    note = ""
    if inf is None:
        if args.no_inf == "skip":
            print(f"skip   {src}: no .inf", file=sys.stderr)
            stats["skipped"] += 1
            return
        out_name, mtime = os.path.basename(src), None
    else:
        try:
            name, quoted, load, exe = read_inf(inf)
        except (InfError, OSError) as e:
            print(f"error  {inf}: {e}", file=sys.stderr)
            stats["errors"] += 1
            return
        leaf = os.path.basename(src) if args.host_names else name
        out_name, mtime = hostfs_name(
            riscos_leaf(leaf, quoted, os.path.basename(src)), load, exe, args.raw)
        if mtime is not None:
            # A typed file's type and date are not in a Text file's name at all: say where they went.
            when = dt.datetime(1970, 1, 1) + dt.timedelta(seconds=mtime)
            note = f"  (type {(load >> 8) & 0xFFF:03X}, dated {when:%Y-%m-%d %H:%M:%S} UTC in the file's time)"

    dst = os.path.join(dest_dir, out_name)
    print(f"{src} -> {dst}{note}")
    if args.dry_run:
        stats["done"] += 1
        return
    if os.path.lexists(dst) and not args.force:
        print(f"error  {dst} exists (use --force)", file=sys.stderr)
        stats["errors"] += 1
        return
    os.makedirs(dest_dir, exist_ok=True)
    if args.move:
        shutil.move(src, dst)
        if inf:
            os.remove(inf)
    else:
        shutil.copy2(src, dst)
    if mtime is not None:
        os.utime(dst, (mtime, mtime))
    stats["done"] += 1


def walk(root, dest, args, stats):
    for entry in sorted(os.scandir(root), key=lambda e: (not e.is_dir(), e.name.lower())):
        if entry.is_symlink():
            continue
        if entry.is_dir():
            # A directory's own .inf (ADFS) carries nothing HostFS keeps.
            walk(entry.path, os.path.join(dest, host_from_leaf(entry.name)), args, stats)
        elif not is_inf(entry.path):
            convert_file(entry.path, dest, args, stats)


def main():
    p = argparse.ArgumentParser(
        description="Convert file + .inf sidecar to RPCEmu/Arculator HostFS names (Name,ttt or Name,load-exec).")
    p.add_argument("paths", nargs="+", help="data files (with NAME.inf beside them) or folders")
    p.add_argument("-o", "--output", required=True, help="output folder (e.g. inside the emulator's hostfs)")
    p.add_argument("-n", "--dry-run", action="store_true", help="show the names, write nothing")
    p.add_argument("--raw", action="store_true", help="always write ,llllllll-eeeeeeee, never ,ttt")
    p.add_argument("--host-names", action="store_true",
                   help="name files after the host file, not the name inside the .inf")
    p.add_argument("--no-inf", choices=("copy", "skip"), default="copy",
                   help="files without an .inf: copy unchanged (HostFS reads them as Text) or skip")
    p.add_argument("--move", action="store_true", help="move instead of copy, and delete the .inf")
    p.add_argument("-f", "--force", action="store_true", help="overwrite existing output files")
    args = p.parse_args()

    stats = {"done": 0, "skipped": 0, "errors": 0}
    for path in args.paths:
        if os.path.isdir(path):
            walk(path, args.output, args, stats)
        elif is_inf(path):
            continue  # its data file is handled (or named) on its own
        elif os.path.isfile(path):
            convert_file(path, args.output, args, stats)
        else:
            print(f"error  {path}: not found", file=sys.stderr)
            stats["errors"] += 1
    print(f"{stats['done']} converted, {stats['skipped']} skipped, {stats['errors']} errors",
          file=sys.stderr)
    return 1 if stats["errors"] else 0


if __name__ == "__main__":
    sys.exit(main())

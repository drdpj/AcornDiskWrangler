/*
 * Acorn Disk Wrangler - view and edit Acorn disc images (ADFS, DFS, DOS Plus, PC FAT)
 * Copyright (C) 2026 Daniel Jameson
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
// adfsvolume.h - an old-map ADFS disc (Adfs::Image) as a DiskWranglerCore dw::fs::Volume, and the whole opened disc
// as a dw::fs::Disc: ADFS with the DOS Plus partition inside it, DFS side 0 and side 2, or a FAT floppy. These are
// the adapters of step 4 of the move to the core; the command-line program (step 4b), the tests and, since step 5i,
// the main window (OpenedDisc is its dw::app::Document) use them.
#pragma once

#include <memory>

#include <diskwrangler/app/document.h>
#include <diskwrangler/fs/disc.h>
#include <diskwrangler/fs/volume.h>

#include <diskwrangler/tape/tapefile.h>

#include "adfs.h"
#include "arcvolume.h"
#include "cfsvolume.h"
#include "riscosvolume.h"
#include "zipvolume.h"
#include "diskformat.h"

namespace Adfs {

class AdfsNameRules : public dw::fs::NameRules {
public:
    bool valid(const QString &name, dw::fs::NodeKind kind, QString *why) const override;
    QString fromHost(const QString &hostName, dw::fs::NodeKind) const override { return sanitizeName(hostName); }
};

// Paths are names from $ ("Games/Elite" is $.Games.Elite). File attributes: R W L E, load, exec (and, read only, the
// file type and date that a stamped load/exec carries). Volume attributes: title and boot option.
class AdfsVolume : public dw::fs::Volume {
public:
    // shared: the disc is the 640K ADFS/DOS Plus hybrid, whose map claims every sector it doesn't hold as free: its
    // disc map then reports only ADFS's own sectors (map, directories, files), never the rest as lost.
    explicit AdfsVolume(Image *img, bool shared = false) : m_img(img), m_shared(shared) {}   // the Image must outlive the volume, and be open
    Image *image() const { return m_img; }
    // DFS files copied in: a letter other than $ becomes a subdirectory of the target (docs/design.md, "DFS
    // directory letters"); flattened, every file goes in the target directory.
    void setFlattenLetters(bool on) { m_flatten = on; }

    QString fsId() const override { return "adfs"; }
    dw::fs::Caps caps() const override;
    QVector<dw::fs::AttrSpec> fileAttrs() const override;
    QStringList attrLetterOrder() const override;
    QVector<dw::fs::AttrSpec> volumeAttrs() const override;
    dw::fs::AttrValues volumeValues() const override;
    const dw::fs::NameRules &names() const override { return m_names; }
    dw::fs::VolumeInfo info() const override;

    bool list(const dw::fs::Path &dir, QVector<dw::fs::Entry> *out, QString *err) const override;
    bool read(const dw::fs::Path &file, QByteArray *out, QString *err) const override;
    bool write(const dw::fs::Path &dir, const QString &name, const QByteArray &data, const dw::fs::AttrValues &attrs,
               const QDateTime &when, bool replace, QString *err) override;
    bool mkdir(const dw::fs::Path &dir, const QString &name, QString *err) override;
    bool remove(const dw::fs::Path &node, QString *err) override;
    bool rename(const dw::fs::Path &from, const dw::fs::Path &to, QString *err) override;   // within one directory
    bool setAttrs(const dw::fs::Path &node, const dw::fs::AttrValues &a, QString *err) override;
    bool setVolumeAttrs(const dw::fs::AttrValues &a, QString *err) override;
    dw::fs::Report check() const override { return m_img->validate(); }
    bool reload(QString *err) override { return m_img->reload(err); }
    // The disc map (core v1.7.0): sectors 0-1 the map, each directory's five sectors, each file's, the free runs,
    // and what the map says is used but nothing owns (lost). Clearing erases the directories' slack.
    bool hasUsage() const override { return m_img->isAdfs(); }
    bool usage(dw::fs::UsageSink *sink, QString *err) const override;
    bool eraseDeleted(dw::fs::WipeResult *r, QString *err) override;

    // retro-files "acorn": load and exec as 8 hex digits (files only), access as letters "LWRE"
    QMap<QString, QJsonObject> toRetro(const dw::fs::Entry &e) const override;
    dw::fs::AttrValues fromRetro(const QMap<QString, QJsonObject> &families, dw::fs::NodeKind kind) const override;
    dw::fs::Placement placeIncoming(const dw::TransferItem &item, const dw::fs::Path &targetDir) const override;
    // "$.Games.Elite" or "Games.Elite" ('.' separates; '/' is a name character); "", "/" and "$" are the root.
    bool parsePath(const QString &text, dw::fs::Path *out, QString *err) const override;
    QString displayPath(const dw::fs::Path &p) const override;

    bool dirSector(const dw::fs::Path &dir, quint32 *sector, QString *err) const;   // a directory's sector
    static dw::fs::Entry entry(const Entry &e);

private:
    bool find(const dw::fs::Path &node, quint32 *parent, Entry *e, QString *err) const;
    Image *m_img;
    AdfsNameRules m_names;
    bool m_flatten = false;
    bool m_shared = false;
};

// Everything an opened disc holds, the way the main window shows it: owns the Image and the volumes, and is the
// window's dw::app::Document as well as what the command-line program opens.
// mounts: ADFS ("ADFS", read-only on a hybrid) and DOS Plus ("DOS", $.DOS.DRIVE_C or the hybrid's FAT); "drive 0"
// and "drive 2" (DFS); "DOS" alone for a FAT floppy; "tape" alone for a tape image (DiskInfo::Tape: the Disc's
// staging is the TapeFile, not a container; read-only when its end is damaged, it holds data but no BBC Micro file, or
// the file can't be written); "ADFS" alone in group "Arc" for an Archimedes floppy (DiskInfo::Arc: ADFS D, E or F,
// Arc::Disc on the raw-opened image); "zip", "spark" or "arcfs" alone for an archive (always read-only, nothing to stage).
// Groups (the window's tabs): "ADFS", "DOS", "DFS", "Tape", "Arc", "Zip" (any archive).
class OpenedDisc : public dw::app::Document {
public:
    OpenedDisc();
    OpenedDisc(const OpenedDisc &) = delete;
    OpenedDisc &operator=(const OpenedDisc &) = delete;
    // The window's rules (step 5i; set before open): a disc nothing recognised is opened as ADFS, so that its problems
    // can be shown; a DFS side or a DOS partition that can't be read is left out instead of refusing the disc (a disc
    // with nothing readable stays open with no mounts); and a save lets only the volumes its changes touch veto it
    // (Disc::validateTouched). Without them (the command line): every mount is checked before a save (validateAll).
    void setWindowRules(bool on) { m_window = on; }
    // Opens path as info says (detectDisk / diskInfo of a detection candidate). Whatever was open is closed first;
    // when it fails nothing is open.
    bool open(const QString &path, const DiskInfo &info, QString *err);
    void close();
    dw::fs::Disc &disc() override { return m_disc; }
    const dw::fs::Disc &disc() const override { return m_disc; }
    Image &image() { return m_img; }
    const Image &image() const { return m_img; }
    const DiskInfo &info() const { return m_info; }
    // The checked save: every mount checked first (command line), or, with the window's rules, the volumes the
    // changes touch (DOS Plus by its region, DFS by any change; ADFS is always checked by Image::commit). Either way
    // the copy that replaces the file is read again and its DOS and DFS volumes checked, if the changes touched them.
    bool save(QString *err, bool backup = false);

    // The volumes as Acorn's own classes (never null: detached when the disc has none), and their mounts (-1: none).
    dw::fat::Volume &dos() const { return *m_dos; }
    dw::dfs::Disc &dfs(int side) const { return *m_dfs[side ? 1 : 0]; }
    int adfsMount() const;
    int dosMount() const;
    int dfsMount(int side) const;
    QString dfsDriveName(int side) const;            // "DFS drive 0" or 2, on an Atom disc "Atom drive 0": for messages
    int tapeMount() const;
    int arcMount() const;
    // An Archimedes floppy (DiskInfo::Arc): its disc (detached when the disc isn't one).
    Arc::Disc &arc() const { return *m_arc; }
    // A tape image (DiskInfo::Tape): the file and its cassette filing system volume (null when no tape is open).
    bool isTape() const { return m_tape.isOpen(); }
    const dw::tape::TapeFile &tape() const { return m_tape; }
    Acorn::CfsVolume *cfs() const { return m_cfs.get(); }
    // An archive (DiskInfo::isArchive: a zip, Spark or ArcFS file): its volume (null when none is open).
    bool isArchive() const { return m_archive != nullptr; }
    Acorn::ArchiveVolume *archive() const { return m_archive.get(); }
    int archiveMount() const;
    bool isZip() const { return m_info.kind == DiskInfo::Zip && isArchive(); }
    Acorn::ArchiveVolume *zip() const { return isZip() ? archive() : nullptr; }
    // The tape into another file, UEF compressed (gz) or not, with its staged changes, through the checked save; the
    // document goes on with the new file.
    bool saveTapeAs(const QString &path, bool gz, QString *err);
    // The window's checks after opening: a DOS or DFS volume that failed its check can be browsed but not changed.
    void setDosOk(bool ok) { m_dosOk = ok; }
    void setDfsOk(int side, bool ok) { m_dfsOk[side ? 1 : 0] = ok; }
    bool dosOk() const { return m_dosOk; }
    bool dfsOk(int side) const { return m_dfsOk[side ? 1 : 0]; }
    // An ADFS disc's DOS Plus partition is the file $.DOS.DRIVE_C: read it again from wherever the file is now (the
    // window does this at every refresh, as it always has), adding or removing the "DOS" mount as the file comes or
    // goes. True if the mounts changed.
    bool followDriveC();

    // dw::app::Document
    bool isOpen() const override { return m_img.isOpen() || m_tape.isOpen() || isArchive(); }
    QString path() const override { return isArchive() ? m_archive->file() : m_tape.isOpen() ? m_tape.path() : m_img.path(); }
    bool dirty() const override { return m_tape.isOpen() ? m_tape.hasPending() : m_img.dirty(); }
    bool save(bool backup, QString *err) override { return save(err, backup); }
    // The disc into another file. Of the same kind (or Kind::None): Image::moveToCopy, then the checked save into it.
    // Of another kind (a floppy only: convertible()): writeCopy with what is staged, then this document is the copy,
    // opened as detection reads it, its DOS and DFS volumes checked (dosOk / dfsOk).
    bool saveAs(const QString &path, dw::device::Kind kind, QString *err) override;

    // Save As into another kind of file (deliberate change 8) and acorndw convert go through this one function: the
    // disc written to out as `to` (raw, ImageDisk, standard or extended DSK; TeleDisk is never written), with what is
    // staged (withStaged) or as the file holds it, then opened again the way this program opens any image (verifyCopy:
    // the same kind of disc, a clean check) before it is put in place. A raw copy of a double-sided floppy is in
    // toSides' order ("interleaved" or "sequential"; empty: a raw file keeps its own order, any other is interleaved).
    // The document itself is unchanged. why (if given) says what kind of failure it was, for the command line's exit
    // codes: Unsupported (a hard disc, a side order where there is none), Failed (reading the disc) or Save (writing).
    enum class CopyFailure { None, Unsupported, Failed, Save };
    bool writeCopy(const QString &out, dw::device::Kind to, const QString &toSides, bool withStaged, QString *err,
                   CopyFailure *why = nullptr);
    // A floppy whose track layout is known (rawLayoutFor): it can be written as any of the kinds writeCopy makes.
    // Hard discs (and discs nothing recognised) can't: their Save As is a copy of the same kind.
    bool convertible(QString *why = nullptr) const;
    // A written copy, opened as the program opens any image (forceSeq as detectCandidates takes it): it must be the
    // same kind of disc (want) and pass its check.
    static bool verifyCopy(const QString &path, DiskInfo::Kind want, int forceSeq, QString *err);

    // Tools > Side order: stage a rewrite of the raw file in the other side order (done by save(), which then records
    // the file's new order in info()), or, with the order the file has, drop a staged one.
    bool setConvertSides(bool toSequential, QString *err) { return m_img.setConvertOnSave(toSequential, err); }
    bool convertPending() const { return m_img.convertPending(); }
    void revert() override;
    // Why a mount can't be changed, in the window's words; mount -1 asks about the image as a whole (and the ADFS
    // side of a hybrid).
    QString readOnlyWhy(int mount) const override;

private:
    dw::device::RawLayout mapLayout(DiskInfo::Kind kind);
    void reloadMounts();
    QStringList touchedErrors();                         // the checks before and after a save is written
    QStringList copyErrors(Image &saved) const;
    bool attachDosCopy(Image &saved, dw::fat::Volume *v, QString *err) const;
    bool openTape(const QString &path, QString *err);    // open()'s steps
    bool openArchive(DiskInfo::Kind kind, const QString &path, QString *err);
    bool mountVolumes(DiskInfo::Kind kind, QString *err);
    void mountDos(bool attached, bool nested);
    bool mountDfs(QString *err);
    bool mountArc(quint32 length, QString *err);
    void mountWhole(const QString &label, std::shared_ptr<dw::fs::Volume> volume, const QString &group);
    bool attachDriveC(QString *err);
    bool sameFiles(const dw::tape::TapeFile &written, QString *err) const;
    Image m_img;
    dw::tape::TapeFile m_tape;
    std::shared_ptr<Acorn::CfsVolume> m_cfs;
    std::shared_ptr<Acorn::ArchiveVolume> m_archive;
    DiskInfo m_info;
    bool m_window = false;
    QString m_tapeReadOnly;                              // why the tape can't be changed (empty: it can)
    bool m_dosOk = false, m_dfsOk[2] = {false, false};
    std::shared_ptr<dw::fat::Volume> m_dos;
    std::shared_ptr<dw::dfs::Disc> m_dfs[2];
    std::shared_ptr<Arc::Disc> m_arc;
    dw::fs::Disc m_disc;
};

} // namespace Adfs

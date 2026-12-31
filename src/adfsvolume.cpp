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
#include "adfsvolume.h"

#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QUuid>
#include <diskwrangler/device/hostfile.h>
#include <diskwrangler/device/sideorder.h>

#include <diskwrangler/fs/dfs/dfsvolume.h>
#include <diskwrangler/fs/fat/fatvolume.h>
#include <diskwrangler/fs/usage.h>

using dw::fs::AttrSpec;
using dw::fs::AttrValues;
using dw::fs::NodeKind;
using dw::fs::Path;

namespace Adfs {

static QString hex8(quint32 v) { return QString("%1").arg(v, 8, 16, QChar('0')).toUpper(); }

bool AdfsNameRules::valid(const QString &name, NodeKind kind, QString *why) const {
    if (kind == NodeKind::Namespace) { if (why) *why = "ADFS has no namespaces"; return false; }
    return isValidName(name, why);
}

dw::fs::Caps AdfsVolume::caps() const {
    dw::fs::Caps c;
    c.dirs = true;
    c.title = true;
    c.dates = true;                      // a stamped load/exec address carries one
    c.maxEntriesPerDir = MaxDirEntries;
    return c;
}

QVector<AttrSpec> AdfsVolume::fileAttrs() const {
    QVector<AttrSpec> v;
    for (const auto &f : {std::make_pair("read", "R"), std::make_pair("write", "W"), std::make_pair("locked", "L"),
                          std::make_pair("execute", "E")}) {
        AttrSpec a;
        a.key = f.first;
        a.label = f.second;
        a.type = AttrSpec::Bool;
        a.dirs = a.key == "locked";
        a.sample = "L";
        a.letter = f.second;                     // the command line's attribute letters, in attrLetterOrder()
        a.retroFamily = "acorn";
        a.retroKey = "access";
        v << a;
    }
    AttrSpec load;
    load.key = "load"; load.label = "Load"; load.type = AttrSpec::Hex; load.sample = "FFFF1900";
    load.retroFamily = "acorn"; load.retroKey = "load";
    AttrSpec exec = load;
    exec.key = "exec"; exec.label = "Exec"; exec.retroKey = "exec";
    AttrSpec type;
    type.key = "type"; type.label = "Type"; type.type = AttrSpec::Hex; type.bits = 12; type.editable = false; type.sample = "FFF";
    return v << load << exec << type;
}

// Acorn's access string reads L W R E (the order of the letters in a catalogue listing); the specs keep their own order.
QStringList AdfsVolume::attrLetterOrder() const { return {"locked", "write", "read", "execute"}; }

QVector<AttrSpec> AdfsVolume::volumeAttrs() const {
    AttrSpec title;
    title.key = "title"; title.label = "Title"; title.type = AttrSpec::Text; title.sample = "MMMMMMMMMM";
    AttrSpec boot;
    boot.key = "boot"; boot.label = "Boot option"; boot.type = AttrSpec::Choice;
    for (int i = 0; i < 4; ++i) boot.choices << bootOptionName(i);
    return {title, boot};
}

AttrValues AdfsVolume::volumeValues() const {
    Dir root;
    QString err;
    const QString t = m_img->readDir(RootSector, &root, &err) ? root.title() : QString();
    return {{"title", t}, {"boot", m_img->bootOption()}};
}

dw::fs::VolumeInfo AdfsVolume::info() const {
    dw::fs::VolumeInfo i;
    i.title = volumeValues().value("title").toString();
    i.total = qint64(m_img->totalSectors()) * SectorSize;
    i.free = qint64(m_img->freeSectors()) * SectorSize;
    i.largestFree = qint64(m_img->largestFreeRun()) * SectorSize;
    return i;
}

dw::fs::Entry AdfsVolume::entry(const Entry &e) {
    dw::fs::Entry x;
    x.name = e.name();
    x.kind = e.isDir() ? NodeKind::Dir : NodeKind::File;
    x.size = e.isDir() ? 0 : e.length;
    x.attrs = {{"read", e.flag(Entry::R)}, {"write", e.flag(Entry::W)}, {"locked", e.flag(Entry::L)}, {"execute", e.flag(Entry::E)}};
    if (!e.isDir()) {
        x.attrs["load"] = e.load;
        x.attrs["exec"] = e.exec;
        if (e.hasStamp()) { x.attrs["type"] = e.fileType(); x.modified = e.stamp(); }
    }
    return x;
}

bool AdfsVolume::dirSector(const Path &dir, quint32 *sector, QString *err) const {
    quint32 s = RootSector;
    for (const QString &part : dir.parts) {
        Dir d;
        if (!m_img->readDir(s, &d, err)) return false;
        const int i = d.indexOf(part);
        if (i < 0 || !d.entries[i].isDir()) { *err = "no such directory: " + dir.toString('.'); return false; }
        s = d.entries[i].sin;
    }
    *sector = s;
    return true;
}

bool AdfsVolume::find(const Path &node, quint32 *parent, Entry *e, QString *err) const {
    if (node.isRoot()) { *err = "$ itself"; return false; }
    Dir d;
    if (!dirSector(node.parent(), parent, err) || !m_img->readDir(*parent, &d, err)) return false;
    const int i = d.indexOf(node.name());
    if (i < 0) { *err = "not found: " + node.toString('.'); return false; }
    *e = d.entries[i];
    return true;
}

bool AdfsVolume::list(const Path &dir, QVector<dw::fs::Entry> *out, QString *err) const {
    quint32 s;
    Dir d;
    if (!dirSector(dir, &s, err) || !m_img->readDir(s, &d, err)) return false;
    out->clear();
    for (const Entry &e : std::as_const(d.entries)) out->append(entry(e));
    return true;
}

bool AdfsVolume::read(const Path &file, QByteArray *out, QString *err) const {
    quint32 p;
    Entry e;
    if (!find(file, &p, &e, err)) return false;
    if (e.isDir()) { *err = file.toString('.') + " is a directory"; return false; }
    return m_img->readFile(e, out, err);
}

static quint8 flagsOf(const AttrValues &a, quint8 base) {
    auto bit = [&](const char *k, quint8 f) {
        if (a.contains(k)) base = a.value(k).toBool() ? quint8(base | f) : quint8(base & ~f);
    };
    bit("read", FlagR);
    bit("write", FlagW);
    bit("locked", FlagL);
    bit("execute", FlagE);
    return base;
}

static quint8 flagsOf(const Entry &e) {
    return quint8((e.flag(Entry::R) ? FlagR : 0) | (e.flag(Entry::W) ? FlagW : 0) | (e.flag(Entry::L) ? FlagL : 0) |
                  (e.flag(Entry::E) ? FlagE : 0));
}

bool AdfsVolume::write(const Path &dir, const QString &name, const QByteArray &data, const AttrValues &a,
                       const QDateTime &, bool replace, QString *err) {
    quint32 s;
    if (!dirSector(dir, &s, err)) return false;
    return m_img->addFile(s, name, data, a.value("load").toUInt(), a.value("exec").toUInt(), flagsOf(a, FlagR | FlagW),
                          replace, err);
}

bool AdfsVolume::mkdir(const Path &dir, const QString &name, QString *err) {
    quint32 s;
    return dirSector(dir, &s, err) && m_img->makeDir(s, name, err);
}

bool AdfsVolume::remove(const Path &node, QString *err) {
    quint32 p;
    Entry e;
    return find(node, &p, &e, err) && m_img->deleteEntry(p, e.name(), err);
}

bool AdfsVolume::rename(const Path &from, const Path &to, QString *err) {
    if (from.parent() != to.parent()) { *err = "moving between directories is not supported yet"; return false; }
    quint32 p;
    Entry e;
    if (!find(from, &p, &e, err)) return false;
    Entry u = e;
    u.setName(to.name());
    return m_img->replaceEntry(p, e.name(), u, err);
}

bool AdfsVolume::setAttrs(const Path &node, const AttrValues &a, QString *err) {
    quint32 p;
    Entry e;
    if (!find(node, &p, &e, err)) return false;
    Entry u = e;
    const quint8 f = flagsOf(a, flagsOf(e));
    u.setFlag(Entry::R, f & FlagR);
    u.setFlag(Entry::W, f & FlagW);
    u.setFlag(Entry::L, f & FlagL);
    u.setFlag(Entry::E, f & FlagE);
    if (!e.isDir()) {
        u.load = a.value("load", e.load).toUInt();
        u.exec = a.value("exec", e.exec).toUInt();
    }
    return m_img->replaceEntry(p, e.name(), u, err);
}

bool AdfsVolume::setVolumeAttrs(const AttrValues &a, QString *err) {
    for (auto it = a.begin(); it != a.end(); ++it) {
        if (it.key() == "title") { if (!m_img->setDiscTitle(it.value().toString(), err)) return false; }
        else if (it.key() == "boot") { if (!m_img->setBootOption(it.value().toInt(), err)) return false; }
        else { *err = "ADFS discs have no " + it.key(); return false; }
    }
    return true;
}

QMap<QString, QJsonObject> AdfsVolume::toRetro(const dw::fs::Entry &e) const {
    QJsonObject a;
    if (!e.isDir()) {
        a["load"] = hex8(e.attrs.value("load").toUInt());
        a["exec"] = hex8(e.attrs.value("exec").toUInt());
    }
    QString s;                           // as Acorn Disk Wrangler's drag-out writes it: L W R E
    if (e.attrs.value("locked").toBool()) s += 'L';
    if (e.attrs.value("write").toBool()) s += 'W';
    if (e.attrs.value("read").toBool()) s += 'R';
    if (e.attrs.value("execute").toBool()) s += 'E';
    a["access"] = s;
    return {{"acorn", a}};
}

AttrValues AdfsVolume::fromRetro(const QMap<QString, QJsonObject> &families, NodeKind kind) const {
    AttrValues v;
    const QJsonObject a = families.value("acorn");
    if (kind == NodeKind::File)
        for (const char *k : {"load", "exec"}) {
            bool ok = false;
            const quint32 n = a.value(k).toString().toUInt(&ok, 16);
            if (ok) v[k] = n;
        }
    if (a.contains("access")) {          // case-sensitive: lower case letters are the public access
        const QString s = a.value("access").toString();
        v["read"] = s.contains('R');
        v["write"] = s.contains('W');
        v["locked"] = s.contains('L');
        v["execute"] = s.contains('E');
    } else {
        v["read"] = v["write"] = true;
        bool ro = false;                 // any family's "readonly" (fat, cpm)
        for (auto f = families.begin(); f != families.end(); ++f) ro = ro || f.value().value("readonly").toBool();
        v["locked"] = ro;
    }
    return v;
}

dw::fs::Placement AdfsVolume::placeIncoming(const dw::TransferItem &item, const Path &targetDir) const {
    dw::fs::Placement p;
    p.dir = targetDir;
    if (item.sourceFs != "dfs" || item.isDir) {
        p.name = sanitizeName(item.name);
        return p;
    }
    QChar letter;
    QString name;
    dw::dfs::splitName(item.name, &letter, &name);
    const dw::dfs::LetterPlace lp =
        dw::dfs::placeLetter(letter, name, m_flatten, [](QChar ch) { return isValidNameChar(ch); });
    if (lp.how == dw::dfs::LetterPlace::Subdir) p.dir = targetDir.child(lp.subdir);
    p.name = sanitizeName(lp.name);
    p.warning = lp.warning;
    return p;
}

bool AdfsVolume::parsePath(const QString &text, Path *out, QString *err) const {
    QString t = text.trimmed();
    *out = Path();
    if (t.isEmpty() || t == "/" || t == "$") return true;
    if (t.startsWith("$.")) t = t.mid(2);
    else if (t.startsWith('$')) { *err = "a path starts $. or is just the name: " + text; return false; }
    const QStringList parts = t.split('.');
    for (const QString &p : parts)
        if (p.isEmpty()) { *err = "empty name in the path: " + text; return false; }
    out->parts = parts;
    return true;
}

// ------------------------------------------------------------------------------------------------ the disc map

bool AdfsVolume::usage(dw::fs::UsageSink *sink, QString *err) const {
    using dw::fs::Use;
    if (!m_img->isAdfs()) { *err = "not an ADFS disc"; return false; }
    dw::device::Linear &lin = m_img->linear();
    // Only sectors both the map and the disc have: a hybrid's map claims more than the file holds.
    const quint32 n = quint32(qMin<quint64>(m_img->totalSectors(), m_img->fullSize() / SectorSize));
    QVector<bool> said(int(n), false);
    auto mark = [&](quint32 start, quint32 count, Use u, int owner) {
        if (start >= n || count == 0) return;
        count = qMin(count, n - start);
        sink->mark(lin, qint64(start) * SectorSize, qint64(count) * SectorSize, u, owner, start, SectorSize);
        for (quint32 i = start; i < start + count; ++i) said[int(i)] = true;
    };
    mark(0, 2, Use::Map, -1);
    QSet<quint32> seen;
    std::function<void(quint32, const Path &, int)> walk = [&](quint32 sector, const Path &path, int depth) {
        if (depth > 64 || seen.contains(sector)) return;
        seen.insert(sector);
        mark(sector, DirSectors, Use::Directory, sink->owner(path, path.isRoot() ? QString("$") : QString()));
        Dir d;
        QString e;
        if (!m_img->readDir(sector, &d, &e)) return;
        for (const Entry &en : std::as_const(d.entries)) {
            const Path p = path.child(en.name());
            if (en.isDir()) walk(en.sin, p, depth + 1);
            else mark(en.sin, sectorsFor(en.length), Use::File, sink->owner(p));
        }
    };
    walk(RootSector, Path(), 0);
    if (m_shared) return true;                    // the hybrid: the rest is DOS Plus's
    for (const FsMap::Run &r : m_img->fsMap().runs) {
        if (r.start >= n) continue;
        const quint32 len = qMin(r.len, n - r.start);
        sink->markFree(lin, qint64(r.start) * SectorSize, qint64(len) * SectorSize, {}, -1, r.start, SectorSize);
        for (quint32 i = r.start; i < r.start + len; ++i) said[int(i)] = true;
    }
    for (quint32 i = 0; i < n;) {                 // used in the map, but no file or directory has it
        if (said[int(i)]) { ++i; continue; }
        quint32 j = i;
        while (j < n && !said[int(j)]) ++j;
        sink->mark(lin, qint64(i) * SectorSize, qint64(j - i) * SectorSize, Use::Lost, -1, i, SectorSize);
        i = j;
    }
    return true;
}

bool AdfsVolume::eraseDeleted(dw::fs::WipeResult *r, QString *err) {
    if (m_shared) return true;                    // the hybrid's ADFS is never changed
    return m_img->eraseDirSlack(&r->entries, err);
}

QString AdfsVolume::displayPath(const Path &p) const { return p.isRoot() ? QString("$") : "$." + p.parts.join('.'); }

// ------------------------------------------------------------------ OpenedDisc

OpenedDisc::OpenedDisc() : m_dos(std::make_shared<dw::fat::Volume>()), m_arc(std::make_shared<Arc::Disc>()) {
    m_dfs[0] = std::make_shared<dw::dfs::Disc>();
    m_dfs[1] = std::make_shared<dw::dfs::Disc>();
    // The checks the main window ran before a save (step 5i: moved here, so the command line has them too). Image's
    // commit checks ADFS itself; a DOS Plus or DFS volume the changes touch vetoes the save with its own errors ...
    m_img.setExtraValidator([this] { return touchedErrors(); });
    // ... and the copy about to replace the file is checked the same way, its volumes read from the copy itself
    m_img.setReopenValidator([this](Image &saved) { return copyErrors(saved); });
}

QStringList OpenedDisc::touchedErrors() {
    QStringList out;
    QVector<dw::fs::Report> per;
    m_disc.validateTouched(&per);
    for (int i = 0; i < m_disc.mounts().size() && i < per.size(); ++i) {
        const QString g = m_disc.mounts()[i].group;
        const QString p = g == "DOS" ? QString("DOS partition: ")
                        : g == "DFS" ? dfsDriveName(i == dfsMount(1) ? 1 : 0) + ": "
                        : g == "Arc" ? Arc::formatName(m_arc->format()) + ": " : QString();
        if (!p.isEmpty()) for (const QString &e : std::as_const(per[i].errors)) out << p + e;
    }
    return out;
}

// A volume of the saved copy: why it couldn't be read, or what its check found.
template <class V>
static QStringList volumeErrors(bool attached, const QString &err, V &volume, const QString &prefix) {
    QStringList out;
    const QStringList errors = attached ? volume.check().errors : QStringList{err};
    for (const QString &e : errors) out << prefix + e;
    return out;
}

// The volumes the changes touched, attached to the saved copy and checked.
QStringList OpenedDisc::copyErrors(Image &saved) const {
    QStringList out;
    QString err;
    const auto touched = [this](int mount) { return mount >= 0 && m_disc.mounts()[mount].touched(); };
    if (touched(dosMount())) {
        dw::fat::Volume v;
        const bool ok = attachDosCopy(saved, &v, &err);
        out << volumeErrors(ok, err, v, "DOS partition: ");
    }
    for (int s = 0; s < 2; ++s) {
        if (!touched(dfsMount(s))) continue;
        dw::dfs::Disc d;
        const bool ok = d.attach(&saved, s, m_info.dfs, &err);
        out << volumeErrors(ok, err, d, dfsDriveName(s) + ": ");
    }
    if (touched(arcMount())) {                        // ADFS D, E, F: the copy attached and checked whole
        Arc::Disc d;
        const bool ok = d.attach(&saved.linear(), m_arc->size(), &err);
        out << volumeErrors(ok, err, d, Arc::formatName(m_arc->format()) + ": ");
    }
    return out;
}

// The saved copy's DOS volume, read as the disc's was.
bool OpenedDisc::attachDosCopy(Image &saved, dw::fat::Volume *v, QString *err) const {
    const auto sin = m_dos->sin();
    const auto length = m_dos->length();
    switch (m_info.kind) {
    case DiskInfo::AdfsDosHybrid: return v->attachFormat(&saved, sin, length, dw::fat::FmtAcorn640, err);
    case DiskInfo::DosAcorn800: return v->attachFormat(&saved, sin, length, dw::fat::FmtAcorn800, err);
    case DiskInfo::DosPc:
        if (m_info.dosFromTable) return v->attachFormat(&saved, sin, length, m_info.dosFormat, err);
        break;
    default: break;
    }
    return v->attach(&saved, sin, length, err);
}

void OpenedDisc::close() {
    m_disc.clearMounts();
    m_disc.setContainer(nullptr);
    m_dos->detach();
    m_dfs[0]->detach();
    m_dfs[1]->detach();
    m_arc->detach();
    m_dosOk = m_dfsOk[0] = m_dfsOk[1] = false;
    m_info = DiskInfo();
    m_img.close();
    m_cfs.reset();
    m_tape.close();
    m_tapeReadOnly.clear();
    m_archive.reset();
}

int OpenedDisc::tapeMount() const {
    for (int i = 0; i < m_disc.mounts().size(); ++i) if (m_disc.mounts()[i].group == "Tape") return i;
    return -1;
}

int OpenedDisc::archiveMount() const { return isArchive() ? 0 : -1; }

int OpenedDisc::arcMount() const {
    for (int i = 0; i < m_disc.mounts().size(); ++i) if (m_disc.mounts()[i].group == "Arc") return i;
    return -1;
}

int OpenedDisc::adfsMount() const {
    for (int i = 0; i < m_disc.mounts().size(); ++i) if (m_disc.mounts()[i].group == "ADFS") return i;
    return -1;
}

int OpenedDisc::dosMount() const {
    for (int i = 0; i < m_disc.mounts().size(); ++i) if (m_disc.mounts()[i].group == "DOS") return i;
    return -1;
}

QString OpenedDisc::dfsDriveName(int side) const {
    return QString(m_info.dfs.atom ? "Atom drive %1" : "DFS drive %1").arg(side * 2);
}

int OpenedDisc::dfsMount(int side) const {
    const QString label = QString("drive %1").arg(side ? 2 : 0);
    for (int i = 0; i < m_disc.mounts().size(); ++i)
        if (m_disc.mounts()[i].group == "DFS" && m_disc.mounts()[i].label == label) return i;
    return -1;
}

// $.DOS.DRIVE_C, attached as the "DOS" mount (an ADFS disc's DOS Plus partition)
bool OpenedDisc::attachDriveC(QString *err) {
    Dir root, dosDir;
    const int i = m_img.readDir(RootSector, &root, err) ? root.indexOf("DOS") : -1;
    const int j = i >= 0 && root.entries[i].isDir() && m_img.readDir(root.entries[i].sin, &dosDir, err)
                      ? dosDir.indexOf("DRIVE_C") : -1;
    return j >= 0 && !dosDir.entries[j].isDir() && m_dos->attach(&m_img, dosDir.entries[j].sin, dosDir.entries[j].length, err);
}

bool OpenedDisc::open(const QString &path, const DiskInfo &info, QString *err) {
    close();
    m_info = info;
    DiskInfo::Kind kind = info.kind;
    if (kind == DiskInfo::Unknown && m_window) kind = DiskInfo::Adfs;      // opened as ADFS, so its problems are shown
    switch (kind) {
    case DiskInfo::Unknown: case DiskInfo::AdfsNewMap: case DiskInfo::AcornCpm: case DiskInfo::TorchCpn:
    case DiskInfo::ForeignTape:
        *err = info.description.isEmpty() ? QString("not a disc this program opens")
                                          : info.description + ": not opened here";
        m_info = DiskInfo();
        return false;
    case DiskInfo::Tape: return openTape(path, err);
    case DiskInfo::Zip: case DiskInfo::SparkArchive: case DiskInfo::ArcFsArchive: return openArchive(kind, path, err);
    default: break;
    }
    const bool raw = kind == DiskInfo::Dfs || kind == DiskInfo::DosPc || kind == DiskInfo::DosAcorn800 ||
                     kind == DiskInfo::Arc;
    if (!(raw ? m_img.openRaw(path, info.fullSize, err, info.sides)
              : m_img.open(path, err, kind == DiskInfo::AdfsDosHybrid ? info.fullSize : 0, info.sides))) {
        close();
        return false;
    }
    m_disc.setContainer(&m_img.container());
    QString e;
    if (!mountVolumes(kind, &e)) { *err = e; close(); return false; }
    if (m_disc.mounts().isEmpty() && !m_window) {
        *err = "nothing on the disc could be read: " + e;
        close();
        return false;
    }
    m_disc.setMapLayout(mapLayout(kind));
    return true;
}

// The Disc's transactions stage on the tape file.
bool OpenedDisc::openTape(const QString &path, QString *err) {
    if (!m_tape.open(path, err)) { close(); return false; }
    m_disc.setStaged(&m_tape);
    m_cfs = std::make_shared<Acorn::CfsVolume>(&m_tape);
    if (!m_tape.readOnlyWhy().isEmpty()) m_tapeReadOnly = "the end of the file is damaged: " + m_tape.readOnlyWhy();
    else if (m_cfs->tapeRead().files() == 0 && !m_cfs->tapeRead().items.isEmpty())
        m_tapeReadOnly = "nothing on it is a BBC Micro file, so it may be another machine's tape";
    else if (!QFileInfo(path).isWritable()) m_tapeReadOnly = "the tape file can't be written";
    m_tape.setWritable(m_tapeReadOnly.isEmpty());
    m_disc.addMount({"tape", m_cfs, !m_tapeReadOnly.isEmpty(), m_tapeReadOnly, "Tape"});
    return true;
}

bool OpenedDisc::openArchive(DiskInfo::Kind kind, const QString &path, QString *err) {
    std::shared_ptr<Acorn::ArchiveVolume> archive;
    bool opened = false;
    if (kind == DiskInfo::Zip) {
        auto zip = std::make_shared<Acorn::ZipVolume>();
        opened = zip->open(path, err);
        archive = zip;
    } else {
        auto riscos = std::make_shared<Acorn::RiscosVolume>();
        opened = riscos->open(path, err);
        archive = riscos;
    }
    if (!opened) { close(); return false; }
    m_archive = archive;
    m_disc.setStaged(nullptr);
    m_disc.addMount({m_archive->fsId(), m_archive, true, m_archive->readOnlyWhy(), "Zip"});
    const QString name = m_archive->kindName();
    const int files = m_archive->files();
    m_info.description = QString("%1: %2 file%3").arg(name.left(1).toUpper() + name.mid(1)).arg(files).arg(files == 1 ? "" : "s");
    if (m_archive->acornFiles()) m_info.description += ", with Acorn addresses";
    return true;
}

// The opened image's volumes. False: one that must be read can't be (err). A volume left out instead leaves its reason
// in err too, for a disc on which there is nothing else.
bool OpenedDisc::mountVolumes(DiskInfo::Kind kind, QString *err) {
    const quint32 len = quint32(m_img.fullSize());
    switch (kind) {
    case DiskInfo::Adfs:
        m_disc.addMount({"ADFS", std::make_shared<AdfsVolume>(&m_img), !m_img.editable(),
                         m_img.editable() ? QString() : QString("read-only"), "ADFS"});
        mountDos(attachDriveC(err), true);       // the DOS Plus partition, $.DOS.DRIVE_C: its map replaces the file's
        return true;
    case DiskInfo::AdfsDosHybrid:
        m_img.setAdfsLocked(true);
        m_disc.addMount({"ADFS", std::make_shared<AdfsVolume>(&m_img, true), true,
                         "the ADFS side of a hybrid disc", "ADFS"});
        mountDos(m_dos->attachFormat(&m_img, 0, len, dw::fat::FmtAcorn640, err), false);
        return true;
    case DiskInfo::DosAcorn800:
        mountDos(m_dos->attachFormat(&m_img, 0, len, dw::fat::FmtAcorn800, err), false);
        return true;
    case DiskInfo::DosPc:
        mountDos(m_info.dosFromTable ? m_dos->attachFormat(&m_img, 0, len, m_info.dosFormat, err)
                                     : m_dos->attach(&m_img, 0, len, err), false);
        return true;
    case DiskInfo::Dfs: return mountDfs(err);
    case DiskInfo::Arc: return mountArc(len, err);
    default: return true;
    }
}

// attached: whether the DOS volume could be read; if not, it is left out. nested: it lies in a file of the ADFS volume.
void OpenedDisc::mountDos(bool attached, bool nested) {
    if (!attached) { m_dos->detach(); return; }
    dw::fs::Disc::Mount m("DOS", std::make_shared<dw::fat::FsVolume>(m_dos), false, QString(), "DOS");
    m.nested = nested;
    m.touched = [this] { return m_img.pendingTouches(m_dos->sin(), sectorsFor(m_dos->length())); };
    m_disc.addMount(m);
}

// Any change to the image counts as one to this volume.
void OpenedDisc::mountWhole(const QString &label, std::shared_ptr<dw::fs::Volume> volume, const QString &group) {
    dw::fs::Disc::Mount m(label, volume, false, QString(), group);
    m.touched = [this] { return m_img.pendingTouches(0, quint32(m_img.fullSize() / SectorSize)); };
    m_disc.addMount(m);
}

bool OpenedDisc::mountDfs(QString *err) {
    for (int s = 0; s < (m_info.dfs.doubleSided ? 2 : 1); ++s) {
        const QString drive = QString("drive %1").arg(s * 2);
        QString e;
        if (m_dfs[s]->attach(&m_img, s, m_info.dfs, &e)) {
            mountWhole(drive, std::make_shared<dw::dfs::Volume>(m_dfs[s]), "DFS");
            continue;
        }
        m_dfs[s]->detach();
        *err = m_window ? e : drive + ": " + e;
        if (!m_window) return false;             // (the window shows the side that can be read)
    }
    return true;
}

// ADFS D, E, F (series arc-1, written since arc-2)
bool OpenedDisc::mountArc(quint32 length, QString *err) {
    QString e;
    if (!m_arc->attach(&m_img.linear(), length, &e)) {
        *err = Arc::formatName(m_info.arcFormat) + ": " + e;
        return false;
    }
    mountWhole("ADFS", std::make_shared<Arc::ArcVolume>(m_arc.get()), "Arc");
    return true;
}

// How the disc map draws a raw file (it has no tracks of its own): an Acorn double-sided floppy by its side order's
// tracks (1024-byte sectors on DOS Plus 800K and ADFS D, E, F); DFS 10 and ADFS 16 sectors of 256 bytes a track; a PC disc by its boot sector's geometry. Sector IDs from 0
// (Acorn's), from 1 on a PC disc. A hard disc, or
// anything else, gets the core's own rows.
dw::device::RawLayout OpenedDisc::mapLayout(DiskInfo::Kind kind) {
    dw::device::RawLayout l;
    if (m_img.containerKind() != dw::device::Kind::Raw) return l;
    const quint64 size = m_img.fullSize();
    const dw::device::SideOrder &so = m_img.sideLayout();
    l.seclen = SectorSize;
    l.firstId = kind == DiskInfo::DosPc ? 1 : 0;  // Acorn's floppies number their sectors from 0, a PC's from 1
    if (so.doubleSided()) {
        if (kind == DiskInfo::DosAcorn800 || kind == DiskInfo::Arc) l.seclen = 1024;   // ADFS D, E, F too
        l.sectrk = int(so.trackBytes / quint32(l.seclen));
        l.cyls = int(so.cylinders);
        l.heads = 2;
        l.sideBySide = so.sequential;
        return l;
    }
    switch (kind) {
    case DiskInfo::Dfs: l.sectrk = 10; break;
    case DiskInfo::Adfs: if (size <= 655360) l.sectrk = 16; break;
    case DiskInfo::DosPc: {
        QByteArray b;
        QString e;
        if (!m_img.linear().read(0, 512, &b, &e) || b.size() < 512) break;
        const int bps = quint8(b[11]) | quint8(b[12]) << 8, spt = quint8(b[24]) | quint8(b[25]) << 8,
                  heads = quint8(b[26]) | quint8(b[27]) << 8;
        if (bps < 128 || spt < 1 || spt > 63 || heads < 1 || heads > 2 || size % (quint64(bps) * spt * heads)) break;
        l.seclen = bps;
        l.sectrk = spt;
        l.heads = heads;
        l.cyls = int(size / (quint64(bps) * spt * heads));
        return l;
    }
    default: break;
    }
    if (l.sectrk == 0) return dw::device::RawLayout();
    l.cyls = int((size + quint64(l.sectrk) * l.seclen - 1) / (quint64(l.sectrk) * l.seclen));
    return l;
}

bool OpenedDisc::followDriveC() {
    if (m_tape.isOpen() || !m_img.isOpen() || !m_img.isAdfs() || m_info.kind == DiskInfo::AdfsDosHybrid) return false;
    QString e;
    const bool have = attachDriveC(&e);           // read again, as the window always has
    const int m = dosMount();
    if (have == (m >= 0)) return false;
    if (have) {
        dw::fs::Disc::Mount d("DOS", std::make_shared<dw::fat::FsVolume>(m_dos), false, QString(), "DOS");
        d.nested = true;
        d.touched = [this] { return m_img.pendingTouches(m_dos->sin(), sectorsFor(m_dos->length())); };
        m_disc.addMount(d);
    } else {
        m_dos->detach();
        m_disc.mounts().remove(m);
    }
    return true;
}

void OpenedDisc::reloadMounts() {
    QString re;
    for (const auto &m : std::as_const(m_disc.mounts()))
        if (m.vol) m.vol->reload(&re);
}

bool OpenedDisc::save(QString *err, bool backup) {
    if (isArchive()) { *err = m_archive->readOnlyWhy(); return false; }
    if (m_tape.isOpen()) {                        // the checked save (commitWith checks the tape first), read back
        if (!m_tape.hasPending()) return true;
        dw::tape::TapeFile::SaveOptions o;
        o.backup = backup;
        o.verify = [this](dw::tape::TapeFile &w, QString *e) { return sameFiles(w, e); };
        const bool ok = m_disc.commitWith([&](QString *e) { return m_tape.commit(o, e); }, err);
        reloadMounts();
        return ok;
    }
    // Adfs::Image keeps its own saving sequence (the map checks, padding, the side-order conversion, the
    // changed-on-disc refusal, and the checks above); the command line checks every mount first
    if (!m_window) {
        const dw::fs::Report r = m_disc.validateAll();
        if (!r.ok()) { *err = "The disc failed its check, so NOTHING was written.\n\n" + r.errors.join("\n"); return false; }
    }
    Report post;
    const bool converting = m_img.convertPending();
    const bool ok = m_img.commit(err, backup, &post);
    if (converting && !m_img.convertPending()) m_info.sides = m_img.sideLayout();   // the file's side order changed
    reloadMounts();
    return ok;
}

bool OpenedDisc::saveAs(const QString &path, dw::device::Kind kind, QString *err) {
    if (isArchive()) { *err = m_archive->readOnlyWhy(); return false; }
    if (m_tape.isOpen()) return saveTapeAs(path, m_tape.gzip(), err);   // UEF as it was opened (gzip or not)
    if (kind == dw::device::Kind::None || kind == m_img.containerKind()) return m_img.moveToCopy(path, err) && save(err, false);
    if (!writeCopy(path, kind, QString(), true, err)) return false;
    DiskInfo unknown;
    const dw::fs::Verdict v = detectCandidates(path, -1, &unknown);
    if (!open(path, v.bestCandidate() ? diskInfo(*v.bestCandidate()) : unknown, err)) return false;
    m_dosOk = m_dos->attached() && m_dos->check().ok();
    for (int s = 0; s < 2; ++s) m_dfsOk[s] = m_dfs[s]->attached() && m_dfs[s]->check().ok();
    return true;
}

// The files a written tape holds, read again, are the files of the tape in memory: names, addresses, flags and data,
// in order.
bool OpenedDisc::sameFiles(const dw::tape::TapeFile &written, QString *err) const {
    const Acorn::Cfs::Tape a = Acorn::Cfs::read(dw::tape::pieces(m_tape)), b = Acorn::Cfs::read(dw::tape::pieces(written));
    bool same = a.items.size() == b.items.size();
    for (int i = 0; same && i < a.items.size(); ++i) {
        const Acorn::Cfs::File &x = a.items[i].file, &y = b.items[i].file;
        same = a.items[i].type == b.items[i].type && x.name == y.name && x.load == y.load && x.exec == y.exec &&
               x.flag == y.flag && x.data == y.data && x.blocks == y.blocks && x.problems == y.problems;
    }
    if (!same) *err = "the tape written doesn't hold the same files when read back";
    return same;
}

bool OpenedDisc::saveTapeAs(const QString &path, bool gz, QString *err) {
    if (!m_tape.isOpen()) { *err = "no tape"; return false; }
    const dw::fs::Report r = m_disc.validateAll();
    if (!r.ok()) { *err = "The tape failed its check, so NOTHING was written.\n\n" + r.errors.join("\n"); return false; }
    if (!m_tape.saveAs(path, gz, err, [this](dw::tape::TapeFile &w, QString *e) { return sameFiles(w, e); })) return false;
    // the new file may be writable where the old one wasn't
    if (m_tapeReadOnly == "the tape file can't be written" && QFileInfo(path).isWritable()) {
        m_tapeReadOnly.clear();
        m_tape.setWritable(true);
        m_disc.mounts()[tapeMount()].readOnly = false;
        m_disc.mounts()[tapeMount()].readOnlyWhy.clear();
    }
    reloadMounts();
    return true;
}

bool OpenedDisc::convertible(QString *why) const {
    dw::device::RawLayout l;
    QString w;
    if (!m_img.isOpen()) w = m_tape.isOpen() ? "a tape is not a disc" : isArchive() ? m_archive->aKind() + " is not a disc" : "no disc";
    else if (rawLayoutFor(m_info, &l, &w)) return true;
    if (why) *why = w;
    return false;
}

bool OpenedDisc::verifyCopy(const QString &path, DiskInfo::Kind want, int forceSeq, QString *err) {
    DiskInfo unknown;
    const dw::fs::Verdict v = detectCandidates(path, forceSeq, &unknown);
    if (v.action != dw::fs::Verdict::Open && v.action != dw::fs::Verdict::Ask) { *err = "the copy isn't recognised as the same kind of disc"; return false; }
    const DiskInfo info = diskInfo(*v.bestCandidate());
    if (info.kind != want) { *err = "the copy is read as " + info.description + ", not as the original kind of disc"; return false; }
    OpenedDisc d;
    if (!d.open(path, info, err)) return false;
    const dw::fs::Report r = d.disc().validateAll();
    if (!r.ok()) { *err = "the copy fails its check: " + r.errors.join("; "); return false; }
    return true;
}

static QString tempBeside(const QString &file) {
    const QFileInfo fi(file);
    return fi.absoluteDir().filePath(QString(".dwconv-%1-%2").arg(QUuid::createUuid().toString(QUuid::Id128).left(8), fi.fileName()));
}

// Moved here from acorndw's convert (src/cli/backend.cpp) in step 5j, so that the window's Save As makes the same bytes.
bool OpenedDisc::writeCopy(const QString &out, dw::device::Kind to, const QString &toSides, bool withStaged, QString *err,
                           CopyFailure *whyFail) {
    using dw::device::Kind;
    CopyFailure dummy;
    CopyFailure &fail = whyFail ? *whyFail : dummy;
    fail = CopyFailure::None;
    auto no = [&](CopyFailure f, const QString &e) { fail = f; *err = e; return false; };
    const DiskInfo &info = m_info;
    if (m_tape.isOpen()) return no(CopyFailure::Unsupported, "a tape can't be converted into a disc image: copy its files instead");
    const Kind from = m_img.container().kind();
    if (!m_img.isOpen()) return no(CopyFailure::Failed, "no disc");
    if (to == Kind::None) to = from;
    if (to == Kind::Td0) return no(CopyFailure::Unsupported, "TeleDisk files can be read but not written");
    if (!toSides.isEmpty() && !info.sides.doubleSided()) return no(CopyFailure::Unsupported, "only a double-sided floppy has a side order");
    if (toSides == "sequential" && info.kind == DiskInfo::Arc) return no(CopyFailure::Unsupported, "an Archimedes floppy image is always in disc-address order, its sides interleaved");
    if (!toSides.isEmpty() && to != Kind::Raw) return no(CopyFailure::Unsupported, "a side order belongs to a raw image: the other containers record where every track is");
    const bool sequentialOut = toSides == "sequential";
    const int forceSeq = to == Kind::Raw && info.sides.doubleSided() ? (toSides.isEmpty() ? 0 : sequentialOut ? 1 : 0) : -1;
    dw::device::Container x = m_img.container();
    if (!withStaged) x.discardPending();
    QString why;
    if (to != Kind::Raw) {
        if (from == Kind::Raw) {                                     // give the raw bytes their tracks
            dw::device::RawLayout l;
            if (!rawLayoutFor(info, &l, &why)) return no(CopyFailure::Unsupported, why);
            x.setRawPadding(qint64(info.fullSize), char(0));
            if (!x.setRawLayout(l, err)) { fail = CopyFailure::Failed; return false; }
        }
        const DiskInfo::Kind want = info.kind;
        if (!x.saveAs(out, to, err, [&](dw::device::Container &w, QString *e) { return verifyCopy(w.path(), want, -1, e); })) {
            fail = CopyFailure::Save;
            return false;
        }
        return true;
    }
    // the stored bytes (interleaved), padded to the disc's full size, in the side order asked for
    const qint64 n = x.storedSize(&why);
    if (n <= 0) return no(CopyFailure::Unsupported, "this container can't be written as a raw image: " + why);
    QByteArray bytes;
    if (!x.readStored(0, n, &bytes, err)) { fail = CopyFailure::Failed; return false; }
    if (quint64(bytes.size()) < info.fullSize) bytes.append(QByteArray(int(info.fullSize - quint64(bytes.size())), char(0)));
    if (from == Kind::Raw && info.sides.sequential) {            // the raw file is sequential: the stored bytes are too
        if (!sequentialOut && !toSides.isEmpty()) bytes = dw::device::reorderSides(bytes, info.sides, false);
    } else if (info.sides.doubleSided() && sequentialOut) {
        bytes = dw::device::reorderSides(bytes, info.sides, true);
    }
    const QString tmp = tempBeside(out);
    QFile f(tmp);
    if (!f.open(QIODevice::WriteOnly) || !dw::writeAll(f, bytes)) {
        *err = QString("cannot write %1: %2").arg(out, f.errorString());
        QFile::remove(tmp);
        fail = CopyFailure::Save;
        return false;
    }
    f.close();
    if (!verifyCopy(tmp, info.kind, forceSeq, err)) { QFile::remove(tmp); fail = CopyFailure::Save; return false; }
    if (!dw::moveOnto(tmp, out)) { QFile::remove(tmp); return no(CopyFailure::Save, "cannot write " + out); }
    return true;
}

void OpenedDisc::revert() {
    if (m_tape.isOpen()) { m_disc.revert(); return; }
    m_img.revert();
    reloadMounts();
}

QString OpenedDisc::readOnlyWhy(int mount) const {
    if (m_tape.isOpen()) return m_tapeReadOnly;
    if (isArchive()) return m_archive->readOnlyWhy();
    if (!m_img.isOpen()) return "no disc";
    if (!m_img.editable())
        return m_img.isAdfs() && !m_img.openReport().ok() ? "the free space map or directories are damaged (Tools > Check disc)"
               : m_img.containerKind() == dw::device::Kind::Td0 ? "TeleDisk images can only be read"
                                                                : "the image file can't be written";
    if (mount >= 0 && mount == dosMount()) return m_dosOk ? QString() : "the DOS volume has errors (Tools > Check disc)";
    if (mount >= 0 && mount == arcMount()) return m_disc.mounts()[mount].readOnlyWhy;
    for (int s = 0; s < 2; ++s)
        if (mount >= 0 && mount == dfsMount(s))
            return m_dfsOk[s] ? QString() : QString("drive %1's catalogue has errors (Tools > Check disc)").arg(s * 2);
    if (m_img.adfsLocked()) return "the ADFS side of a DOS Plus disc is kept read-only, so the DOS files stay safe";
    return QString();
}

} // namespace Adfs

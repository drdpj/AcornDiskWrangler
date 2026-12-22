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
#include "hostpolicy.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTimeZone>
#include <diskwrangler/fs/dfs/dfs.h>
#include <diskwrangler/fs/dfs/inf.h>
#include <diskwrangler/xfer/hostname.h>
#include <functional>
#include <memory>

// --- .inf sidecar files:  NAME LOAD EXEC [LENGTH] [ATTR|L|Locked]
bool readInf(const QString &hostPath, InfData *out) {
    dw::dfs::Inf i;
    if (!dw::dfs::readInf(hostPath, &i)) return false;
    InfData d;
    d.name = i.name;
    d.dir = i.dir;
    QFile f(dw::dfs::infPathFor(hostPath));
    static const QRegularExpression spaces("\\s+"), copyNumber(" \\(\\d+\\)$");     // "NAME (2)": a copy's host name
    if (i.dir.isNull() && f.open(QIODevice::ReadOnly)) {
        const QString line = QString::fromLatin1(f.readLine()).trimmed();
        const bool quoted = line.startsWith('"') && line.indexOf('"', 1) > 0;
        const QString whole = quoted ? line.mid(1, line.indexOf('"', 1) - 1) : line.section(spaces, 0, 0);
        QString host = QFileInfo(hostPath).fileName();
        host.remove(copyNumber);
        if (whole.contains('.') && (quoted || host == whole)) d.name = whole;
    }
    d.load = i.load;
    d.exec = i.exec;
    if (i.hasAccess)
        d.flags = quint8(((i.access & dw::dfs::InfR) ? Adfs::FlagR : 0) | ((i.access & dw::dfs::InfW) ? Adfs::FlagW : 0) |
                         ((i.access & dw::dfs::InfE) ? Adfs::FlagE : 0) | ((i.access & dw::dfs::InfL) ? Adfs::FlagL : 0));
    // the core keeps only the low four access bits: RISC OS's public r and w (bits 4, 5) read from the line here, the
    // fields as the core takes them (NAME LOAD EXEC LENGTH ACCESS, the name maybe quoted)
    if (i.hasAccess) {
        QFile g(dw::dfs::infPathFor(hostPath));
        if (g.open(QIODevice::ReadOnly)) {
            QString line = QString::fromLatin1(g.readLine()).trimmed();
            if (line.startsWith('"') && line.indexOf('"', 1) > 0) line = line.mid(line.indexOf('"', 1) + 1);
            else line = line.section(spaces, 1);
            const QStringList t = line.split(spaces, Qt::SkipEmptyParts);
            bool ok = false;
            const uint a = t.size() > 3 ? t[3].toUInt(&ok, 16) : 0;
            if (ok) { d.pubRead = a & 0x10; d.pubWrite = a & 0x20; }
        }
    }
    *out = d;
    return true;
}

bool takeAtomHeaderErrors(QVector<dw::TransferItem> *items, QVector<dw::xfer::HostReadError> *errors) {
    bool ok = true;
    for (int i = 0; i < items->size(); ++i) {
        dw::TransferItem &it = (*items)[i];
        if (it.isDir) { ok = takeAtomHeaderErrors(&it.kids, errors) && ok; continue; }
        const QString why = it.attrs.value("atomhdr").value("error").toString();
        if (why.isEmpty()) continue;
        dw::xfer::HostReadError e;
        e.kind = dw::xfer::HostReadError::CannotRead;
        e.path = it.hostPath;
        e.reason = why;
        if (errors) errors->append(e);
        items->removeAt(i--);
        ok = false;
    }
    return ok;
}

void applyAtomHeaders(QVector<dw::TransferItem> *items, bool apply) {
    for (dw::TransferItem &it : *items) {
        if (it.isDir) { applyAtomHeaders(&it.kids, apply); continue; }
        if (!it.attrs.contains("atomhdr")) continue;
        const QJsonObject m = it.attrs.take("atomhdr");
        if (!apply || m.contains("error")) continue;
        it.data = it.data.mid(m["offset"].toInt(), int(m["length"].toDouble()));
        it.name = m["name"].toString();
        it.sourceFs = "adfs";
        QJsonObject a;
        a["load"] = RetroFiles::hex8(quint32(m["load"].toInt()));
        a["exec"] = RetroFiles::hex8(quint32(m["exec"].toInt()));
        a["access"] = "WR";
        it.attrs["acorn"] = a;
    }
}

static bool readHostFsName(const QString &p, dw::TransferItem *it, bool asText = false);

void applyHostFsText(QVector<dw::TransferItem> *items) {
    std::function<bool(const QVector<dw::TransferItem> &)> named = [&](const QVector<dw::TransferItem> &v) {
        for (const dw::TransferItem &t : v)
            if (t.isDir ? named(t.kids) : t.attrs.value("hostfs").contains("named")) return true;
        return false;
    };
    const bool any = named(*items);
    std::function<void(QVector<dw::TransferItem> *)> apply = [&](QVector<dw::TransferItem> *v) {
        for (dw::TransferItem &t : *v) {
            if (t.isDir) { apply(&t.kids); continue; }
            const QJsonObject m = t.attrs.take("hostfs");
            if (any && m.contains("plain")) readHostFsName(m["plain"].toString(), &t, true);
        }
    };
    apply(items);
}

bool isSidecar(const QString &p, bool useInf) {
    return useInf && p.endsWith(".inf", Qt::CaseInsensitive) && QFileInfo::exists(p.left(p.size() - 4));
}

// The header of an Atom file (acornHostRead): the mark applyAtomHeaders acts on.
static void markAtomHeader(const QString &p, bool atm, bool atomInPc, dw::TransferItem *it) {
    const bool isAtm = atm && p.endsWith(".atm", Qt::CaseInsensitive);
    if (!isAtm && !atomInPc) return;
    QFile f(p);
    if (!f.open(QIODevice::ReadOnly)) return;                  // readHost reports it
    const qint64 size = f.size();
    const QByteArray h = f.read(22);
    auto u16 = [&](int o) { return quint32(quint8(h[o])) | quint32(quint8(h[o + 1])) << 8; };
    QJsonObject m;
    if (isAtm) {
        if (h.size() < 22 || qint64(u16(20)) > size - 22) return;   // not one: a plain file
        QByteArray nm = h.left(16);
        const int nul = nm.indexOf('\0');
        if (nul >= 0) nm.truncate(nul);
        QString name = QString::fromLatin1(nm).trimmed();
        if (name.isEmpty()) name = it->name.left(it->name.size() - 4);
        m["offset"] = 22;
        m["length"] = qint64(u16(20));
        m["name"] = name;
        m["load"] = qint64(u16(16));
        m["exec"] = qint64(u16(18));
    } else {
        const quint32 len = h.size() < 16 ? 0 : u16(4) | u16(6) << 16;
        if (h.size() < 16 || qint64(len) > size - 16) {
            m["error"] = h.size() < 16 ? QString("not an AtomInPC file: shorter than its 16-byte header")
                                       : QString("not an AtomInPC file: its header says %1 bytes, but %2 follow").arg(len).arg(size - 16);
        } else {
            m["offset"] = 16;
            m["length"] = len ? qint64(len) : size - 16;
            m["name"] = it->name;
            m["load"] = qint64(u16(0));
            m["exec"] = qint64(u16(2));
        }
    }
    it->attrs["atomhdr"] = m;
}

// A file with a RISC OS HostFS name (no .inf read for it): its name and addresses from the name. asText: a plain name
// read as HostFS reads it, as Text (FFF) dated by the file's time.
static bool readHostFsName(const QString &p, dw::TransferItem *it, bool asText) {
    QString name;
    quint32 load = 0, exec = 0;
    const QFileInfo fi(p);
    if (!RetroFiles::parseHostFsName(fi.fileName() + (asText ? ",fff" : ""), fi.lastModified().toMSecsSinceEpoch(), &name, &load, &exec))
        return false;
    it->name = name;
    it->attrs.remove("hostfs");
    it->sourceFs = "adfs";
    QJsonObject a;
    a["load"] = RetroFiles::hex8(load);
    a["exec"] = RetroFiles::hex8(exec);
    a["access"] = "WR";
    it->attrs["acorn"] = a;
    return true;
}

// Does a host folder hold a file with a HostFS name? (Then it is a HostFS folder, and its plain names are Text.)
static bool hostFsFolder(const QString &dir) {
    QString name;
    quint32 load, exec;
    const auto files = QDir(dir).entryList(QDir::Files | QDir::Hidden | QDir::System);
    for (const QString &f : files)
        if (RetroFiles::parseHostFsName(f, 0, &name, &load, &exec)) return true;
    return false;
}

dw::xfer::HostReadOptions acornHostRead(bool useInf, bool atm, bool atomInPc) {
    dw::xfer::HostReadOptions o;
    auto folders = std::make_shared<QHash<QString, bool>>();      // hostFsFolder, once per folder
    o.fileHook = [useInf, atm, atomInPc, folders](const QString &p, bool, dw::TransferItem *it) {
        if (isSidecar(p, useInf)) return false;
        InfData inf;
        if (!useInf || !readInf(p, &inf)) {
            if (!atomInPc && readHostFsName(p, it)) {
                it->attrs["hostfs"] = QJsonObject{{"named", true}};        // for applyHostFsText: the batch has one
                return true;
            }
            markAtomHeader(p, atm, atomInPc, it);
            if (atomInPc || it->attrs.contains("atomhdr")) return true;
            // a plain name: Text if it is in a HostFS folder, else perhaps (applyHostFsText) if others in the batch are
            const QString dir = QFileInfo(p).absolutePath();
            auto f = folders->find(dir);
            if (f == folders->end()) f = folders->insert(dir, hostFsFolder(dir));
            if (*f) readHostFsName(p, it, true);
            else it->attrs["hostfs"] = QJsonObject{{"plain", p}};
            return true;
        }
        if (!inf.name.isEmpty()) it->name = inf.name;
        if (!inf.dir.isNull() && dw::dfs::validDir(inf.dir)) { it->name = QString(inf.dir) + "." + it->name; it->sourceFs = "dfs"; }
        else it->sourceFs = "adfs";
        QJsonObject a;
        a["load"] = RetroFiles::hex8(it->sourceFs == "dfs" ? dw::dfs::extendAddr(inf.load & 0x3FFFF) : inf.load);
        a["exec"] = RetroFiles::hex8(it->sourceFs == "dfs" ? dw::dfs::extendAddr(inf.exec & 0x3FFFF) : inf.exec);
        QString access;
        if (inf.flags & Adfs::FlagL) access += 'L';
        if (inf.flags & Adfs::FlagW) access += 'W';
        if (inf.flags & Adfs::FlagR) access += 'R';
        if (inf.flags & Adfs::FlagE) access += 'E';
        if (inf.pubWrite) access += 'w';                  // RISC OS's public access (ADFS D, E, F); 8-bit ADFS ignores it
        if (inf.pubRead) access += 'r';
        a["access"] = access;
        it->attrs["acorn"] = a;
        return true;
    };
    return o;
}

namespace RetroFiles {

// RISC OS time: centiseconds since 1900-01-01; the host's (RPCEmu's view of it) is UTC.
static const qint64 RoEpochOffsetMs = Q_INT64_C(2208988800) * 1000;
static qint64 roCs(int year) { return QDateTime(QDate(year, 1, 1), QTime(0, 0), QTimeZone::utc()).toMSecsSinceEpoch() / 10 + RoEpochOffsetMs / 10; }

QString hostFsName(const QString &base, quint32 load, quint32 exec, bool typed, qint64 *stampMs) {
    if (stampMs) *stampMs = -1;
    if (typed && (load >> 20) == 0xFFF) {
        const qint64 cs = qint64((quint64(load & 0xFF) << 32) | exec);
        if (cs >= roCs(1981) && cs < roCs(2101)) {
            if (stampMs) *stampMs = cs * 10 - RoEpochOffsetMs;
            const quint32 type = (load >> 8) & 0xFFF;
            QString n;
            quint32 a, b;
            // Text has no suffix, as HostFS writes it, unless the name itself would be read as one
            if (type == 0xFFF && !parseHostFsName(base, 0, &n, &a, &b)) return base;
            return base + QString(",%1").arg(type, 3, 16, QChar('0'));
        }
    }
    return base + QString(",%1-%2").arg(load, 8, 16, QChar('0')).arg(exec, 8, 16, QChar('0'));
}

bool parseHostFsName(const QString &host, qint64 mtimeMs, QString *name, quint32 *load, quint32 *exec) {
    static const QRegularExpression typed("^(.+),([0-9A-Fa-f]{3})$"), addrs("^(.+),([0-9A-Fa-f]{8})-([0-9A-Fa-f]{8})$");
    QRegularExpressionMatch m = addrs.match(host);
    if (m.hasMatch()) {
        *load = m.captured(2).toUInt(nullptr, 16);
        *exec = m.captured(3).toUInt(nullptr, 16);
    } else if ((m = typed.match(host)).hasMatch()) {
        // RPCEmu: load = &FFFtttdd, exec = the low 32 bits of the stamp, from the host file's time
        const quint64 cs = quint64(mtimeMs + RoEpochOffsetMs) / 10;
        *load = 0xFFF00000u | (m.captured(2).toUInt(nullptr, 16) << 8) | quint32((cs >> 32) & 0xFF);
        *exec = quint32(cs & 0xFFFFFFFFu);
    } else {
        return false;
    }
    *name = m.captured(1).replace('.', '/');
    return true;
}

QString hex8(quint32 v) { return QString("%1").arg(v, 8, 16, QChar('0')).toUpper(); }

bool parseHex(const QJsonValue &v, quint32 *out) {
    bool ok = false;
    quint32 n = v.toString().toUInt(&ok, 16);
    if (ok) *out = n;
    return ok && v.isString();
}

QString AcornPolicy::baseName(const dw::TransferItem &it) const {
    if (!it.hostName.isEmpty()) return it.hostName;                     // a tape's second GAME: "GAME (2)"
    const bool dfs = it.sourceFs == "dfs";
    return dfs && it.name.startsWith("$.") ? it.name.mid(2) : it.name;
}

bool AcornPolicy::hostFsFile(const dw::TransferItem &it) const {
    return m_names == HostNames::HostFs && !it.isDir && (it.sourceFs == "adfs" || it.sourceFs == "dfs" || it.sourceFs == "cfs") &&
           it.attrs.contains("acorn");
}

QString AcornPolicy::hostName(const dw::TransferItem &it) const {
    if (m_names == HostNames::HostFs && it.sourceFs == "adfs" && it.isDir)    // HostFS's own swap, for folders too
        return dw::hostSafeName(QString(baseName(it)).replace('/', '.'));
    if (!hostFsFile(it)) return dw::hostSafeName(baseName(it));
    quint32 load = 0, exec = 0;
    const QJsonObject acorn = it.attrs.value("acorn");
    parseHex(acorn["load"], &load);
    parseHex(acorn["exec"], &exec);
    return hostFsName(dw::hostSafeName(QString(baseName(it)).replace('/', '.')), load, exec, it.sourceFs == "adfs");
}

int AcornPolicy::uniqueAt(const dw::TransferItem &it, const QString &host) const {
    if (!hostFsFile(it)) return HostPolicy::uniqueAt(it, host);
    QString name;
    quint32 load, exec;
    // the suffix this policy put on (a Text file's has none: then at the end)
    return parseHostFsName(host, 0, &name, &load, &exec) ? host.lastIndexOf(',') : -1;
}

void AcornPolicy::afterFile(const dw::TransferItem &it, const QString &absDir, const QString &relDir, const QString &host,
                            dw::xfer::UsedNames &used, QStringList *topLevel, QStringList *errors) const {
    const bool dfs = it.sourceFs == "dfs";
    const bool tape = it.sourceFs == "cfs";
    if (hostFsFile(it)) {                // a typed file's date is the host file's time; nothing else is written
        quint32 load = 0, exec = 0;
        const QJsonObject acorn = it.attrs.value("acorn");
        parseHex(acorn["load"], &load);
        parseHex(acorn["exec"], &exec);
        qint64 ms;
        hostFsName(QString(), load, exec, it.sourceFs == "adfs", &ms);
        QFile f(absDir + "/" + host);
        if (ms >= 0 && !(f.open(QIODevice::Append) && f.setFileTime(QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::utc()), QFileDevice::FileModificationTime)))
            errors->append(host + ": the date can't be set (" + f.errorString() + ")");
        return;
    }
    if (m_names != HostNames::Inf || !(dfs || tape || it.sourceFs == "adfs")) return;
    if (tape && !it.attrs.contains("acorn")) return;     // a tape's unrecognised data: no file, so no .inf
    const QJsonObject acorn = it.attrs.value("acorn");
    const QString access = acorn["access"].toString();
    quint32 load = 0, exec = 0;
    parseHex(acorn["load"], &load);
    parseHex(acorn["exec"], &exec);
    QString line;
    if (dfs)
        line = dw::dfs::infLineDfs(it.name[0], it.name.mid(2), load, exec, quint32(it.data.size()), access.contains('L'));
    else {
        const quint8 attr = quint8((access.contains('R') ? dw::dfs::InfR : 0) | (access.contains('W') ? dw::dfs::InfW : 0) |
                                   (access.contains('E') ? dw::dfs::InfE : 0) | (access.contains('L') ? dw::dfs::InfL : 0) |
                                   (access.contains('r') ? 0x10 : 0) | (access.contains('w') ? 0x20 : 0));   // RISC OS's public r, w
        line = dw::dfs::infLineAdfs(it.name, load, exec, quint32(it.data.size()), attr);
        // a tape file's name may hold a space, which would end the name, or a '.', which a reader takes for ADFS's
        // levels: such a name is quoted, as the .inf format allows (readInf keeps a quoted name whole)
        static const QRegularExpression spaceOrDot("[\\s.]");
        if (tape && it.name.contains(spaceOrDot))
            line = QString::asprintf("\"%s\" %08X %08X %08X %02X\n", qPrintable(it.name), load, exec, unsigned(it.data.size()), unsigned(attr));
    }
    QString infName = used.unique(host + ".inf", false);
    dw::clearBrokenLink(absDir + "/" + infName);
    QFile inf(absDir + "/" + infName);
    if (!inf.open(QIODevice::WriteOnly | QIODevice::Truncate) || inf.write(line.toLatin1()) < 0)
        errors->append(QString("%1: %2").arg(infName, inf.errorString()));
    else if (topLevel)
        topLevel->append(relDir.isEmpty() ? infName : relDir + "/" + infName);
}

} // namespace RetroFiles

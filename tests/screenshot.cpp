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
// Renders every kind of pane and saves PNGs, for eyeballing layout/alignment.
//   screenshot <outdir> <dsd> [<image> ...]      (images are opened read/write: pass copies)
// The DSD gets some host files dropped on drive 0 (dfs.png), and every dialog the main window opens for it is
// saved as dialog_<slot>.png. Every tab of every further image is saved
// as <outdir>/<image file name>_<tab>.png, at a wide (1300px) and at the default window size, so
// both the column stretch and the narrow-window case can be checked. The disc map window (series map-acorn) is saved
// as map_dfs.png for the first image and <image file name>_map.png for each further one that has a map.
// For the first image the Edit and View menus are saved as menu_edit.png and menu_view.png. An image whose name starts "deleted" (series
// undelete) has its first file deleted in the window (not saved), and is saved with View > Show deleted files on and
// the deleted row chosen (<name>_deleted.png), the Undelete dialog (dialog_undelete.png), its map with the deleted
// file's sector shown (<name>_map_deleted.png), and its map with a blank free sector shown in a light and a dark
// palette (the outline of the sector shown must show on any colour: <name>_map_free_light.png, _map_free_dark.png).
#include "mainwindow.h"
#include <diskwrangler/ui/discmap.h>
#include "windowhelp.h"
#include <QApplication>
#include <QAction>
#include <QMenuBar>
#include <QMenu>
#include <QDialog>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QMetaObject>
#include <QMimeData>
#include <QTabWidget>
#include <QTimer>
#include <QTreeWidget>
#include <cstdio>

static void pump() { for (int i = 0; i < 5; ++i) QCoreApplication::processEvents(); }
static void dropFiles(MainWindow &w, QTreeWidget *tree, const QStringList &paths) {
    w.tabWidget()->setCurrentWidget(tree);
    QMimeData m; QList<QUrl> u; for (auto &p : paths) u << QUrl::fromLocalFile(p); m.setUrls(u);
    QPoint pt(5, tree->viewport()->height() - 5);
    QDragEnterEvent en(pt, Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(tree->viewport(), &en);
    QDragMoveEvent mv(pt, Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(tree->viewport(), &mv);
    QDropEvent ev(QPointF(pt), Qt::CopyAction, &m, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(tree->viewport(), &ev);
    pump();
}
static void shoot(MainWindow &w, QWidget *tab, const QString &file) {
    w.tabWidget()->setCurrentWidget(tab); pump();
    w.grab().save(file); printf("wrote %s\n", qPrintable(file));
}
static QString slug(QString t) {
    for (QChar &c : t) if (!c.isLetterOrNumber()) c = '_';
    return t.toLower();
}
// The first file row of a tree (not a root or a directory row), selected so that a slot acting on the
// selection has something to act on.
static void selectFirstFile(QTreeWidget *t) {
    QList<QTreeWidgetItem *> q;
    for (int i = 0; t && i < t->topLevelItemCount(); ++i) q << t->topLevelItem(i);
    while (!q.isEmpty()) {
        QTreeWidgetItem *it = q.takeFirst();
        if (!it->data(0, RoleIsDir).toBool() && !it->data(0, RoleIsRoot).toBool()) { t->setCurrentItem(it); return; }
        for (int i = 0; i < it->childCount(); ++i) q << it->child(i);
    }
}
static QList<QDialog *> shownDialogs() {
    QList<QDialog *> l;
    for (QWidget *w : QApplication::topLevelWidgets())
        if (QDialog *d = qobject_cast<QDialog *>(w)) if (d->isVisible()) l << d;
    return l;
}
static void saveDialog(QWidget *d, const QString &file) {
    QDialog *dlg = qobject_cast<QDialog *>(d);
    d->resize(dlg ? 1120 : 1000, 640);
    pump();
    d->grab().save(file); printf("wrote %s\n", qPrintable(file));
    if (dlg) dlg->reject(); else d->close();
}
// Calls the slot and saves the dialog it opens as dialog_<slot>.png, then closes it. A modal dialog is caught
// while the slot waits for it; the viewer opens without waiting, so it is caught once the slot has returned.
// Returns false if the slot opened no dialog.
static bool dialogShot(MainWindow &w, const char *slot, const QString &outdir) {
    const QString file = outdir + "/dialog_" + slot + ".png";
    QTimer t; t.setInterval(20);
    bool taken = false;
    QObject::connect(&t, &QTimer::timeout, [&] {
        QWidget *d = QApplication::activeModalWidget();
        if (!d || taken) return;
        taken = true;
        saveDialog(d, file);
    });
    const QList<QDialog *> before = shownDialogs();
    t.start();
    QMetaObject::invokeMethod(&w, slot);
    t.stop();
    if (!taken)
        for (QDialog *d : shownDialogs())
            if (!taken && !before.contains(d)) { taken = true; saveDialog(d, file); }
    if (!taken) printf("FAIL: %s opened no dialog\n", slot);
    pump();
    return taken;
}
// The disc map window (Tools > Disc map...), with the first file's first sector shown beside the map.
static bool mapShot(MainWindow &w, const QString &file) {
    QMetaObject::invokeMethod(&w, "showDiscMap"); pump();
    dw::ui::DiscMapWindow *m = w.discMapWindow();
    if (!m) { printf("FAIL: no disc map window\n"); return false; }
    for (int i = 0; i < m->map().cells.size(); ++i)
        if (m->map().cells[i].use == dw::fs::Use::File) { m->showCell(i); break; }
    m->resize(1100, 640); pump();
    m->grab().save(file); printf("wrote %s\n", qPrintable(file));
    m->close(); pump();
    return true;
}
static void shootWidget(QWidget *w, const QString &file) {
    pump();
    w->grab().save(file);
    printf("wrote %s\n", qPrintable(file));
}

// The menu bar's menu titled title, open, saved.
static void menuShot(MainWindow &w, const QString &title, const QString &file) {
    for (QAction *a : w.menuBar()->actions())
        if (a->menu() && a->text() == title) {
            QMenu *m = a->menu();
            m->popup(w.mapToGlobal(QPoint(20, 20)));
            pump();
            m->grab().save(file);
            printf("wrote %s\n", qPrintable(file));
            m->hide();
            pump();
        }
}

// The deleted row, chosen; the window, the Undelete dialog, the map at its sector; then the outline on a blank free
// sector in a light palette and a dark one.
static bool deletedShots(MainWindow &w, const QString &base, const QString &outdir) {
    using Act = dw::ui::DiscWindow::Act;
    QTreeWidget *t = w.currentPane();
    auto rows = [t] {
        QList<QTreeWidgetItem *> all, q;
        for (int i = 0; i < t->topLevelItemCount(); ++i) q << t->topLevelItem(i);
        while (!q.isEmpty()) {
            QTreeWidgetItem *it = q.takeFirst();
            all << it;
            for (int i = 0; i < it->childCount(); ++i) q << it->child(i);
        }
        return all;
    };
    QTreeWidgetItem *file = nullptr;              // the first file with something in it
    for (QTreeWidgetItem *it : rows()) {
        const dw::ui::PaneRow r = dw::ui::VolumePane::rowOf(it);
        const dw::fs::Volume *v = r.isFile() && !file ? w.document()->disc().volume(r.mount) : nullptr;
        QVector<dw::fs::Entry> l;
        QString e;
        if (v && v->list(r.path.parent(), &l, &e))
            for (const dw::fs::Entry &x : l) if (x.name == r.path.name() && x.size > 0) file = it;
    }
    if (!file) { printf("FAIL: no file to delete\n"); return false; }
    const dw::ui::PaneRow r = dw::ui::VolumePane::rowOf(file);
    QString err;
    if (!w.deleteFiles({dw::ui::DiscWindow::Item(r.mount, r.path)}, &err)) { printf("FAIL: delete: %s\n", qPrintable(err)); return false; }
    w.action(Act::ShowDeleted)->trigger();
    pump();
    QTreeWidgetItem *del = nullptr;              // the file just deleted (its name less what the filesystem lost)
    for (QTreeWidgetItem *it : rows()) {
        const dw::ui::PaneRow d = dw::ui::VolumePane::rowOf(it);
        if (!del && d.isDeleted() && d.path.name().endsWith(r.path.name().mid(1)) && it->toolTip(0) == "Deleted: it can be undeleted") del = it;
    }
    if (!del) { printf("FAIL: no deleted row that can be undeleted\n"); return false; }
    t->clearSelection();
    t->setCurrentItem(del, 0, QItemSelectionModel::NoUpdate);
    del->setSelected(true);
    shootWidget(&w, base + "_deleted.png");
    {
        QTimer tm;
        tm.setInterval(20);
        bool taken = false;
        QObject::connect(&tm, &QTimer::timeout, [&] {
            QWidget *d = QApplication::activeModalWidget();
            if (!d || taken) return;
            taken = true;
            pump();
            d->grab().save(outdir + "/dialog_undelete.png");
            printf("wrote %s\n", qPrintable(outdir + "/dialog_undelete.png"));
            if (QDialog *dlg = qobject_cast<QDialog *>(d)) dlg->reject(); else d->close();
        });
        tm.start();
        w.action(Act::Undelete)->trigger();
        tm.stop();
        if (!taken) { printf("FAIL: Undelete opened no dialog\n"); return false; }
    }
    w.action(Act::DiscMap)->trigger();
    pump();
    dw::ui::DiscMapWindow *m = w.discMapWindow();
    if (!m) { printf("FAIL: no disc map window\n"); return false; }
    m->resize(1100, 640);
    int dcell = -1, fcell = -1;
    for (int i = 0; i < m->map().cells.size(); ++i) {
        if (dcell < 0 && m->map().cells[i].use == dw::fs::Use::Deleted) dcell = i;
        if (fcell < 0 && m->map().cells[i].use == dw::fs::Use::FreeBlank) fcell = i;
    }
    bool ok = dcell >= 0 && fcell >= 0;
    if (dcell >= 0) { m->showCell(dcell); shootWidget(m, base + "_map_deleted.png"); }
    if (fcell >= 0) {
        m->showCell(fcell);
        shootWidget(m, base + "_map_free_light.png");
        const QPalette light = QApplication::palette();
        QPalette dark;
        dark.setColor(QPalette::Window, QColor(45, 45, 45));
        dark.setColor(QPalette::WindowText, Qt::white);
        dark.setColor(QPalette::Base, QColor(30, 30, 30));
        dark.setColor(QPalette::AlternateBase, QColor(45, 45, 45));
        dark.setColor(QPalette::Text, Qt::white);
        dark.setColor(QPalette::Button, QColor(45, 45, 45));
        dark.setColor(QPalette::ButtonText, Qt::white);
        dark.setColor(QPalette::Highlight, QColor(42, 130, 218));
        dark.setColor(QPalette::HighlightedText, Qt::black);
        QApplication::setPalette(dark);
        shootWidget(m, base + "_map_free_dark.png");
        QApplication::setPalette(light);
    }
    if (!ok) printf("FAIL: the map has no deleted or no blank free sector\n");
    m->close();
    pump();
    return ok;
}

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QApplication::setOrganizationName("acorndiskwrangler-shots"); QApplication::setApplicationName("s");
    if (argc < 3) { printf("usage: screenshot <outdir> <dsd> [<image> ...]\n"); return 2; }
    QString out = argv[1];
    MainWindow a; a.resize(1300, 560); a.show();
    a.openFile(argv[2]); pump();
    dropFiles(a, wt::dfsTree(a), {"/tmp/drop/proj/hello.txt", "/tmp/drop/proj/hello.txt.inf", "/tmp/drop/proj/prog.bas", "/tmp/drop/proj/prog.bas.inf", "/tmp/drop/proj/test.bas", "/tmp/drop/proj/sub"});
    shoot(a, wt::dfsTree(a), out + "/dfs.png");
    // the dialogs, for the first image. A DFS disc's files are in the DFS tab, not tree() (the ADFS tab), so the
    // first file row is selected in the visible tab
    bool dialogsOk = true;
    selectFirstFile(qobject_cast<QTreeWidget *>(a.tabWidget()->currentWidget()));
    for (const char *slot : {"newImageDialog", "editProperties", "viewSelected", "bootOptionDialog", "checkImage", "about", "clearUnused"})
        dialogsOk = dialogShot(a, slot, out) && dialogsOk;
    dialogsOk = mapShot(a, out + "/map_dfs.png") && dialogsOk;
    menuShot(a, "&Edit", out + "/menu_edit.png");
    menuShot(a, "&View", out + "/menu_view.png");
    for (int i = 3; i < argc; ++i) {
        MainWindow w; w.resize(1300, 560); w.show();
        w.openFile(argv[i]); pump();
        QString base = out + "/" + QFileInfo(argv[i]).fileName();
        for (int t = 0; t < w.tabWidget()->count(); ++t)
            shoot(w, w.tabWidget()->widget(t), base + "_" + slug(w.tabWidget()->tabText(t)) + ".png");
        if (QFileInfo(argv[i]).fileName().startsWith("deleted")) dialogsOk = deletedShots(w, base, out) && dialogsOk;
        if (w.action(dw::ui::DiscWindow::Act::DiscMap)->isEnabled()) mapShot(w, base + "_map.png");
        MainWindow n; n.show();                  // default size, clamped to the minimum width
        n.openFile(argv[i]); pump();
        for (int t = 0; t < n.tabWidget()->count(); ++t)
            shoot(n, n.tabWidget()->widget(t), base + "_" + slug(n.tabWidget()->tabText(t)) + "_narrow.png");
    }
    return dialogsOk ? 0 : 1;
}

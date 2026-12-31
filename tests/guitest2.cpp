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
#include "mainwindow.h"
#include "windowhelp.h"
#include "hostpolicy.h"
#include "newdisc.h"
#include "viewer.h"
#include <diskwrangler/app/fileopen.h>
#include <diskwrangler/ui/discmap.h>
#include <diskwrangler/xfer/mime.h>
#include <QApplication>
#include <QTabBar>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QDialogButtonBox>
#include <QLineEdit>
#include <QCheckBox>
#include <QComboBox>
#include <QInputDialog>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QTabWidget>
#include <QTimer>
#include <QClipboard>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QMenuBar>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTest>
#include <QToolBar>
#include <QUrl>
#include <QDir>
#include <QFile>
#include <cstdio>
#include <functional>
using namespace Adfs;
static int fails=0;
#define CHECK(c) do{ if(!(c)){printf("FAIL line %d: %s\n",__LINE__,#c);++fails;} }while(0)

static QTreeWidgetItem* findItem(QTreeWidgetItem* it,const QString& name){
    if(it->data(0,Qt::UserRole+1).toString()==name) return it;
    for(int i=0;i<it->childCount();++i) if(auto*r=findItem(it->child(i),name)) return r; return nullptr; }
static QTreeWidgetItem* find(QTreeWidget* t,const QString& name){ for(int i=0;i<t->topLevelItemCount();++i) if(auto*r=findItem(t->topLevelItem(i),name)) return r; return nullptr; }
static void pump(){ for(int i=0;i<5;++i){ QCoreApplication::processEvents(); QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);} }
static void sendDrop(QTreeWidget* tree,QMimeData* mime,QTreeWidgetItem* target){
    if(target) tree->scrollToItem(target);
    QPoint pt = target ? tree->visualItemRect(target).center() : QPoint(5,tree->viewport()->height()-5);
    QDragEnterEvent en(pt,Qt::CopyAction,mime,Qt::LeftButton,Qt::NoModifier); QApplication::sendEvent(tree->viewport(),&en);
    QDragMoveEvent mv(pt,Qt::CopyAction,mime,Qt::LeftButton,Qt::NoModifier); QApplication::sendEvent(tree->viewport(),&mv);
    QDropEvent ev(QPointF(pt),Qt::CopyAction,mime,Qt::LeftButton,Qt::NoModifier); QApplication::sendEvent(tree->viewport(),&ev);
    pump();
}
static void dropFiles(MainWindow& w,QTreeWidget* tree,const QStringList& paths,QTreeWidgetItem* target=nullptr){
    w.tabWidget()->setCurrentWidget(tree); QMimeData m; QList<QUrl> u; for(auto&p:paths) u<<QUrl::fromLocalFile(p); m.setUrls(u); sendDrop(tree,&m,target); }
// drag the named items from srcTree and drop them onto dstTree (optionally onto a named row)
static void drag(MainWindow& src,DropTree* srcTree,const QStringList& names,MainWindow& dst,DropTree* dstTree,const QString& onto=QString(),QTreeWidgetItem* ontoItem=nullptr){
    src.tabWidget()->setCurrentWidget(srcTree); srcTree->clearSelection(); QList<QTreeWidgetItem*> items;
    for(auto&n:names){ auto*it=find(srcTree,n); if(!it){ printf("  (missing source item %s)\n",qPrintable(n)); ++fails; continue;} it->setSelected(true); items<<it; }
    QMimeData* m=srcTree->makeMime(items); if(!m){ printf("  (no mime)\n"); ++fails; return; }
    dst.tabWidget()->setCurrentWidget(dstTree);
    QTreeWidgetItem* tgt = ontoItem?ontoItem:onto.isEmpty()?nullptr:find(dstTree,onto);
    sendDrop(dstTree,m,tgt); delete m; }
// Runs act on the first modal dialog of type T to appear within 3 s (polling: a fixed delay can fire before a slow
// dialog shows, which made the tests flaky), else says what was missing.
// waiting: how many whenModal are waiting for their dialog. The guard (main) leaves a dialog alone while one is: it
// ticks every 2 s, and could otherwise close an expected dialog in the 50 ms before its waiter sees it
static int waiting=0;
template<class T> static void whenModal(std::function<void(T*)> act,const char* missing){
    auto* t=new QTimer; auto* waited=new int(0); t->setInterval(50); ++waiting;
    QObject::connect(t,&QTimer::timeout,[t,waited,act,missing]{
        if(T* w=qobject_cast<T*>(QApplication::activeModalWidget())){ t->stop(); t->deleteLater(); delete waited; --waiting; act(w); return; }
        if((*waited+=50)>=3000){ printf("  (%s)\n",missing); t->stop(); t->deleteLater(); delete waited; --waiting; } });
    t->start(); }
static void autoYes(){ whenModal<QMessageBox>([](QMessageBox* mb){ auto*b=mb->button(QMessageBox::Yes); if(b) b->click(); else printf("  (no Yes button)\n"); },"expected a prompt"); }
static void intoFolder(const QString& dir){ whenModal<QFileDialog>([dir](QFileDialog* f){
    f->findChild<QLineEdit*>("fileNameEdit")->setText(dir);
    QMetaObject::invokeMethod(f,"accept"); },"expected a folder question"); }
static MainWindow* openWin(const QString& path){ auto* w=new MainWindow; w->resize(900,600); w->show(); if(!w->openFile(path)){ printf("open failed %s\n",qPrintable(path)); ++fails; } pump(); return w; }
// Files from the computer let go at a point of the window, as Qt's own window gets them (it finds the widget there).
static void dropAt(MainWindow* w,const QPoint& at,const QString& path){
    QMimeData m; m.setUrls({QUrl::fromLocalFile(path)});
    QDragEnterEvent en(at,Qt::CopyAction,&m,Qt::LeftButton,Qt::NoModifier); QApplication::sendEvent(static_cast<QObject*>(w->windowHandle()),&en);
    QDragMoveEvent mv(at,Qt::CopyAction,&m,Qt::LeftButton,Qt::NoModifier); QApplication::sendEvent(static_cast<QObject*>(w->windowHandle()),&mv);
    QDropEvent ev(QPointF(at),Qt::CopyAction,&m,Qt::LeftButton,Qt::NoModifier); QApplication::sendEvent(static_cast<QObject*>(w->windowHandle()),&ev);
    pump(); pump();
}
static dw::fs::Entry onDisc(MainWindow* w,int mount,const QStringList& path){
    dw::fs::Entry e; QString err; if(!w->document()->disc().volume(mount)->stat(dw::fs::Path(path),&e,&err)) e.problem="none"; return e; }

// A zip opens in a window of its own, read-only; its files go onto ADFS and DFS discs with their addresses; dropped on a
// disc's list the zip itself is added, dropped on the menu bar or the button bar it opens
static void zipFiles(const QString& d){
    using Act=dw::ui::DiscWindow::Act;
    MainWindow* Z=openWin(d+"/riscos.zip");
    auto* zt=static_cast<DropTree*>(Z->pane("Zip"));
    CHECK(Z->document()->isZip() && Z->tabWidget()->count()==1 && Z->tabWidget()->tabText(0)=="Zip" && Z->windowTitle().startsWith("riscos.zip - "));
    CHECK(Z->readOnlyReason()=="zip files can only be read" && !Z->paneEditable(PaneZip));
    QTreeWidgetItem* game=find(zt,"GAME"); CHECK(game);
    if(game) CHECK(game->text(1)=="LWR" && game->text(2).trimmed()=="FFFF1900" && game->text(3).trimmed()=="FFFF8023" && game->text(4).trimmed()=="600"
                   && game->text(5).trimmed()=="1994-05-06 07:08");
    QTreeWidgetItem* bbc=find(zt,"6502-Z80.BBC"); CHECK(bbc && bbc->text(0)=="6502-Z80/BBC" && bbc->text(5).startsWith("1C7   1984-02-04"));
    zt->clearSelection(); if(game) game->setSelected(true); pump();
    for(Act a : {Act::Copy,Act::View,Act::Extract}) CHECK(Z->action(a)->isEnabled());
    for(Act a : {Act::AddFiles,Act::AddFolder,Act::NewDirectory,Act::Paste,Act::Delete,Act::Rename,Act::Properties,Act::Save,Act::SaveAs,Act::Revert,Act::DiscMap})
        CHECK(!Z->action(a)->isEnabled());

    // onto ADFS: addresses and the lock kept, a folder with what is in it, a long name cut to ADFS's ten
    QString e; const QString adl=d+"/zip.adl", ssd=d+"/zip.ssd";
    CHECK(NewDisc::create(adl,NewDisc::AdfsL,"ZIPS",false,&e) && NewDisc::create(ssd,NewDisc::DfsSs80,"ZIPS",false,&e));
    MainWindow *A=openWin(adl), *S=openWin(ssd);
    drag(*Z,zt,{"GAME","APP","6502-Z80.BBC"},*A,wt::adfsTree(A));
    const int am=A->document()->adfsMount(), sm=S->document()->dfsMount(0);
    dw::fs::Entry g=onDisc(A,am,{"GAME"});
    CHECK(g.size==600 && g.attrs["load"].toUInt()==0xFFFF1900 && g.attrs["exec"].toUInt()==0xFFFF8023 && g.attrs["locked"].toBool());
    CHECK(onDisc(A,am,{"APP","!Run"}).attrs["load"].toUInt()==0xFFFFEB4E && onDisc(A,am,{"APP","TOOLONGANA"}).size==20);
    CHECK(onDisc(A,am,{"6502-Z80/B"}).size==26);
    QByteArray one,two; CHECK(Z->document()->zip()->read(dw::fs::Path({"GAME"}),&one,&e) &&
                              A->document()->disc().volume(am)->read(dw::fs::Path({"GAME"}),&two,&e) && one==two && one.size()==600);
    // onto DFS by Copy and Paste
    zt->clearSelection(); if((game=find(zt,"GAME"))) game->setSelected(true); pump();
    Z->copySelected(); pump(); S->paste(); pump();
    g=onDisc(S,sm,{"$.GAME"}); CHECK(g.size==600 && (g.attrs["load"].toUInt()&0x3FFFF)==0x31900 && g.attrs["locked"].toBool());

    // .inf files: DFS files, their letters directories on ADFS as from a DFS disc; the .inf files aren't listed
    MainWindow* I=openWin(d+"/inf.zip"); auto* it=static_cast<DropTree*>(I->pane("Zip"));
    CHECK(!find(it,"GAME.inf") && !find(it,"A.PROG.INF") && find(it,"LONE.inf") && find(it,"GAME") && find(it,"GAME")->text(0)=="$.GAME");
    drag(*I,it,{"A.PROG","README.TXT"},*S,wt::dfsTree(S));
    CHECK(onDisc(S,sm,{"A.PROG"}).attrs["load"].toUInt()==0x1900 && onDisc(S,sm,{"$.README"}).problem.isEmpty() + onDisc(S,sm,{"$.README/"}).problem.isEmpty()
          + onDisc(S,sm,{"$.README_"}).problem.isEmpty()>=1);
    drag(*I,it,{"A.PROG"},*A,wt::adfsTree(A)); CHECK(onDisc(A,am,{"A","PROG"}).size==8);

    // a zip let go on the disc's list is a file for the disc; on the menu bar and the button bar it opens
    auto centre=[](MainWindow* w,QWidget* x){ return x->mapTo(w,x->rect().center()); };
    int n=wt::windows().size();
    dropAt(A,centre(A,wt::adfsTree(A)),d+"/hostfs.zip");
    CHECK(wt::windows().size()==n && onDisc(A,am,{"hostfs_zip"}).size==QFileInfo(d+"/hostfs.zip").size());
    for(QWidget* bar : {static_cast<QWidget*>(A->menuBar()),static_cast<QWidget*>(A->findChild<QToolBar*>())}){
        const QList<MainWindow*> before=wt::windows();
        dropAt(A,centre(A,bar),d+"/hostfs.zip");
        QList<MainWindow*> made; for(MainWindow* w : wt::windows()) if(!before.contains(w)) made<<w;
        CHECK(made.size()==1 && made[0]->document()->isZip());
        for(MainWindow* w : made){
            auto* t=static_cast<DropTree*>(w->pane("Zip"));
            CHECK(find(t,"Code,ffa") && find(t,"Code,ffa")->text(0)=="Code" && find(t,"Raw,00001900-00008023")->text(2).trimmed()=="00001900"
                  && find(t,"Notes.old")->text(0)=="Notes/old" && find(t,"__"));
            w->close(); pump(); } }
    // nothing goes into a zip, and one that is cut short isn't opened
    whenModal<QMessageBox>([](QMessageBox* mb){ CHECK(mb->text().contains("zip files can only be read")); mb->accept(); },"no read-only message");
    dropAt(Z,centre(Z,zt),d+"/hostfs.zip");
    auto* bad=new MainWindow; bad->show(); pump();
    whenModal<QMessageBox>([](QMessageBox* mb){ CHECK(mb->text().contains("damaged or cut short")); mb->accept(); },"no message for a zip cut short");
    CHECK(!bad->openFile(d+"/short.zip")); delete bad;
    CHECK(A->save() && S->save());
    for(MainWindow* w : {Z,I,A,S}) delete w;
}

// Spark and ArcFS archives (series acorn-archives) are as zips are: a window of their own, read-only, their files dragged
// onto discs with their addresses; dropped on a disc's list the archive itself is added, on the menu bar it opens
static void archives(const QString& d){
    using Act=dw::ui::DiscWindow::Act;
    struct Kind{ const char *file,*tab,*why; };
    QString e; const QString adl=d+"/arc.adl";
    CHECK(NewDisc::create(adl,NewDisc::AdfsL,"ARCS",false,&e));
    MainWindow* A=openWin(adl); const int am=A->document()->adfsMount();
    for(const Kind& k : {Kind{"spark.arc","Spark","Spark archives can only be read"},Kind{"arcfs.arc","ArcFS","ArcFS archives can only be read"}}){
        MainWindow* W=openWin(d+"/"+k.file); auto* t=static_cast<DropTree*>(W->pane("Zip"));
        CHECK(W->document()->isArchive() && !W->document()->isZip() && W->tabWidget()->count()==1 && W->tabWidget()->tabText(0)==k.tab);
        CHECK(W->readOnlyReason()==k.why && !W->paneEditable(PaneZip));
        QTreeWidgetItem* game=find(t,"GAME");
        CHECK(game && game->text(1)=="LWR" && game->text(2).trimmed()=="FFFF1900" && game->text(3).trimmed()=="FFFF8023" && game->text(4).trimmed()=="600");
        QTreeWidgetItem* nested=find(t,"Nested"); CHECK(nested && nested->childCount()==0 && nested->text(5).startsWith("DDC"));
        t->clearSelection(); if(game) game->setSelected(true); pump();
        for(Act a : {Act::Copy,Act::View,Act::Extract}) CHECK(W->action(a)->isEnabled());
        for(Act a : {Act::AddFiles,Act::NewDirectory,Act::Paste,Act::Delete,Act::Rename,Act::Properties,Act::Save,Act::SaveAs,Act::DiscMap})
            CHECK(!W->action(a)->isEnabled());
        drag(*W,t,{"GAME","APP"},*A,wt::adfsTree(A));
        const dw::fs::Entry g=onDisc(A,am,{"GAME"});
        CHECK(g.size==600 && g.attrs["load"].toUInt()==0xFFFF1900 && g.attrs["exec"].toUInt()==0xFFFF8023 && g.attrs["locked"].toBool());
        CHECK(onDisc(A,am,{"APP","!Run"}).attrs["load"].toUInt()==0xFFFFEB4E);
        CHECK(QString(k.tab)=="Spark" ? onDisc(A,am,{"APP","6502-Z80/B"}).size==26 : onDisc(A,am,{"APP","Sub","Deep"}).size==8);
        A->document()->revert(); pump();
        delete W; }
    delete A;
    A=openWin(adl);
    auto centre=[](MainWindow* w,QWidget* x){ return x->mapTo(w,x->rect().center()); };
    const int n=wt::windows().size();
    dropAt(A,centre(A,wt::adfsTree(A)),d+"/squeezed.arc");
    CHECK(wt::windows().size()==n && onDisc(A,am,{"squeezed_a"}).size + onDisc(A,am,{"squeezed_arc"}).size==QFileInfo(d+"/squeezed.arc").size());
    const QList<MainWindow*> before=wt::windows();
    dropAt(A,centre(A,A->menuBar()),d+"/squeezed.arc");
    MainWindow* made=nullptr; for(MainWindow* w : wt::windows()) if(!before.contains(w)) made=w;
    CHECK(made && made->document()->isArchive());
    if(made){ auto* t=static_cast<DropTree*>(made->pane("Zip")); CHECK(find(t,"Old") && find(t,"Old")->text(6).contains("can't be read")); made->close(); pump(); }
    auto* bad=new MainWindow; bad->show(); pump();
    whenModal<QMessageBox>([](QMessageBox* mb){ CHECK(mb->text().contains("newer kind")); mb->accept(); },"no message for a newer ArcFS archive");
    CHECK(!bad->openFile(d+"/arcfs11.arc")); delete bad;
    CHECK(A->save()); delete A;

    // files with a password: asked for on opening, again after a wrong one, and Cancel opens it with them marked
    auto answer=[](const QString& shown,const QString& password){ whenModal<QInputDialog>([shown,password](QInputDialog* q){
        CHECK(q->labelText().contains(shown)); if(password.isEmpty()) q->reject(); else { q->setTextValue(password); q->accept(); } },"no password asked for"); };
    auto marked=[](MainWindow* w){ int k=0; auto* t=static_cast<DropTree*>(w->pane("Zip"));
        for(const char* f : {"One","Two","Plain"}) if(find(t,f) && find(t,f)->text(6).contains("password")) ++k;
        return k; };
    answer("2 of its 3 files don't",QString());
    MainWindow* G=openWin(d+"/garbled2.arc"); CHECK(G->document()->isArchive() && marked(G)==2); delete G;
    whenModal<QInputDialog>([answer](QInputDialog* wrong){                    // wrong, then one file's, then the other's
        whenModal<QInputDialog>([answer](QInputDialog* q){
            CHECK(q->labelText().contains("That password opens none")); answer("That password opened 1","Electron");
            q->setTextValue("acorn"); q->accept(); },"not asked again after a wrong password");
        wrong->setTextValue("wrong"); wrong->accept(); },"no password asked for");
    G=openWin(d+"/garbled2.arc"); CHECK(marked(G)==0);
    QByteArray one,two; CHECK(G->document()->archive()->read(dw::fs::Path({"One"}),&one,&e) && G->document()->archive()->read(dw::fs::Path({"Two"}),&two,&e)
                              && one.size()==2000 && one==two);
    delete G;
}

// A file and its .inf written where broken symbolic links have their names: the links are replaced (deliberate
// change 24)
static void overBrokenLinks(){
#ifdef Q_OS_UNIX
    QTemporaryDir td; const QString in=td.path()+"/in"; QDir().mkpath(in);
    for(const char* n : {"PROG","PROG.inf"}) CHECK(QFile::link(td.path()+"/nowhere-"+n,in+"/"+n));
    dw::TransferItem t; t.name="PROG"; t.data="data"; t.sourceFs="adfs";
    t.attrs["acorn"]=QJsonObject{{"load","1900"},{"exec","8023"}};
    QJsonArray j; QStringList errors;
    dw::xfer::writeHost({t},in,RetroFiles::AcornPolicy(RetroFiles::HostNames::Inf),nullptr,&j,&errors);
    CHECK(errors.isEmpty() && QDir(td.path()).entryList(QDir::Files)==QStringList());
    for(const char* n : {"PROG","PROG.inf"}) CHECK(QFileInfo(in+"/"+n).isFile() && !QFileInfo(in+"/"+n).isSymLink());
#endif
}
// Extract with only the deleted file ?ONE.BIN selected (deliberate change 25): that file, not the whole disc (KEEP.TXT)
static void extractDeleted(MainWindow* w,const QByteArray& gone){
    QTemporaryDir td; intoFolder(td.path());
    w->action(dw::ui::DiscWindow::Act::Extract)->trigger(); pump();
    const QStringList got=QDir(td.path()).entryList(QDir::Files);
    QFile f(td.path()+"/_ONE.BIN");
    printf("  extracted: %s; %s\n",qPrintable(got.join(",")),qPrintable(w->statusBar()->currentMessage()));
    CHECK(got==QStringList("_ONE.BIN") && f.open(QIODevice::ReadOnly) && f.readAll()==gone && !w->document()->dirty());
}
static void spit(const QString& path,const QByteArray& bytes){
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path); CHECK(f.open(QIODevice::WriteOnly) && f.write(bytes)==bytes.size());
}
static QByteArray slurp(const QString& path){
    QFile f(path);
    return f.open(QIODevice::ReadOnly)?f.readAll():QByteArray("<missing>");
}
// Answers the message box expected next, and keeps its text.
static QString asked;
static void answer(QMessageBox::StandardButton with){
    asked.clear();
    whenModal<QMessageBox>([with](QMessageBox* mb){ asked=mb->text(); mb->button(with)->click(); },
                           "expected a question");
}
// Extract never overwrites a file without asking (deliberate change 26): the names it will really write. An unexpected
// question is reported by the guard in main, and dismissed.
static void extractAsks(){
    using Act=dw::ui::DiscWindow::Act;
    QTemporaryDir td; const QString d=td.path(); QString err;
    CHECK(NewDisc::create(d+"/x.dsd",NewDisc::DfsDs80,"",false,&err));
    CHECK(NewDisc::create(d+"/x.adl",NewDisc::AdfsL,"",true,&err));
    MainWindow* S=openWin(d+"/x.dsd"); MainWindow* H=openWin(d+"/x.adl");
    auto put=[&](MainWindow* w,int mount,const dw::fs::Path& dir,const char* name,const char* bytes){
        CHECK(w->document()->disc().transact([&](QString* e){
            const dw::fs::AttrValues attrs{{"load",0x1900u},{"exec",0x8023u}};
            return w->document()->disc().volume(mount)->write(dir,name,bytes,attrs,QDateTime(),false,e); },&err));
    };
    put(S,S->document()->dfsMount(0),{},"$.HELLO","side 0"); put(S,S->document()->dfsMount(1),{},"$.HELLO","side 2");
    const int hm=H->document()->adfsMount();
    put(H,hm,{},"HELLO","adfs");
    CHECK(H->document()->disc().transact([&](QString* e){
        return H->document()->disc().volume(hm)->mkdir({},"SUB",e); },&err));
    put(H,hm,dw::fs::Path({"SUB"}),"INNER","inner");
    S->refresh(); H->refresh(); pump();
    int n=0; QString in;                                   // a new folder for each case
    auto folder=[&]{ in=d+QString("/out%1").arg(++n); QDir().mkpath(in); };
    auto extract=[&](MainWindow* w){ intoFolder(in); w->action(Act::Extract)->trigger(); pump(); };
    auto choose=[&](MainWindow* w,QTreeWidget* t,const QList<QTreeWidgetItem*>& rows){
        w->tabWidget()->setCurrentWidget(t); t->clearSelection();
        for(QTreeWidgetItem* it : rows){ CHECK(it); if(it) it->setSelected(true); }
        w->updateUi(); pump(); };
    auto files=[&]{ return QDir(in).entryList(QDir::Files|QDir::System); };

    // DFS, one side: nothing there; the file and its .inf there; No, then Yes
    QTreeWidget* dt=wt::dfsTree(S);
    QTreeWidgetItem *zero=findItem(S->dfsRoot(0),"$.HELLO"), *two=findItem(S->dfsRoot(1),"$.HELLO");
    choose(S,dt,{zero}); folder(); extract(S);
    CHECK(slurp(in+"/HELLO")=="side 0" && slurp(in+"/HELLO.inf").startsWith("$.HELLO"));
    spit(in+"/HELLO","mine"); spit(in+"/HELLO.inf","mine");
    answer(QMessageBox::No); extract(S);
    printf("  DFS: %s\n",qPrintable(asked));
    CHECK(asked=="2 files already exist in that folder: HELLO, HELLO.inf. Overwrite them?");
    CHECK(slurp(in+"/HELLO")=="mine" && slurp(in+"/HELLO.inf")=="mine");
    answer(QMessageBox::Yes); extract(S);
    CHECK(slurp(in+"/HELLO")=="side 0" && slurp(in+"/HELLO.inf").startsWith("$.HELLO"));
    // DFS, both sides: each side's folder; No writes none of it
    choose(S,dt,{zero,two}); folder(); spit(in+"/Drive 0/HELLO.inf","mine"); spit(in+"/Drive 2/HELLO","mine");
    answer(QMessageBox::No); extract(S);
    printf("  both sides: %s\n",qPrintable(asked));
    CHECK(asked=="2 files already exist in that folder: Drive 0/HELLO.inf, Drive 2/HELLO. Overwrite them?");
    CHECK(slurp(in+"/Drive 0/HELLO.inf")=="mine" && slurp(in+"/Drive 2/HELLO")=="mine"
          && !QFileInfo::exists(in+"/Drive 0/HELLO"));
    answer(QMessageBox::Yes); extract(S);
    CHECK(slurp(in+"/Drive 0/HELLO")=="side 0" && slurp(in+"/Drive 2/HELLO")=="side 2");

    // ADFS: only the .inf there; a broken link; a file in a folder; the folder alone (nothing to lose, not asked)
    QTreeWidget* ht=wt::adfsTree(H);
    choose(H,ht,{find(ht,"HELLO")}); folder(); spit(in+"/HELLO.inf","mine");
    answer(QMessageBox::No); extract(H);
    CHECK(asked=="HELLO.inf already exists in that folder. Overwrite it?" && files()==QStringList("HELLO.inf")
          && slurp(in+"/HELLO.inf")=="mine");
#ifdef Q_OS_UNIX
    folder(); CHECK(QFile::link(d+"/nowhere",in+"/HELLO"));
    answer(QMessageBox::No); extract(H);
    CHECK(asked=="HELLO already exists in that folder. Overwrite it?" && QFileInfo(in+"/HELLO").isSymLink()
          && files()==QStringList("HELLO"));
#endif
    choose(H,ht,{find(ht,"SUB")}); folder(); spit(in+"/SUB/INNER","mine");
    answer(QMessageBox::No); extract(H);
    CHECK(asked=="SUB/INNER already exists in that folder. Overwrite it?" && slurp(in+"/SUB/INNER")=="mine");
    folder(); spit(in+"/SUB/OTHER","mine"); extract(H);
    CHECK(slurp(in+"/SUB/INNER")=="inner" && slurp(in+"/SUB/OTHER")=="mine");
    // RISC OS HostFS names
    const auto option=[&](const QString& text){
        for(QAction* a : H->findChildren<QAction*>()) if(a->text()==text) return a;
        return static_cast<QAction*>(nullptr); };
    QAction *hostFs=option("Write RISC OS HostFS names when extracting");
    QAction *inf=option("Write .inf sidecar files when extracting");
    CHECK(hostFs && inf && inf->isChecked());
    hostFs->setChecked(true);
    choose(H,ht,{find(ht,"HELLO")}); folder(); spit(in+"/HELLO,00001900-00008023","mine");
    answer(QMessageBox::No); extract(H);
    CHECK(asked=="HELLO,00001900-00008023 already exists in that folder. Overwrite it?"
          && slurp(in+"/HELLO,00001900-00008023")=="mine");
    inf->setChecked(true);
    S->document()->revert(); H->document()->revert(); S->refresh(); H->refresh();
    S->close(); H->close(); pump();
}
// New disc image, a name typed without its extension where a file with it is there (deliberate change 26)
static void newImageAsks(MainWindow* w){
    QTemporaryDir td; const QString made=td.path()+"/untitled.adl";
    auto create=[&]{
        whenModal<QDialog>([&](QDialog* dlg){
            QComboBox* type=dlg->findChild<QComboBox*>();
            type->setCurrentIndex(type->findData(int(NewDisc::AdfsL)));
            whenModal<QFileDialog>([&](QFileDialog* f){
                f->findChild<QLineEdit*>("fileNameEdit")->setText(td.path()+"/untitled");
                QMetaObject::invokeMethod(f,"accept"); },"expected the file dialog");
            dlg->accept(); },"expected the New image dialog");
        QMetaObject::invokeMethod(w,"newImageDialog",Qt::DirectConnection); pump(); };
    spit(made,"mine");
    const int n=wt::windows().size();
    answer(QMessageBox::No); create();
    CHECK(asked=="untitled.adl already exists in that folder. Overwrite it?" && slurp(made)=="mine"
          && wt::windows().size()==n);
    answer(QMessageBox::Yes); create();
    CHECK(QFileInfo(made).size()==655360 && wt::windows().size()==n+1);
    if(wt::windows().size()==n+1){ wt::windows().last()->close(); pump(); }
}
static QStringList tabTexts(MainWindow& w){ QStringList l; for(int i=0;i<w.tabWidget()->count();++i) l<<w.tabWidget()->tabText(i); return l; }

// An Atom disc's default directory (a space) and a real $ in the window (series atom-2). M: a saved disc with BASIC and
// PROG in the default directory, its file at path.
static void atomDirectories(MainWindow* M,const QString& path){
    DropTree* t=wt::dfsTree(M);
    const QString d=QFileInfo(path).absolutePath();
    auto disc=[&]()->dw::dfs::Disc&{ return M->document()->dfs(0); };
    auto has=[&](QChar dir,const QString& n){ return disc().indexOf(dir,n)>=0; };
    auto select=[&](const QStringList& l){ t->clearSelection(); for(auto&n:l){ auto*it=find(t,n); if(it) it->setSelected(true); else { printf("  (no row '%s')\n",qPrintable(n)); ++fails; } } };
    // Properties on the selection: its title and Qualifier field, then the text typed there and OK
    QString title,was,hint,offered; QStringList labels;
    auto properties=[&](const QStringList& l,const QString& type){
        select(l);
        whenModal<QDialog>([&](QDialog* dlg){
            QLineEdit* q=nullptr; labels.clear(); title=dlg->windowTitle();
            for(QLabel* x : dlg->findChildren<QLabel*>()) labels<<x->text();
            for(QLineEdit* e : dlg->findChildren<QLineEdit*>()) if(e->maxLength()==1) q=e;
            if(q){ was=q->text(); hint=q->placeholderText(); q->setText(type); }
            dlg->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click(); },"no properties dialog");
        QMetaObject::invokeMethod(M,"editProperties",Qt::DirectConnection); pump(); };
    auto rename=[&](const QString& row,const QString& to){
        select({row});
        whenModal<QInputDialog>([&](QInputDialog* dlg){ offered=dlg->textValue(); dlg->setTextValue(to); dlg->accept(); },"no rename dialog");
        M->action(dw::ui::DiscWindow::Act::Rename)->trigger(); pump(); };
    properties({" .BASIC"},"$");
    CHECK(title=="Properties - BASIC" && was.isEmpty() && hint=="space" && labels.contains("Qualifier:") && labels.contains("space = default directory"));
    CHECK(has('$',"BASIC") && !has(' ',"BASIC"));
    QTreeWidgetItem* r=find(t,"$.BASIC"); CHECK(r && r->text(0)=="$.BASIC");
    properties({"$.BASIC"},"A");
    CHECK(title=="Properties - $.BASIC" && was=="$" && has('A',"BASIC"));
    properties({"A.BASIC"},"");                                                 // one file, empty: the default directory
    CHECK(title=="Properties - A.BASIC" && was=="A" && has(' ',"BASIC"));
    properties({" .BASIC"," .PROG"},"$");
    CHECK(hint=="unchanged" && has('$',"BASIC") && has('$',"PROG"));
    properties({"$.BASIC","$.PROG"},"");                                        // several, empty: left as they are
    CHECK(has('$',"BASIC") && has('$',"PROG"));
    properties({"$.BASIC","$.PROG"}," ");                                       // several, a space: the default directory
    CHECK(has(' ',"BASIC") && has(' ',"PROG") && !has('$',"BASIC"));
    // Delete asks about the Atom drive (No: nothing goes)
    QString question;
    select({" .BASIC"});
    whenModal<QMessageBox>([&](QMessageBox* mb){ question=mb->text(); mb->button(QMessageBox::No)->click(); },"no delete question");
    M->action(dw::ui::DiscWindow::Act::Delete)->trigger(); pump();
    CHECK(question=="Delete 1 file(s) from Atom drive 0?" && has(' ',"BASIC"));
    // Rename: NAME, Q.NAME, $.NAME and ' .NAME'
    rename(" .PROG","Q.PROG2"); CHECK(offered=="PROG" && has('Q',"PROG2"));
    rename("Q.PROG2","$.BASIC"); CHECK(offered=="Q.PROG2" && has('$',"BASIC") && has(' ',"BASIC"));       // two files
    CHECK(disc().check().ok());
    rename("$.BASIC","PROG"); CHECK(offered=="$.BASIC" && has(' ',"PROG"));
    rename(" .PROG","$.PROG"); rename("$.PROG"," .PROG"); CHECK(has(' ',"PROG") && !has('$',"PROG"));
    // a move that clashes names the files as the list does
    { QString e; CHECK(disc().addFile('$',"PROG",QByteArray("real"),0,0,false,false,&e)); M->refresh(); }
    QStringList clashes,errors;
    select({"$.PROG"}); CHECK(M->dfsMoveSelected(' ',false,&clashes,&errors)==0 && clashes==QStringList({"$.PROG: PROG is taken"}));
    select({" .PROG"}); CHECK(M->dfsMoveSelected('$',false,&clashes,&errors)==0 && clashes==QStringList({"PROG: $.PROG is taken"}));
    // a host file of the same name replaces the default directory's, asked by that name; $.PROG is left alone
    QString asked;
    whenModal<QMessageBox>([&](QMessageBox* mb){ asked=mb->text(); mb->button(QMessageBox::Yes)->click(); },"no replace question");
    dropFiles(*M,t,{d+"/PROG"}); pump();
    CHECK(asked.startsWith("'PROG' already exists on this disc.") && has('$',"PROG") && disc().files()[disc().indexOf('$',"PROG")].length==4);
    // to another Atom disc a real $ stays one; to a BBC disc the default directory is $
    QFile::copy(d+"/blank.ssd",d+"/atom2.ssd"); QFile::copy(d+"/blank.ssd",d+"/bbc2.ssd");
    MainWindow::openNextAs(d+"/atom2.ssd","atom");
    MainWindow* N=openWin(d+"/atom2.ssd"); MainWindow* B=openWin(d+"/bbc2.ssd");
    CHECK(N->atomDisc() && !B->atomDisc());
    drag(*M,t,{"$.PROG"," .PROG"," .BASIC"},*N,wt::dfsTree(N));
    { const dw::dfs::Disc& n0=N->document()->dfs(0);
      CHECK(n0.files().size()==3 && n0.indexOf('$',"PROG")>=0 && n0.indexOf(' ',"PROG")>=0 && n0.indexOf(' ',"BASIC")>=0); }
    drag(*M,t,{" .BASIC"},*B,wt::dfsTree(B)); CHECK(B->document()->dfs(0).indexOf('$',"BASIC")>=0);
    // back from the BBC disc: $ is the default directory
    { QString e; CHECK(disc().remove(' ',"BASIC",&e)); M->refresh(); }
    drag(*B,wt::dfsTree(B),{"$.BASIC"},*M,t); CHECK(has(' ',"BASIC") && !has('$',"BASIC"));
    for(MainWindow* w : {N,B}) { CHECK(w->save()); w->close(); }
    pump();
    CHECK(M->save());
    { QFile f(path); CHECK(f.open(QIODevice::ReadOnly)); const QByteArray c=f.read(512); QByteArray dirs;
      for(int i=1;i<=quint8(c[256+5])/8;++i) if(c.mid(i*8,7)=="PROG   ") dirs+=c[i*8+7];
      CHECK(dirs.size()==2 && dirs.contains(' ') && dirs.contains('$')); }                 // the bytes on the disc
}

int main(int argc,char**argv){
    QApplication app(argc,argv);
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);   // Qt's own file dialog, which a test can fill in
    QApplication::setOrganizationName("acorndiskwrangler-test"); QApplication::setApplicationName("t2");
    QString d=argv[1];       // directory holding the working copies
    // watchdog: any modal dialog that nobody is expecting is a bug in the app or the test - report it and dismiss it, never hang
    QTimer guard; guard.setInterval(2000);
    QObject::connect(&guard,&QTimer::timeout,[]{ if(waiting) return; if(QWidget* m=QApplication::activeModalWidget()){ QString t; if(auto* mb=qobject_cast<QMessageBox*>(m)) t=mb->windowTitle()+": "+mb->text()+" | "+mb->detailedText(); else t=m->windowTitle();
        printf("  !! unexpected modal dialog [%s]\n",qPrintable(t.replace('\n',' '))); ++fails; m->close(); } });
    guard.start();
    // ---------------------------------------------------------------- open everything
    QFile::copy(d+"/c.img",d+"/u.img"); QFile::copy(d+"/f.hybrid",d+"/u.hybrid"); QFile::copy(d+"/d.dat",d+"/u.dat");   // undelete's, untouched
    MainWindow* A=openWin(d+"/a.dsd");  MainWindow* B=openWin(d+"/b.adl"); MainWindow* C=openWin(d+"/c.img");
    MainWindow* D=openWin(d+"/d.dat");  MainWindow* E=openWin(d+"/e.ssd"); MainWindow* F=openWin(d+"/f.hybrid"); MainWindow* G=openWin(d+"/g.a800");
    printf("tabs: A=%s B=%s C=%s D=%s E=%s F=%s G=%s\n",qPrintable(tabTexts(*A).join("|")),qPrintable(tabTexts(*B).join("|")),qPrintable(tabTexts(*C).join("|")),qPrintable(tabTexts(*D).join("|")),qPrintable(tabTexts(*E).join("|")),qPrintable(tabTexts(*F).join("|")),qPrintable(tabTexts(*G).join("|")));
    CHECK(wt::windows().size()==7);
    CHECK(tabTexts(*A)==QStringList({"DFS"}));
    // both sides in one tree, a root row each (as CP/M Disk Wrangler shows a disc with a filesystem per side)
    CHECK(wt::dfsTree(A)->topLevelItemCount()==2 && A->dfsRoot(0) && A->dfsRoot(1));
    if(A->dfsRoot(1)){ CHECK(A->dfsRoot(0)->text(0).startsWith("Drive 0")); CHECK(A->dfsRoot(1)->text(0).startsWith("Drive 2")); }
    CHECK(wt::dfsTree(E)->topLevelItemCount()==1); CHECK(tabTexts(*B)==QStringList({"ADFS"})); CHECK(tabTexts(*C)==QStringList({"PC FAT"}));
    CHECK(tabTexts(*D)==QStringList({"ADFS","DOS Plus (DRIVE_C)"})); CHECK(tabTexts(*E)==QStringList({"DFS"}));
    CHECK(tabTexts(*F)==QStringList({"ADFS (read-only)","DOS Plus (640K hybrid)"})); CHECK(tabTexts(*G)==QStringList({"DOS Plus (800K)"}));
    CHECK(A->document()->info().kind==DiskInfo::Dfs && A->document()->info().dfs.doubleSided && B->document()->info().kind==DiskInfo::Adfs && C->document()->info().kind==DiskInfo::DosPc);
    CHECK(E->document()->image().needsPadding()); CHECK(!A->document()->image().needsPadding());
    CHECK(A->paneEditable(PaneDfs0)&&A->paneEditable(PaneDfs1)&&B->paneEditable(PaneAdfs)&&C->paneEditable(PaneDos)&&D->paneEditable(PaneAdfs)&&D->paneEditable(PaneDos));
    CHECK(!F->paneEditable(PaneAdfs)); CHECK(F->paneEditable(PaneDos)); CHECK(G->paneEditable(PaneDos)); CHECK(!G->document()->image().isAdfs());

    // ---------------------------------------------------------------- host files onto a DFS side (+ .inf, folder flattened)
    dropFiles(*A,wt::dfsTree(A),{"/tmp/drop/proj/hello.txt","/tmp/drop/proj/hello.txt.inf","/tmp/drop/proj/prog.bas","/tmp/drop/proj/prog.bas.inf","/tmp/drop/proj/test.bas","/tmp/drop/proj/sub"});
    printf("A side0 files:"); for(auto&f:A->document()->dfs(0).files()) printf(" %s",qPrintable(f.fullName())); printf("\n");
    CHECK(A->document()->dfs(0).files().size()==7);
    { int i=A->document()->dfs(0).indexOf('$',"hello"); CHECK(i>=0); if(i>=0){ auto f=A->document()->dfs(0).files()[i]; CHECK(f.load==0x31900 && f.exec==0x38023 && f.locked); }
      i=A->document()->dfs(0).indexOf('$',"prog"); CHECK(i>=0); if(i>=0){ auto f=A->document()->dfs(0).files()[i]; CHECK(f.load==0x1900 && f.exec==0x1900 && !f.locked && f.length==5000); } }
    CHECK(A->document()->image().dirty());

    // ---------------------------------------------------------------- DFS drive 0 -> drive 2 (two sides of one disc, one window)
    drag(*A,wt::dfsTree(A),{"$.hello","$.prog"},*A,wt::dfsTree(A),QString(),A->dfsRoot(1));
    CHECK(A->document()->dfs(1).files().size()==2); { int i=A->document()->dfs(1).indexOf('$',"hello"); CHECK(i>=0 && A->document()->dfs(1).files()[i].locked && A->document()->dfs(1).files()[i].load==0x31900); }
    CHECK(A->document()->dfs(0).files().size()==7);           // copy, not move
    // onto its own side: nothing happens (no "replace?" question either - the watchdog would report one)
    drag(*A,wt::dfsTree(A),{"$.hello"},*A,wt::dfsTree(A),"$.prog");
    CHECK(A->document()->dfs(0).files().size()==7 && A->document()->dfs(1).files().size()==2);
    // the selected or current row says which side Add files, Paste, Boot option... use
    A->tabWidget()->setCurrentWidget(wt::dfsTree(A)); wt::dfsTree(A)->clearSelection();
    wt::dfsTree(A)->setCurrentItem(find(wt::dfsTree(A),"$.hello"),0,QItemSelectionModel::NoUpdate); CHECK(A->dfsSide()==0);
    wt::dfsTree(A)->setCurrentItem(A->dfsRoot(1),0,QItemSelectionModel::NoUpdate); CHECK(A->dfsSide()==1);

    // ---------------------------------------------------------------- DFS -> ADFS floppy (attributes extended, locked kept)
    drag(*A,wt::dfsTree(A),{"$.hello","$.d_bin","$.test_ba"},*B,wt::adfsTree(B));
    { Dir r; QString e; CHECK(B->document()->image().readDir(RootSector,&r,&e)); int i=r.indexOf("hello"); CHECK(i>=0 && r.indexOf("d_bin")>=0 && r.indexOf("test_ba")>=0);
      if(i>=0){ auto en=r.entries[i]; CHECK(en.load==0xFFFF1900 && en.exec==0xFFFF8023 && en.flag(Entry::L) && en.flag(Entry::R) && en.flag(Entry::W)); } }
    // second copy of the same file: conflict prompt -> Replace
    autoYes(); drag(*A,wt::dfsTree(A),{"$.hello"},*B,wt::adfsTree(B)); CHECK(B->document()->image().dirty());

    // ---------------------------------------------------------------- ADFS floppy -> PC FAT floppy
    drag(*B,wt::adfsTree(B),{"hello","d_bin"},*C,wt::dosTree(C));
    { QVector<dw::fat::DEntry> L; QString e; CHECK(C->document()->dos().listDir(0,&L,&e)); bool h=false,dd=false; for(auto&x:L){ if(x.name=="HELLO"){ h=true; CHECK(x.attr&dw::fat::AttrR); CHECK(x.size==20);} if(x.name=="D_BIN"){ dd=true; CHECK(x.size==70000);} } CHECK(h&&dd); }

    // ---------------------------------------------------------------- hard disc -> floppies: attributes preserved exactly, directory tree copied
    drag(*D,wt::adfsTree(D),{"!Config","BeebSCSI","DOSBOOT"},*B,wt::adfsTree(B));
    { Dir src,dst; QString e; D->document()->image().readDir(RootSector,&src,&e); B->document()->image().readDir(RootSector,&dst,&e);
      auto s=src.entries[src.indexOf("!Config")]; int j=dst.indexOf("!Config"); CHECK(j>=0);
      if(j>=0){ auto t=dst.entries[j]; CHECK(t.load==s.load && t.exec==s.exec && t.length==s.length && t.attrString()==s.attrString()); }
      auto sd=src.entries[src.indexOf("BeebSCSI")]; int k=dst.indexOf("BeebSCSI"); CHECK(k>=0 && dst.entries[k].isDir());
      Dir sc,dc; D->document()->image().readDir(sd.sin,&sc,&e); if(k>=0) B->document()->image().readDir(dst.entries[k].sin,&dc,&e); CHECK(sc.entries.size()==dc.entries.size() && sc.entries.size()==2);
      for(auto&x:sc.entries){ int q=dc.indexOf(x.name()); CHECK(q>=0); if(q>=0){ QByteArray a,b; D->document()->image().readFile(x,&a,&e); B->document()->image().readFile(dc.entries[q],&b,&e); CHECK(a==b && dc.entries[q].load==x.load); } } }
    // stamped RISC OS style file -> DFS: narrowed to 18 bits like any address, never zeroed on a guess
    drag(*D,wt::adfsTree(D),{"!Config"},*E,wt::dfsTree(E));
    { Dir src; QString e; D->document()->image().readDir(RootSector,&src,&e); auto s=src.entries[src.indexOf("!Config")];
      int i=E->document()->dfs(0).indexOf('$',"!Config"); CHECK(i>=0 && E->document()->dfs(0).files()[i].load==(s.load&0x3FFFF) && E->document()->dfs(0).files()[i].exec==(s.exec&0x3FFFF) && E->document()->dfs(0).files()[i].length==128); }
    // DOS partition inside the hard disc -> DFS side 1 and ADFS floppy
    drag(*D,wt::dosTree(D),{"ALARM.DAT"},*A,wt::dfsTree(A),QString(),A->dfsRoot(1)); CHECK(A->document()->dfs(1).indexOf('$',"ALARM_D")>=0);
    drag(*D,wt::dosTree(D),{"ALARM.DAT"},*B,wt::adfsTree(B)); { Dir r; QString e; B->document()->image().readDir(RootSector,&r,&e); CHECK(r.indexOf("ALARM_DAT")>=0); }
    // a DOS directory tree -> DFS (flattened) : build one on the PC floppy first
    { quint32 sub=0; QString e; CHECK(C->document()->dos().makeDir(0,"SUB",&e,&sub)); CHECK(C->document()->dos().addFile(sub,"X.TXT",QByteArray("xx"),false,&e)); CHECK(C->document()->dos().addFile(sub,"Y.TXT",QByteArray("yyy"),false,&e)); C->refresh(); }
    drag(*C,wt::dosTree(C),{"SUB"},*E,wt::dfsTree(E)); CHECK(E->document()->dfs(0).indexOf('$',"X_TXT")>=0 && E->document()->dfs(0).indexOf('$',"Y_TXT")>=0);
    // ... and the same directory into the ADFS floppy as a real directory
    drag(*C,wt::dosTree(C),{"SUB"},*B,wt::adfsTree(B)); { Dir r; QString e; B->document()->image().readDir(RootSector,&r,&e); int i=r.indexOf("SUB"); CHECK(i>=0 && r.entries[i].isDir()); }
    // DFS -> DOS keeps nothing but the name: 7 chars -> 8.3, locked -> read-only
    drag(*A,wt::dfsTree(A),{"$.hello"},*G,wt::dosTree(G)); { QVector<dw::fat::DEntry> L; QString e; G->document()->dos().listDir(0,&L,&e); bool h=false; for(auto&x:L) if(x.name=="HELLO"){ h=true; CHECK(x.attr&dw::fat::AttrR);} CHECK(h); }
    // read-only target: the ADFS side of the hybrid refuses (checked via paneEditable, no dialog needed)
    drag(*A,wt::dfsTree(A),{"$.hello"},*F,wt::dosTree(F)); { QVector<dw::fat::DEntry> L; QString e; F->document()->dos().listDir(0,&L,&e); bool h=false; for(auto&x:L) if(x.name=="HELLO") h=true; CHECK(h); }

    // ---------------------------------------------------------------- host drops on the other kinds of disc
    dropFiles(*G,wt::dosTree(G),{"/tmp/drop/proj/sub"}); { QVector<dw::fat::DEntry> L; QString e; G->document()->dos().listDir(0,&L,&e); bool s=false; for(auto&x:L) if(x.name=="SUB"&&x.isDir()) s=true; CHECK(s); }
    // DFS rename / properties / delete through the real slots
    { auto*it=find(wt::dfsTree(A),"$.prog"); A->tabWidget()->setCurrentWidget(wt::dfsTree(A)); wt::dfsTree(A)->clearSelection(); it->setSelected(true);
      whenModal<QInputDialog>([](QInputDialog* dlg){ dlg->setTextValue("prog2"); dlg->accept(); },"no rename dialog");
      QMetaObject::invokeMethod(A,"renameSelected",Qt::DirectConnection); CHECK(A->document()->dfs(0).indexOf('$',"prog2")>=0 && A->document()->dfs(0).indexOf('$',"prog")<0); }
    { A->tabWidget()->setCurrentWidget(wt::dfsTree(A)); QTreeWidgetItem* root=wt::dfsTree(A)->topLevelItem(0); wt::dfsTree(A)->clearSelection(); root->setSelected(true);
      whenModal<QInputDialog>([](QInputDialog* dlg){ dlg->setTextValue("SIDE ZERO"); dlg->accept(); },"no title dialog");
      QMetaObject::invokeMethod(A,"renameSelected",Qt::DirectConnection); CHECK(A->document()->dfs(0).title()=="SIDE ZERO"); }


    // ---------------------------------------------------------------- menus and buttons: the same order as CP/M Disk Wrangler's
    {   // (this program's extra items sit in between; with them taken out, both programs list the same things in the same order)
        QStringList edit, buttons, common;
        for(QAction* m : A->menuBar()->actions()) if(m->menu() && m->text()=="&Edit")
            for(QAction* a : m->menu()->actions()) edit << (a->isSeparator()?QString("-"):a->text().remove('&'));
        for(QToolBar* tb : A->findChildren<QToolBar*>()) for(QPushButton* b : tb->findChildren<QPushButton*>()) buttons << b->text();
        printf("  Edit: %s\n  buttons: %s\n",qPrintable(edit.join(" | ")),qPrintable(buttons.join(" | ")));
        CHECK(edit==QStringList({"View (text / hex / BASIC)","Extract to folder...","-","Add files...","Add folder...","New directory...","-",
                                 "Copy","Paste","-","Rename...","Properties / attributes...","Delete","Undelete...","-","Rename disc / volume...","Boot option..."}));
        QStringList bar, view;                                             // the View menu (core v1.8.0), between Edit and Tools
        for(QAction* m : A->menuBar()->actions()) if(m->menu()){ bar << m->text(); if(m->text()=="&View") for(QAction* a : m->menu()->actions()) view << a->text(); }
        CHECK(bar==QStringList({"&File","&Edit","&View","&Tools","&Help"}) && view==QStringList({"Show &deleted files"}));
        CHECK(buttons==QStringList({"View","Extract","Add files","Add folder","New dir","Rename","Properties","Delete"}));
        for(const QString& b : buttons) if(b!="Add folder" && b!="New dir") common << b;
        CHECK(common==QStringList({"View","Extract","Add files","Rename","Properties","Delete"}));   // = CP/M Disk Wrangler's, before its Format
        QPushButton* nd=nullptr; for(QPushButton* b : A->findChildren<QPushButton*>()) if(b->text()=="New dir") nd=b;
        CHECK(nd && nd->toolTip().contains("ADFS") && nd->toolTip().contains("DFS discs have no directories"));
        A->tabWidget()->setCurrentWidget(wt::dfsTree(A)); pump(); CHECK(nd && !nd->isEnabled());      // a DFS disc: greyed out, the tip says why
        CHECK(A->windowTitle()=="a.dsd * - Acorn Disk Wrangler");
        CHECK(!A->tabWidget()->tabBar()->isHidden());                       // a disc open: its tabs show
        MainWindow empty; CHECK(empty.windowTitle()=="no disc - Acorn Disk Wrangler");
        CHECK(empty.tabWidget()->tabBar()->isHidden());                     // no disc: no tab (not an "ADFS" one)
        QLabel* st=nullptr; for(QLabel* l : empty.statusBar()->findChildren<QLabel*>()) if(l->text().contains("drop one here")) st=l;
        CHECK(st!=nullptr);
        QStringList tools;                                                  // Check disc, then the disc map's two (core v1.7.0)
        for(QAction* m : A->menuBar()->actions()) if(m->menu() && m->text()=="&Tools")
            for(QAction* a : m->menu()->actions()) tools << (a->isSeparator()?QString("-"):a->text().remove('&'));
        CHECK(tools.mid(0,3)==QStringList({"Check disc","Disc map...","Clear unused space..."}));
    }

    // ---------------------------------------------------------------- copy and paste, with the platform's keys
    {
        auto action=[](MainWindow* w,const QString& text)->QAction*{ for(QAction* a : w->findChildren<QAction*>()) if(a->text()==text) return a; return nullptr; };
        auto key=[](MainWindow* w,QWidget* tree,QKeySequence::StandardKey k){ w->activateWindow(); QTest::qWaitForWindowActive(w); tree->setFocus(); pump();
            QTest::keySequence(tree,QKeySequence(k)); pump(); };
        QClipboard* cb=QApplication::clipboard();
        // copy from DFS drive 0 with Ctrl+C (the tree's own Ctrl+C, which copies a row's text, must not get it)
        A->tabWidget()->setCurrentWidget(wt::dfsTree(A)); wt::dfsTree(A)->clearSelection(); find(wt::dfsTree(A),"$.test_ba")->setSelected(true);
        key(A,wt::dfsTree(A),QKeySequence::Copy);
        const QMimeData* cm=cb->mimeData();
        CHECK(cm && cm->hasFormat(DW_MIME_CLIP) && cm->hasFormat(RetroFiles::MimeType) && cm->hasUrls() && cm->hasFormat("x-special/gnome-copied-files"));
        // paste onto drive 2 of the same disc with Ctrl+V
        wt::dfsTree(A)->clearSelection(); wt::dfsTree(A)->setCurrentItem(A->dfsRoot(1)); CHECK(A->dfsSide()==1);
        CHECK(action(A,"&Paste") && action(A,"&Paste")->isEnabled());
        key(A,wt::dfsTree(A),QKeySequence::Paste);
        { int i=A->document()->dfs(0).indexOf('$',"test_ba"), j=A->document()->dfs(1).indexOf('$',"test_ba"); CHECK(i>=0 && j>=0);
          if(i>=0&&j>=0){ QByteArray a,b; QString e; A->document()->dfs(0).readFile(A->document()->dfs(0).files()[i],&a,&e); A->document()->dfs(1).readFile(A->document()->dfs(1).files()[j],&b,&e);
            CHECK(a==b && A->document()->dfs(0).files()[i].load==A->document()->dfs(1).files()[j].load); } }
        // what was copied is kept: the file can go from the source disc and still be pasted elsewhere (here the PC floppy)
        { QString e; CHECK(A->document()->dfs(0).remove('$',"test_ba",&e)); A->refresh(); }
        C->tabWidget()->setCurrentWidget(wt::dosTree(C)); wt::dosTree(C)->setCurrentItem(wt::dosTree(C)->topLevelItem(0)); pump();
        QMetaObject::invokeMethod(C,"paste",Qt::DirectConnection);
        { QVector<dw::fat::DEntry> L; QString e; C->document()->dos().listDir(0,&L,&e); bool t=false; for(auto&x:L) if(x.name=="TEST_BA") t=true; CHECK(t); }
        // files copied in a file manager: a URL list (with an .inf beside it) ...
        { auto* m=new QMimeData; m->setUrls({QUrl::fromLocalFile("/tmp/drop/proj/hello.txt")}); cb->setMimeData(m); pump();
          E->tabWidget()->setCurrentWidget(wt::dfsTree(E)); wt::dfsTree(E)->setCurrentItem(E->dfsRoot(0)); pump();
          key(E,wt::dfsTree(E),QKeySequence::Paste); CHECK(E->document()->dfs(0).indexOf('$',"hello")>=0); }
        // ... or GNOME Files' own list
        { auto* m=new QMimeData; m->setData("x-special/gnome-copied-files","copy\nfile:///tmp/drop/proj/test.bas"); cb->setMimeData(m); pump();
          G->tabWidget()->setCurrentWidget(wt::dosTree(G)); pump();
          QMetaObject::invokeMethod(G,"paste",Qt::DirectConnection);
          QVector<dw::fat::DEntry> L; QString e; G->document()->dos().listDir(0,&L,&e); bool t=false; for(auto&x:L) if(x.name=="TEST.BAS") t=true; CHECK(t); }
        // copied here, pasted in a file manager: the files are written when it asks, as for a drag
        A->tabWidget()->setCurrentWidget(wt::dfsTree(A)); wt::dfsTree(A)->clearSelection(); find(wt::dfsTree(A),"$.prog")->setSelected(true);   // drive 2's
        QMetaObject::invokeMethod(A,"copySelected",Qt::DirectConnection);
        { const QMimeData* m=cb->mimeData(); QList<QUrl> u=m?m->urls():QList<QUrl>(); QStringList names;
          for(const QUrl& x : u) names << QFileInfo(x.toLocalFile()).fileName();
          CHECK(names==QStringList({"prog","prog.inf"}));             // the file and its .inf, as Extract and a drag write them
          if(!u.isEmpty()){ QFile f(u[0].toLocalFile()); CHECK(f.open(QIODevice::ReadOnly)); int i=A->document()->dfs(1).indexOf('$',"prog"); QByteArray want; QString e;
            if(i>=0) A->document()->dfs(1).readFile(A->document()->dfs(1).files()[i],&want,&e); CHECK(i>=0 && f.readAll()==want); }
          CHECK(m && m->data("x-special/gnome-copied-files").startsWith("copy\nfile://")); }
        // nothing to paste into a read-only disc (the ADFS side of the 640K hybrid)
        F->tabWidget()->setCurrentIndex(0); pump(); CHECK(action(F,"&Paste") && !action(F,"&Paste")->isEnabled());
    }

    // ---------------------------------------------------------------- optional: a REAL Acorn 640K hybrid disc (argv[2], modified: pass a copy)
    if(argc>2){
        QByteArray before; { QFile f(argv[2]); f.open(QIODevice::ReadOnly); before=f.readAll(); }
        MainWindow* H=openWin(argv[2]);
        printf("real hybrid tabs: %s\n",qPrintable(tabTexts(*H).join("|")));
        CHECK(tabTexts(*H)==QStringList({"ADFS (read-only)","DOS Plus (640K hybrid)"})); CHECK(H->document()->info().kind==DiskInfo::AdfsDosHybrid);
        CHECK(!H->document()->image().needsPadding()); CHECK(H->document()->image().editable()); CHECK(!H->paneEditable(PaneAdfs)); CHECK(H->paneEditable(PaneDos));
        CHECK(H->document()->dos().label()=="M512 Disk 1"); CHECK(H->document()->dos().totalClusters()==316);
        { QVector<dw::fat::DEntry> L; QString e; CHECK(H->document()->dos().listDir(0,&L,&e));   // real CONTENT, not just structure: ISSUE.BAT must be a readable batch file
          bool seen=false; for(auto&x:L) if(x.name=="ISSUE.BAT"){ seen=true; QByteArray b; CHECK(H->document()->dos().readFile(x,&b,&e)); CHECK(b.startsWith("echo off\r\n")); } CHECK(seen); }
        CHECK(!H->document()->image().dirty());
        dropFiles(*H,wt::dosTree(H),{"/tmp/drop/proj/hello.txt","/tmp/drop/proj/sub"});
        CHECK(H->document()->image().dirty()); CHECK(H->save());
        CHECK(QFile(argv[2]).size()==655360);
        QByteArray after; { QFile f(argv[2]); f.open(QIODevice::ReadOnly); after=f.readAll(); }
        CHECK(after.left(16*256)==before.left(16*256));
        // the real ADFS side can be browsed and copied FROM (here to the ADFS floppy window B), but not into
        // (B already holds a 3584-byte DOSBOOT from the hard disc, so this asks before replacing it with the hybrid's 2303-byte one)
        autoYes(); drag(*H,wt::adfsTree(H),{"dosboot"},*B,wt::adfsTree(B));
        { Dir r; QString e; B->document()->image().readDir(RootSector,&r,&e); int i=r.indexOf("dosboot"); CHECK(i>=0 && r.entries[i].length==2303); }
        // DOS files copy out of the real disc into a DFS side
        autoYes(); drag(*H,wt::dosTree(H),{"ALARM.DAT"},*A,wt::dfsTree(A),QString(),A->dfsRoot(1)); CHECK(A->document()->dfs(1).indexOf('$',"ALARM_D")>=0);
        CHECK(B->save()); CHECK(A->save());
    }

    // ---------------------------------------------------------------- Save as: B (the ADFS L floppy, with unsaved changes) to a new file
    {
        QString orig=B->document()->image().path(), copy=QFileInfo(d+"/b-copy.adl").absoluteFilePath();
        QFile::remove(copy);
        QByteArray before; { QFile f(orig); f.open(QIODevice::ReadOnly); before=f.readAll(); }
        B->tabWidget()->setCurrentWidget(wt::adfsTree(B)); CHECK(B->setBootOption(2));   // an unsaved change for the copy to carry
        CHECK(B->document()->image().dirty());
        whenModal<QFileDialog>([copy](QFileDialog* fd){ fd->selectFile(copy); QMetaObject::invokeMethod(fd,"accept"); },"no Save as dialog");
        QMetaObject::invokeMethod(B,"saveAsDialog",Qt::DirectConnection); pump();
        CHECK(B->document()->image().path()==copy);                       // the window carries on with the copy
        CHECK(!B->document()->image().dirty());                           // the changes went into it
        CHECK(QFileInfo(copy).size()==655360);
        CHECK(B->windowTitle().startsWith("b-copy.adl - "));
        QByteArray after; { QFile f(orig); f.open(QIODevice::ReadOnly); after=f.readAll(); }
        CHECK(after==before);                                 // the original file is untouched
        MainWindow re; CHECK(re.openFile(copy));             // the copy reopens with the files in it
        Dir r; QString e; CHECK(re.document()->image().readDir(RootSector,&r,&e)); CHECK(r.indexOf("hello")>=0 && r.indexOf("BeebSCSI")>=0);
        CHECK(re.bootOption()==2);                            // ... and the change made before Save as
    }


    // ---------------------------------------------------------------- DFS: several files into one directory (a rename), clashes trapped
    {
        A->tabWidget()->setCurrentWidget(wt::dfsTree(A)); pump();
        auto row=[&](int side,const QString& n)->QTreeWidgetItem*{ QTreeWidgetItem* r=A->dfsRoot(side); if(r) for(int i=0;i<r->childCount();++i) if(r->child(i)->data(0,Qt::UserRole+1).toString()==n) return r->child(i); return nullptr; };
        auto select=[&](QList<QPair<int,QString>> l){ wt::dfsTree(A)->clearSelection(); for(auto&p:l){ auto*it=row(p.first,p.second); if(it) it->setSelected(true); else { printf("  (no row %d:%s)\n",p.first,qPrintable(p.second)); ++fails; } } };
        auto has=[&](int side,QChar dir,const QString& n){ int i=A->document()->dfs(side).indexOf(dir,n); return i>=0 && A->document()->dfs(side).files()[i].dir==dir; };
        QStringList clashes, errors;
        // two files, both sides at once: each keeps its name and side
        select({{0,"$.a_bin"},{0,"$.b_bin"},{1,"$.hello"}});
        CHECK(A->dfsMoveSelected('G',false,&clashes,&errors)==3 && clashes.isEmpty() && errors.isEmpty());
        CHECK(has(0,'G',"a_bin") && has(0,'G',"b_bin") && has(1,'G',"hello") && !has(0,'$',"a_bin") && has(0,'$',"hello"));
        // a name already in the directory: nothing moves; then "move the others"
        { QString e; CHECK(A->document()->dfs(0).modify('$',"d_bin",'K',"c_bin",false,0,0,&e)); A->refresh(); }    // K.c_bin is taken
        select({{0,"$.c_bin"},{0,"$.hello"}});
        CHECK(A->dfsMoveSelected('K',false,&clashes,&errors)==0 && clashes.size()==1 && clashes[0].startsWith("$.c_bin: K.c_bin"));
        CHECK(has(0,'$',"c_bin") && has(0,'$',"hello"));
        CHECK(A->dfsMoveSelected('k',true,&clashes,&errors)==1 && has(0,'k',"hello") && has(0,'$',"c_bin"));  // k and K are one directory
        A->refresh();
        // two selected files that would get the same name; and a file already there just changes the letter's case
        { QString e; CHECK(A->document()->dfs(0).addFile('$',"hello",QByteArray("x"),0,0,false,false,&e)); A->refresh(); }
        select({{0,"k.hello"},{0,"$.hello"}});
        CHECK(A->dfsMoveSelected('K',false,&clashes,&errors)==0 && clashes.size()==1);
        select({{0,"k.hello"}});
        CHECK(A->dfsMoveSelected('K',false,&clashes,&errors)==1 && has(0,'K',"hello"));
        A->refresh();
        // the same through Edit > Properties: a letter for several files, a clash, "Move the others"
        select({{0,"$.c_bin"},{0,"$.prog2"}});
        whenModal<QDialog>([](QDialog* dlg){ QLineEdit* le=dlg->findChild<QLineEdit*>();
            whenModal<QMessageBox>([](QMessageBox* mb){ printf("  asked: %s\n",qPrintable(mb->text().section('\n',0,0))); mb->button(QMessageBox::Yes)->click(); },
                                   "no clash question");          // after the Properties dialog: the clash question
            if(le){ le->setText("K"); dlg->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click(); } else printf("  (no letter field)\n"); },
                           "no properties dialog");
        QMetaObject::invokeMethod(A,"editProperties",Qt::DirectConnection); pump();
        CHECK(has(0,'K',"prog2") && has(0,'$',"c_bin") && has(0,'K',"c_bin"));
        printf("  drive 0 now:"); for(auto&f:A->document()->dfs(0).files()) printf(" %s",qPrintable(f.fullName())); printf("\n");
    }

    // ---------------------------------------------------------------- a tape (series cfs-1, cfs-2): its own window and pane, in tape
    // order; its files dragged onto an ADFS and a DFS window keep load and exec, and drop the protected flag; files dropped on
    // it go on its end; rows dragged within it move; rename, properties, delete; saved and read back
    {
        using Act=dw::ui::DiscWindow::Act;
        MainWindow* T=openWin(d+"/h.uef");
        DropTree* tt=static_cast<DropTree*>(T->pane("Tape"));
        CHECK(T->document()->isTape()); CHECK(tabTexts(*T)==QStringList({"Tape"})); CHECK(!T->tabWidget()->tabBar()->isHidden());
        printf("tape tabs: %s\n",qPrintable(tabTexts(*T).join("|")));
        CHECK(T->windowTitle().startsWith("h.uef - "));
        QTreeWidgetItem* root=tt->topLevelItemCount()==1 ? tt->topLevelItem(0) : nullptr;
        CHECK(root && root->childCount()==4);
        if(root && root->childCount()==4){
            QStringList shown,names; for(int i=0;i<4;++i){ shown<<root->child(i)->text(0); names<<root->child(i)->data(0,RoleName).toString(); }
            printf("tape rows: %s / %s\n",qPrintable(shown.join(",")),qPrintable(names.join(",")));
            CHECK(shown==QStringList({"GAME","LOADER","GAME","EMPTY"}));              // in tape order, by their own names
            CHECK(names==QStringList({"GAME","LOADER","GAME (2)","EMPTY"}));          // told apart underneath
            CHECK(root->child(1)->text(1)=="P" && root->child(0)->text(1).isEmpty());
            CHECK(root->child(0)->text(2).trimmed()=="00001900" && root->child(0)->text(4).trimmed()=="600" && root->child(0)->text(5).trimmed()=="3");
        }
        tt->clearSelection(); if(auto* it=find(tt,"GAME")) it->setSelected(true); pump();
        CHECK(T->action(Act::Copy)->isEnabled() && T->action(Act::View)->isEnabled() && T->action(Act::Extract)->isEnabled());
        CHECK(T->action(Act::AddFiles)->isEnabled() && T->action(Act::Delete)->isEnabled() && T->action(Act::Rename)->isEnabled()
              && T->action(Act::Properties)->isEnabled() && !T->action(Act::Save)->isEnabled());
        CHECK(!T->action(Act::AddFolder)->isEnabled() && !T->action(Act::NewDirectory)->isEnabled());   // a tape has no folders
        CHECK(T->paneEditable(PaneTape) && T->readOnlyReason().isEmpty());
        // onto ADFS: GAME and the protected LOADER (it arrives readable and writable, not execute-only)
        drag(*T,tt,{"GAME","LOADER"},*B,wt::adfsTree(B));
        { Dir r; QString e; B->document()->image().readDir(RootSector,&r,&e); int g=r.indexOf("GAME"), l=r.indexOf("LOADER");
          CHECK(g>=0 && l>=0);
          if(g>=0){ QByteArray a; B->document()->image().readFile(r.entries[g],&a,&e); CHECK(a.size()==600 && r.entries[g].load==0x1900 && r.entries[g].exec==0x8023); }
          if(l>=0){ CHECK(r.entries[l].load==0xFFFF0E00 && r.entries[l].exec==0xFFFF801F && r.entries[l].length==300);
                    CHECK(r.entries[l].attrString().contains('R') && r.entries[l].attrString().contains('W') && !r.entries[l].attrString().contains('E')); } }
        // onto DFS: the second GAME (named GAME there) and EMPTY; addresses narrowed to 18 bits as DFS keeps them
        drag(*T,tt,{"GAME (2)","EMPTY"},*E,wt::dfsTree(E));
        { int i=E->document()->dfs(0).indexOf('$',"GAME"), j=E->document()->dfs(0).indexOf('$',"EMPTY");
          CHECK(i>=0 && j>=0);
          if(i>=0){ auto f=E->document()->dfs(0).files()[i]; CHECK(f.length==100 && f.load==0x3000 && f.exec==0x3000 && !f.locked); }
          if(j>=0) CHECK(E->document()->dfs(0).files()[j].length==0); }
        CHECK(!T->document()->dirty());                                          // a copy: the tape is untouched
        // Edit > Copy on the tape, Paste in the DFS window: LOADER again, through the clipboard
        tt->clearSelection(); if(auto* it=find(tt,"LOADER")) it->setSelected(true); pump();
        T->copySelected(); pump();
        E->tabWidget()->setCurrentWidget(wt::dfsTree(E)); wt::dfsTree(E)->setCurrentItem(E->dfsRoot(0)); pump();
        E->paste(); pump();
        { int i=E->document()->dfs(0).indexOf('$',"LOADER"); CHECK(i>=0 && E->document()->dfs(0).files()[i].load==0x30E00); }

        // writing (series cfs-2). A host file dropped on the tape: added at its end
        auto rowsOf=[&]{ QStringList l; QTreeWidgetItem* r=tt->topLevelItemCount()==1?tt->topLevelItem(0):nullptr;
                         for(int i=0;r&&i<r->childCount();++i) l<<r->child(i)->text(0); return l; };
        auto settle=[&](int n){ for(int i=0;i<40 && rowsOf().size()!=n;++i){ pump(); QTest::qWait(50); } };
        dropFiles(*T,tt,{"/tmp/drop/proj/hello.txt"}); settle(5);
        printf("tape after a drop: %s\n",qPrintable(rowsOf().join(",")));
        CHECK(rowsOf()==QStringList({"GAME","LOADER","GAME","EMPTY","hello"}) && T->document()->dirty() && T->action(Act::Save)->isEnabled());
        CHECK(T->windowTitle().startsWith("h.uef * - "));
        // a DFS file dragged from another window: added too, as K.prog2 (a letter other than $ stays in the name)
        drag(*A,wt::dfsTree(A),{"K.prog2"},*T,tt); settle(6);
        CHECK(rowsOf().value(5)=="K.prog2");
        // a name on the tape already, another file (a host file LOADER of other bytes): added at the end, no question
        // (a tape holds any number of files of one name)
        { QDir().mkpath(d+"/other"); QFile f(d+"/other/LOADER"); CHECK(f.open(QIODevice::WriteOnly) && f.write("another LOADER")==14); }
        dropFiles(*T,tt,{d+"/other/LOADER"}); settle(7);
        CHECK(rowsOf().size()==7 && rowsOf().value(6)=="LOADER");
        { dw::fs::Entry e; QString err; CHECK(T->document()->cfs()->stat(dw::fs::Path({"LOADER (2)"}),&e,&err) &&
                                               e.label=="LOADER" && e.size==14); }
        // a file identical to one on the tape (GAME, copied onto ADFS above, back): asked (No: nothing added)
        static bool askedSame; askedSame=false;   // static: the timer's lambda may outlive this block
        whenModal<QMessageBox>([](QMessageBox* mb){ printf("  asked: %s\n",qPrintable(mb->text()));
                                   askedSame=mb->text().contains("already on the tape"); mb->button(QMessageBox::No)->click(); },"no same-file question");
        drag(*B,wt::adfsTree(B),{"GAME"},*T,tt); pump(); QTest::qWait(200); pump();
        CHECK(askedSame && rowsOf().size()==7);
        // rows dragged within the tape: EMPTY and hello onto the first GAME, so before it
        drag(*T,tt,{"EMPTY","hello"},*T,tt,"GAME"); pump();
        printf("tape after a move: %s\n",qPrintable(rowsOf().join(",")));
        CHECK(rowsOf()==QStringList({"EMPTY","hello","GAME","LOADER","GAME","K.prog2","LOADER"}));
        // rename (F2): hello is HELLO
        tt->clearSelection(); if(auto* it=find(tt,"hello")) { tt->setCurrentItem(it); tt->clearSelection(); it->setSelected(true); } pump();
        whenModal<QInputDialog>([](QInputDialog* dlg){ dlg->setTextValue("HELLO"); dlg->accept(); },"no rename dialog");
        T->action(Act::Rename)->trigger(); pump();
        CHECK(rowsOf().value(1)=="HELLO");
        // properties: HELLO protected, load &1900
        tt->clearSelection(); if(auto* it=find(tt,"HELLO")) it->setSelected(true); pump();
        whenModal<QDialog>([](QDialog* dlg){
            auto* cb=dlg->findChild<QCheckBox*>(); QList<QLineEdit*> le=dlg->findChildren<QLineEdit*>();
            if(cb && le.size()==3){ cb->setChecked(true); le[1]->setText("1900"); dlg->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click(); }
            else { printf("  (tape properties: %d fields)\n",int(le.size())); dlg->reject(); } },"no properties dialog");
        QMetaObject::invokeMethod(T,"editProperties",Qt::DirectConnection); pump();
        { dw::fs::Entry e; QString err; CHECK(T->document()->cfs()->stat(dw::fs::Path({"HELLO"}),&e,&err) && e.attrs.value("protected").toBool() &&
                                               e.attrs.value("load").toUInt()==0x1900); }
        // delete both GAMEs (the second is removed first, so the first keeps its name)
        tt->clearSelection(); for(const char* n:{"GAME","GAME (2)"}) if(auto* it=find(tt,n)) it->setSelected(true); pump();
        autoYes(); T->action(Act::Delete)->trigger(); pump();
        printf("tape after a delete: %s\n",qPrintable(rowsOf().join(",")));
        CHECK(rowsOf()==QStringList({"EMPTY","HELLO","LOADER","K.prog2","LOADER"}));
        // saved (as it was: plain UEF), and read back from the file
        CHECK(T->save() && !T->document()->dirty());
        { dw::tape::TapeFile f; QString err; CHECK(f.open(d+"/h.uef",&err) && !f.gzip());
          const Acorn::Cfs::Tape r=Acorn::Cfs::read(dw::tape::pieces(f)); QStringList n;
          for(const auto& i:r.items) n<<QString::fromLatin1(i.file.name);
          CHECK(n==QStringList({"EMPTY","HELLO","LOADER","K.prog2","LOADER"}) && r.items.value(1).file.isProtected() && r.items.value(1).file.data.size()>0); }
        // copied, and pasted as from another copy of the program (only its files and their list on the clipboard): the
        // list says it is a tape, so load and exec are kept (deliberate change 36)
        tt->clearSelection(); if(auto* it=find(tt,"LOADER")) it->setSelected(true); pump();
        QMetaObject::invokeMethod(T,"copySelected",Qt::DirectConnection);
        QClipboard* cb=QApplication::clipboard();
        const QByteArray list=cb->mimeData()?cb->mimeData()->data(RetroFiles::MimeType):QByteArray();
        CHECK(QJsonDocument::fromJson(list).object().value("source").toObject().value("filesystem").toString()=="cfs");
        dw::fs::Entry onTape, onDisc; QString err;
        CHECK(T->document()->cfs()->stat(dw::fs::Path({"LOADER"}),&onTape,&err) && onTape.attrs.value("load").toUInt()!=0);
        CHECK(NewDisc::create(d+"/fromtape.adl",NewDisc::AdfsL,"TAPE",false,&err));
        MainWindow* P=openWin(d+"/fromtape.adl");
        auto* other=new QMimeData; other->setData(RetroFiles::MimeType,list); cb->setMimeData(other); pump();
        QMetaObject::invokeMethod(P,"paste",Qt::DirectConnection); pump();
        CHECK(P->document()->disc().volume(0)->stat(dw::fs::Path({"LOADER"}),&onDisc,&err));
        CHECK(onDisc.attrs.value("load")==onTape.attrs.value("load") && onDisc.attrs.value("exec")==onTape.attrs.value("exec"));
        P->document()->revert();
    }

    // ---------------------------------------------------------------- Acorn Atom DOS discs (series atom)
    {
        auto toolsAction=[](MainWindow* w,const QString& text)->QAction*{
            for(QAction* m : w->menuBar()->actions()) if(m->menu() && m->text()=="&Tools")
                for(QAction* a : m->menu()->actions()) if(a->text().remove('&')==text) return a;
            return nullptr; };
        auto statusOf=[](MainWindow* w){ QString t; for(QLabel* l : w->statusBar()->findChildren<QLabel*>()) t+=l->text()+"|"; return t; };
        // a disc as the Atom's DOS writes it: BASIC in its default directory (a space), 16-bit addresses
        QByteArray img(400*256,0);
        img.replace(0,8,"ATOMDISC"); img.replace(8,8,QByteArray("BASIC  ")+' ');
        img[256+5]=8; img[256+6]=1; img[256+7]=char(0x90);
        const char e[8]={0x00,char(0xC0),char(0xB2),char(0xC2),0x00,0x01,0x00,0x02};    // C000 C2B2 256 bytes at 2
        img.replace(256+8,8,QByteArray(e,8));
        { QFile f(d+"/atom.ssd"); f.open(QIODevice::WriteOnly); f.write(img); }
        QByteArray blank(400*256,0); blank[256+6]=1; blank[256+7]=char(0x90);         // what the Atom's FORMAT leaves
        { QFile f(d+"/blank.ssd"); f.open(QIODevice::WriteOnly); f.write(blank); }
        QByteArray prog; prog.append(char(0x00)).append(char(0x29)).append(char(0xB2)).append(char(0xC2));   // AtomInPC: 2900 C2B2
        prog.append(QByteArray(12,0)).append(QByteArray(300,'p'));                       // length 0: the rest of the file
        { QFile f(d+"/PROG"); f.open(QIODevice::WriteOnly); f.write(prog); }
        MainWindow* M=openWin(d+"/atom.ssd");
        M->tabWidget()->setCurrentWidget(wt::dfsTree(M)); pump();
        QTreeWidgetItem* b=find(wt::dfsTree(M)," .BASIC");
        CHECK(b && b->text(0)=="BASIC" && b->text(2).trimmed()=="C000" && b->text(3).trimmed()=="C2B2");   // as the Atom's *CAT
        CHECK(tabTexts(*M)==QStringList({"Atom DOS"}));
        CHECK(statusOf(M).contains("Atom DOS - 1 file") && !statusOf(M).contains("boot"));
        QAction* readAtom=toolsAction(M,"Read as Acorn Atom DOS (DFS discs)");
        QAction* inPc=toolsAction(M,"Read AtomInPC headers when adding to an Atom disc");
        CHECK(readAtom && readAtom->isChecked() && !readAtom->isEnabled());   // a file in its directory: no DFS reading
        for(QAction* m : M->menuBar()->actions()) if(m->menu() && m->text()=="&Edit")
            for(QAction* a : m->menu()->actions()) if(a->text()=="&Boot option...") CHECK(!a->isEnabled());
        // AtomInPC: off, the header stays; on, it is taken off and gives the addresses
        CHECK(inPc && !inPc->isChecked());
        dropFiles(*M,wt::dfsTree(M),{d+"/PROG"});
        QTreeWidgetItem* p1=find(wt::dfsTree(M)," .PROG");
        CHECK(p1 && p1->text(4).trimmed()=="316" && p1->text(2).trimmed()=="0000");
        inPc->setChecked(true);
        autoYes(); dropFiles(*M,wt::dfsTree(M),{d+"/PROG"}); pump();          // it exists: replace
        p1=find(wt::dfsTree(M)," .PROG");
        CHECK(p1 && p1->text(4).trimmed()=="300" && p1->text(2).trimmed()=="2900" && p1->text(3).trimmed()=="C2B2");
        inPc->setChecked(false);
        CHECK(M->save());
        { QFile f(d+"/atom.ssd"); f.open(QIODevice::ReadOnly); const QByteArray c=f.read(512);
          int at=-1; for(int i=1;i<=quint8(c[256+5])/8;++i) if(c.mid(i*8,7)=="PROG   ") at=i;
          CHECK(at>0 && c[at*8+7]==' ' && quint8(c[256+4])==0 && quint8(c[256+6])==1); }       // a space; byte 4 never counted
        atomDirectories(M,d+"/atom.ssd");
        M->close(); pump();
        // a blank disc reads as DFS until told; Read as Acorn Atom DOS, then back (nothing written)
        MainWindow* N=openWin(d+"/blank.ssd");
        N->tabWidget()->setCurrentWidget(wt::dfsTree(N)); pump();
        readAtom=toolsAction(N,"Read as Acorn Atom DOS (DFS discs)");
        CHECK(tabTexts(*N)==QStringList({"DFS"}));
        CHECK(statusOf(N).contains("DFS - 0 files") && readAtom && readAtom->isEnabled() && !readAtom->isChecked());
        readAtom->trigger(); pump();
        CHECK(N->atomDisc() && readAtom->isChecked() && readAtom->isEnabled() && statusOf(N).contains("Atom DOS - 0 files"));
        CHECK(tabTexts(*N)==QStringList({"Atom DOS"}));
        CHECK(N->openFile(d+"/blank.ssd")); pump();
        CHECK(N->atomDisc());                                                 // still Atom DOS when the file is read again
        readAtom->trigger(); pump();
        CHECK(!N->atomDisc() && !readAtom->isChecked() && tabTexts(*N)==QStringList({"DFS"}));
        { QFile f(d+"/blank.ssd"); f.open(QIODevice::ReadOnly); CHECK(f.readAll()==blank); }
        N->close(); pump();
        // a new Atom disc opens as Atom DOS (MainWindow::openNextAs, as File > New image does)
        QFile::copy(d+"/blank.ssd",d+"/new.ssd");
        MainWindow::openNextAs(d+"/new.ssd","atom");
        MainWindow* O=openWin(d+"/new.ssd");
        CHECK(O->atomDisc());
        O->close(); pump();
    }

    // ---------------------------------------------------------------- the disc map and Clear unused space (series map-acorn)
    {
        using Act=dw::ui::DiscWindow::Act;
        auto mapOf=[](MainWindow* w)->dw::ui::DiscMapWindow*{ w->action(Act::DiscMap)->trigger(); pump(); return w->discMapWindow(); };
        auto count=[](const dw::fs::UsageMap& m,dw::fs::Use u){ int n=0; for(const dw::fs::UsageCell& c : m.cells) if(c.use==u) ++n; return n; };
        // every disc of the folder: the map, in the disc's own tracks (an Acorn floppy's sectors from 0, a PC's from 1)
        struct Want { MainWindow* w; int cells, rows, firstId; } wants[]={{A,800,80,0},{B,2560,160,0},{C,1440,160,1},{F,2560,160,0},{G,800,160,0}};
        for(const Want& x : wants){
            dw::ui::DiscMapWindow* m=mapOf(x.w);
            CHECK(m && m->isVisible() && x.w->action(Act::DiscMap)->isEnabled());
            if(!m) continue;
            printf("  map of %s: %d cells, %d rows, notes: %s\n",qPrintable(QFileInfo(x.w->document()->path()).fileName()),int(m->map().cells.size()),
                   m->grid()->rows(),qPrintable(m->map().notes.join("; ")));
            CHECK(m->map().cells.size()==x.cells && m->grid()->rows()==x.rows && m->map().tracks.value(0).ids.value(0)==x.firstId && m->map().notes.isEmpty());
            CHECK(count(m->map(),dw::fs::Use::Outside)==0 && m->map().conflicts==0);
        }
        // the hard disc: a strip of runs; the DOS Plus partition shown as DOS's, not as the file $.DOS.DRIVE_C
        {
            dw::ui::DiscMapWindow* m=mapOf(D);
            CHECK(m && m->map().synthetic && m->map().cells.size()>dw::ui::DiscMapGrid::MaxCells);
            int dos=-1, adfs=-1;
            for(int i=0;i<D->document()->disc().mounts().size();++i){ const QString l=D->document()->disc().mounts()[i].label; if(l=="DOS") dos=i; if(l=="ADFS") adfs=i; }
            int asFile=0, asDos=0;
            if(m) for(const dw::fs::UsageCell& c : m->map().cells){
                if(c.owner>=0 && m->map().owners[c.owner].path==dw::fs::Path({"DOS","DRIVE_C"})) ++asFile;
                if(c.mount==dos) ++asDos; }
            printf("  hard disc: DOS mount %d (%d sectors), ADFS %d, shown as the file: %d\n",dos,asDos,adfs,asFile);
            CHECK(dos>adfs && adfs>=0 && asDos>1000 && asFile==0);
            // its runs listed under the strip (the owner: "an RLE type map"); a row shows its first sector
            CHECK(m && m->runsList()->isVisibleTo(m) && m->runs().size()>100 && m->runsList()->topLevelItemCount()==m->runs().size());
            if(m && m->runs().size()>3){ m->runsList()->setCurrentItem(m->runsList()->topLevelItem(2));
                CHECK(m->grid()->current()==m->runs()[2].first && m->detailText().contains("$.Format")); }
        }
        // the ADFS L disc: a file selected in the window is picked out on the map; a click on its cell selects it
        {
            dw::ui::DiscMapWindow* m=B->discMapWindow();
            QTreeWidget* t=wt::adfsTree(B);
            QTreeWidgetItem* it=nullptr; for(QTreeWidgetItem* r : t->findItems("*",Qt::MatchWildcard|Qt::MatchRecursive)) if(!it && !r->data(0,RoleIsDir).toBool() && !r->data(0,RoleIsRoot).toBool()) it=r;
            CHECK(it!=nullptr);
            const QString name=it?it->text(0):QString();
            if(it){ t->clearSelection(); t->setCurrentItem(it); it->setSelected(true); pump(); }
            int owner=-1; for(int o : m->grid()->highlight()) owner=o;
            CHECK(m->grid()->highlight().size()==1 && owner>=0 && m->map().owners[owner].path.name()==name);
            int cell=-1; for(int i=0;i<m->map().cells.size() && cell<0;++i) if(m->map().cells[i].owner==owner) cell=i;
            t->clearSelection(); pump();
            m->showCell(cell); emit m->grid()->ownerClicked(owner); pump();
            CHECK(B->selectedFiles().size()==1 && B->selectedFiles()[0].path.name()==name);
            CHECK(m->detailText().contains(name) && m->detailText().contains("Sector") && m->hexText().startsWith("0000  "));
            // cleared from the map window's own button, with no questions: free sectors E5, the map redrawn at once
            const bool before=dw::ui::DiscWindow::autoAnswer; dw::ui::DiscWindow::autoAnswer=true;
            QPushButton* clear=nullptr; for(QPushButton* b : m->findChildren<QPushButton*>()) if(b->text().startsWith("Clear unused")) clear=b;
            CHECK(clear && clear->isEnabled());
            if(clear) clear->click(); pump();
            dw::ui::DiscWindow::autoAnswer=before;
            int notE5=0; QString err;
            for(int i=0;i<m->map().cells.size();++i) if(dw::fs::useIsFree(m->map().cells[i].use)){
                QByteArray b; B->document()->disc().sectorBytes(m->map(),i,&b); if(b!=QByteArray(256,char(0xE5))) ++notE5; }
            CHECK(B->document()->dirty() && count(m->map(),dw::fs::Use::FreeData)==0 && count(m->map(),dw::fs::Use::FreeBlank)>0 && notE5==0);
            m->close(); pump();
        }
        // the hybrid: the ADFS side is read-only, so only DOS's free space is cleared, and it says so
        {
            dw::fs::WipeResult r; QString err;
            CHECK(F->action(Act::ClearUnused)->isEnabled());
            CHECK(F->clearUnusedSpace(dw::fs::WipeOptions(),&r,&err) && r.sectors>0);
            printf("  hybrid: %d sectors, skipped: %s\n",r.sectors,qPrintable(r.skipped.join("; ")));
            CHECK(r.skipped.size()==1 && r.skipped[0].startsWith("ADFS"));
        }
        // a tape: no disc map
        {
            QFile::copy(d+"/h.uef",d+"/map.uef");
            MainWindow* T=openWin(d+"/map.uef");
            CHECK(!T->action(Act::DiscMap)->isEnabled() && !T->action(Act::ClearUnused)->isEnabled());
            T->close(); pump();
        }
        for(MainWindow* w : {A,C,D,F,G}) if(w->discMapWindow()) w->discMapWindow()->close();
        pump();
    }

    // ---------------------------------------------------------------- undelete (series undelete): FAT through the core, in the DOS pane
    {
        using Act=dw::ui::DiscWindow::Act;
        auto deletedRows=[](MainWindow* w){ QVector<QTreeWidgetItem*> out; QTreeWidget* t=wt::dosTree(w); QList<QTreeWidgetItem*> q;
            for(int i=0;t && i<t->topLevelItemCount();++i) q<<t->topLevelItem(i);
            while(!q.isEmpty()){ QTreeWidgetItem* it=q.takeFirst(); if(dw::ui::VolumePane::rowOf(it).isDeleted()) out<<it; for(int i=0;i<it->childCount();++i) q<<it->child(i); }
            return out; };
        auto choose=[](MainWindow* w,QTreeWidgetItem* it){ w->tabWidget()->setCurrentWidget(wt::dosTree(w)); QTreeWidget* t=it->treeWidget();
            // current without a selection command: Qt reads the keyboard's modifiers for one, and the copy and paste
            // section's Ctrl keys can leave them looking held (a toggle)
            t->clearSelection(); t->setCurrentItem(it,0,QItemSelectionModel::NoUpdate); it->setSelected(true); pump(); };
        auto status=[](MainWindow* w){ return w->statusBar()->currentMessage(); };
        const bool before=dw::ui::DiscWindow::autoAnswer; dw::ui::DiscWindow::autoAnswer=true;      // the lost first letter: X
        QString err;
        // a PC disc: two files written, one deleted and saved; listed, undeleted from the menu, Revert
        MainWindow* U=openWin(d+"/u.img");
        const int um=U->document()->dosMount();
        dw::fs::Volume* v=U->document()->disc().volume(um);
        QByteArray gone(3000,0); for(int i=0;i<gone.size();++i) gone[i]=char(i*7);
        CHECK(v && U->document()->disc().transact([&](QString* e){ return v->write(dw::fs::Path(),"GONE.BIN",gone,{},QDateTime(),false,e)
                  && v->write(dw::fs::Path(),"KEEP.TXT",QByteArray(700,'k'),{},QDateTime(),false,e); },&err));
        CHECK(U->deleteFiles({dw::ui::DiscWindow::Item(um,dw::fs::Path({"GONE.BIN"}))},&err) && U->save());
        QAction* show=U->action(Act::ShowDeleted); QAction* und=U->action(Act::Undelete);
        CHECK(show && und && show->isEnabled() && !show->isChecked() && !und->isEnabled() && deletedRows(U).isEmpty());
        show->trigger(); pump();
        QVector<QTreeWidgetItem*> rows=deletedRows(U);
        printf("  PC disc: %s; %s\n",rows.isEmpty()?"no deleted row":qPrintable(rows[0]->text(0)),qPrintable(status(U)));
        CHECK(rows.size()==1 && rows[0]->text(0)=="?ONE.BIN  (deleted)" && rows[0]->toolTip(0)=="Deleted: it can be undeleted" && status(U)=="1 deleted file shown");
        if(rows.size()==1){
            choose(U,rows[0]);
            CHECK(und->isEnabled() && !U->action(Act::Delete)->isEnabled() && !U->action(Act::Copy)->isEnabled() && !U->action(Act::Properties)->isEnabled()
                  && !U->action(Act::Rename)->isEnabled());
            CHECK(wt::dosTree(U)->makeMime({rows[0]})==nullptr);           // nothing to drag
            extractDeleted(U,gone);
            overBrokenLinks();
            und->trigger(); pump();
            QByteArray got; v=U->document()->disc().volume(um);
            CHECK(v && v->read(dw::fs::Path({"XONE.BIN"}),&got,&err) && got==gone && U->document()->dirty() && v->check().ok());
            printf("  %s\n",qPrintable(status(U)));
            CHECK(status(U).startsWith("Undeleted ?ONE.BIN as ") && status(U).endsWith("XONE.BIN"));
            CHECK(deletedRows(U).isEmpty());
        }
        autoYes(); U->action(Act::Revert)->trigger(); pump();
        CHECK(!U->document()->dirty() && deletedRows(U).size()==1);
        U->close(); pump();
        // the hybrid: the ADFS side can't undelete; the count, and ADFS named
        MainWindow* H=openWin(d+"/u.hybrid");
        const int hm=H->document()->dosMount();
        QVector<dw::fs::Entry> l; QString first;
        if(dw::fs::Volume* hv=H->document()->disc().volume(hm)) if(hv->list(dw::fs::Path(),&l,&err)) for(const dw::fs::Entry& e : l) if(e.kind==dw::fs::NodeKind::File && first.isEmpty()) first=e.name;
        CHECK(!first.isEmpty() && H->deleteFiles({dw::ui::DiscWindow::Item(hm,dw::fs::Path({first}))},&err));
        H->action(Act::ShowDeleted)->trigger(); pump();
        printf("  hybrid: %s\n",qPrintable(status(H)));
        CHECK(status(H).startsWith("1 deleted file shown; no undelete on ADFS") && deletedRows(H).size()==1);
        autoYes(); H->action(Act::Revert)->trigger(); pump(); H->close(); pump();
        // $.DOS.DRIVE_C on the hard disc: a file in it deleted, undeleted from the map's button
        MainWindow* W=openWin(d+"/u.dat");
        const int wm=W->document()->dosMount();
        dw::fs::Volume* wv=W->document()->disc().volume(wm);
        CHECK(wv && W->document()->disc().transact([&](QString* e){ return wv->write(dw::fs::Path(),"LOST.DAT",QByteArray(5000,'L'),{},QDateTime(),false,e); },&err));
        CHECK(W->deleteFiles({dw::ui::DiscWindow::Item(wm,dw::fs::Path({"LOST.DAT"}))},&err));
        W->action(Act::ShowDeleted)->trigger(); pump();
        W->action(Act::DiscMap)->trigger(); pump();
        dw::ui::DiscMapWindow* m=W->discMapWindow();
        int cell=-1;
        if(m) for(int i=0;i<m->map().cells.size() && cell<0;++i){ const int o=m->map().cells[i].owner; if(o>=0 && m->map().owners[o].path==dw::fs::Path({"?OST.DAT"}) && m->map().cells[i].mount==wm) cell=i; }
        CHECK(m && cell>=0);
        if(m && cell>=0){
            m->showCell(cell); CHECK(m->undeleteShown());
            m->requestUndelete(); pump();
            QByteArray got; wv=W->document()->disc().volume(wm);
            CHECK(wv && wv->read(dw::fs::Path({"XOST.DAT"}),&got,&err) && got==QByteArray(5000,'L') && wv->check().ok());
            m->close(); pump();
        }
        autoYes(); W->action(Act::Revert)->trigger(); pump(); W->close(); pump();
        dw::ui::DiscWindow::autoAnswer=before;
    }

    // ---------------------------------------------------------------- zip files (series acorn-zip)
    zipFiles(d);
    archives(d);

    // ---------------------------------------------------------------- files already there: Extract, New disc image
    extractAsks();
    newImageAsks(A);

    // ---------------------------------------------------------------- save everything, check the files
    for(MainWindow* w : {A,B,C,D,E,F,G}){ CHECK(w->save()); }
    CHECK(QFile(d+"/e.ssd").size()==102400);      // the truncated image was padded to a full disc
    CHECK(QFile(d+"/a.dsd").size()==204800);
    for(MainWindow* w : {A,B,C,D,E,F,G}) CHECK(!w->document()->image().dirty() && !w->document()->image().needsPadding());

    // ---------------------------------------------------------------- files opened from the Finder (fileopen.h)
    {
        FileOpen::FileOpenFilter<MainWindow> filter; qApp->installEventFilter(&filter);
        auto holding=[](const QString& p){ QList<MainWindow*> r; for(MainWindow* w:wt::windows())
            if(w->document()->image().isOpen()&&QFileInfo(w->document()->image().path()).canonicalFilePath()==QFileInfo(p).canonicalFilePath()) r<<w; return r; };
        auto finderOpen=[](const QString& p){ QFileOpenEvent ev(p); QCoreApplication::sendEvent(qApp,&ev); pump(); };
        QFile::copy(d+"/e.ssd",d+"/fo1.ssd"); QFile::copy(d+"/e.ssd",d+"/fo2.ssd");
        const int n=wt::windows().size();
        finderOpen(d+"/e.ssd");                  // already open (E): brought forward, not opened a second time
        CHECK(wt::windows().size()==n && holding(d+"/e.ssd").size()==1);
        finderOpen(d+"/fo1.ssd");                // every window holds a disc: it gets a window of its own
        CHECK(wt::windows().size()==n+1 && holding(d+"/fo1.ssd").size()==1);
        auto* empty=new MainWindow; empty->setAttribute(Qt::WA_DeleteOnClose); empty->show(); pump();
        finderOpen(d+"/fo2.ssd");                // an empty window takes it
        CHECK(wt::windows().size()==n+2 && holding(d+"/fo2.ssd").value(0)==empty);
    }
    printf("\n%s (%d failures)\n",fails?"FAILED":"ALL OK",fails);
    return fails?1:0;
}

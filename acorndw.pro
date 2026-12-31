# Acorn Disk Wrangler - Copyright (C) 2026 Daniel Jameson
# Licensed under the GNU General Public License v3 or later (see LICENSE).
# acorndw: the command-line program (QtCore only: no window, no display needed). Build it beside the GUI program:
#     mkdir b && cd b && qmake ../acorndw.pro && make
QT = core
CONFIG += c++17 console
CONFIG -= app_bundle
TARGET = acorndw
TEMPLATE = app
win32 {                                            # version-info strings in the .exe (Explorer: file Properties > Details)
    QMAKE_TARGET_PRODUCT = Acorn Disk Wrangler
    QMAKE_TARGET_DESCRIPTION = acorndw, the command-line program of Acorn Disk Wrangler
    QMAKE_TARGET_COPYRIGHT = Copyright (C) 2026 Daniel Jameson. Licensed under the GNU GPL v3 or later.
}
unix:!macx {
    isEmpty(PREFIX): PREFIX = /usr/local
    target.path = $$PREFIX/bin
    INSTALLS += target
}
SOURCES += src/cli/main.cpp src/cli/backend.cpp src/diskformat.cpp src/adfs.cpp src/arcfs.cpp src/arcfs_dir.cpp \
    src/arcfs_map.cpp src/arcfs_write.cpp \
    src/arcvolume.cpp src/adfsvolume.cpp src/cfs.cpp src/cfsvolume.cpp src/zipvolume.cpp src/archivevolume.cpp src/riscosvolume.cpp src/riscosarchive.cpp src/riscosunpack.cpp src/newdisc.cpp src/hostpolicy.cpp
HEADERS += src/cli/backend.h src/diskformat.h src/adfs.h src/arcfs.h src/arcfs_p.h src/arcvolume.h src/adfsflags.h \
    src/adfsvolume.h src/cfs.h src/cfsvolume.h src/zipvolume.h src/archivevolume.h src/riscosvolume.h src/riscosarchive.h src/riscosunpack.h src/newdisc.h src/hostpolicy.h
!exists(core/diskwrangler/cli/cli.h): error("core/ is empty or too old: run 'git submodule update --init'")
INCLUDEPATH += core
include(core/diskwrangler-dfs.pri)
include(core/diskwrangler-fat.pri)
include(core/diskwrangler-tape.pri)               # tape images (UEF): the cassette filing system
include(core/diskwrangler-archive.pri)            # zip files
include(core/diskwrangler-cli.pri)
include(version.pri)

QT += testlib network widgets concurrent
QT -= sql
CONFIG += c++17 console testcase warn_on utf8_source
CONFIG -= app_bundle

TEMPLATE = app
TARGET = tst_tasks

INCLUDEPATH += $$PWD/../../src

DESTDIR = build
OBJECTS_DIR = build/obj
MOC_DIR = build/moc
RCC_DIR = build/rcc

SOURCES += \
    tst_tasks.cpp \
    ../../src/apiclient.cpp \
    ../../src/models.cpp \
    ../../src/taskutils.cpp \
    ../../src/taskdialog.cpp \
    ../../src/taskspage.cpp \
    ../../src/rdpcontroller.cpp \
    ../../src/rdpsettings.cpp \
    ../../src/securestore.cpp \
    ../../src/tlsconfig.cpp

HEADERS += \
    ../../src/apiclient.h \
    ../../src/models.h \
    ../../src/taskutils.h \
    ../../src/taskdialog.h \
    ../../src/taskspage.h \
    ../../src/rdpcontroller.h \
    ../../src/rdpsettings.h \
    ../../src/securestore.h \
    ../../src/tlsconfig.h

QT += testlib network widgets
QT -= sql
CONFIG += c++17 console testcase warn_on utf8_source
CONFIG -= app_bundle

TEMPLATE = app
TARGET = tst_rdp

INCLUDEPATH += $$PWD/../../src

DESTDIR = build
OBJECTS_DIR = build/obj
MOC_DIR = build/moc
RCC_DIR = build/rcc

SOURCES += \
    tst_rdp.cpp \
    ../../src/apiclient.cpp \
    ../../src/models.cpp \
    ../../src/rdpsettings.cpp \
    ../../src/rdpsettingsdialog.cpp \
    ../../src/securestore.cpp \
    ../../src/tlsconfig.cpp

HEADERS += \
    ../../src/apiclient.h \
    ../../src/models.h \
    ../../src/rdpsettings.h \
    ../../src/rdpsettingsdialog.h \
    ../../src/securestore.h \
    ../../src/tlsconfig.h

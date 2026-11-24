QT += testlib network sql
QT -= gui

CONFIG += c++17 console testcase warn_on utf8_source
CONFIG -= app_bundle

TEMPLATE = app
TARGET = tst_files

INCLUDEPATH += $$PWD/../src

DESTDIR = build
OBJECTS_DIR = build/obj
MOC_DIR = build/moc
RCC_DIR = build/rcc

SOURCES += \
    tst_files.cpp \
    ../src/apiclient.cpp \
    ../src/cache.cpp \
    ../src/models.cpp \
    ../src/rdpsettings.cpp \
    ../src/securestore.cpp \
    ../src/tlsconfig.cpp

HEADERS += \
    ../src/apiclient.h \
    ../src/cache.h \
    ../src/models.h \
    ../src/rdpsettings.h \
    ../src/securestore.h \
    ../src/tlsconfig.h

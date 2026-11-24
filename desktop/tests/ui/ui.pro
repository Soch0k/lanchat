QT += widgets network websockets sql concurrent testlib
QT -= qml quick

CONFIG += c++17 console testcase warn_on utf8_source
CONFIG -= app_bundle

TEMPLATE = app
TARGET = tst_ui

INCLUDEPATH += $$PWD/../../src

DESTDIR = build
OBJECTS_DIR = build/obj
MOC_DIR = build/moc
RCC_DIR = build/rcc
UI_DIR = build/ui

RESOURCES += ../../resources.qrc

SOURCES += \
    tst_ui.cpp \
    ../../src/mainwindow.cpp \
    ../../src/loginwidget.cpp \
    ../../src/apiclient.cpp \
    ../../src/appconfig.cpp \
    ../../src/traycontroller.cpp \
    ../../src/models.cpp \
    ../../src/cache.cpp \
    ../../src/wsclient.cpp \
    ../../src/chatpage.cpp \
    ../../src/chatutils.cpp \
    ../../src/securestore.cpp \
    ../../src/tlsconfig.cpp \
    ../../src/taskutils.cpp \
    ../../src/taskdialog.cpp \
    ../../src/taskspage.cpp \
    ../../src/passworddialog.cpp \
    ../../src/rdpcontroller.cpp \
    ../../src/rdpsettings.cpp \
    ../../src/rdpsettingsdialog.cpp \
    ../../src/adminutils.cpp \
    ../../src/adminpage.cpp

HEADERS += \
    ../../src/mainwindow.h \
    ../../src/loginwidget.h \
    ../../src/apiclient.h \
    ../../src/appconfig.h \
    ../../src/traycontroller.h \
    ../../src/models.h \
    ../../src/cache.h \
    ../../src/wsclient.h \
    ../../src/chatpage.h \
    ../../src/chatutils.h \
    ../../src/securestore.h \
    ../../src/tlsconfig.h \
    ../../src/taskutils.h \
    ../../src/taskdialog.h \
    ../../src/taskspage.h \
    ../../src/passworddialog.h \
    ../../src/rdpcontroller.h \
    ../../src/rdpsettings.h \
    ../../src/rdpsettingsdialog.h \
    ../../src/adminutils.h \
    ../../src/adminpage.h

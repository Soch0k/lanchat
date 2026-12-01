QT += widgets network websockets sql concurrent

CONFIG += c++17 warn_on utf8_source
CONFIG -= qml quick

TEMPLATE = app
TARGET = lanchat
VERSION = 0.5.1

DEFINES += APP_VERSION=\\\"$$VERSION\\\"

INCLUDEPATH += $$PWD/src

RESOURCES += resources.qrc

DESTDIR = build
OBJECTS_DIR = build/obj
MOC_DIR = build/moc
RCC_DIR = build/rcc
UI_DIR = build/ui

SOURCES += \
    src/main.cpp \
    src/mainwindow.cpp \
    src/loginwidget.cpp \
    src/apiclient.cpp \
    src/appconfig.cpp \
    src/traycontroller.cpp \
    src/models.cpp \
    src/cache.cpp \
    src/wsclient.cpp \
    src/chatpage.cpp \
    src/chatutils.cpp \
    src/securestore.cpp \
    src/tlsconfig.cpp \
    src/taskutils.cpp \
    src/taskdialog.cpp \
    src/taskspage.cpp \
    src/passworddialog.cpp \
    src/rdpcontroller.cpp \
    src/rdpsettings.cpp \
    src/rdpsettingsdialog.cpp \
    src/adminutils.cpp \
    src/adminpage.cpp

HEADERS += \
    src/mainwindow.h \
    src/loginwidget.h \
    src/apiclient.h \
    src/appconfig.h \
    src/traycontroller.h \
    src/models.h \
    src/cache.h \
    src/wsclient.h \
    src/chatpage.h \
    src/chatutils.h \
    src/securestore.h \
    src/tlsconfig.h \
    src/taskutils.h \
    src/taskdialog.h \
    src/taskspage.h \
    src/passworddialog.h \
    src/rdpcontroller.h \
    src/rdpsettings.h \
    src/rdpsettingsdialog.h \
    src/adminutils.h \
    src/adminpage.h

# Необязательный QR-рендер для пейринга Android. Без libqrencode клиент
# собирается и показывает payload текстом, а не «нарисованный» QR.
packagesExist(libqrencode) {
    DEFINES += LANCHAT_HAVE_QRENCODE
    CONFIG += link_pkgconfig
    PKGCONFIG += libqrencode
}

unix:!macx {
    target.path = /usr/local/bin
    INSTALLS += target
}

win32 {
    QMAKE_TARGET_PRODUCT = "LanChat Modern"
    QMAKE_TARGET_DESCRIPTION = "LanChat modern desktop client"
    QMAKE_TARGET_COMPANY = "LanChat"
    QMAKE_TARGET_COPYRIGHT = "LanChat"

    # DPAPI для SecureStore.
    win32-msvc*: LIBS += crypt32.lib
    win32-g++: LIBS += -lcrypt32
}

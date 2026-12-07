INCLUDEPATH += $$PWD
win32: LIBS += -lshell32

SOURCES += \
    $$PWD/ClientLauncher.cpp \
    $$PWD/FileOperations.cpp \
    $$PWD/OperationLogger.cpp \
    $$PWD/PatchManager.cpp \
    $$PWD/PatchScanner.cpp \
    $$PWD/PathReplacement.cpp \
    $$PWD/ProcessLauncher.cpp \
    $$PWD/RemoteLauncherManager.cpp \
    $$PWD/ServerManager.cpp \
    $$PWD/VersionClientLauncher.cpp \
    $$PWD/VersionRegistry.cpp \
    $$PWD/gamecontroller.cpp

HEADERS += \
    $$PWD/ClientLauncher.h \
    $$PWD/FileOperations.h \
    $$PWD/OperationLogger.h \
    $$PWD/PatchManager.h \
    $$PWD/PatchScanner.h \
    $$PWD/PathReplacement.h \
    $$PWD/ProcessLauncher.h \
    $$PWD/RemoteLauncherManager.h \
    $$PWD/ServerManager.h \
    $$PWD/VersionClientLauncher.h \
    $$PWD/VersionRegistry.h \
    $$PWD/gamecontroller.h

RESOURCES += $$PWD/qml.qrc

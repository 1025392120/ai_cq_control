INCLUDEPATH += $$PWD
win32: LIBS += -lshell32 -lole32 -loleaut32 -luuid -luser32

SOURCES += \
    $$PWD/ProcessShutdown.cpp \
    $$PWD/VersionRuntimeInspector.cpp \
    $$PWD/VersionSwitchCoordinator.cpp \
    $$PWD/GameControllerVersionSwitch.cpp \
    $$PWD/UsageGuideController.cpp \
    $$PWD/UsageGuideSession.cpp \
    $$PWD/VersionPackageCleaner.cpp \
    $$PWD/VersionDeletionManager.cpp \
    $$PWD/GameControllerVersionDeletion.cpp \
    $$PWD/LaunchToolsManager.cpp \
    $$PWD/GameCenterConfigurator.cpp \
    $$PWD/GameControllerConfiguration.cpp \
    $$PWD/GameControllerServerId.cpp \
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
    $$PWD/ProcessShutdown.h \
    $$PWD/VersionRuntimeInspector.h \
    $$PWD/VersionSwitchCoordinator.h \
    $$PWD/UsageGuideController.h \
    $$PWD/UsageGuideSession.h \
    $$PWD/VersionPackageCleaner.h \
    $$PWD/VersionDeletionManager.h \
    $$PWD/LaunchToolsManager.h \
    $$PWD/GameCenterConfigurator.h \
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

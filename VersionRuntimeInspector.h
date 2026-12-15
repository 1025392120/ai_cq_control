#pragma once

#include "VersionRegistry.h"

class VersionRuntimeInspector {
public:
    struct ClientState {
        bool client = false;
        bool remote = false;
        QString error;
        bool running() const { return client || remote; }
    };

    static bool serverRunning(const VersionInfo &version, QString *error);
    static ClientState clientState(const VersionInfo &version);
    static bool sameServer(const VersionInfo &first, const VersionInfo &second);
    static bool sameClient(const VersionInfo &first, const VersionInfo &second);
};

// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <string>

namespace lyra::routing {
// True when the standard VB-CABLE driver is registered on this Windows install.
bool installed();
struct InstallResult {
    bool reboot = false;
    std::wstring error;
};
// Uses the bundled official VB-CABLE package (downloading it if missing), verifies
// its pinned SHA-256, extracts it, and runs the vendor setup elevated with -i -h.
// error is empty on success; reboot means setup completed and Windows needs a restart.
InstallResult install();
}

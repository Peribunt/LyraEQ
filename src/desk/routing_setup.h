// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <string>
#include <string_view>

namespace lyra::detail {
// Matches the standard VB-CABLE PnP device (not VB-CABLE A/B or Hi-Fi Cable).
bool standardCableIdentity(std::wstring_view service, std::wstring_view description,
                           std::wstring_view hardwareIds);
}

namespace lyra::routing {
// True when the standard VB-CABLE driver is installed on this Windows install,
// whether it was installed by Lyra, the vendor setup, or another product.
bool installed();
enum class CableStatus { Missing, Unknown, Existing, LyraInstalled };
CableStatus cableStatus();
void recordCableInstall();
struct InstallResult {
    bool reboot = false;
    std::wstring error;
};
// Uses the bundled official VB-CABLE package (downloading it if missing), verifies
// its pinned SHA-256, extracts it, and runs the vendor setup elevated with -i -h.
// error is empty on success; reboot means setup completed and Windows needs a restart.
InstallResult install();
}

// SPDX-License-Identifier: GPL-2.0-or-later
#include "../endpoints.h"
#include "../routing_setup.h"
#include <cassert>
#include <string>

int main()
{
    using lyra::detail::legacyLyra;
    using lyra::detail::standardCableIdentity;
    using lyra::detail::vbRole;
    constexpr auto cable = L"VB-Audio Virtual Cable";
    constexpr auto vaio = L"VB-Audio Voicemeeter VAIO";
    constexpr auto aux = L"VB-Audio VoiceMeeter AUX VAIO";

    assert(vbRole(false, cable, L"CABLE Input", {}) == VbRole::CableInput);
    assert(vbRole(true, cable, L"CABLE Output", {}) == VbRole::CableOutput);
    assert(vbRole(true, cable, L"Renamed capture", {}) == VbRole::CableOutput);
    assert(vbRole(false, cable, L"CABLE Output", {}) == VbRole::Virtual);
    assert(vbRole(false, cable, L"Music", {}, L"CABLE Input") == VbRole::CableInput);
    assert(vbRole(false, cable, L"Lyra Music", {}) == VbRole::CableInput);
    assert(vbRole(false, cable, L"Lyra Music", {}, L"CABLE In 16 Ch") == VbRole::Cable16);
    assert(vbRole(false, L"Sound Blaster", L"Lyra Music", {}) == VbRole::Other);
    assert(vbRole(false, L"Sound Blaster", L"Lyra Media", {}) == VbRole::Other);
    assert(vbRole(false, cable, L"CABLE Input", {}, L"CABLE In 16 Ch") == VbRole::Cable16);
    assert(vbRole(false, cable, L"CABLE In 16 Ch", {}) == VbRole::Cable16);
    assert(vbRole(false, cable, L"CABLE In 16ch", {}) == VbRole::Cable16);
    assert(vbRole(false, L"VB-Audio Cable A", L"CABLE Input", {}) == VbRole::Virtual);
    assert(vbRole(true, L"VB-Audio Cable B", L"CABLE-B Output", {}) == VbRole::Virtual);
    assert(vbRole(false, L"VB-Audio Hi-Fi Cable", L"CABLE Input", {}) == VbRole::Virtual);

    // Legacy dedicated adapter vs. multiple pins sharing the 2024 VAIO adapter.
    assert(vbRole(false, aux, L"My renamed input", {}) == VbRole::AuxInput);
    assert(vbRole(true, aux, L"VoiceMeeter Aux Output", {}) == VbRole::Virtual);
    assert(vbRole(false, vaio, L"VoiceMeeter Aux Input", {}, L"Line") == VbRole::AuxInput);
    assert(vbRole(false, vaio, L"Media", {}, L"Voicemeeter AUX Input") == VbRole::AuxInput);
    assert(vbRole(false, vaio, L"Voicemeeter AUX Input", {}, L"Voicemeeter Input") == VbRole::Virtual);
    assert(vbRole(false, vaio, L"Voicemeeter Input", {}) == VbRole::Virtual);
    assert(vbRole(false, vaio, L"Voicemeeter AUX Input 2", {}) == VbRole::Virtual);
    assert(vbRole(false, vaio, L"Voicemeeter VAIO3 Input", {}) == VbRole::Virtual);
    assert(vbRole(true, vaio, L"Voicemeeter Out B2", {}) == VbRole::Virtual);

    // A full configured name can supply missing properties, not override identity.
    constexpr auto configured = L"CABLE Input (2- VB-Audio Virtual Cable)";
    assert(vbRole(false, {}, {}, configured) == VbRole::CableInput);
    assert(vbRole(true, {}, {}, L"CABLE Output (VB-Audio Virtual Cable)") == VbRole::CableOutput);
    assert(vbRole(false, {}, {}, L"Voicemeeter AUX Input (VB-Audio Voicemeeter VAIO)") == VbRole::AuxInput);
    assert(vbRole(false, L"Realtek Audio", L"CABLE Input", configured) == VbRole::Other);
    assert(vbRole(false, {}, {}, L"CABLE Input (Realtek Audio)") == VbRole::Other);
    assert(vbRole(false, {}, {}, L"Voicemeeter AUX Input") == VbRole::Other);
    assert(vbRole(false, {}, {}, L"CABLE Input (VB-Audio Virtual Cable) (Headset)") == VbRole::Other);

    assert(legacyLyra(L"usb\\vid_1209&pid_1e71\\LyraMusic01", {}));
    assert(legacyLyra(L"USB\\VID_1209&PID_1E72\\6&1234&0&1", L"Lyra Media"));
    assert(!legacyLyra(L"USB\\VID_1209&PID_1E72\\Other", L"Lyra Music"));
    assert(!legacyLyra(L"USB\\VID_1209&PID_1E71&MI_00\\LyraMusic01", L"Lyra Music"));

    assert(standardCableIdentity(L"VBAudioVACMME", {}, {}));
    assert(standardCableIdentity({}, L"@oem10.inf,%DeviceName%;VB-Audio Virtual Cable", {}));
    assert(standardCableIdentity({}, {}, L"VBAudioVACWDM"));
    const std::wstring multi = std::wstring(L"Other") + L'\0' + L"VBAudioVACWDM";
    assert(standardCableIdentity({}, {}, multi));
    assert(!standardCableIdentity(L"VBAudioVACAWDM", L"VB-Audio Cable A", L"VBAudioVACAWDM"));
    assert(!standardCableIdentity(L"VBAudioVACMMEA", L"VB-Audio Cable B", L"VBAudioVACWDMA"));
    assert(!standardCableIdentity({}, L"VB-Audio Hi-Fi Cable", L"VBAudioHiFiCable"));
    assert(!standardCableIdentity({}, L"VB-Audio Voicemeeter VAIO", {}));
    assert(!standardCableIdentity({}, L"Speakers (Realtek(R) Audio)", {}));
}

// SPDX-License-Identifier: GPL-2.0-or-later
#include "../app_routing.h"
#include <algorithm>
#include <cassert>

using lyra::routing::Path;
int main()
{
    std::vector<Endpoint> playback(5), inputs(1);
    auto& headphones = playback[0];
    headphones.id = L"headphones";
    headphones.normal = true;
    auto& aux = playback[1];
    aux.vb = VbRole::AuxInput;
    aux.id = L"aux";
    auto& music = playback[2];
    music.vb = VbRole::CableInput;
    music.id = L"music";
    music.channels = 2;
    music.rate = 48000;
    playback[3].vb = VbRole::Cable16;
    playback[3].id = L"other virtual";
    auto& capture = inputs[0];
    capture.vb = VbRole::CableOutput;
    capture.id = L"capture";
    auto& speakers = playback[4];
    speakers.id = L"speakers";
    speakers.attached = true;
    const auto path = [&] { return Path(playback,inputs,headphones.id); };
    auto plan = path();
    assert(plan.problem().empty() && plan.music==&music && plan.capture==&capture);
    assert(plan.output==&headphones);
    assert(!plan.attached());
    for (auto d : {&music,&headphones}) {
        d->attached = true;
        assert(path().problem().empty() && !path().attached());
        d->attached = false;
        d->effectsOff = true;
        assert(!path().problem().empty());
        d->effectsOff = false;
    }
    music.attached = headphones.attached = true;
    assert(path().problem().empty() && path().attached());
    music.needsCableRepair = true;
    assert(path().problem().empty() && !path().attached());
    music.needsCableRepair = false;
    capture.attached = true;
    assert(!path().problem().empty());
    capture.attached = false;
    capture.effectsOff = true;
    assert(!path().problem().empty());
    capture.effectsOff = false;
    music.channels = 1;
    assert(!path().problem().empty());
    music.channels = 2;
    // Both devices share one cable. The requested output, not the Windows
    // default or the order returned by the enumerator, determines the sink.
    auto second = Path(playback,inputs,speakers.id);
    assert(second.attached() && second.output==&speakers && second.music==&music && second.capture==&capture);
    speakers.attached = false;
    assert(!Path(playback,inputs,speakers.id).attached() && path().attached());
    speakers.attached = true;
    headphones.normal = false;
    speakers.normal = true;
    assert(path().output==&headphones && path().attached());
    speakers.normal = false;
    music.normal = true;
    assert(path().output==&headphones && path().problem().empty());
    for (const auto& id : {aux.id,music.id,playback[3].id,std::wstring(L"removed")}) {
        const Path rejected(playback,inputs,id);
        assert(!rejected.output && !rejected.attached() && !rejected.problem().empty());
    }
    music.normal = false;
    headphones.normal = true;
    for (auto d : {&music,&capture}) {
        auto role=d->vb;
        d->vb=VbRole::Other;
        assert(!path().problem().empty());
        d->vb=role;
    }
    playback[3].vb = VbRole::AuxInput;
    assert(path().problem().empty()); // Auxiliary virtual endpoints are ignored.
    std::reverse(playback.begin(),playback.end());
    const Path restored(playback,inputs,L"speakers");
    assert(restored.attached() && restored.output->id==L"speakers" && restored.music->id==L"music");
}

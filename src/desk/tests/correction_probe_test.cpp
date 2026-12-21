// SPDX-License-Identifier: GPL-2.0-or-later
#include "../correction_probe.h"
#include <winrt/base.h>
#include <cassert>

using namespace correction_probe;

int main()
{
    winrt::init_apartment();
    // AutoEq needs *both* files with the exact folder basename, including
    // spaces, Unicode and variant parentheses. A different rig can't supply it.
    const auto folders = headphoneFolders(LR"json({"truncated":false,"tree":[
        {"type":"tree","path":"GRAS"},
        {"type":"blob","path":"GRAS/Éar (ANC On)/Éar (ANC On).csv","size":500},
        {"type":"blob","path":"GRAS/Éar (ANC On)/Éar (ANC On) ParametricEQ.txt","size":80},
        {"type":"blob","path":"GRAS/Éar (ANC Off)/Éar (ANC Off).csv","size":400},
        {"type":"blob","path":"711/Éar (ANC Off)/Éar (ANC Off) ParametricEQ.txt","size":40},
        {"type":"blob","path":"GRAS/Other/Other.csv","size":400},
        {"type":"blob","path":"GRAS/Other/Other GraphicEQ.txt","size":60},
        {"type":"blob","path":"GRAS/Other/Other ParametricEQ.txt","size":0}
    ]})json");
    Availability a;
    assert(a.headphone(L"Deleted/GRAS/Other"));
    assert(headphoneSources(LR"({"tree":[{"type":"blob","path":"INDEX.md"}],"truncated":true})").empty());
    const auto sources = headphoneSources(LR"({"tree":[
        {"type":"blob","path":"INDEX.md"},
        {"type":"tree","path":"Lab","sha":"0123456789abcdef0123456789abcdef01234567"},
        {"type":"tree","path":"Unverified","sha":"123456789abcdef0123456789abcdef012345678"}
    ],"truncated":false})");
    for (const auto& source : sources) a.headphones.try_emplace(source.first);
    a.headphones.at(L"Lab") = folders;
    assert(a.headphone(L"Lab/GRAS/Éar (ANC On)"));
    assert(!a.headphone(L"Lab/GRAS/Éar (ANC Off)"));
    assert(!a.headphone(L"Lab/711/Éar (ANC Off)"));
    assert(!a.headphone(L"Lab/GRAS/Other"));
    auto& unverified = a.headphones.at(L"Unverified");
    unverified = headphoneFolders(LR"({"truncated":true,"tree":[{"type":"blob","path":"GRAS/Other/Other.csv","size":50}]})");
    assert(a.headphone(L"Unverified/GRAS/Other"));
    unverified = headphoneFolders(LR"({"truncated":false,"tree":[{"type":"blob","path":"GRAS/Other/Other.csv","size":50}]})");
    assert(!a.headphone(L"Unverified/GRAS/Other"));
    assert(!a.headphone(L"Deleted/GRAS/Other"));

    // A single unverified provider (rate limit, broken response or GitHub
    // truncation) must not turn absence at the other providers into a 404.
    a.api.insert(L"API only");
    a.compact = mirrorFiles(LR"({"tree":[{"type":"blob","path":"b-w-606-s2.spb","size":500}],"truncated":false})", L".spb");
    for (const auto* missing : {L"", L"<html>", LR"({"message":"rate limit"})",
          LR"({"tree":[{"type":"blob","path":"Pair/asr.zip","size":32}],"truncated":true})",
          LR"({"tree":[{"type":"blob","path":"Pair/asr.zip","size":32}]})"}) {
        a.archives = mirrorFiles(missing,L".zip");
        assert(a.speaker(L"Unlisted",L"asr",true));
    }
    a.archives = mirrorFiles(LR"({"tree":[{"type":"blob","path":"Pair/asr.zip","size":32}],"truncated":false})",L".zip");
    assert(a.speaker(L"API only",L"horizontal",true));
    assert(!a.speaker(L"API only",L"vendor",false));
    assert(a.speaker(L"Pair",L"asr",true));
    assert(!a.speaker(L"Pair",L"asr-v2",true));
    assert(a.speaker(L"B & W 606 (S2)",L"vendor",false));
    assert(!a.speaker(L"Unlisted",L"asr",true));
    a.demo = false;
    assert(a.speaker(L"API only",L"vendor",false));
    winrt::uninit_apartment();
}

// SPDX-License-Identifier: GPL-2.0-or-later
#include "../releases.h"
#include <windows.h>
#include <winrt/base.h>
#include <cassert>
#include <fstream>

int main()
{
    winrt::init_apartment();
    using releases::parse;
    const auto metadata = [](std::wstring tag) {
        return LR"({"draft":false,"prerelease":false,"target_commitish":"main","tag_name":")"+tag+
               LR"(","assets":[{"name":"notes.txt"},{"name":"LyraEQ-Setup.exe","state":"uploaded","size":12000000,"digest":"sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"}]})";
    };
    const auto next = parse(metadata(L"v1.10.0"),L"1.9.9");
    assert(next.tag==L"v1.10.0" && next.bytes==12000000);
    for (auto tag : {L"v1.9.9",L"1.9.8",L"1.10.0b",L"1.10.0-rc.1",L"2.0",L"2.0.0/other"})
        assert(parse(metadata(tag),L"1.9.9").tag.empty());
    for (auto field : {L"draft",L"prerelease"}) {
        auto text = metadata(L"2.0.0");
        text.replace(text.find(L"false",text.find(field)),5,L"true");
        assert(parse(text,L"1.0.0").tag.empty());
    }
    auto branch = metadata(L"2.0.0");
    branch.replace(branch.find(L"main"),4,L"beta");
    assert(parse(branch,L"1.0.0").tag.empty());
    for (auto field : {L"sha256:",L"LyraEQ-Setup.exe",L"uploaded"}) {
        auto text = metadata(L"2.0.0");
        text.replace(text.find(field),1,L"_");
        bool rejected = false;
        try { parse(text,L"1.0.0"); } catch (const std::runtime_error&) { rejected = true; }
        assert(rejected);
    }
    // A complete but altered payload must not pass the same gate as the original.
    namespace fs = std::filesystem;
    const auto file = fs::temp_directory_path()/(L"LyraEQ-release-"+std::to_wstring(GetCurrentProcessId())+L".part");
    const releases::Release small{next.tag,next.digest,3};
    std::ofstream(file,std::ios::binary)<<"abc";
    assert(releases::verified(file,small));
    assert(!releases::verified(file,next));
    std::ofstream(file,std::ios::binary)<<"abd";
    assert(!releases::verified(file,small));
    fs::remove(file);
    winrt::uninit_apartment();
}

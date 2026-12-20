// SPDX-License-Identifier: GPL-2.0-or-later
#include "studio.h"
#include "view.h"
#include "live_config.h"
#include <fstream>
#include <cwctype>
#include <roapi.h>
#undef GetObject

using C = Control;
using namespace view;
using namespace winrt::Windows::Data::Json;
namespace {
struct Theme { const char* id; const wchar_t* label; Color color; };
constexpr Theme themes[] = {
    {"desk",L"Desk",white},{"crimson",L"Crimson",0xff7389},{"cyan",L"Cyan",0x57dce9},
    {"ember",L"Ember",0xffa366},{"emerald",L"Emerald",0x67dfab},{"violet",L"Violet",0xc1a1ff},
    {"cobalt",L"Cobalt",0x80adff}
};
}

bool Desk::action(Rect r,C id,int index,std::wstring_view label,bool enabled,bool selected)
{
    const bool hot = enabled && zone(r,id,index);
    canvas.fill(r,selected ? accent : panel,6);
    if (!selected) {
        const float amount = enabled ? highlight({id,index}) : 0.f;
        if (amount) canvas.fill(r,raised,6,amount);
        canvas.outline(r,hot ? faint : border,6);
    }
    canvas.text(label,r,13,!enabled ? faint : selected ? background : hot ? white : soft,550,1);
    return hot;
}

void Desk::updateHeadset()
{
    headset = headsetChoice;
    if (headset!=Headphones::Auto) return;
    auto name = headphoneId;
    if (name.empty() && audio.current()) name = audio.current()->name;
    for (auto& c : name) c = std::towlower(c);
    auto contains = [&](const wchar_t* text) { return name.find(text)!=std::wstring::npos; };
    if (contains(L"earbud") || contains(L"ear-bud") || contains(L"earpod") || (contains(L"airpods") && !contains(L"max")))
        headset = Headphones::Buds;
    else if (contains(L"in-ear") || contains(L"in ear") || contains(L"iem/")) headset = Headphones::InEar;
    else if (contains(L"on-ear") || contains(L"on ear")) headset = Headphones::OnEar;
    else if (contains(L"open-back") || contains(L"open back")) headset = Headphones::Open;
    else headset = Headphones::OverEar;
}

void Desk::preferences(bool save)
{
    try {
        const auto root = live::dataFolder();
        if (save) {
            fs::create_directories(root);
            live::writeAtomic(root/L"desk-headset.json","{\"style\":"+std::to_string(int(headsetChoice))+"}");
            live::writeAtomic(root/L"ui-theme.json",std::string("{\"theme\":\"")+themes[theme].id+"\"}");
            live::writeAtomic(root/L"ui-units.json",imperial ? R"({"units":"imperial"})" : R"({"units":"metric"})");
        } else {
            auto preference = [&](const wchar_t* file,const wchar_t* key) {
                std::ifstream in(root/file,std::ios::binary);
                JsonObject obj{nullptr};
                if (!in || !JsonObject::TryParse(winrt::to_hstring(std::string(std::istreambuf_iterator<char>{in},{})),obj))
                    return std::string{};
                return winrt::to_string(obj.GetNamedString(key,L""));
            };
            std::ifstream input(root/L"desk-headset.json");
            JsonObject choice{nullptr};
            if (input && JsonObject::TryParse(winrt::to_hstring(std::string(std::istreambuf_iterator<char>{input},{})),choice)) {
                const auto v = choice.GetNamedNumber(L"style",0.);
                if (v>=0 && v<std::size(headphoneNames)) headsetChoice = Headphones(int(v));
            }
            headphoneId = winrt::to_hstring(preference(L"headphone-correction.json",L"id"));
            headphoneName = winrt::to_hstring(preference(!headphoneId.empty() ? L"headphone-correction.json" :
                fs::exists(root/Correction::libraryFile) ? Correction::libraryFile : L"desk-last-correction.json",L"name"));
            updateHeadset();
            const auto id = preference(L"ui-theme.json",L"theme");
            for (int i=0;i<int(std::size(themes));++i) if (id==themes[i].id) theme = i;
            const auto unit = preference(L"ui-units.json",L"units");
            imperial = unit=="imperial" || unit=="ft" || unit=="feet";
        }
    } catch (const std::exception&) { notify(L"Cannot access display preferences."); }
      catch (const winrt::hresult_error&) { notify(L"Cannot read display preferences."); }
    accent = themes[theme].color;
}

void Desk::checkUpdate(bool beta)
{
    if (updateCheck.valid()) return;
    updateStatus = L"Checking GitHub…";
    updateCheck = std::async(std::launch::async,[beta]() -> std::wstring {
        if (FAILED(RoInitialize(RO_INIT_MULTITHREADED))) return L"Could not start update check.";
        struct Apartment { ~Apartment(){ RoUninitialize(); } } apartment;
        try {
            const auto payload = std::string("{\"currentVersion\":\"")+lyra_backend_version()+"\",\"channel\":\""+
                                 (beta?"beta":"release")+"\"}";
            const auto data = studio::call(nullptr,"update.check",payload).GetObject();
            if (data.GetNamedBoolean(L"updateAvailable"))
                return L"Upstream "+std::wstring(data.GetNamedString(L"version"))+L" downloaded to "+std::wstring(data.GetNamedString(L"installer"));
            return beta ? L"No newer upstream beta or release." : L"No newer upstream release.";
        } catch (const std::exception& e) { return std::wstring(winrt::to_hstring(e.what())); }
          catch (const winrt::hresult_error& e) { return std::wstring(e.message()); }
    });
}

void Desk::advancedPanel()
{
    constexpr const wchar_t* pages[] = {L"Correction",L"Tracking",L"Analysis",L"Preferences"};
    canvas.line({28,111},{width-28,111},border);
    for (int i=0;i<int(std::size(pages));++i) {
        const auto r = box(width/2-224+i*112,65,112,44);
        tab(r,{C::Page,i},pages[i],page==i,109,settingsTabs);
        if (i==1 && tracking.active()) canvas.circle({r.right-15,87},3,accent);
    }
    canvas.text(room.name,box(width/2+234,65,width/2-262,44),13,muted,500,2);
    if (page==0) { correctionPanel(); return; }
    if (page==1) { trackingPanel(); return; }
    if (page==2) { analysisPanel(); return; }
    const float w = width-56;
    canvas.text(L"Accent",box(28,134,w,36),19,white,600);
    const float slot = std::min(150.f,(w+10)/std::size(themes));
    for (int i=0;i<int(std::size(themes));++i) {
        const auto& t = themes[i];
        action(box(28+i*slot,181,slot-10,40),C::Theme,i,t.label,true,i==theme);
        canvas.circle({44+i*slot,201},4,i==theme?background:t.color);
    }
    canvas.text(L"Display units",box(28,249,202,36),18,white,600);
    action(box(234,250,168,36),C::Units,0,L"Metric   /   m, °C",true,!imperial);
    action(box(412,250,168,36),C::Units,1,L"Imperial   /   ft, °F",true,imperial);
    canvas.line({28,317},{width-28,317},border);
    canvas.text(L"Experimental Desk   /   Lyra EQ backend "+std::wstring(winrt::to_hstring(lyra_backend_version())),box(28,335,w,36),18,white,600);
    canvas.text(L"Checks download newer Studio installers. These are not Desk builds and are never run automatically.",box(28,378,w,28),14,soft);
    action(box(28,425,166,36),C::CheckUpdate,0,L"Check releases",!updateCheck.valid());
    action(box(204,425,166,36),C::CheckUpdate,1,L"Include beta builds",!updateCheck.valid());
    action(box(380,425,166,36),C::Releases,0,L"GitHub releases ↗");
    canvas.text(updateStatus,box(28,475,w,36),13,soft);
}

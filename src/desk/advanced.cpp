// SPDX-License-Identifier: GPL-2.0-or-later
#include "studio.h"
#include "view.h"
#include "live_config.h"
#include <fstream>
#include <cwctype>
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
            std::ifstream checks(root/L"ui-updates.json");
            JsonObject settings{nullptr};
            if (checks && JsonObject::TryParse(winrt::to_hstring(std::string(std::istreambuf_iterator<char>{checks},{})),settings))
                startupCheck = settings.GetNamedBoolean(L"checkOnStartup",false);
        }
    } catch (const std::exception&) { notify(L"Cannot access display preferences."); }
      catch (const winrt::hresult_error&) { notify(L"Cannot read display preferences."); }
    accent = themes[theme].color;
}

void Desk::toggleStartupCheck()
{
    try {
        const auto root = live::dataFolder();
        fs::create_directories(root);
        live::writeAtomic(root/L"ui-updates.json",startupCheck ? R"({"checkOnStartup":false})" : R"({"checkOnStartup":true})");
        startupCheck = !startupCheck;
    } catch (const std::exception&) { notify(L"Could not save the update preference."); }
}

void Desk::checkUpdate(bool automatic)
{
    if (updateJob.valid()) return;
    automaticCheck = automatic;
    updateNotice = false;
    update = {{},L"Checking GitHub for a stable release…"};
    updateJob = releases::check();
}

void Desk::updateTick()
{
    if (!updateJob.valid() || updateJob.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
    update = updateJob.get();
    if (downloading) {
        downloading = false;
        updateNotice = false;
        notify(update.message);
    } else {
        updateNotice = !update.available.tag.empty() && (!automaticCheck || startupCheck);
    }
    refresh();
}

void Desk::updatePanel()
{
    const float x = width-384, y = 128;
    const auto r = box(x,y,360,downloading ? 112.f : 180.f);
    zone(r,C::UpdatePanel,0,false);
    canvas.fill(box(x-4,y+4,368,r.bottom-y+3),0,14,.28f);
    card(r,12);
    canvas.outline(r,faint,12);
    canvas.text(L"Lyra EQ "+update.available.tag,box(x+20,y+12,320,30),18,white,600);
    if (downloading) {
        canvas.text(update.message,box(x+20,y+43,320,25),14,soft);
        button(box(x+240,y+72,100,30),C::DismissUpdate,L"Hide");
        return;
    }
    canvas.text(installedDesk ? L"Update installs this release and reopens Desk." :
                               L"Update opens Setup for a per-user installation.",
                box(x+20,y+43,320,26),14,soft);
    check(box(x+20,y+75,320,30),{C::StartupCheck,1},L"Check for updates at startup",startupCheck);
    action(box(x+20,y+122,154,38),C::DismissUpdate,0,L"Not now");
    action(box(x+186,y+122,154,38),C::InstallUpdate,0,L"Update",!audio.installing());
}

void Desk::advancedPanel()
{
    constexpr const wchar_t* pages[] = {L"Correction",L"Tracking",L"Analysis",L"Hearing test",L"Preferences"};
    canvas.line({28,111},{width-28,111},border);
    const auto bar=box(width/2-280,65,560,44);
    for (int i=0;i<int(std::size(pages));++i) {
        const auto r = ui::cell(bar,i,int(std::size(pages)));
        tab(r,{C::Page,i},pages[i],page==i,109,settingsTabs);
        if (i==1 && tracking.active()) canvas.circle({r.right-15,87},3,accent);
    }
    canvas.text(room.name,box(bar.right+10,65,width-bar.right-38,44),13,muted,500,2);
    if (page==0) { correctionPanel(); return; }
    if (page==1) { trackingPanel(); return; }
    if (page==2) { analysisPanel(); return; }
    if (page==hearingPage) { hearingPanel(); return; }
    const SettingsLayout layout(width,height,111);
    const float left = layout.left, right = layout.right, split = layout.split, mid = layout.middle;
    const float y = (layout.top+mid)*.5f;
    const float spacing = std::min(88.f,(mid-layout.top)*.25f);
    canvas.text(L"Accent color",box(left,y-spacing-16,240,32),19,white,550);
    canvas.text(L"Active controls and highlights",box(left,y-spacing+16,300,22),13,muted);
    const float slot = (split-left-48)/std::size(themes);
    for (int i=0;i<int(std::size(themes));++i) {
        const auto& t = themes[i];
        const Point p{left+(i+.5f)*slot,y+spacing*.25f};
        const auto r = box(p.x-slot/2,p.y-25,slot,78);
        const bool hot = zone(r,C::Theme,i);
        canvas.circle(p,16,t.color);
        if (theme==i || hot) canvas.ring(p,21,theme==i?t.color:muted,1.5f);
        if (theme==i) ui::draw::icon(canvas,ui::Icon::Check,p,background);
        canvas.text(t.label,box(r.left,p.y+26,slot,24),13,theme==i||hot?white:soft,theme==i?600:450,1);
    }

    canvas.text(L"Display units",box(split,y-spacing-16,260,32),19,white,550);
    canvas.text(L"Room dimensions and temperature",box(split,y-spacing+16,right-split,22),13,muted);
    const float units = y+spacing*.25f;
    const float half = (right-split)/2;
    check(box(split,units-20,half,40),{C::Units,0},L"Metric   ·   m, °C",!imperial,true);
    check(box(split+half,units-20,half,40),{C::Units,1},L"Imperial   ·   ft, °F",imperial,true);
    wchar_t example[100];
    swprintf_s(example,L"%.2f × %.2f × %.2f %s    ·    %.1f °%s",display(C::Width,room.width),
               display(C::Depth,room.depth),display(C::Height,room.height),imperial?L"ft":L"m",
               display(C::Temperature,value(C::Temperature)),imperial?L"F":L"C");
    canvas.text(example,box(split,units+26,right-split,24),14,soft,500);

    canvas.line({left,mid},{right,mid},border);
    const float updates = (mid+layout.bottom)*.5f-25;
    const float controls = left+(right-left)*.285f;
    canvas.text(L"Software updates",box(left,updates-19,controls-left,34),19,white,550);
    static const auto versionLabel = std::wstring(L"Lyra EQ  ")+releases::version;
    canvas.text(versionLabel,box(left,updates+18,controls-left,24),14,muted);
    const bool hot = toggle(box(controls,updates-19,272,38),{C::StartupCheck},{controls,updates-11},startupKnob,startupCheck);
    canvas.text(L"Check for updates at startup",box(controls+54,updates-19,246,38),15,hot?white:soft,500);
    canvas.text(L"Checks stable releases on GitHub.",box(controls,updates+18,right-controls-166,24),13,muted);
    canvas.text(L"Downloads start only when you choose Update.",box(controls,updates+42,right-controls-166,24),13,muted);
    action(box(right-152,updates-19,152,38),C::CheckUpdate,0,L"Check now",!updateJob.valid());
    button(box(right-152,updates+27,152,36),C::Releases,L"Release notes ↗");
    canvas.text(update.message,box(controls,updates+77,right-controls,24),13,soft);
}

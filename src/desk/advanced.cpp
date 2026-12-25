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
struct ThemePreset {
    const char* id;
    const wchar_t* label;
    Color background, panel, raised, border, white, soft, muted, faint, accent;
};
constexpr Color defaultBackground = 0x151514;
constexpr Color defaultPanel = 0x20201f;
constexpr Color defaultRaised = 0x30302e;
constexpr Color defaultBorder = 0x333331;
constexpr Color defaultWhite = 0xf7f6f2;
constexpr Color defaultSoft = 0xc5c4c0;
constexpr Color defaultMuted = 0x989894;
constexpr Color defaultFaint = 0x61615e;
constexpr ThemePreset themes[] = {
    {"desk", L"Desk", defaultBackground, defaultPanel, defaultRaised, defaultBorder,
     defaultWhite, defaultSoft, defaultMuted, defaultFaint, defaultWhite},
    {"cobalt", L"Cobalt", defaultBackground, defaultPanel, defaultRaised, defaultBorder,
     defaultWhite, defaultSoft, defaultMuted, defaultFaint, 0x80adff},
    {"crimson", L"Crimson", defaultBackground, defaultPanel, defaultRaised, defaultBorder,
     defaultWhite, defaultSoft, defaultMuted, defaultFaint, 0xff7389},
    {"cyan", L"Cyan", defaultBackground, defaultPanel, defaultRaised, defaultBorder,
     defaultWhite, defaultSoft, defaultMuted, defaultFaint, 0x57dce9},
    {"ember", L"Ember", defaultBackground, defaultPanel, defaultRaised, defaultBorder,
     defaultWhite, defaultSoft, defaultMuted, defaultFaint, 0xffa366},
    {"emerald", L"Emerald", defaultBackground, defaultPanel, defaultRaised, defaultBorder,
     defaultWhite, defaultSoft, defaultMuted, defaultFaint, 0x67dfab},
    {"forest", L"Forest", 0x101712, 0x18231b, 0x24362a, 0x324a39,
     0xf1f8f2, 0xc3d6c6, 0x8fa892, 0x5d7561, 0x7bd88f},
    {"midnight", L"Midnight", 0x0b0f17, 0x121926, 0x1c2738, 0x26344a,
     0xf2f6ff, 0xc3cfe2, 0x8797b0, 0x56657d, 0x7aa2ff},
    {"nord", L"Nord", 0x1c2027, 0x252b35, 0x333c4a, 0x414c5e,
     0xeceff4, 0xc2cbd9, 0x909eb3, 0x607086, 0x88c0d0},
    {"oled", L"OLED", 0x000000, 0x090909, 0x161616, 0x262626,
     0xffffff, 0xd0d0d0, 0x8a8a8a, 0x4f4f4f, 0x67e8f9},
    {"rose", L"Rose", 0x1b1418, 0x261b21, 0x362831, 0x473641,
     0xfff1f6, 0xdcc4cf, 0xa88a97, 0x705865, 0xff8fb1},
    {"slate", L"Slate", 0x15181d, 0x1e232b, 0x2b323d, 0x3a4350,
     0xf2f5f8, 0xc5ccd5, 0x929ca9, 0x606b78, 0x9db4d0},
    {"sunset", L"Sunset", 0x1c1214, 0x28191c, 0x3a2428, 0x4c3036,
     0xfff2ea, 0xe2c7ba, 0xac8e82, 0x725c54, 0xff8a5c},
    {"violet", L"Violet", defaultBackground, defaultPanel, defaultRaised, defaultBorder,
     defaultWhite, defaultSoft, defaultMuted, defaultFaint, 0xc1a1ff},
    {"warm", L"Warm", 0x1b1510, 0x261e17, 0x382c21, 0x493a2c,
     0xfff3e2, 0xdbc8b3, 0xa8917b, 0x6e5b49, 0xffb36b},
    {"cream", L"Cream", 0xf7f1e5, 0xeee5d5, 0xe0d3bd, 0xcdbc9f,
     0x2b241a, 0x554a3a, 0x7c6e59, 0xb3a48c, 0xc26a2e},
    {"day", L"Day", 0xf7f7f4, 0xecebe6, 0xdedcd4, 0xc8c5ba,
     0x1f1e1b, 0x47443d, 0x706c62, 0xa8a397, 0x2f6fed},
    {"mint", L"Mint", 0xf1f7f3, 0xe3efe7, 0xd1e3d6, 0xb8cfc0,
     0x1c2a21, 0x40564a, 0x687d70, 0xa2b5a8, 0x16875a},
    {"paper", L"Paper", 0xf2efe7, 0xe6e0d4, 0xd8d0c0, 0xc5bba8,
     0x2a2620, 0x514a3e, 0x776e60, 0xa69b89, 0x2f6fed},
    {"sky", L"Sky", 0xf1f5fa, 0xe2eaf4, 0xcfdbea, 0xb4c5db,
     0x1b2634, 0x3e4e62, 0x68788d, 0xa0afc1, 0x2563c9}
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
    const auto& selected = themes[theme];
    ui::Theme next{};
    next.background = selected.background;
    next.panel = selected.panel;
    next.raised = selected.raised;
    next.border = selected.border;
    next.white = selected.white;
    next.soft = selected.soft;
    next.muted = selected.muted;
    next.faint = selected.faint;
    next.accent = selected.accent;
    setTheme(next);
    canvas.setBackground(selected.background);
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
    canvas.text(L"Theme presets",box(left,y-spacing-16,240,32),19,white,550);
    canvas.text(L"Interface palette and accent",box(left,y-spacing+16,300,22),13,muted);
    const int themeColumns = split-left>=540.f ? 5 : 4;
    const int themeRows = (int(std::size(themes))+themeColumns-1)/themeColumns;
    const float themeGap = 6.f;
    const float themeRightMargin = 26.f;
    const float themeTop = y-8.f;
    const float themeAvailable = std::max(64.f,mid-themeTop-8.f);
    const float themeHeight = std::clamp((themeAvailable-themeGap*(themeRows-1))/themeRows,20.f,32.f);
    const float themeWidth = (split-left-themeRightMargin-themeGap*(themeColumns-1))/themeColumns;
    const float themeFont = split-left<500 ? 9.5f : split-left<700 ? 10.5f : 11.5f;
    for (int i=0;i<int(std::size(themes));++i) {
        const auto& t = themes[i];
        const int col = i%themeColumns, row = i/themeColumns;
        const Rect r = box(left+col*(themeWidth+themeGap),themeTop+row*(themeHeight+themeGap),themeWidth,themeHeight);
        const bool hot = zone(r,C::Theme,i);
        const bool selected = theme==i;
        if (selected || hot) canvas.fill(r,raised,6,selected?.72f:.45f);
        const float swatchSize = std::clamp(themeHeight-10.f,14.f,18.f);
        const Rect swatch = box(r.left+4,r.top+(themeHeight-swatchSize)/2,swatchSize,swatchSize);
        canvas.fill(swatch,t.background,3);
        const float bandWidth = std::max(3.f,swatchSize-6.f);
        const float bandHeight = std::max(1.5f,swatchSize*.28f);
        canvas.fill(box(swatch.left+3,swatch.top+3,bandWidth,bandHeight),t.panel,1);
        canvas.fill(box(swatch.left+3,swatch.top+3+bandHeight+1,bandWidth*.58f,std::max(1.5f,bandHeight*.55f)),t.raised,1);
        canvas.circle({swatch.right-4.5f,swatch.bottom-4.5f},2.4f,t.accent);
        canvas.outline(swatch,t.border,3);
        if (selected) canvas.outline(r,accent,6,1.5f);
        const float labelLeft = swatch.right+5;
        canvas.text(t.label,box(labelLeft,r.top,r.right-labelLeft-3,themeHeight),themeFont,
                    selected||hot?white:soft,selected?600:450,0);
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

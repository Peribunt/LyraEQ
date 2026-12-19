// SPDX-License-Identifier: GPL-2.0-or-later
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include "view.h"
#include "live_config.h"
#include <shlobj.h>
#undef GetObject
#include <fstream>
#include <iomanip>
#include <sstream>

using namespace view;
using namespace winrt::Windows::Data::Json;
using C = Control;
fs::path live::dataFolder()
{
    // Portable builds and the CMake output share the repository's Studio data.
    wchar_t module[32768];
    const DWORD length = GetModuleFileNameW(nullptr,module,32768);
    if (length && length < std::size(module)) {
        auto root = fs::path(module).parent_path();
        if (root.filename()==L"dist" && root.parent_path().filename()==L"headless" &&
            root.parent_path().parent_path().filename()==L"build")
            root = root.parent_path().parent_path().parent_path();
        if (fs::is_directory(root/L"ui"/L"data") && fs::exists(root/L"src"/L"desk"/L"CMakeLists.txt"))
            return root/L"ui"/L"data";
    }
    PWSTR value = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&value))) throw std::runtime_error("No user profile");
    fs::path folder(value);
    CoTaskMemFree(value);
    return folder/L"Lyra EQ";
}

namespace {
using live::dataFolder;

JsonObject legacy(const fs::path& file)
{
    std::ifstream in(file,std::ios::binary);
    if (!in) return nullptr;
    std::string contents{std::istreambuf_iterator<char>(in),{}};
    JsonObject json{nullptr};
    if (!JsonObject::TryParse(winrt::to_hstring(contents),json)) return nullptr;
    return json;
}

Equalizer oldCurve(const JsonObject& obj)
{
    Equalizer eq;
    eq.output = float(std::clamp(obj.GetNamedNumber(L"preamp",0.),-60.,60.));
    int scale = int(obj.GetNamedNumber(L"range",12.));
    if (scale==24 || scale==48) eq.range = scale;
    auto mode = obj.GetNamedString(L"curve_mode",obj.GetNamedString(L"curveMode",L""));
    eq.clamped = mode==L"clamped" || mode==L"graphic";
    const auto q = obj.GetNamedString(L"q_mode",obj.GetNamedString(L"qMode",L"constant"));
    if (q==L"proportional" || q==L"asymmetric") eq.qMode = winrt::to_string(q);
    for (auto item : obj.GetNamedArray(L"bands")) {
        const auto band = item.GetObject();
        const auto code = winrt::to_string(band.GetNamedString(L"type",L"PK"));
        Band b{float(band.GetNamedNumber(L"frequency",1000.)),float(band.GetNamedNumber(L"gain",0.)),
               float(band.GetNamedNumber(L"q",1.))};
        for (int i=0;i<int(std::size(shapes));++i) if (code==shapes[i].code) b.shape = i;
        b.on = band.GetNamedBoolean(L"enabled",true);
        b.channel = winrt::to_string(band.GetNamedString(L"channel",L""));
        if (b.channel.find_first_not_of("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz ")!=std::string::npos)
            throw std::runtime_error("Invalid channel");
        eq.bands.push_back(std::move(b));
    }
    eq.limit(20000);
    return Equalizer::parse(eq.presetText());
}

Room oldRoom(const JsonObject& obj)
{
    Room r = Room::preset(0);
    r.width = float(obj.GetNamedNumber(L"width"));
    r.depth = float(obj.GetNamedNumber(L"depth"));
    r.height = float(obj.GetNamedNumber(L"height"));
    r.temperature_c = float(obj.GetNamedNumber(L"temperatureC",20.));
    r.order = int(obj.GetNamedNumber(L"reflectionOrder",4.));
    r.max_time_ms = float(obj.GetNamedNumber(L"maxReflectionTimeMs",250.));
    auto material = [&](const wchar_t* key,int fallback) {
        const auto name = obj.GetNamedString(key,L"");
        constexpr const wchar_t* list[] = {L"drywall",L"plaster",L"wood",L"glass",L"concrete",L"carpet",L"hardwood",L"tile",L"acousticPanel"};
        for (int i=0;i<int(std::size(list));++i) if (name==list[i]) return i;
        return fallback;
    };
    const int wall = material(L"wallMaterial",LYRA_DRYWALL);
    r.material[LYRA_LEFT] = material(L"leftWallMaterial",wall);
    r.material[LYRA_RIGHT] = material(L"rightWallMaterial",wall);
    r.material[LYRA_FRONT] = material(L"frontWallMaterial",wall);
    r.material[LYRA_BACK] = material(L"backWallMaterial",wall);
    r.material[4] = material(L"floorMaterial",LYRA_CARPET);
    r.material[5] = material(L"ceilingMaterial",LYRA_PLASTER);
    const auto person = obj.GetNamedObject(L"listener");
    r.listener_x = float(person.GetNamedNumber(L"x"));
    r.listener_y = float(person.GetNamedNumber(L"y"));
    r.facing_deg = float(person.GetNamedNumber(L"facingDeg",0.));
    const auto speakers = obj.GetNamedArray(L"speakers");
    for (int i=0;i<2;++i) {
        const auto s = speakers.GetObjectAt(i);
        r.speakers[i] = {float(s.GetNamedNumber(L"x")),float(s.GetNamedNumber(L"y")),float(s.GetNamedNumber(L"z",1.2)),
            float(s.GetNamedNumber(L"gainDb",0.)),int(s.GetNamedNumber(L"polarity",1.))};
        r.aim.width_deg[i] = 0;
        r.aim.degrees[i] = r.listenerBearing(i);
    }
    std::istringstream in(r.presetText());
    return Room::parse(in);
}
}

void Desk::loadSession()
{
    try {
        const auto root = dataFolder();
        std::ifstream in(root/L"desk.state",std::ios::binary);
        if (in) {
            std::string header,eqName,roomName,ids;
            std::getline(in,header);
            if (header!="LyraDesk 1") throw std::runtime_error("Unknown session");
            bool enabled;
            in >> bypass >> enabled >> split >> reflections >> approximate >> std::quoted(eqName) >> std::quoted(roomName);
            std::getline(in,ids);
            auto loaded = Room::parse(in);
            loaded.enabled = enabled;
            loaded.name = fs::u8path(roomName).wstring();
            auto curve = Equalizer::parse(std::string(std::istreambuf_iterator<char>(in),{}));
            curve.name = fs::u8path(eqName).wstring();
            eq = std::move(curve);
            room = std::move(loaded);
            std::istringstream selected(ids);
            std::string guid;
            while (selected >> guid) audio.selected.emplace_back(guid.begin(),guid.end());
        } else {
            if (const auto settings = legacy(root/L"state.json")) {
                eq = oldCurve(settings);
                eq.name = L"Lyra EQ";
                bypass = settings.GetNamedBoolean(L"bypass",false);
            }
            if (const auto settings = legacy(root/L"room-state.json")) {
                room = oldRoom(settings);
                room.name = L"Lyra EQ";
                if (const auto mix = legacy(root/L"room-applied.json")) {
                    room.enabled = mix.GetNamedBoolean(L"applied",false);
                    room.original = mix.GetNamedBoolean(L"originalMixEnabled",false);
                    room.originalDb = float(std::clamp(mix.GetNamedNumber(L"originalMixDb",-6.),-60.,6.));
                }
            }
        }
    } catch (const std::exception&) { notify(L"Could not load the last Desk session. Review settings before choosing outputs."); }
      catch (const winrt::hresult_error&) { notify(L"Could not import the previous Lyra EQ session."); }
}

void Desk::saveSession()
{
    try {
        const auto root = dataFolder();
        fs::create_directories(root);
        std::ostringstream out;
        out << "LyraDesk 1\n" << bypass << ' ' << room.enabled << ' ' << split << ' ' << reflections << ' ' << approximate << ' '
            << std::quoted(fs::path(eq.name).u8string()) << ' ' << std::quoted(fs::path(room.name).u8string());
        for (const auto& guid : audio.selected) out << ' ' << std::string(guid.begin(),guid.end());
        out << '\n' << room.presetText() << eq.presetText();
        live::writeAtomic(root/L"desk.state",out.str());
        modified = false;
    } catch (const std::exception&) { notify(L"Could not save the Desk session to Local AppData."); }
}

void Desk::loadSaved(int index)
{
    if (roomView) switchRoom(savedRooms.at(index));
    else switchEq(savedEq.at(index));
}

void Desk::readLibrary()
{
    savedEq.clear();
    savedRooms.clear();
    try {
        const auto folder = presetFolder();
        if (fs::exists(folder)) for (const auto& entry : fs::directory_iterator(folder)) {
            const auto ext = entry.path().extension();
            if (!entry.is_regular_file()) continue;
            try {
                if (roomView && ext==L".lyraroom") savedRooms.push_back(Room::load(entry.path()));
                if (!roomView && ext==L".txt") savedEq.push_back(Equalizer::load(entry.path()));
            } catch (const std::exception&) { continue; }
        }
        const auto old = legacy(dataFolder()/(roomView?L"saved-rooms.json":L"saved-configs.json"));
        if (!old) return;
        for (auto item : old.GetNamedArray(roomView?L"rooms":L"configs")) {
            const auto value = item.GetObject();
            const std::wstring name(value.GetNamedString(L"name"));
            if (roomView) {
                auto r = oldRoom(value.GetNamedObject(L"room"));
                r.name = name;
                savedRooms.push_back(std::move(r));
            } else {
                auto e = oldCurve(value.GetNamedObject(value.HasKey(L"eq")?L"eq":L"state"));
                e.name = name;
                savedEq.push_back(std::move(e));
            }
        }
    } catch (const winrt::hresult_error&) { notify(L"A legacy preset could not be read."); }
      catch (const std::exception&) { notify(L"Could not load the entire preset library."); }
}

void Desk::library()
{
    popupStart = zones.size();
    const int count = int(roomView?savedRooms.size():savedEq.size());
    const int rows = std::min(std::max(1,count),int((height-153)/35));
    scroll = std::min(scroll,std::max(0,count-rows));
    canvas.fill(box(180,54,298,rows*35+64),panel,9);
    canvas.outline(box(180,54,298,rows*35+64),border,9);
    canvas.text(count>rows?L"Saved presets   ·   Scroll for more":L"Saved presets",box(198,60,264,37),14,muted,550);
    if (!count) canvas.text(L"No saved presets yet",box(198,104,260,33),14,soft);
    for (int i=scroll;i<std::min(count,scroll+rows);++i) {
        auto r = box(187,102.f+(i-scroll)*35,284,35);
        if (zone(r,C::LoadSaved,i)) canvas.fill(r,raised,6);
        canvas.text(roomView?savedRooms[i].name:savedEq[i].name,box(198,r.top,266,35),14,white,500);
    }
}

void Desk::clipboard(bool paste)
{
    if (!OpenClipboard(window)) { notify(L"Clipboard unavailable."); return; }
    struct Close { ~Close(){ CloseClipboard(); } } close;
    if (paste) {
        const auto data = GetClipboardData(CF_UNICODETEXT);
        auto p = data ? static_cast<const wchar_t*>(GlobalLock(data)) : nullptr;
        if (!p) { notify(L"Copy an APO or Peace curve first."); return; }
        std::wstring text(p,wcsnlen(p,GlobalSize(data)/sizeof(wchar_t)));
        GlobalUnlock(data);
        try {
            auto next = Equalizer::parse(winrt::to_string(text));
            next.name = L"Pasted curve";
            switchEq(std::move(next));
        } catch (const std::exception&) { notify(L"No valid EQ curve on the clipboard."); }
    } else {
        const auto text = winrt::to_hstring(eq.presetText());
        const auto size = (text.size()+1)*sizeof(wchar_t);
        auto data = GlobalAlloc(GMEM_MOVEABLE,size);
        auto p = GlobalLock(data);
        if (p) { memcpy(p,text.c_str(),size); GlobalUnlock(data); }
        if (p && EmptyClipboard() && SetClipboardData(CF_UNICODETEXT,data)) notify(L"EQ configuration copied.");
        else { GlobalFree(data); notify(L"Could not copy this EQ."); }
    }
}

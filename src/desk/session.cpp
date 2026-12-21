// SPDX-License-Identifier: GPL-2.0-or-later
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include "view.h"
#include "dialog.h"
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
    if (!dataOverride.empty()) return dataOverride;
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
    eq.output = float(std::clamp(obj.GetNamedNumber(L"preamp",0.),-30.,30.));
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

void readWoofers(Room& r,const JsonObject& obj)
{
    r.wooferLowpassHz = float(std::clamp(obj.GetNamedNumber(L"wooferLowpassHz",80.),40.,200.));
    if (!obj.HasKey(L"woofers")) return;
    for (auto item : obj.GetNamedArray(L"woofers")) {
        if (r.speakerCount==LYRA_MAX_SPEAKERS || r.wooferCount==4) break;
        const auto s = item.GetObject();
        const int i = r.speakerCount++;
        ++r.wooferCount;
        r.speakers[i] = {std::clamp(float(s.GetNamedNumber(L"x")),0.f,r.width),
                         std::clamp(float(s.GetNamedNumber(L"y")),0.f,r.depth),
                         std::clamp(float(s.GetNamedNumber(L"z",.3)),0.f,r.height),
                         float(std::clamp(s.GetNamedNumber(L"gainDb",0.),-24.,24.)),s.GetNamedNumber(L"polarity",1.)<0?-1:1};
        r.aim.degrees[i] = r.listenerBearing(i);
    }
}

void readRouting(Room& room,const fs::path& root,bool initial)
{
    if (const auto mix = legacy(root/L"room-applied.json")) {
        room.bypassEq = mix.GetNamedBoolean(L"bypassEq",false);
        room.preampDb = float(std::clamp(mix.GetNamedNumber(L"roomPreampDb",0.),-60.,0.));
        if (initial) {
            room.enabled = mix.GetNamedBoolean(L"applied",false);
            room.original = mix.GetNamedBoolean(L"originalMixEnabled",false);
            room.originalDb = float(std::clamp(mix.GetNamedNumber(L"originalMixDb",-6.),-60.,6.));
        }
    }
}

Room oldRoom(const JsonObject& obj)
{
    Room r{};
    r.mix = 1;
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
    readWoofers(r,obj);
    std::istringstream in(r.presetText());
    return Room::parse(in);
}
}

void Desk::loadSession()
{
    try {
        const auto root = dataFolder();
        try {
            if (std::ifstream effectsIn{root/L"desk-effects.txt",std::ios::binary}) {
                effects = Effects::parse(std::string(std::istreambuf_iterator<char>(effectsIn),{}));
            }
        } catch (const std::exception&) {
            effects = {};
            notify(L"Could not read the saved effects settings.");
        }
        std::ifstream in(root/L"desk.state",std::ios::binary);
        if (in) {
            std::string header,eqName,roomName,ids;
            std::getline(in,header);
            bool dual = false;
            std::string musicOrigin,mediaOrigin;
            bool musicEdited = false,mediaEdited = false;
            if (header=="LyraDesk 3" && !(in >> musicEdited >> std::quoted(musicOrigin)
                                              >> mediaEdited >> std::quoted(mediaOrigin)))
                throw std::runtime_error("Incomplete room presets");
            if (header=="LyraDesk 2" || header=="LyraDesk 3") {
                std::string music,media,curveText;
                bool roomOn;
                bool mediaEditor, musicCorrection, musicTracking; // Retired per-profile mixer switches.
                if (!(in >> dual >> mediaEditor >> musicCorrection >> mediaCorrection >> musicTracking >> mediaTracking
                         >> std::quoted(music) >> std::quoted(media) >> roomOn >> std::quoted(eqName)
                         >> std::quoted(roomName) >> std::quoted(curveText)))
                    throw std::runtime_error("Incomplete mixer settings");
                if (dual && (music.empty() || media.empty() || music==media))
                    throw std::runtime_error("Invalid mixer outputs");
                mediaEq = Equalizer::parse(curveText);
                mediaEq.name = fs::u8path(eqName).wstring();
                in >> std::ws;
                mediaRoom = Room::parse(in);
                mediaRoom.enabled = roomOn;
                mediaRoom.name = fs::u8path(roomName).wstring();
                mediaRoom.edited = mediaEdited;
                mediaRoom.loadOrigin(mediaOrigin);
            } else if (header!="LyraDesk 1") throw std::runtime_error("Unknown session");
            bool enabled, oldReflectionMode;
            if (!(in >> bypass >> enabled >> split >> reflections >> oldReflectionMode >> std::quoted(eqName) >> std::quoted(roomName)))
                throw std::runtime_error("Incomplete session");
            std::getline(in,ids);
            bool migrate;
            auto loaded = Room::parse(in,&migrate);
            if (migrate) {
                readRouting(loaded,root,false);
                if (loaded.speakerCount==2) {
                    if (const auto settings = legacy(root/L"room-state.json")) readWoofers(loaded,settings);
                }
                modified = true;
            }
            loaded.enabled = enabled;
            loaded.name = fs::u8path(roomName).wstring();
            loaded.edited = musicEdited;
            loaded.loadOrigin(musicOrigin);
            auto curve = Equalizer::parse(std::string(std::istreambuf_iterator<char>(in),{}));
            curve.name = fs::u8path(eqName).wstring();
            eq = std::move(curve);
            room = std::move(loaded);
            std::istringstream selected(ids);
            std::string guid;
            while (selected >> guid) {
                if (guid=="inputGainDb") {
                    float gain;
                    if (selected >> gain && std::isfinite(gain)) setValue(C::InputGain,gain);
                } else if (guid=="routingOutput" || guid=="bananaA1") {
                    std::string id;
                    if ((selected >> id) && !dual) resumeOutput = fs::u8path(id).wstring();
                } else if (!guid.empty() && guid.front()=='{') audio.selected.emplace_back(guid.begin(),guid.end());
            }
            if (dual) {
                // Old hardware pairs did not authorize a relay or endpoint renaming.
                modified = true;
                notify(L"Turn on App routing in Mixer to set up Lyra Music and Lyra Media.");
            }
        } else {
            if (const auto settings = legacy(root/L"state.json")) {
                eq = oldCurve(settings);
                eq.name = L"Lyra EQ";
                bypass = settings.GetNamedBoolean(L"bypass",false);
            }
            if (const auto settings = legacy(root/L"room-state.json")) {
                room = oldRoom(settings);
                readRouting(room,root,true);
                room.markSaved(L"Lyra EQ");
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
        // Re-discover VB-Audio endpoints, never persist them as manual APO targets.
        const bool temporary = hasRoutingPair();
        out << "LyraDesk 3\n";
        for (const Room* r : {&room,&mediaRoom})
            out << r->edited << ' ' << std::quoted(r->saved ? r->saved->presetText() : std::string{}) << '\n';
        out << "0 0 1 " << mediaCorrection << " 1 " << mediaTracking << " \"\" \"\" " << mediaRoom.enabled
            << ' ' << std::quoted(fs::path(mediaEq.name).u8string()) << ' ' << std::quoted(fs::path(mediaRoom.name).u8string())
            << ' ' << std::quoted(mediaEq.presetText()) << '\n' << mediaRoom.presetText() << '\n';
        out << bypass << ' ' << room.enabled << ' ' << split << ' ' << reflections << " 1 "
            << std::quoted(fs::path(eq.name).u8string()) << ' ' << std::quoted(fs::path(room.name).u8string());
        for (const auto& guid : temporary ? simpleOutputs : audio.selected) out << ' ' << std::string(guid.begin(),guid.end());
        out << " inputGainDb " << audio.monitorInput.gainDb();
        // An update can restart Desk before the cable has reappeared. A
        // settings save in that window must not forget the selected output.
        const auto& pinned = temporary ? routeOutput : resumeOutput;
        if (!pinned.empty()) out << " routingOutput " << fs::path(pinned).u8string();
        out << '\n' << room.presetText() << eq.presetText();
        live::writeAtomic(root/L"desk.state",out.str());
        live::writeAtomic(root/L"desk-effects.txt",effects.presetText());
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
    savedFiles.clear();
    savedEq.clear();
    savedRooms.clear();
    try {
        const auto folder = presetFolder();
        if (fs::exists(folder)) for (const auto& entry : fs::directory_iterator(folder)) {
            const auto ext = entry.path().extension();
            if (!entry.is_regular_file()) continue;
            try {
                if (roomView && ext==L".lyraroom") savedRooms.push_back(Room::load(entry.path()));
                else if (!roomView && ext==L".txt") savedEq.push_back(Equalizer::load(entry.path()));
                else continue;
                savedFiles.push_back(entry.path());
            } catch (const std::exception&) { continue; }
        }
        const auto old = legacy(dataFolder()/(roomView?L"saved-rooms.json":L"saved-configs.json"));
        if (!old) return;
        for (auto item : old.GetNamedArray(roomView?L"rooms":L"configs")) {
            const auto value = item.GetObject();
            const std::wstring name(value.GetNamedString(L"name"));
            if (roomView) {
                auto r = oldRoom(value.GetNamedObject(L"room"));
                r.markSaved(name);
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

void Desk::deleteSaved(int index)
{
    if (index>=int(savedFiles.size())) return;
    const auto& path = savedFiles[index];
    if (lyraDialog(window,L"Permanently delete preset?",path.c_str(),L"Delete preset",DialogTone::Warning)) {
        std::error_code ec;
        fs::remove(path,ec);
        if (ec) notify(L"Could not delete preset.");
        readLibrary();
    }
    menu = C::Library;
}

void Desk::library()
{
    const int count = int(roomView?savedRooms.size():savedEq.size());
    const int rows = std::min(std::max(1,count),int((height-153)/35));
    const auto list=ui::visibleRows(box(187,102,250,rows*35),count,35,scroll*35.f);
    scroll=list.first;
    card(box(180,54,298,rows*35+64));
    canvas.text(count>rows?L"Saved presets   ·   Scroll for more":L"Saved presets",box(198,60,264,37),14,muted,550);
    if (!count) canvas.text(L"No saved presets yet",box(198,104,260,33),14,soft);
    for (int i=list.first;i<list.last;++i) {
        const auto r=list.row(i);
        row(r,{C::LoadSaved,i},false,6);
        canvas.text(roomView?savedRooms[i].name:savedEq[i].name,box(198,r.top,233,35),14,white,500);
        if (i<int(savedFiles.size())) {
            const bool hot = zone(box(437,r.top,34,35),C::DeleteSaved,i);
            icon(C::Remove,{454,r.top+17},hot?white:muted);
        }
    }
}

bool Desk::copyText(std::wstring_view text)
{
    const auto result=ui::copyText(window,text);
    if (result==ui::EditResult::Handled) return true;
    notify(result==ui::EditResult::ClipboardUnavailable ? L"Clipboard unavailable." : L"Could not copy to the clipboard.");
    return false;
}

void Desk::clipboard(bool paste)
{
    if (!paste) {
        if (copyText(winrt::to_hstring(eq.presetText()))) notify(L"EQ configuration copied.");
        return;
    }
    if (!OpenClipboard(window)) { notify(L"Clipboard unavailable."); return; }
    struct Close { ~Close(){ CloseClipboard(); } } close;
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
}

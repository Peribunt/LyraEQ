// SPDX-License-Identifier: GPL-2.0-or-later
#include "studio.h"
#include <windows.h>
#undef GetObject
#include <fstream>
#include <mutex>
#include "circuit.h"
#include "audio.h"
#include "equalizer.h"
#include "managed_impulses.h"
#include <algorithm>
#include <memory>
#include <stdexcept>
#include <utility>

namespace studio {
using String = std::unique_ptr<char,decltype(&lyra_backend_string_free)>;

IJsonValue call(LyraStudio* studio,const char* method,const std::string& payload)
{
    const auto json = payload.empty()?nullptr:payload.c_str();
    String text(studio ? lyra_studio_call(studio,method,json) : lyra_backend_call(method,json),lyra_backend_string_free);
    if (!text) throw std::runtime_error("No response from Lyra EQ backend");
    const auto reply = JsonObject::Parse(winrt::to_hstring(text.get()));
    if (!reply.GetNamedBoolean(L"ok")) throw std::runtime_error(winrt::to_string(reply.GetNamedString(L"error")));
    return reply.GetNamedValue(L"result");
}

// Studio 0.4 publishes a room on construction even with no_sync. Keep
// preview sessions away from the live mapping, serializing creation and
// publication because the DLL resolves PUBLIC through the process environment.
static std::mutex publisher;

static Session create(const std::filesystem::path& data)
{
    char* error = nullptr;
    Session session(lyra_studio_create(nullptr,data.u8string().c_str(),1,&error),lyra_studio_destroy);
    String message(error,lyra_backend_string_free);
    if (!session) throw std::runtime_error(error?error:"Could not start Lyra EQ backend");
    return session;
}

Session open(const std::filesystem::path& data)
{
    const auto preview = data/L"preview";
    std::filesystem::create_directories(preview/L"LyraEQ");
    std::lock_guard lock(publisher);
    const auto size = GetEnvironmentVariableW(L"PUBLIC",nullptr,0);
    std::wstring old(size,L'\0');
    if (size) GetEnvironmentVariableW(L"PUBLIC",old.data(),size);
    if (!SetEnvironmentVariableW(L"PUBLIC",preview.c_str())) throw std::runtime_error("Cannot isolate preview");
    struct Restore {
        const wchar_t* path;
        ~Restore() { SetEnvironmentVariableW(L"PUBLIC",path); }
    } restore{size ? old.c_str() : nullptr};
    return create(data);
}

std::string eqState(const Equalizer& eq)
{
    JsonObject state;
    state.SetNamedValue(L"preamp",JsonValue::CreateNumberValue(eq.output));
    state.SetNamedValue(L"curveMode",JsonValue::CreateStringValue(eq.clamped?L"clamped":L"biquad"));
    state.SetNamedValue(L"qMode",JsonValue::CreateStringValue(winrt::to_hstring(eq.qMode)));
    JsonArray bands;
    for (const auto& b : eq.bands) {
        JsonObject band;
        band.SetNamedValue(L"type",JsonValue::CreateStringValue(winrt::to_hstring(shapes[b.shape].code)));
        band.SetNamedValue(L"frequency",JsonValue::CreateNumberValue(b.hz));
        band.SetNamedValue(L"gain",JsonValue::CreateNumberValue(b.db));
        band.SetNamedValue(L"q",JsonValue::CreateNumberValue(b.q));
        band.SetNamedValue(L"enabled",JsonValue::CreateBooleanValue(b.on));
        if (!b.channel.empty()) band.SetNamedValue(L"channel",JsonValue::CreateStringValue(winrt::to_hstring(b.channel)));
        bands.Append(band);
    }
    state.SetNamedValue(L"bands",bands);
    return winrt::to_string(state.Stringify());
}

static std::string roomState(const SoundRoom& r,bool live)
{
    static constexpr const wchar_t* keys[] = {L"leftWallMaterial",L"rightWallMaterial",L"frontWallMaterial",
                                              L"backWallMaterial",L"floorMaterial",L"ceilingMaterial"};
    // Studio's nine-profile vocabulary for legacy processors. The Desk filter
    // gets the exact extended curves and scattering via the directive below.
    static constexpr const wchar_t* ids[] = {L"drywall",L"plaster",L"wood",L"glass",L"concrete",L"carpet",
        L"hardwood",L"tile",L"acousticPanel",L"concrete",L"wood",L"acousticPanel",
        L"concrete",L"hardwood",L"carpet",L"carpet",L"acousticPanel",L"wood",L"wood",L"tile",
        L"hardwood",L"wood",L"tile",L"concrete"};
    static_assert(std::size(ids)==LYRA_MATERIAL_COUNT);
    JsonObject state;
    auto number = [](double value){ return JsonValue::CreateNumberValue(value); };
    state.SetNamedValue(L"width",number(r.width));
    state.SetNamedValue(L"depth",number(r.depth));
    state.SetNamedValue(L"height",number(r.height));
    state.SetNamedValue(L"temperatureC",number(r.temperature_c));
    state.SetNamedValue(L"reflectionOrder",number(r.order));
    state.SetNamedValue(L"maxReflectionTimeMs",number(r.max_time_ms));
    for (int i=0;i<LYRA_SURFACES;++i) state.SetNamedValue(keys[i],JsonValue::CreateStringValue(ids[r.material[i]]));
    JsonObject listener;
    listener.SetNamedValue(L"x",number(r.listener_x));
    listener.SetNamedValue(L"y",number(r.listener_y));
    listener.SetNamedValue(L"facingDeg",number(r.facing_deg));
    state.SetNamedValue(L"listener",listener);
    JsonArray speakers, extras;
    for (int i=0;i<r.speakerCount;++i) {
        if (!live && i>=2 && !r.woofer(i)) continue;
        const auto& s = r.speakers[i];
        JsonObject speaker;
        speaker.SetNamedValue(L"x",number(s.x));
        speaker.SetNamedValue(L"y",number(s.y));
        speaker.SetNamedValue(L"z",number(s.z));
        speaker.SetNamedValue(L"gainDb",number(s.gain_db));
        speaker.SetNamedValue(L"polarity",number(s.polarity));
        (i<2 && !r.woofer(i) ? speakers : extras).Append(speaker);
    }
    state.SetNamedValue(L"speakers",speakers);
    // The v2 publisher provides four extra position/gain slots. The filter
    // directive distinguishes full-range Desk channels from Studio woofers.
    state.SetNamedValue(L"woofers",extras);
    state.SetNamedValue(L"wooferLowpassHz",number(r.wooferLowpassHz));
    return winrt::to_string(state.Stringify());
}

std::string roomJson(const SoundRoom& r) { return roomState(r,false); }
}

void Circuit::reloadCorrection(const std::filesystem::path& data)
{
    if (!studio) return;
    std::ifstream file(data/L"headphone-correction.json",std::ios::binary);
    std::string correction(std::istreambuf_iterator<char>{file},{});
    if (correction.empty() || correction=="null") studio::call(studio,"headphones.clear");
    else studio::call(studio,"headphones.apply",correction);
}

std::string Circuit::build(const std::filesystem::path& data,const std::vector<Endpoint>& selected,
                           const Equalizer& eq,bool bypass,const SoundRoom* room)
{
    if (bypass || selected.empty()) return {};
    std::string devices, stereo, eqOnly;
    for (const auto& endpoint : selected) {
        if (!desk_ir::guid(std::wstring_view(endpoint.guid))) throw std::invalid_argument("Invalid output GUID");
        auto add = [&](std::string& list) {
            if (!list.empty()) list += "; ";
            list.append(endpoint.guid.begin(),endpoint.guid.end());
        };
        add(devices);
        add(endpoint.supportsRoom() ? stereo : eqOnly);
    }
    if (room) {
        LyraReflection paths[LYRA_SURFACES];
        if (lyra_room_reflections_3d(room,&room->aim,0,paths)!=LYRA_OK) throw std::invalid_argument("Invalid room");
    }
    try {
        using studio::call;
        if (!studio) {
            std::lock_guard lock(studio::publisher);
            studio = studio::create(data).release();
        }
        const auto curve = studio::eqState(eq);
        call(studio,"eq.set",curve);
        const bool wet = room && !stereo.empty() && (room->original || room->mix>0);
        const bool dry = wet && (room->original || room->mix<1);
        const double dryGain = !dry ? 0 : room->original ? std::pow(10.,room->originalDb/20.) : 1.-room->mix;
        if (wet) {
            call(studio,"room.set",studio::roomState(*room,true));
            const double mix = room->original ? 1. : room->mix;
            call(studio,"room.set_preamp",std::to_string(room->preampDb+20*std::log10(mix)));
            call(studio,"room.set_original_mix",std::string("{\"enabled\":")+(dry && !room->bypassEq?"true":"false")+
                 ",\"db\":"+std::to_string(dry ? 20*std::log10(dryGain) : -60)+"}");
            std::lock_guard lock(studio::publisher);
            call(studio,"room.publish");
        }
        auto body = winrt::to_string(call(studio,"config.compose").GetString());
        std::string result;
        const auto route = [&](const std::string& ids,const std::string& config) {
            result += "Device: "+ids+"\r\nIf: stage != \"capture\"\r\nChannel: all\r\n";
            result += config;
            result += "EndIf:\r\n";
        };
        const auto correction = body.find("# Headphone correction:");
        // 0.4's room.set_applied flushes the entire global configuration.
        // Compose the same dry/room split inside Desk's playback scope instead.
        const auto filters = winrt::to_string(call(nullptr,"eq.generate_config",curve).GetString());
        if (!wet || !room->bypassEq) route(devices,filters);
        if (wet) {
            auto snippet = winrt::to_string(call(studio,"room.snippet").GetString());
            if (room->bypassEq && dry) {
                const auto gain = std::to_string(dryGain);
                auto dryFilters = filters;
                // A per-band reset to 'all' would include the virtual wet channels.
                for (size_t i=0;(i=dryFilters.find("Channel: all\r\n",i))!=std::string::npos;)
                    dryFilters.replace(i,12,"Channel: L R");
                snippet = "Copy: LROOM=L RROOM=R\r\nChannel: LROOM RROOM\r\n"+snippet+
                          "Channel: L R\r\n"+dryFilters+"Channel: L R\r\nCopy: L=LROOM+"+gain+"*L R=RROOM+"+gain+"*R\r\n";
            }
            route(stereo,snippet);
            if (room->bypassEq && !eqOnly.empty()) route(eqOnly,filters);
        }
        if (correction!=std::string::npos) route(devices,body.substr(correction));
        if (wet) {
            std::string options;
            if (room->mains()!=2) options = " speakers="+std::to_string(room->mains());
            if (std::any_of(std::begin(room->material),std::end(room->material),[](int id){ return id>=LYRA_BRICK; })) {
                options += " surfaces=";
                for (int i=0;i<LYRA_SURFACES;++i) {
                    if (i) options += ',';
                    const int id = room->material[i];
                    options += std::to_string(id>=LYRA_BRICK ? id : 0);
                }
            }
            if (!options.empty()) {
                const auto command = result.find("DynamicConvolution: LyraEQRoom");
                if (command==std::string::npos) throw std::runtime_error("Missing room filter");
                result.insert(result.find_first_of("\r\n",command),options);
            }
        }
        return result+"Device: all\r\n";
    } catch (const winrt::hresult_error& e) { throw std::runtime_error(winrt::to_string(e.message())); }
}

void Circuit::disconnect() noexcept { lyra_studio_destroy(std::exchange(studio,nullptr)); }
Circuit::~Circuit() { disconnect(); }

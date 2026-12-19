// SPDX-License-Identifier: GPL-2.0-or-later
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#undef GetObject
#include "circuit.h"
#include "audio.h"
#include "equalizer.h"
#include "managed_impulses.h"
#include <memory>
#include <stdexcept>
#include <utility>

namespace {
using namespace winrt::Windows::Data::Json;
using String = std::unique_ptr<char,decltype(&lyra_backend_string_free)>;

IJsonValue call(LyraStudio* studio,const char* method,const std::string& payload={})
{
    const auto json = payload.empty()?nullptr:payload.c_str();
    String text(studio ? lyra_studio_call(studio,method,json) : lyra_backend_call(method,json),lyra_backend_string_free);
    if (!text) throw std::runtime_error("No response from Lyra EQ backend");
    const auto reply = JsonObject::Parse(winrt::to_hstring(text.get()));
    if (!reply.GetNamedBoolean(L"ok")) throw std::runtime_error(winrt::to_string(reply.GetNamedString(L"error")));
    return reply.GetNamedValue(L"result");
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

std::string roomState(LyraStudio* studio,const SoundRoom& r)
{
    static constexpr const wchar_t* keys[] = {L"leftWallMaterial",L"rightWallMaterial",L"frontWallMaterial",
                                              L"backWallMaterial",L"floorMaterial",L"ceilingMaterial"};
    static constexpr const wchar_t* ids[] = {L"drywall",L"plaster",L"wood",L"glass",L"concrete",L"carpet",
        L"hardwood",L"tile",L"acousticPanel",L"concrete",L"wood",L"acousticPanel"};
    static_assert(std::size(ids)==LYRA_MATERIAL_COUNT);
    // Desk edits the main pair. Keep the backend's WF sources and crossover.
    auto state = call(studio,"room.get").GetObject();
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
    JsonArray speakers;
    for (const auto& s : r.speakers) {
        JsonObject speaker;
        speaker.SetNamedValue(L"x",number(s.x));
        speaker.SetNamedValue(L"y",number(s.y));
        speaker.SetNamedValue(L"z",number(s.z));
        speaker.SetNamedValue(L"gainDb",number(s.gain_db));
        speaker.SetNamedValue(L"polarity",number(s.polarity));
        speakers.Append(speaker);
    }
    state.SetNamedValue(L"speakers",speakers);
    return winrt::to_string(state.Stringify());
}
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
        if (!studio) {
            char* error = nullptr;
            // Compose without flushing: only the device-scoped writer may replace config.txt.
            studio = lyra_studio_create(nullptr,data.u8string().c_str(),1,&error);
            String message(error,lyra_backend_string_free);
            if (!studio) throw std::runtime_error(error?error:"Could not start Lyra EQ backend");
            const auto applied = call(studio,"room.applied_json").GetObject();
            roomPreamp = applied.GetNamedNumber(L"roomPreampDb",0.);
            roomBypass = applied.GetNamedBoolean(L"applied",false) && applied.GetNamedBoolean(L"bypassEq",false);
        }
        const auto curve = eqState(eq);
        call(studio,"eq.set",curve);
        const bool wet = room && !stereo.empty() && (room->original || room->mix>0);
        if (wet) {
            call(studio,"room.set",roomState(studio,*room));
            const double mix = room->original ? 1. : room->mix;
            call(studio,"room.set_preamp",std::to_string(roomPreamp+20*std::log10(mix)));
            const double dry = room->original ? room->originalDb : mix<1 ? 20*std::log10(1-mix) : -60;
            call(studio,"room.set_original_mix",std::string("{\"enabled\":")+(room->original || mix<1?"true":"false")+
                 ",\"db\":"+std::to_string(dry)+"}");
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
        if (roomBypass) {
            // The backend's dry-only EQ uses a multi-line Copy/Channel circuit.
            // Route it intact, never splice a second room filter into it.
            if (wet) route(stereo,body);
            if (!wet || !eqOnly.empty()) {
                const auto& dry = wet ? eqOnly : devices;
                route(dry,winrt::to_string(call(nullptr,"eq.generate_config",curve).GetString()));
                if (correction!=std::string::npos) route(dry,body.substr(correction));
            }
        } else {
            const auto snippet = winrt::to_string(call(studio,"room.snippet").GetString());
            auto eqEnd = body.find(snippet);
            if (eqEnd==std::string::npos) eqEnd = correction;
            route(devices,body.substr(0,eqEnd));
            if (wet) route(stereo,snippet);
            if (correction!=std::string::npos) route(devices,body.substr(correction));
        }
        return result+"Device: all\r\n";
    } catch (const winrt::hresult_error& e) { throw std::runtime_error(winrt::to_string(e.message())); }
}

void Circuit::disconnect() noexcept { lyra_studio_destroy(std::exchange(studio,nullptr)); }
Circuit::~Circuit() { disconnect(); }

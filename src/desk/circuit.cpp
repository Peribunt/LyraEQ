// SPDX-License-Identifier: GPL-2.0-or-later
#include "studio.h"
#include <windows.h>
#undef GetObject
#include <fstream>
#include <mutex>
#include "circuit.h"
#include "audio.h"
#include "equalizer.h"
#include "hearing_profile.h"
#include "managed_impulses.h"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <memory>
#include <sstream>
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

enum class Mapping { Music, Media, Preview };

static Session openMapping(const std::filesystem::path& data,Mapping mapping)
{
    std::lock_guard lock(publisher);
    if (mapping==Mapping::Music) return create(data);
    const auto size = GetEnvironmentVariableW(L"PUBLIC",nullptr,0);
    std::wstring old(size,L'\0');
    if (size) GetEnvironmentVariableW(L"PUBLIC",old.data(),size);
    const auto root = mapping==Mapping::Preview ? data/L"preview" :
        std::filesystem::path(size>1 ? old.c_str() : L"C:\\Users\\Public")/L"LyraEQ-Media";
    std::filesystem::create_directories(root);
    if (!SetEnvironmentVariableW(L"PUBLIC",root.c_str())) throw std::runtime_error("Cannot isolate room mapping");
    struct Restore {
        const wchar_t* path;
        ~Restore() { SetEnvironmentVariableW(L"PUBLIC",path); }
    } restore{size ? old.c_str() : nullptr};
    return create(data);
}

Session open(const std::filesystem::path& data) { return openMapping(data,Mapping::Preview); }

static LyraStudio* live(const std::filesystem::path& data,Mapping mapping)
{
    auto session = openMapping(data,mapping);
    // Studio caches the mapping on first publication. Creation can succeed
    // even when that failed; never let a Media retry open the Music file.
    if (!call(session.get(),"room.live_enabled").GetBoolean())
        throw std::runtime_error("Cannot open live room mapping");
    return session.release();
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
    JsonArray speakers, extras, aims, pitches, beams;
    for (int i=0;i<r.speakerCount;++i) {
        if (!live && i>=2 && !r.woofer(i)) continue;
        const auto& s = r.speakers[i];
        JsonObject speaker;
        speaker.SetNamedValue(L"x",number(s.x));
        speaker.SetNamedValue(L"y",number(s.y));
        speaker.SetNamedValue(L"z",number(s.z));
        speaker.SetNamedValue(L"gainDb",number(live ? r.speakerGain(i) : r.listenerGain(i)));
        speaker.SetNamedValue(L"polarity",number(s.polarity));
        (i<2 && !r.woofer(i) ? speakers : extras).Append(speaker);
        aims.Append(number(r.aim.degrees[i]));
        pitches.Append(number(r.aim.pitch_deg[i]));
        beams.Append(number(r.aim.width_deg[i]));
    }
    state.SetNamedValue(L"speakers",speakers);
    // The v2 publisher provides four extra position/gain slots. The filter
    // directive distinguishes full-range Desk channels from Studio woofers.
    state.SetNamedValue(L"woofers",extras);
    state.SetNamedValue(L"wooferLowpassHz",number(r.wooferLowpassHz));
    state.SetNamedValue(L"sourceMode",JsonValue::CreateStringValue(r.sourceMode == 1 ? L"head" : L"speakers"));
    state.SetNamedValue(L"aimDegrees",aims);
    state.SetNamedValue(L"aimPitchDeg",pitches);
    state.SetNamedValue(L"beamWidthDeg",beams);
    state.SetNamedValue(L"preDelayMs",number(r.preDelayMs));
    state.SetNamedValue(L"earlyGainDb",number(r.earlyGainDb));
    state.SetNamedValue(L"tailGainDb",number(r.tailGainDb));
    state.SetNamedValue(L"clarity",number(r.clarity));
    state.SetNamedValue(L"hfDampingDb",number(r.hfDampingDb));
    state.SetNamedValue(L"tailDecayScale",number(r.tailDecayScale));
    state.SetNamedValue(L"wetWidth",number(r.wetWidth));
    state.SetNamedValue(L"bassMonoHz",number(r.bassMonoHz));
    state.SetNamedValue(L"duckingDb",number(r.duckingDb));
    state.SetNamedValue(L"presenceDuckDb",number(r.presenceDuckDb));
    state.SetNamedValue(L"binauralAmount",number(r.binauralAmount));
    state.SetNamedValue(L"limiter",JsonValue::CreateBooleanValue(r.limiter));
    JsonArray filters;
    for (int i=0;i<r.reflectionFilterCount;++i) {
        const auto& filter = r.reflectionFilters[i];
        JsonObject band;
        band.SetNamedValue(L"hz",number(filter.hz));
        band.SetNamedValue(L"q",number(filter.q));
        band.SetNamedValue(L"rate",number(filter.rate));
        band.SetNamedValue(L"on",JsonValue::CreateBooleanValue(filter.on));
        const int shape = std::clamp(filter.shape,0,int(std::size(shapes))-1);
        band.SetNamedValue(L"shape",JsonValue::CreateStringValue(winrt::to_hstring(shapes[shape].code)));
        filters.Append(band);
    }
    state.SetNamedValue(L"reflectionFilters",filters);
    return winrt::to_string(state.Stringify());
}

std::string roomJson(const SoundRoom& r) { return roomState(r,false); }
}

namespace {
// Correction is shared, not part of either room. Use the stateless backend
// curve generator so even EQ-only playback never publishes a room snapshot.
studio::JsonObject correctionProfile(const std::filesystem::path& data)
{
    const auto file = data/L"headphone-correction.json";
    std::ifstream in(file,std::ios::binary);
    if (!in && std::filesystem::exists(file)) throw std::runtime_error("Cannot read headphone correction");
    const std::string text(std::istreambuf_iterator<char>{in},{});
    if (text.empty()) return nullptr;
    using namespace winrt::Windows::Data::Json;
    const auto value = JsonValue::Parse(winrt::to_hstring(text));
    if (value.ValueType()==JsonValueType::Null) return nullptr;
    return value.GetObject();
}

std::string correctionConfig(const std::filesystem::path& data)
{
    using namespace winrt::Windows::Data::Json;
    const auto profile = correctionProfile(data);
    if (!profile) return {};
    JsonObject curve;
    curve.SetNamedValue(L"preamp",profile.GetNamedValue(L"preampDb"));
    curve.SetNamedValue(L"bands",profile.GetNamedValue(L"bands"));
    auto label = [&](const wchar_t* key) {
        auto name = winrt::to_string(profile.GetNamedString(key,L""));
        std::replace_if(name.begin(),name.end(),[](char c){ return c=='\r' || c=='\n'; },' ');
        return name;
    };
    std::string config = "# Headphone correction: "+label(L"name")+" ("+label(L"source")+")\r\n";
    if (auto target = label(L"target"); !target.empty()) config += "# Headphone target: "+target+"\r\n";
    config += winrt::to_string(studio::call(nullptr,"eq.generate_curve_config",winrt::to_string(curve.Stringify())).GetString());
    return config;
}

void validateGuid(const Endpoint& endpoint)
{
    if (!desk_ir::guid(std::wstring_view(endpoint.guid))) throw std::invalid_argument("Invalid output GUID");
}

bool wet(const SoundRoom* room,bool stereo)
{
    if (!room || !stereo || (!room->original && room->mix<=0)) return false;
    LyraReflection paths[LYRA_SURFACES];
    if (lyra_room_reflections_3d(room,&room->aim,0,paths)!=LYRA_OK) throw std::invalid_argument("Invalid room");
    return true;
}

double originalGain(const SoundRoom& room)
{
    if (room.sourceMode==1) return 0.0;
    return room.original ? std::pow(10.,room.originalDb/20.) : 1.-room.mix;
}

struct Outputs {
    std::string devices, stereo, eqOnly;
    int stereoRate = 0;

    void add(const Endpoint& endpoint)
    {
        auto append = [&](std::string& list) {
            if (!list.empty()) list += "; ";
            list.append(endpoint.guid.begin(),endpoint.guid.end());
        };
        append(devices);
        if (endpoint.supportsRoom()) {
            append(stereo);
            if (!stereoRate && endpoint.rate) stereoRate = endpoint.rate;
        } else append(eqOnly);
    }
};

double dryAlignmentDelayMs(const SoundRoom& room,int sampleRate)
{
    const double rate = sampleRate>=8000 ? sampleRate : 48000.;
    const int earHalf = std::clamp(int(std::llround(32.*rate/48000.)),16,64);
    const int headHalf = std::clamp(int(std::llround(4.*rate/48000.)),4,16);
    const int pinnaHalf = std::clamp(int(std::llround(16.*rate/48000.)),16,32);
    double nearest = 1.0e30;
    for (int i=0;i<room.speakerCount;++i) {
        const auto& speaker = room.speakers[i];
        const double dx = room.listener_x-speaker.x;
        const double dy = room.listener_y-speaker.y;
        const double dz = acoustics::earHeight-speaker.z;
        nearest = std::min(nearest,std::max(acoustics::minDirectDistance,std::sqrt(dx*dx+dy*dy+dz*dz)));
    }
    if (nearest>1.0e20) nearest = acoustics::minDirectDistance;
    const double samples = nearest/acoustics::soundSpeed(room)*rate + earHalf + headHalf + pinnaHalf;
    return samples/rate*1000.;
}

std::string eqConfig(const Equalizer& eq)
{
    return winrt::to_string(studio::call(nullptr,"eq.generate_config",studio::eqState(eq)).GetString());
}

std::string effectNumber(double value)
{
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(6) << value;
    return out.str();
}

std::string reverseConfig(const Effects& effects,bool before)
{
    const bool active = before ? effects.reverse==ReverseChannels::Before : effects.reverse==ReverseChannels::After;
    return active ? "Copy: L=R R=L\r\n" : std::string{};
}

std::string crossfeedConfig(const Effects& effects)
{
    if (effects.crossfeed==CrossfeedFilter::Off || effects.crossfeedChannels>=99.999f) return {};
    double cutoff, feedDb, delayMs;
    if (effects.crossfeed==CrossfeedFilter::ChuMoy) {
        cutoff = 700; feedDb = 6; delayMs = .26;
    } else {
        cutoff = 650; feedDb = 9.5; delayMs = .32;
    }
    const double mono = std::clamp((100.-effects.crossfeedChannels)/100.,0.,1.);
    if (mono<=.0001) return {};
    if (mono>=.9999)
        return "Copy: L=0.5*L+0.5*R R=0.5*L+0.5*R\r\nChannel: all\r\n";
    const double feedLinear = std::pow(10.,-feedDb/20.);
    const double direct = 1.-mono+.5*mono*mono;
    const double opposite = .5*mono*mono;
    const double filtered = mono*(1.-mono)*feedLinear;
    std::string out = "Channel: L R\r\n";
    out += "Copy: L2=L R2=R\r\n";
    out += "Channel: L2 R2\r\n";
    out += "Filter: ON LP Fc "+effectNumber(cutoff)+" Hz\r\n";
    out += "Delay: "+effectNumber(delayMs)+" ms\r\n";
    out += "Copy: L="+effectNumber(direct)+"*L+"+effectNumber(opposite)+"*R+"+effectNumber(filtered)+"*R2"
         +" R="+effectNumber(direct)+"*R+"+effectNumber(opposite)+"*L+"+effectNumber(filtered)+"*L2\r\n";
    out += "Channel: L R\r\n";
    out += "Channel: all\r\n";
    return out;
}

std::string effectsBefore(const Effects& effects)
{
    std::string out = reverseConfig(effects,true);
    if (effects.order==EffectOrder::Before) out += crossfeedConfig(effects);
    return out;
}

std::string effectsAfter(const Effects& effects)
{
    std::string out = reverseConfig(effects,false);
    if (effects.order==EffectOrder::After) out += crossfeedConfig(effects);
    return out;
}

void route(std::string& result,const std::string& ids,const std::string& config)
{
    result += "Device: ";
    result += ids;
    result += "\r\nIf: stage != \"capture\"\r\nChannel: all\r\n";
    result += config;
    result += "EndIf:\r\n";
}

std::string publishRoom(LyraStudio* session,const SoundRoom& room,double dryGain,bool media,bool separateDry = false)
{
    using studio::call;
    call(session,"room.set",studio::roomState(room,true));
    const double mix = room.original ? 1. : room.mix;
    call(session,"room.set_preamp",std::to_string(room.preampDb+20*std::log10(mix)));
    call(session,"room.set_original_mix",std::string("{\"enabled\":")+(dryGain && !separateDry?"true":"false")+
         ",\"db\":"+std::to_string(dryGain ? 20*std::log10(dryGain) : -60)+"}");
    {
        std::lock_guard lock(studio::publisher);
        call(session,"room.publish");
    }
    auto snippet = winrt::to_string(call(session,"room.snippet").GetString());
    std::string options;
    if (room.mains()!=2 && room.sourceMode!=1) options = " speakers="+std::to_string(room.mains());
    if (std::any_of(std::begin(room.material),std::end(room.material),[](int id){ return id>=LYRA_BRICK; })) {
        options += " surfaces=";
        for (int i=0;i<LYRA_SURFACES;++i) {
            if (i) options += ',';
            const int id = room.material[i];
            options += std::to_string(id>=LYRA_BRICK ? id : 0);
        }
    }
    if (media) options += " profile=media";
    if (!options.empty()) {
        const auto command = snippet.find("DynamicConvolution: LyraEQRoom");
        if (command==std::string::npos) throw std::runtime_error("Missing room filter");
        snippet.insert(snippet.find_first_of("\r\n",command),options);
    }
    return snippet;
}

std::string separateDrySnippet(const SoundRoom& room,std::string snippet,const std::string& filters,
                               double dryGain,int sampleRate)
{
    if (!(dryGain>0)) return snippet;
    const auto gain = std::to_string(dryGain);
    auto dryFilters = filters;
    // A per-band reset to 'all' would include the virtual wet channels.
    for (size_t i=0;(i=dryFilters.find("Channel: all\r\n",i))!=std::string::npos;)
        dryFilters.replace(i,12,"Channel: L R");
    const double delayMs = dryAlignmentDelayMs(room,sampleRate);
    return "Copy: LROOM=L RROOM=R\r\nChannel: LROOM RROOM\r\n"+snippet+
           "Channel: L R\r\n"+dryFilters+"Channel: L R\r\nDelay: "+effectNumber(delayMs)+" ms\r\n"+
           "Copy: L=LROOM+"+gain+"*L R=RROOM+"+gain+"*R\r\n";
}

void compose(std::string& result,const Outputs& outputs,const Equalizer& eq,const SoundRoom* room,
             LyraStudio* session,bool media,const Effects& effects)
{
    // room.set_applied flushes the entire global configuration. Compose the
    // same dry/room split inside this profile's playback scope instead.
    const bool bypassEq = room && room->bypassEq;
    const double dryGain = room ? originalGain(*room) : 0;
    std::string filters;
    if (!bypassEq || dryGain || !outputs.eqOnly.empty()) filters = eqConfig(eq);
    const std::string before = effectsBefore(effects);
    const std::string after = effectsAfter(effects);
    if (!before.empty()) route(result,outputs.devices,before);
    if (!bypassEq) route(result,outputs.devices,filters);
    if (room) {
        auto snippet = publishRoom(session,*room,dryGain,media,bypassEq);
        if (bypassEq)
            snippet = separateDrySnippet(*room,std::move(snippet),filters,dryGain,outputs.stereoRate);
        route(result,outputs.stereo,snippet);
        if (bypassEq && !outputs.eqOnly.empty()) route(result,outputs.eqOnly,filters);
    }
    if (!after.empty()) route(result,outputs.devices,after);
}
}

Equalizer readHeadphoneCorrection(const std::filesystem::path& data)
{
    try {
        const auto object = correctionProfile(data);
        if (!object) return {};
        Equalizer curve;
        curve.output = float(object.GetNamedNumber(L"preampDb"));
        curve.name = object.GetNamedString(L"name",L"");
        for (const auto& item : object.GetNamedArray(L"bands")) {
            const auto filter = item.GetObject();
            if (!filter.GetNamedBoolean(L"enabled",true)) continue;
            const auto code = winrt::to_string(filter.GetNamedString(L"type"));
            const auto shape = std::find_if(std::begin(shapes),std::end(shapes),[&](const Shape& s){ return code==s.code; });
            if (shape==std::end(shapes)) throw std::runtime_error("Unsupported correction filter");
            curve.bands.push_back({float(filter.GetNamedNumber(L"frequency")),float(filter.GetNamedNumber(L"gain")),
                float(filter.GetNamedNumber(L"q")),int(shape-shapes),true,winrt::to_string(filter.GetNamedString(L"channel",L""))});
        }
        return curve;
    } catch (const winrt::hresult_error& e) { throw std::runtime_error(winrt::to_string(e.message())); }
}

void Circuit::reloadCorrection(const std::filesystem::path& data)
{
    hearingFilters.clear();
    correction.reset();
    try { correction = correctionConfig(data); }
    catch (const winrt::hresult_error& e) { throw std::runtime_error(winrt::to_string(e.message())); }
}

const std::string& Circuit::correctionFor(const std::filesystem::path& data,const Endpoint& output)
{
    if (!correction) reloadCorrection(data);
    if (hearing::supported(output)) {
        // The hearing test measures the residual after headphone EQ. Cache
        // the combined chain only for outputs with a personal adjustment.
        auto [it,inserted] = hearingFilters.try_emplace(output.guid);
        if (inserted) {
            const auto profile = hearing::load(data,output);
            if (profile && profile->enabled)
                it->second = *correction + hearing::filters(hearing::correction(profile->thresholds));
        }
        if (!it->second.empty()) return it->second;
    }
    return *correction;
}

std::string Circuit::build(const std::filesystem::path& data,const std::vector<Endpoint>& selected,
                           const Equalizer& eq,bool bypass,const SoundRoom* room,const std::wstring& mediaGuid,
                           const Equalizer* mediaEq,const SoundRoom* mediaRoom,bool musicCorrection,bool mediaCorrection,
                           const Effects& effects)
{
    if (bypass || selected.empty()) return {};
    Outputs musicOutputs, mediaOutputs;
    const auto isMedia = [&](const Endpoint& endpoint) {
        return mediaEq && !mediaGuid.empty() && !_wcsicmp(endpoint.guid.c_str(),mediaGuid.c_str());
    };
    for (const auto& endpoint : selected) {
        validateGuid(endpoint);
        (isMedia(endpoint) ? mediaOutputs : musicOutputs).add(endpoint);
    }
    if (!wet(room,!musicOutputs.stereo.empty())) room = nullptr;
    if (!wet(mediaRoom,!mediaOutputs.stereo.empty())) mediaRoom = nullptr;
    try {
        if (room && !music) music = studio::live(data,studio::Mapping::Music);
        if (mediaRoom && !media) media = studio::live(data,studio::Mapping::Media);
        std::string result;
        if (!musicOutputs.devices.empty())
            compose(result,musicOutputs,eq,room,music,false,effects);
        if (!mediaOutputs.devices.empty())
            compose(result,mediaOutputs,*mediaEq,mediaRoom,media,true,effects);
        for (const auto& endpoint : selected) {
            if (!(isMedia(endpoint) ? mediaCorrection : musicCorrection)) continue;
            const auto& filters = correctionFor(data,endpoint);
            if (!filters.empty()) route(result,std::string(endpoint.guid.begin(),endpoint.guid.end()),filters);
        }
        result += "Device: all\r\n";
        return result;
    } catch (const winrt::hresult_error& e) { throw std::runtime_error(winrt::to_string(e.message())); }
}

std::string Circuit::buildRouted(const std::filesystem::path& data,const Endpoint& cable,const Endpoint& output,
                                 const Equalizer& eq,bool bypass,const SoundRoom* room,bool correctionEnabled,
                                 const Effects& effects)
{
    if (bypass) return {};
    validateGuid(cable);
    validateGuid(output);
    if (!wet(room,cable.supportsRoom())) room = nullptr;
    const auto* finalFilters = correctionEnabled ? &correctionFor(data,output) : nullptr;
    try {
        std::string result;
        const std::string cableId(cable.guid.begin(),cable.guid.end());
        const std::string id(output.guid.begin(),output.guid.end());
        const std::string before = effectsBefore(effects);
        const std::string after = effectsAfter(effects);
        const std::string filters = eqConfig(eq);
        if (room) {
            if (!music) music = studio::live(data,studio::Mapping::Music);
            if (room->bypassEq) {
                // The relay renders raw so Music skips the physical output APO;
                // carry the complete Music chain on the cable, with EQ applied
                // only to the original channels and headphone correction last.
                const double dryGain = originalGain(*room);
                auto snippet = publishRoom(music,*room,dryGain,false,true);
                snippet = separateDrySnippet(*room,std::move(snippet),filters,dryGain,cable.rate);
                if (!before.empty()) route(result,cableId,before);
                route(result,cableId,snippet);
                if (!after.empty()) route(result,cableId,after);
                if (finalFilters && !finalFilters->empty()) route(result,cableId,*finalFilters);
            } else {
                // Both wet and dry reach the physical output's shared EQ and
                // correction through the relay; the cable only renders Room.
                route(result,cableId,publishRoom(music,*room,originalGain(*room),false));
            }
        }
        // Media and system sounds still use the physical output's APO. The
        // routed Music relay is a raw stream, so it skips pre-mix processing;
        // Equalizer APO installations that register both stages can still run
        // the post-mix APO on it. Keep the physical chain in pre-mix while
        // bypassEq is active so the relay is not equalized a second time while
        // Media and system sounds keep their EQ and correction.
        if (room && room->bypassEq)
            result += "Stage: pre-mix\r\n";
        if (!before.empty()) route(result,id,before);
        route(result,id,filters);
        if (!after.empty()) route(result,id,after);
        if (finalFilters && !finalFilters->empty()) route(result,id,*finalFilters);
        result += "Device: all\r\n";
        return result;
    } catch (const winrt::hresult_error& e) { throw std::runtime_error(winrt::to_string(e.message())); }
}

void Circuit::disconnect() noexcept
{
    lyra_studio_destroy(std::exchange(music,nullptr));
    lyra_studio_destroy(std::exchange(media,nullptr));
    hearingFilters.clear();
    correction.reset();
}
Circuit::~Circuit() { disconnect(); }

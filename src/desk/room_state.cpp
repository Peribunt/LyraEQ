// SPDX-License-Identifier: GPL-2.0-or-later
#include "desk.h"
#include "room_geometry.h"
#include "room_presets.h"
#include <fstream>
#include <iomanip>
#include <sstream>
#include <utility>

using C = Control;

Room Room::preset(int index)
{
    Room r{};
    const auto& preset = acoustics::rooms[index];
    static_cast<LyraRoom&>(r) = preset.room;
    r.name = preset.name;
    r.preampDb = preset.trimDb;
    std::fill_n(r.autoGain.begin(),r.speakerCount,true);
    if (preset.aim) r.aim = *preset.aim;
    else {
        r.autoFace = r.mirrorPlacement = true;
        r.autoFaceWoofers = r.wooferCount > 0;
        r.faceAllSpeakers();
        r.faceAllWoofers();
        for (int i=0;i<r.mains();++i)
            r.aim.width_deg[i] = r.lastWidth[i] = preset.beamWidth;
    }
    return r;
}

void Room::markSaved(std::wstring title)
{
    name = std::move(title);
    edited = false;
    saved.reset();
    saved = std::make_shared<Room>(*this);
}

void Room::loadOrigin(const std::string& source)
{
    if (source.empty()) {
        for (const auto& preset : acoustics::rooms) if (name==preset.name) {
            if (!edited) std::fill_n(autoGain.begin(),speakerCount,true);
            return;
        }
        // Older sessions stored only the current settings of custom rooms.
        markSaved(name);
    } else {
        std::istringstream in(source);
        auto original = std::make_shared<Room>(parse(in));
        original->name = name;
        saved = std::move(original);
    }
}

Room Room::resetTarget() const
{
    if (saved) {
        Room restored = *saved;
        restored.saved = saved;
        return restored;
    }
    for (int i=0;i<int(std::size(acoustics::rooms));++i)
        if (name==acoustics::rooms[i].name) return preset(i);
    return *this;
}

void Room::copySpeaker(int dest,int src)
{
    copySource(dest,*this,src);
    lastWidth[dest] = lastWidth[src];
}

void Room::addSpeaker(bool sub)
{
    if (speakerCount>=LYRA_MAX_SPEAKERS || (sub && wooferCount>=4)) return;
    const int i = sub ? speakerCount : mains();
    const bool compensate = allAutoGain();
    const bool syncWoofer = sub && wooferCount > 0;
    const int wooferSource = syncWoofer ? speakerCount - wooferCount : -1;
    for (int j=speakerCount;j>i;--j) copySpeaker(j,j-1);
    autoGain[i] = compensate;
    ++speakerCount;
    // Pick a clear position, including after removing a middle source.
    float best = -1;
    for (float y : {.25f,.8f,.5f}) for (float side : {.22f,.1f,.38f,.5f}) {
        if (!sub && side==.5f) continue;
        const float x = width*(i%2 ? 1-side : side);
        float gap = std::hypot(x-listener_x,y*depth-listener_y);
        for (int j=0;j<speakerCount;++j)
            if (j!=i) gap = std::min(gap,std::hypot(x-speakers[j].x,y*depth-speakers[j].y));
        if (gap>best) {
            speakers[i] = {x,y*depth,sub?.3f:1.2f,!sub && i>=2 ? -6.f : 0.f,1};
            best = gap;
        }
    }
    if (sub) ++wooferCount;
    if (syncWoofer) {
        const auto& source = speakers[wooferSource];
        speakers[i].z = source.z;
        speakers[i].gain_db = source.gain_db;
        speakers[i].polarity = source.polarity;
        autoGain[i] = autoGain[wooferSource];
        aim.degrees[i] = aim.degrees[wooferSource];
        aim.pitch_deg[i] = aim.pitch_deg[wooferSource];
        aim.width_deg[i] = aim.width_deg[wooferSource];
        lastWidth[i] = lastWidth[wooferSource];
    } else {
        aim.degrees[i] = listenerBearing(i);
        aim.pitch_deg[i] = listenerPitch(i);
        aim.width_deg[i] = 0;
        lastWidth[i] = 80;
    }
    if (autoFace) faceAllSpeakers();
    if (autoFaceWoofers) faceAllWoofers();
}

void Room::removeSpeaker(int index)
{
    if (index<0 || index>=speakerCount || (mains()==1 && !woofer(index))) return;
    if (woofer(index)) --wooferCount;
    --speakerCount;
    for (int i=index;i<speakerCount;++i) copySpeaker(i,i+1);
    if (autoFace) faceAllSpeakers();
    if (autoFaceWoofers) faceAllWoofers();
}

fs::path Room::save(const fs::path& folder) const
{
    return savePreset(folder,L"Room ",L".lyraroom",presetText());
}

std::string Room::presetText() const
{
    std::ostringstream out;
    out << "LyraRoom 16\n" << std::setprecision(9) << width << ' ' << depth << ' ' << height << ' ' << temperature_c << '\n';
    for (int id : material) out << id << ' ';
    out << order << ' ' << max_time_ms
        << '\n' << facing_deg << ' ' << listener_x << ' ' << listener_y << ' ' << mix << '\n';
    out << speakerCount << ' ' << wooferCount << ' ' << wooferLowpassHz << ' ' << preampDb << ' ' << bypassEq
        << ' ' << (autoFace ? 1 : 0) << ' ' << (mirrorPlacement ? 1 : 0)
        << ' ' << (autoFaceWoofers ? 1 : 0) << '\n';
    for (int i=0;i<speakerCount;++i) {
        const auto& s = speakers[i];
        out << s.x << ' ' << s.y << ' ' << s.z << ' ' << s.gain_db << ' ' << s.polarity << ' ' << autoGain[i] << '\n';
    }
    for (int i=0;i<speakerCount;++i) out << aim.degrees[i] << ' ' << aim.width_deg[i] << ' ' << lastWidth[i] << '\n';
    out << original << ' ' << originalDb << '\n';
    for (int i=0;i<speakerCount;++i) out << aim.pitch_deg[i] << ' ';
    out << '\n';
    out << preDelayMs << ' ' << earlyGainDb << ' ' << tailGainDb << ' ' << clarity << ' '
        << hfDampingDb << ' ' << tailDecayScale << ' ' << wetWidth << ' ' << bassMonoHz << ' '
        << duckingDb << ' ' << presenceDuckDb << ' ' << (limiter ? 1 : 0) << ' '
        << binauralAmount << ' ' << (sourceMode == 1 ? 1 : 0) << '\n';
    out << reflectionFilterCount << '\n';
    for (int i=0;i<reflectionFilterCount;++i) {
        const auto& filter = reflectionFilters[i];
        out << filter.hz << ' ' << filter.q << ' ' << filter.rate << ' ' << (filter.on ? 1 : 0) << ' '
            << std::clamp(filter.shape,0,int(std::size(shapes))-1) << '\n';
    }
    return out.str();
}

Room Room::load(const fs::path& file)
{
    std::ifstream in(file);
    auto r = parse(in);
    r.markSaved(file.stem().wstring());
    return r;
}

Room Room::parse(std::istream& in,bool* legacy)
{
    Room r{};
    std::string header;
    std::getline(in,header);
    in >> r.width >> r.depth >> r.height >> r.temperature_c;
    for (int& id : r.material) in >> id;
    in >> r.order >> r.max_time_ms >> r.facing_deg >> r.listener_x >> r.listener_y >> r.mix;
    const bool sourceModeHeader = header=="LyraRoom 16";
    const bool binauralHeader = sourceModeHeader || header=="LyraRoom 15";
    const bool shapeHeader = binauralHeader || header=="LyraRoom 14";
    const bool filterHeader = shapeHeader || header=="LyraRoom 13";
    const bool adjustHeader = filterHeader || header=="LyraRoom 12";
    const bool autoFaceWoofersHeader = adjustHeader || header=="LyraRoom 11";
    const bool gainHeader = autoFaceWoofersHeader || header=="LyraRoom 10";
    const bool mirrorHeader = gainHeader || header=="LyraRoom 9";
    const bool autoFaceHeader = mirrorHeader || header=="LyraRoom 8";
    const bool routing = autoFaceHeader || header=="LyraRoom 7";
    if (legacy) *legacy = !routing;
    const bool layout = header=="LyraRoom 6" || routing;
    if (layout && (!(in >> r.speakerCount) || r.speakerCount<1 || r.speakerCount>LYRA_MAX_SPEAKERS))
        throw std::runtime_error("Invalid speaker count");
    if (routing && (!(in >> r.wooferCount >> r.wooferLowpassHz >> r.preampDb >> r.bypassEq) ||
                    !(r.preampDb>=-60 && r.preampDb<=0))) throw std::runtime_error("Invalid room routing");
    if (autoFaceHeader) {
        int autoFace = 0;
        if (!(in >> autoFace) || (autoFace != 0 && autoFace != 1))
            throw std::runtime_error("Invalid auto-face setting");
        r.autoFace = autoFace != 0;
    }
    if (mirrorHeader) {
        int mirror = 0;
        if (!(in >> mirror) || (mirror != 0 && mirror != 1))
            throw std::runtime_error("Invalid mirror-placement setting");
        r.mirrorPlacement = mirror != 0;
    }
    if (autoFaceWoofersHeader) {
        int autoFaceWoofers = 0;
        if (!(in >> autoFaceWoofers) || (autoFaceWoofers != 0 && autoFaceWoofers != 1))
            throw std::runtime_error("Invalid woofer auto-face setting");
        r.autoFaceWoofers = autoFaceWoofers != 0;
    } else {
        // Older rooms had one auto-face switch for every source.
        r.autoFaceWoofers = r.autoFace;
    }
    for (int i=0;i<r.speakerCount;++i) {
        auto& s = r.speakers[i];
        in >> s.x >> s.y >> s.z >> s.gain_db >> s.polarity;
        if (gainHeader) in >> r.autoGain[i];
        else r.autoGain[i] = true;
    }
    if (header == "LyraRoom 2") {
        r.aim.width_deg[0] = r.aim.width_deg[1] = 0;
    } else if (header == "LyraRoom 3" || header == "LyraRoom 4" || header == "LyraRoom 5" || layout) {
        for (int i=0;i<r.speakerCount;++i) {
            in >> r.aim.degrees[i] >> r.aim.width_deg[i] >> r.lastWidth[i];
            if (!(r.lastWidth[i]>=30 && r.lastWidth[i]<=160)) throw std::runtime_error("Invalid beam width");
        }
    } else throw std::runtime_error("Invalid room preset");
    if (header=="LyraRoom 4" || header=="LyraRoom 5" || layout) {
        in >> r.original >> r.originalDb;
        if (!(r.originalDb>=-60 && r.originalDb<=6)) throw std::runtime_error("Invalid original channel level");
    }
    if (header=="LyraRoom 5" || layout)
        for (int i=0;i<r.speakerCount;++i) in >> r.aim.pitch_deg[i];
    if (adjustHeader) {
        int limiterFlag = 0;
        if (!(in >> r.preDelayMs >> r.earlyGainDb >> r.tailGainDb >> r.clarity >> r.hfDampingDb
                 >> r.tailDecayScale >> r.wetWidth >> r.bassMonoHz >> r.duckingDb >> r.presenceDuckDb >> limiterFlag) ||
            !(r.preDelayMs>=0 && r.preDelayMs<=60) || !(r.earlyGainDb>=-12 && r.earlyGainDb<=6) ||
            !(r.tailGainDb>=-12 && r.tailGainDb<=6) || !(r.clarity>=0 && r.clarity<=100) ||
            !(r.hfDampingDb>=0 && r.hfDampingDb<=12) || !(r.tailDecayScale>=.5f && r.tailDecayScale<=1.5f) ||
            !(r.wetWidth>=0 && r.wetWidth<=1.5f) || !(r.bassMonoHz>=0 && r.bassMonoHz<=200) ||
            !(r.duckingDb>=0 && r.duckingDb<=9) || !(r.presenceDuckDb>=0 && r.presenceDuckDb<=9) ||
            (limiterFlag!=0 && limiterFlag!=1))
            throw std::runtime_error("Invalid sound adjustments");
        r.limiter = limiterFlag!=0;
        if (binauralHeader && (!(in >> r.binauralAmount) || !(r.binauralAmount>=0 && r.binauralAmount<=1)))
            throw std::runtime_error("Invalid binaural amount");
        if (sourceModeHeader) {
            int mode = 0;
            if (!(in >> mode) || (mode!=0 && mode!=1))
                throw std::runtime_error("Invalid room source mode");
            r.sourceMode = mode;
        }
    }
    if (filterHeader) {
        if (!(in >> r.reflectionFilterCount) || r.reflectionFilterCount<0 ||
            r.reflectionFilterCount>LYRA_MAX_REFLECTION_FILTERS)
            throw std::runtime_error("Invalid reflection filter count");
        for (int i=0;i<r.reflectionFilterCount;++i) {
            auto& filter = r.reflectionFilters[i];
            int on = 0, shape = 0;
            if (!(in >> filter.hz >> filter.q >> filter.rate >> on) ||
                !(filter.hz>=20 && filter.hz<=20000) || !(filter.q>=.1f && filter.q<=20) ||
                !(filter.rate>=0 && filter.rate<=100) || (on!=0 && on!=1))
                throw std::runtime_error("Invalid reflection filter");
            if (shapeHeader && (!(in >> shape) || shape<0 || shape>=int(std::size(shapes))))
                throw std::runtime_error("Invalid reflection filter shape");
            filter.on = on!=0;
            filter.shape = shape;
        }
    }
    if (r.autoFace) r.faceAllSpeakers();
    if (r.autoFaceWoofers) r.faceAllWoofers();
    LyraReflection paths[LYRA_SURFACES];
    if (!in || lyra_room_reflections_3d(&r,&r.aim,0,paths)!=LYRA_OK) throw std::runtime_error("Invalid room preset");
    for (float& angle : r.aim.degrees) angle = std::remainder(angle,360.f);
    r.facing_deg = std::remainder(r.facing_deg,360.f);
    return r;
}

void Desk::switchRoom(Room next)
{
    next.enabled = room.enabled;
    remember();
    room = std::move(next);
    if (room.autoFace) room.faceAllSpeakers();
    if (room.autoFaceWoofers) room.faceAllWoofers();
    if (room.enabled) apply();
    roomView = true;
    advanced = mixerView = effectsView = false;
    inspector = 0;
    roomScroll = 0;
    pending = false;
    refresh();
}

// Object 1 is the listener; the speaker slots start at 2.
Point Desk::location(int point) const
{
    if (point == 1) return {room.listener_x,room.listener_y};
    const auto& s = room.speakers[point-2];
    return {s.x,s.y};
}

float Room::listenerBearing(int speaker) const
{
    const auto& s = speakers[speaker];
    const float dx = listener_x-s.x, dy = s.y-listener_y;
    return dx || dy ? std::atan2(dx,dy)*57.29577951f : 0;
}

float Room::aimOffset(int speaker) const
{
    return std::remainder(aim.degrees[speaker]-listenerBearing(speaker),360.f);
}

float Room::listenerPitch(int speaker) const
{
    const auto& s = speakers[speaker];
    const float dz = float(acoustics::earHeight)-s.z;
    return dz ? std::atan2(dz,std::hypot(listener_x-s.x,listener_y-s.y))*57.29577951f : 0;
}

void Room::setPitchOffset(int speaker, float degrees)
{
    aim.pitch_deg[speaker] = std::clamp(listenerPitch(speaker)+degrees,-90.f,90.f);
}

void Room::faceAllSpeakers()
{
    for (int i=0;i<mains();++i) {
        aim.degrees[i] = listenerBearing(i);
        aim.pitch_deg[i] = listenerPitch(i);
    }
}

void Room::faceAllWoofers()
{
    for (int i=mains();i<speakerCount;++i) {
        aim.degrees[i] = listenerBearing(i);
        aim.pitch_deg[i] = listenerPitch(i);
    }
}

int Room::mirrorPartner(int speaker) const
{
    if (speaker < 0 || speaker >= speakerCount) return -1;
    if (woofer(speaker)) {
        const int index = speaker - mains();
        if (index % 2 == 0) return index + 1 < wooferCount ? speaker + 1 : -1;
        return speaker - 1;
    }
    if (speaker % 2 == 0) return speaker + 1 < mains() ? speaker + 1 : -1;
    return speaker - 1;
}

void Room::mirrorSpeaker(int source)
{
    const int partner = mirrorPartner(source);
    if (partner < 0) return;
    const float offset = aimOffset(partner);
    const float pitch = pitchOffset(partner);
    speakers[partner].x = std::clamp(width - speakers[source].x, 0.f, width);
    speakers[partner].y = std::clamp(speakers[source].y, 0.f, depth);
    speakers[partner].z = std::clamp(speakers[source].z, 0.f, height);
    const bool partnerWoofer = woofer(partner);
    const bool autoFacePartner = partnerWoofer ? autoFaceWoofers : autoFace;
    if (autoFacePartner) {
        if (partnerWoofer) faceAllWoofers();
        else faceAllSpeakers();
    } else if (aim.width_deg[partner]) {
        aim.degrees[partner] = std::remainder(listenerBearing(partner)+offset,360.f);
        setPitchOffset(partner,pitch);
    }
}

void Room::resetPlacement()
{
    const int mainCount = mains();
    float aimOffset[LYRA_MAX_SPEAKERS], pitchOffset[LYRA_MAX_SPEAKERS];
    for (int i=0;i<speakerCount;++i) {
        aimOffset[i] = this->aimOffset(i);
        pitchOffset[i] = this->pitchOffset(i);
    }
    auto spread = [&](int index, int count) {
        if (count <= 1) return width * 0.5f;
        return width * (0.25f + 0.5f * index / (count - 1));
    };
    for (int i=0;i<speakerCount;++i) {
        const bool isWoofer = woofer(i);
        const int index = isWoofer ? i - mainCount : i;
        const int count = isWoofer ? wooferCount : mainCount;
        speakers[i].x = std::clamp(spread(index, count), 0.f, width);
        speakers[i].y = std::clamp(depth * (isWoofer ? 0.75f : 0.25f), 0.f, depth);
        speakers[i].z = std::clamp(isWoofer ? 0.5f : 1.2f, 0.f, height);
    }
    for (int i=0;i<speakerCount;++i) {
        const bool autoFaceSource = woofer(i) ? autoFaceWoofers : autoFace;
        if (!autoFaceSource && aim.width_deg[i]) {
            aim.degrees[i] = std::remainder(listenerBearing(i)+aimOffset[i],360.f);
            setPitchOffset(i,pitchOffset[i]);
        }
    }
    if (autoFace) faceAllSpeakers();
    if (autoFaceWoofers) faceAllWoofers();
}

void Room::applySoundPreset(int index)
{
    struct Preset {
        float preDelayMs, earlyGainDb, tailGainDb, clarity, hfDampingDb, tailDecayScale;
        float wetWidth, bassMonoHz, duckingDb, presenceDuckDb;
        bool limiter;
    };
    static constexpr Preset presets[] = {
        { 0,  0,  0,  0, 0,   1.00f, 1.00f,   0, 0, 0, false },
        { 20, -4, -3, 45, 4,  0.80f, 0.85f, 120, 4, 3, true  },
        { 30, -6, -6, 65, 6,  0.70f, 0.75f, 150, 6, 5, true  },
        { 10,  2,  2, 10, 1.5f,1.15f, 1.15f,  80, 0, 0, true  },
    };
    if (index < 0 || index >= int(std::size(presets))) return;
    const auto& p = presets[index];
    preDelayMs = p.preDelayMs;
    earlyGainDb = p.earlyGainDb;
    tailGainDb = p.tailGainDb;
    clarity = p.clarity;
    hfDampingDb = p.hfDampingDb;
    tailDecayScale = p.tailDecayScale;
    wetWidth = p.wetWidth;
    bassMonoHz = p.bassMonoHz;
    duckingDb = p.duckingDb;
    presenceDuckDb = p.presenceDuckDb;
    limiter = p.limiter;
}

float Room::reflectionRate(float hz) const
{
    double db = 0;
    const float frequency = std::clamp(hz,20.f,20000.f);
    for (int i=0;i<reflectionFilterCount;++i) {
        const auto& filter = reflectionFilters[i];
        if (!filter.on) continue;
        const int shape = std::clamp(filter.shape,0,int(std::size(shapes))-1);
        const bool gainShape = shapes[shape].gain;
        const float rate = std::clamp(filter.rate,0.f,100.f);
        if (gainShape && rate>=99.99f) continue;
        const float gainDb = gainShape ? 20.f*std::log10(std::max(rate,.001f)/100.f) : 0.f;
        BiQuad biquad(shapes[shape].type,gainDb,std::clamp(filter.hz,20.f,20000.f),48000,
                      std::clamp(filter.q,.1f,20.f),false);
        db += biquad.gainAt(frequency,48000);
    }
    return std::clamp(float(100*std::pow(10,db/20)),0.f,100.f);
}

bool Room::addReflectionFilter(float hz,float rate)
{
    if (reflectionFilterCount>=LYRA_MAX_REFLECTION_FILTERS) return false;
    const int index = reflectionFilterCount++;
    reflectionFilters[index] = {std::clamp(hz,20.f,20000.f),1.f,std::clamp(rate,0.f,100.f),true,0};
    reflectionSelected = index;
    return true;
}

void Room::removeReflectionFilter()
{
    if (reflectionFilterCount<=0) return;
    const int index = std::clamp(reflectionSelected,0,reflectionFilterCount-1);
    for (int i=index;i+1<reflectionFilterCount;++i) reflectionFilters[i] = reflectionFilters[i+1];
    if (--reflectionFilterCount>0) reflectionFilters[reflectionFilterCount] = {};
    reflectionSelected = std::clamp(index,0,std::max(0,reflectionFilterCount-1));
}

void Room::clearReflectionFilters()
{
    for (int i=0;i<reflectionFilterCount;++i) reflectionFilters[i] = {};
    reflectionFilterCount = 0;
    reflectionSelected = 0;
}

void Desk::place(int point, Point p)
{
    p.x = std::clamp(std::round(p.x*100)/100,0.f,room.width);
    p.y = std::clamp(std::round(p.y*100)/100,0.f,room.depth);
    if (point==1) {
        room.listener_x = p.x;
        room.listener_y = p.y;
        // A listener can walk out of a manually aimed speaker's beam.
        if (room.autoFace) room.faceAllSpeakers();
        if (room.autoFaceWoofers) room.faceAllWoofers();
        return;
    }
    const int i = point-2;
    const bool isWoofer = room.woofer(i);
    const bool autoFaceSource = isWoofer ? room.autoFaceWoofers : room.autoFace;
    const bool directed = room.aim.width_deg[i]>0 && !autoFaceSource;
    const float offset = directed ? room.aimOffset(i) : 0;
    const float pitch = directed ? room.pitchOffset(i) : 0;
    room.speakers[i].x = p.x;
    room.speakers[i].y = p.y;
    if (autoFaceSource || directed) {
        room.aim.degrees[i] = std::remainder(room.listenerBearing(i)+offset,360.f);
        room.setPitchOffset(i,pitch);
    }
}

Range Desk::range(C id) const
{
    switch (id) {
    case C::Frequency: return {1,maxHz(),1,L"%.0f Hz",true};
    case C::Quality: return {.01f,100,.01f,L"%.2f",true};
    case C::Gain: return {-60,60,.1f,L"%+.3f dB"};
    case C::Output: return {-30,30,.1f,L"%+.3f dB"};
    case C::InputGain: return {-60,12,.5f,L"%+.1f dB"};
    case C::HearingLevel: return {hearing::silenceDb,0,1,L"%.0f dB"};
    case C::RoomPreamp: return {-60,0,.1f,L"%.1f dB"};
    case C::Lowpass: return {40,200,1,L"%.0f Hz"};
    case C::OriginalDb: return {-60,6,.1f,L"%+.1f dB"};
    case C::Width: case C::Depth: return {1.5f,50,.01f,L"%.2f m"};
    case C::Height: return {1.5f,25,.01f,L"%.2f m"};
    case C::Wet: return {0,100,1,L"%.0f%%"};
    case C::Order: return {0,6,1,L"%.0f"};
    case C::Time: return {20,1000,5,L"%.0f ms",true};
    case C::Temperature: return {0,40,1,L"%.0f °C"};
    case C::Facing: return {-180,180,1,L"%.0f°"};
    case C::Pitch: {
        if (inspector == Room::allTab) return {-90,90,1,L"%+.0f°"};
        const float center = room.listenerPitch(inspector-2);
        return {-90-center,90-center,1,L"%+.0f°"};
    }
    case C::BeamWidth: return {30,160,1,L"%.0f°"};
    case C::PosX: return {0,room.width,.01f,L"%.2f m"};
    case C::PosY: return {0,room.depth,.01f,L"%.2f m"};
    case C::Elevation: return {0,room.height,.01f,L"%.2f m"};
    case C::WooferElevation: return {0,room.height,.01f,L"%.2f m"};
    case C::WooferGain: return {-24,24,.1f,L"%+.1f dB"};
    case C::Crossfeed: return {0,100,1,L"%.0f%%"};
    case C::Clarity: return {0,100,1,L"%.0f%%"};
    case C::PreDelay: return {0,60,1,L"%.0f ms"};
    case C::EarlyGain: return {-12,6,.5f,L"%+.1f dB"};
    case C::TailGain: return {-12,6,.5f,L"%+.1f dB"};
    case C::HfDamping: return {0,12,.5f,L"%.1f dB"};
    case C::TailDecay: return {.5f,1.5f,.05f,L"%.2f×"};
    case C::WetWidth: return {0,150,1,L"%.0f%%"};
    case C::BassMono: return {0,200,5,L"%.0f Hz"};
    case C::WetDucking: return {0,9,.5f,L"%.1f dB"};
    case C::PresenceDuck: return {0,9,.5f,L"%.1f dB"};
    case C::BinauralAmount: return {0,100,1,L"%.0f%%"};
    case C::ReflectionHz: return {20,20000,1,L"%.0f Hz",true};
    case C::ReflectionQ: return {.1f,20,.05f,L"%.2f"};
    case C::ReflectionRate: return {0,100,1,L"%.0f%%"};
    default: return {-24,24,.1f,L"%+.1f dB"};
    }
}

float Desk::value(C id) const
{
    switch (id) {
    case C::Frequency: return eq.bands[eq.selected].hz;
    case C::Quality: return eq.bands[eq.selected].q;
    case C::Gain: return eq.bands[eq.selected].db;
    case C::Output: return eq.output;
    case C::Crossfeed: return effects.crossfeedChannels;
    case C::InputGain: return audio.monitorInput.gainDb();
    case C::HearingLevel: return float(hearingTest.level);
    case C::Width: return room.width;
    case C::Depth: return room.depth;
    case C::Height: return room.height;
    case C::Wet: return room.mix*100;
    case C::OriginalDb: return room.originalDb;
    case C::RoomPreamp: return room.preampDb;
    case C::Lowpass: return room.wooferLowpassHz;
    case C::Clarity: return room.clarity;
    case C::PreDelay: return room.preDelayMs;
    case C::EarlyGain: return room.earlyGainDb;
    case C::TailGain: return room.tailGainDb;
    case C::HfDamping: return room.hfDampingDb;
    case C::TailDecay: return room.tailDecayScale;
    case C::WetWidth: return room.wetWidth*100.f;
    case C::BassMono: return room.bassMonoHz;
    case C::WetDucking: return room.duckingDb;
    case C::PresenceDuck: return room.presenceDuckDb;
    case C::BinauralAmount: return room.binauralAmount*100.f;
    case C::ReflectionHz: case C::ReflectionQ: case C::ReflectionRate: {
        const int index = std::clamp(room.reflectionSelected,0,std::max(0,room.reflectionFilterCount-1));
        if (room.reflectionFilterCount<=0) return id==C::ReflectionHz ? 2000.f : id==C::ReflectionQ ? 1.f : 100.f;
        const auto& filter = room.reflectionFilters[index];
        return id==C::ReflectionHz ? filter.hz : id==C::ReflectionQ ? filter.q : filter.rate;
    }
    case C::Order: return static_cast<float>(room.order);
    case C::Time: return room.max_time_ms;
    case C::Temperature: return room.temperature_c;
    case C::Facing:
        if (inspector==1) return room.facing_deg;
        if (inspector==Room::allTab) return room.aimOffset(0);
        return room.aimOffset(inspector-2);
    case C::Pitch:
        if (inspector==Room::allTab) return room.pitchOffset(0);
        return room.pitchOffset(inspector-2);
    case C::BeamWidth: {
        if (inspector==Room::allTab) {
            float sum = 0;
            int count = 0;
            for (int i=0;i<room.mains();++i)
                if (room.aim.width_deg[i] > 0) { sum += room.aim.width_deg[i]; ++count; }
            return count ? sum/count : room.lastWidth[0];
        }
        return room.aim.width_deg[inspector-2];
    }
    case C::PosX: return location(inspector).x;
    case C::PosY: return location(inspector).y;
    case C::Elevation: {
        if (inspector==Room::allTab) {
            float sum = 0;
            for (int i=0;i<room.mains();++i) sum += room.speakers[i].z;
            return sum/room.mains();
        }
        return room.speakers[inspector-2].z;
    }
    case C::SpeakerGain: {
        if (inspector==Room::allTab) {
            float sum = 0;
            for (int i=0;i<room.mains();++i) sum += room.speakers[i].gain_db;
            return sum/room.mains();
        }
        return room.speakers[inspector-2].gain_db;
    }
    case C::WooferElevation: {
        float sum = 0;
        int count = 0;
        for (int i=room.mains();i<room.speakerCount;++i) { sum += room.speakers[i].z; ++count; }
        return count ? sum/count : 0.f;
    }
    case C::WooferGain: {
        float sum = 0;
        int count = 0;
        for (int i=room.mains();i<room.speakerCount;++i) { sum += room.speakers[i].gain_db; ++count; }
        return count ? sum/count : 0.f;
    }
    default: return room.speakers[inspector-2].gain_db;
    }
}

void Desk::setValue(C id, float v)
{
    const auto r = range(id);
    v = id==C::Gain || id==C::Output ? std::round(v*1000)/1000 : std::round(v/r.step)*r.step;
    v = std::clamp(v,r.low,r.high);
    switch (id) {
    case C::Frequency: eq.current()->hz = v; break;
    case C::Gain: if (eq.clamped || shapes[eq.current()->shape].gain) eq.current()->db = v; break;
    case C::OriginalDb: room.originalDb = v; break;
    case C::RoomPreamp: room.preampDb = v; break;
    case C::Lowpass: room.wooferLowpassHz = v; break;
    case C::Clarity: room.clarity = v; break;
    case C::PreDelay: room.preDelayMs = v; break;
    case C::EarlyGain: room.earlyGainDb = v; break;
    case C::TailGain: room.tailGainDb = v; break;
    case C::HfDamping: room.hfDampingDb = v; break;
    case C::TailDecay: room.tailDecayScale = v; break;
    case C::WetWidth: room.wetWidth = v/100.f; break;
    case C::BassMono: room.bassMonoHz = v; break;
    case C::WetDucking: room.duckingDb = v; break;
    case C::PresenceDuck: room.presenceDuckDb = v; break;
    case C::BinauralAmount: room.binauralAmount = v/100.f; break;
    case C::ReflectionHz: case C::ReflectionQ: case C::ReflectionRate:
        if (room.reflectionFilterCount>0) {
            const int index = std::clamp(room.reflectionSelected,0,room.reflectionFilterCount-1);
            auto& filter = room.reflectionFilters[index];
            if (id==C::ReflectionHz) filter.hz = v;
            else if (id==C::ReflectionQ) filter.q = v;
            else filter.rate = v;
        }
        break;
    case C::Quality: eq.current()->q = v; break;
    case C::Output: eq.output = v; break;
    case C::Crossfeed: effects.crossfeedChannels = v; break;
    case C::InputGain: audio.monitorInput.setGainDb(v); break;
    case C::HearingLevel:
        hearingTest.level = int(v);
        hearingTest.updateSound();
        break;
    case C::Width: case C::Depth: {
        const float w = id == C::Width ? v : room.width, d = id == C::Depth ? v : room.depth;
        const auto& base = (pressed.id==C::Dimension || pressed.id==id) ? undo.back().room : room;
        const float sx = w/base.width, sy = d/base.depth;
        room.width = w;
        room.depth = d;
        place(1,{base.listener_x*sx,base.listener_y*sy});
        for (int i=0; i<room.speakerCount; ++i) place(i+2,{base.speakers[i].x*sx,base.speakers[i].y*sy});
        break;
    }
    case C::Height:
        room.height = v;
        for (int i=0; i<room.speakerCount; ++i) {
            const auto& base = (pressed.id==C::Dimension || pressed.id==id) ? undo.back().room : room;
            const float offset = base.pitchOffset(i);
            room.speakers[i].z = std::min(v,base.speakers[i].z);
            if (room.aim.width_deg[i]) room.setPitchOffset(i,offset);
        }
        if (room.autoFace) room.faceAllSpeakers();
        if (room.autoFaceWoofers) room.faceAllWoofers();
        break;
    case C::Wet: room.mix = v/100; break;
    case C::Order: room.order = static_cast<int>(v); break;
    case C::Time: room.max_time_ms = v; break;
    case C::Temperature: room.temperature_c = v; break;
    case C::Facing:
        if (inspector==1) room.facing_deg = v;
        else if (!room.autoFace) {
            if (inspector==Room::allTab) {
                for (int i=0;i<room.mains();++i)
                    room.aim.degrees[i] = std::remainder(room.listenerBearing(i)+v,360.f);
            } else room.aim.degrees[inspector-2] = std::remainder(room.listenerBearing(inspector-2)+v,360.f);
        }
        break;
    case C::Pitch:
        if (!room.autoFace) {
            if (inspector==Room::allTab) {
                for (int i=0;i<room.mains();++i) room.setPitchOffset(i,v);
            } else room.setPitchOffset(inspector-2,v);
        }
        break;
    case C::BeamWidth:
        if (inspector==Room::allTab) {
            for (int i=0;i<room.mains();++i) room.aim.width_deg[i] = v;
        } else room.aim.width_deg[inspector-2] = v;
        break;
    case C::PosX:
        place(inspector,{v,location(inspector).y});
        if (room.mirrorPlacement && inspector>=2) room.mirrorSpeaker(inspector-2);
        break;
    case C::PosY:
        place(inspector,{location(inspector).x,v});
        if (room.mirrorPlacement && inspector>=2) room.mirrorSpeaker(inspector-2);
        break;
    case C::Elevation: {
        if (inspector==Room::allTab) {
            float offset[LYRA_MAX_SPEAKERS];
            for (int i=0;i<room.mains();++i) offset[i] = room.pitchOffset(i);
            for (int i=0;i<room.mains();++i) {
                room.speakers[i].z = v;
                if (room.aim.width_deg[i]) room.setPitchOffset(i,offset[i]);
            }
            if (room.autoFace) room.faceAllSpeakers();
            break;
        }
        const int i = inspector-2;
        const float offset = room.pitchOffset(i);
        room.speakers[i].z = v;
        if (room.aim.width_deg[i]) room.setPitchOffset(i,offset);
        if (room.autoFace) room.faceAllSpeakers();
        if (room.mirrorPlacement && inspector>=2) room.mirrorSpeaker(i);
        break;
    }
    case C::WooferElevation:
        for (int i=room.mains();i<room.speakerCount;++i) room.speakers[i].z = v;
        if (room.autoFaceWoofers) room.faceAllWoofers();
        break;
    case C::SpeakerGain:
        if (inspector==Room::allTab) {
            for (int i=0;i<room.mains();++i) room.speakers[i].gain_db = v;
        } else room.speakers[inspector-2].gain_db = v;
        break;
    case C::WooferGain:
        for (int i=room.mains();i<room.speakerCount;++i) room.speakers[i].gain_db = v;
        break;
    default: break;
    }
}

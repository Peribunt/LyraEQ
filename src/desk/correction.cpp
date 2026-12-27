// SPDX-License-Identifier: GPL-2.0-or-later
#include "studio.h"
#include "view.h"
#include "dialog.h"
#include "live_config.h"
#include "model_search.h"
#include "correction_probe.h"
#include <winrt/Windows.Foundation.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <future>
#include <thread>
#undef GetObject

using namespace view;
using namespace winrt::Windows::Data::Json;
using C = Control;

namespace {
enum Command {
    AutoEq = 1, Spinorama, BrowseHeadphones, Speakers, ResetQuery, Catalog,
    RefreshCurve, Preview, Apply, Clear, TrimDown, TrimUp, TrimReset, Retry,
    AddSub, RemoveSub, LowerCutoff, RaiseCutoff, RestoreProfile, Row = 100
};
constexpr Color green = 0x99dacc, amber = 0xf2c48c, warning = 0xffad91;

template<class T> bool ready(std::future<T>& job)
{
    return job.valid() && job.wait_for(std::chrono::seconds(0))==std::future_status::ready;
}

// A curl request can outlive the window. Workers only own values and a session
// reference, never Desk, HWND or apartment-bound objects from the UI thread.
template<class F> auto backgroundJob(F fn)
{
    std::packaged_task<decltype(fn())()> task([fn=std::move(fn)] {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        struct Apartment { ~Apartment() { winrt::uninit_apartment(); } } apartment;
        return fn();
    });
    auto result = task.get_future();
    std::thread(std::move(task)).detach();
    return result;
}

template<class F> bool attempt(std::wstring& error, F fn)
{
    try { fn(); return true; }
    catch (const winrt::hresult_error& e) { error = e.message(); }
    catch (const std::exception& e) { error = winrt::to_hstring(e.what()); }
    return false;
}

struct Entry {
    std::wstring id, name, measurement, description, normalizedName, keywords;
    std::string json;
    bool measuredByAsr = false;
};
using Entries = std::vector<Entry>;
using Index = std::unique_ptr<Entries>;

Entry entryOf(const JsonObject& obj, bool speaker)
{
    Entry entry;
    entry.id = obj.GetNamedString(L"id");
    entry.name = obj.GetNamedString(L"name");
    entry.description = obj.GetNamedString(speaker ? L"origin" : L"source");
    entry.measuredByAsr = speaker && entry.description==L"ASR";
    // Studio 0.4 splits Markdown links at the first ')' in variants such as
    // "(ANC Off)". Recover the rest of the path from the source field before
    // sending the entry back for a curve, including already cached catalogs.
    if (!speaker) {
        const auto split = entry.description.rfind(L") by ");
        if (split!=std::wstring::npos) {
            entry.id += L')';
            entry.id += winrt::Windows::Foundation::Uri::UnescapeComponent(entry.description.substr(0,split));
            entry.description.erase(0,split+5);
            obj.SetNamedValue(L"id",JsonValue::CreateStringValue(entry.id));
            obj.SetNamedValue(L"source",JsonValue::CreateStringValue(entry.description));
            obj.SetNamedValue(L"displayName",JsonValue::CreateStringValue(entry.name+L" — "+entry.description));
        }
    }
    for (const auto key : {L"measurement", L"speakerType"}) {
        auto part = obj.GetNamedString(key,L"");
        if (!part.empty()) entry.description += L"  ·  " + std::wstring(part);
        if (speaker && std::wstring_view(key)==L"measurement") entry.measurement = part;
    }
    std::wstring words = entry.description;
    if (speaker) for (const auto key : {L"brand", L"model", L"shape"}) {
        words += L' ';
        words += obj.GetNamedString(key);
    }
    entry.normalizedName = model_search::normalize(entry.name);
    entry.keywords = model_search::normalize(words);
    entry.json = winrt::to_string(obj.Stringify());
    return entry;
}

Index catalogOf(const JsonArray& entries, bool speaker)
{
    auto result = std::make_unique<Entries>();
    result->reserve(entries.Size());
    for (const auto& item : entries) result->push_back(entryOf(item.GetObject(),speaker));
    return result;
}

IJsonValue cached(const fs::path& path)
{
    std::ifstream in(path,std::ios::binary);
    if (!in) return nullptr;
    std::string text{std::istreambuf_iterator<char>(in),{}};
    return JsonValue::Parse(winrt::to_hstring(text));
}

std::wstring curveFile(const std::wstring& id)
{
    uint64_t hash = 0xcbf29ce484222325ULL;
    for (unsigned char c : winrt::to_string(id)) hash = (hash^c)*0x100000001b3ULL;
    wchar_t name[32];
    swprintf_s(name,L"%016llx.json",hash);
    return name;
}

Index downloadCatalog(LyraStudio* session, bool speaker)
{
    const auto method = speaker ? "speakers.catalog" : "headphones.catalog";
    return catalogOf(studio::call(session,method,R"({"refresh":true})").GetArray(),speaker);
}

struct Browser {
    Index index;
    ui::TextEditor query{128};
    std::wstring device;
    struct Match { int score; size_t index; };
    std::vector<Match> matches;
    int first = 0, cursor = 0, suggested = 0;
    std::future<Index> updating;
    std::future<correction_probe::Availability> checking;
    correction_probe::Availability available;
    bool readingCache = true;

    void start(bool speaker)
    {
        const auto data = live::dataFolder();
        checking = backgroundJob([data,speaker] { return correction_probe::check(data,speaker); });
        updating = backgroundJob([data,speaker] {
            const auto folder = data/(speaker ? L"speaker-curves" : L"headphone-curves");
            const auto json = cached(folder/L"catalog.json");
            return json ? catalogOf(json.GetArray(),speaker) : Index{};
        });
    }

    void publish(bool speaker, const std::wstring& selected)
    {
        if (!index) return;
        std::erase_if(*index,[&](const Entry& e) {
            const bool online = speaker ? available.speaker(e.name,e.measurement,e.measuredByAsr) : available.headphone(e.id);
            return !online && e.id!=selected && !available.cached.contains(curveFile(e.id));
        });
        filter();
    }

    bool tick(bool speaker, const std::wstring& selected)
    {
        if (!ready(checking) && !ready(updating)) return false;
        // Failed requests are not evidence of dead measurements. Keep the
        // current list usable; explicit Refresh still reports download errors.
        const auto id = cursor<count() ? at(cursor).id : std::wstring{};
        const int row = cursor-first;
        std::wstring error;
        if (ready(checking)) attempt(error,[&] { available = checking.get(); });
        if (ready(updating)) {
            attempt(error,[&] { if (auto next = updating.get()) index = std::move(next); });
            if (readingCache) {
                readingCache = false;
                updating = backgroundJob([data=live::dataFolder(),speaker] {
                    return downloadCatalog(studio::open(data).get(),speaker);
                });
            }
        }
        publish(speaker,selected);
        if (!id.empty()) for (int i=0; i<count(); ++i) {
            if (at(i).id!=id) continue;
            cursor = i;
            first = std::max(0,i-row);
            break;
        }
        return true;
    }
    bool ranked() const { return !query.empty() || !device.empty(); }
    int count() const { return !index ? 0 : int(ranked() ? matches.size() : index->size()); }
    const Entry& at(int i) const { return (*index)[ranked() ? matches[i].index : size_t(i)]; }

    void filter()
    {
        first = cursor = suggested = 0;
        matches.clear();
        if (!index || !ranked()) return;
        const bool automatic = query.empty();
        const model_search::Query search(automatic ? device : query.text());
        for (size_t i=0; i<index->size(); ++i) {
            const auto& e = (*index)[i];
            const int score = search.score(e.normalizedName,automatic ? std::wstring_view{} : e.keywords);
            if (automatic && score>0) ++suggested;
            if (score>=0 || automatic) matches.push_back({score,i});
        }
        std::sort(matches.begin(),matches.end(),[](const Match& a,const Match& b) {
            return a.score!=b.score ? a.score>b.score : a.index<b.index;
        });
    }
};

struct HeadphoneProfile {
    std::wstring id, target, name, source, signature, details;
    bool sameModel(const HeadphoneProfile& other) const { return id==other.id && target==other.target; }
    std::string json;
    bool speaker = false;
    double trim = 0;
};

HeadphoneProfile profileOf(const JsonObject& obj)
{
    HeadphoneProfile p;
    p.id = obj.GetNamedString(L"id");
    p.name = obj.GetNamedString(L"name");
    p.source = obj.GetNamedString(L"source",L"");
    p.target = obj.GetNamedString(L"targetId",L"");
    p.signature = obj.GetNamedString(L"roomSignature",L"");
    p.speaker = obj.GetNamedString(L"kind",L"autoeq")==L"speaker";
    p.details = std::to_wstring(obj.GetNamedArray(L"bands").Size()) + L" filters  ·  " +
                number(L"%.1f dB preamp",obj.GetNamedNumber(L"preampDb"));
    if (auto wf = obj.GetNamedObject(L"woofer",nullptr)) {
        p.trim = wf.GetNamedNumber(L"gainDb");
        p.details += number(L"  ·  WF %.0f Hz",wf.GetNamedNumber(L"crossoverHz")) + number(L" / %+.1f dB",p.trim);
    }
    p.json = winrt::to_string(obj.Stringify());
    return p;
}

struct Sample { float x, hz, db[3]; };
struct Curve {
    Entry entry;
    HeadphoneProfile profile;
    std::vector<Sample> samples;
    float bottom = -12, top = 12;
};

enum class Kind { Headphone, Speaker, Match };
Curve curveOf(const JsonObject& obj, Kind kind)
{
    Curve result;
    const bool speaker = kind==Kind::Speaker, match = kind==Kind::Match;
    if (!match) result.entry = entryOf(obj.GetNamedObject(L"entry"),speaker);
    if (!speaker) result.profile = profileOf(obj.GetNamedObject(L"correction"));
    const auto f = obj.GetNamedArray(L"frequencies");
    const auto source = obj.GetNamedArray(speaker ? L"onAxisDb" : match ? L"headphoneDb" : L"smoothedDb");
    const auto target = speaker ? JsonArray{nullptr} : obj.GetNamedArray(L"targetDb");
    const auto eq = speaker ? JsonArray{nullptr} : obj.GetNamedArray(match ? L"correctionDb" : L"equalizationDb");
    const auto count = f.Size();
    if (source.Size()!=count || (!speaker && (target.Size()!=count || eq.Size()!=count)))
        throw std::runtime_error("Frequency response arrays do not match. Refresh the measurement.");
    result.samples.reserve(count);
    float low = speaker ? 1000.f : -6.f, high = speaker ? -1000.f : 6.f;
    for (uint32_t i=0; i<count; ++i) {
        const float hz = float(f.GetNumberAt(i));
        if (hz<20 || hz>20000) continue;
        Sample p{normalized(hz,20,20000),hz,{float(source.GetNumberAt(i))}};
        if (!speaker) {
            p.db[1] = float(target.GetNumberAt(i));
            p.db[2] = float(eq.GetNumberAt(i));
        }
        for (int j=0; j<(speaker ? 1 : 3); ++j) {
            low = std::min(low,p.db[j]);
            high = std::max(high,p.db[j]);
        }
        result.samples.push_back(p);
    }
    if (result.samples.size()<2) throw std::runtime_error("No usable response in 20 Hz to 20 kHz.");
    result.bottom = std::floor((low-1)/4)*4;
    result.top = result.bottom + 4*std::ceil((high+1-result.bottom)/4);
    return result;
}

struct RoomKey {
    std::string json;
    double trim = 0;
    bool operator==(const RoomKey&) const = default;
};

struct Result {
    std::shared_ptr<LyraStudio> session;
    HeadphoneProfile active;
    std::vector<HeadphoneProfile> saved;
    Index catalogs[2];
    Curve curves[2], match;
    RoomKey room;
    std::wstring error;
};

void loadMeasurements(Result& result,const fs::path& data,const std::wstring& headphone,const std::wstring& target)
{
    for (int i=0; i<2; ++i) {
        const auto& id = i ? target : headphone;
        if (id.empty()) continue;
        const auto folder = data/(i ? L"speaker-curves" : L"headphone-curves");
        if (!attempt(result.error,[&] {
            if (auto json = cached(folder/L"curves"/curveFile(id))) {
                auto curve = curveOf(json.GetObject(),i ? Kind::Speaker : Kind::Headphone);
                if (curve.entry.id==id) result.curves[i] = std::move(curve);
            }
        })) result.error = L"Invalid cached measurement. Select the model again and refresh its curve.";
    }
}

Result loadCache()
{
    Result result;
    const auto data = live::dataFolder();
    result.session = studio::open(data);
    const auto active = studio::call(result.session.get(),"headphones.get");
    if (active && active.ValueType()==JsonValueType::Object) result.active = profileOf(active.GetObject());
    if (!result.active.id.empty()) result.saved.push_back(result.active);
    if (auto library=cached(data/Correction::libraryFile)) {
        for (auto item : library.GetObject().GetNamedArray(L"profiles")) {
            auto profile=profileOf(item.GetObject());
            if (!profile.sameModel(result.active)) result.saved.push_back(std::move(profile));
        }
    } else if (auto last=cached(data/L"desk-last-correction.json")) {
        auto profile=profileOf(last.GetObject());
        if (!profile.sameModel(result.active)) result.saved.push_back(std::move(profile));
    }
    if (!result.saved.empty()) loadMeasurements(result,data,result.saved.front().id,result.saved.front().target);
    return result;
}

void chart(Canvas& canvas, Rect bounds, const Curve& curve, Kind kind, bool single,
           Point mouse, std::vector<Point>& points)
{
    const auto& data = curve.samples;
    Rect graph{bounds.left+34,bounds.top+26,bounds.right-16,bounds.bottom-23};
    const float w = graph.right-graph.left, h = graph.bottom-graph.top;
    if (w<=0 || h<=0) return;
    const float range = curve.top-curve.bottom;
    auto y = [&](float level) { return graph.top+h*(curve.top-level)/range; };
    for (int i=0; i<=4; ++i) {
        float db = curve.top-range*i/4, line = y(db);
        canvas.line({graph.left,line},{graph.right,line},border);
        canvas.text(number(L"%.0f",db),box(bounds.left,line-10,27,20),11,muted,400,2);
    }
    if (curve.bottom<=0 && curve.top>=0)
        canvas.line({graph.left,y(0)},{graph.right,y(0)},faint);
    for (float hz : {20.f,50.f,100.f,200.f,500.f,1000.f,2000.f,5000.f,10000.f,20000.f}) {
        float x = graph.left+w*normalized(hz,20,20000);
        canvas.line({x,graph.top},{x,graph.bottom},border);
        canvas.text(hz>=1000 ? number(L"%.0fk",hz/1000) : number(L"%.0f",hz),
                    box(x-15,graph.bottom+3,30,18),11,muted,400,1);
    }
    const Color colors[] = {white,green,amber};
    const wchar_t* labels[] = {kind==Kind::Speaker ? L"On axis" : L"Headphone FR",
                               kind==Kind::Match ? L"Pair + room" : L"AutoEq target",L"Correction"};
    const Sample* cursor = nullptr;
    if (mouse.x>=graph.left && mouse.x<=graph.right && mouse.y>=graph.top && mouse.y<=graph.bottom) {
        const float x = (mouse.x-graph.left)/w;
        auto it = std::lower_bound(data.begin(),data.end(),x,[](const Sample& p,float v) { return p.x<v; });
        if (it==data.end() || (it!=data.begin() && x-(it-1)->x<it->x-x)) --it;
        cursor = &*it;
        const float at = graph.left+it->x*w;
        canvas.line({at,graph.top},{at,graph.bottom},muted);
    }
    canvas.text(cursor ? number(L"%.0f Hz",cursor->hz) : L"dB",box(bounds.left,bounds.top,65,19),11,soft,500);
    points.reserve(data.size());
    for (int j=0; j<(single ? 1 : 3); ++j) {
        const float part = (w-33)/3, x = graph.left+33+j*part;
        canvas.line({x,bounds.top+10},{x+15,bounds.top+10},colors[j],2);
        canvas.text(cursor ? number(L"%+.1f dB",cursor->db[j]) : labels[j],
                    box(x+21,bounds.top,part-21,19),12,colors[j],500);
        points.clear();
        for (const auto& p : data) points.push_back({graph.left+p.x*w,y(p.db[j])});
        canvas.path(points,colors[j],1.65f);
        if (cursor) canvas.circle({graph.left+cursor->x*w,y(cursor->db[j])},3,colors[j]);
    }
}
}

struct CorrectionState {
    Browser lists[2];
    Curve curves[2], match;
    HeadphoneProfile active;
    std::vector<HeadphoneProfile> saved;
    std::shared_ptr<LyraStudio> session;
    std::future<Result> work;
    int operation = Retry, rows = 1;
    bool speaker = false, browsingSpeaker = false, loadingSpeaker = false;
    bool opened = false, focused = false, enterPending = false, menuFromPanel = false;
    std::wstring error, status, signature, outputName;
    Rect field{}, results{};
    RoomKey roomKey, matchKey;
    double trim = 0;
    ULONGLONG previewAt = 0;
    std::vector<Point> points;

    bool busy() const { return work.valid(); }
    bool pairReady() const { return !curves[0].samples.empty() && !curves[1].samples.empty(); }
    bool stale() const { return !matchKey.json.empty() && roomKey!=matchKey; }
    const Curve& preview() const { return speaker ? match : curves[0]; }

    void open()
    {
        opened = true;
        operation = Retry;
        status = L"Reading cached measurements…";
        work = backgroundJob(loadCache);
    }
    void download(bool forSpeaker, std::string entry, bool refresh)
    {
        loadingSpeaker = forSpeaker;
        operation = entry.empty() ? Catalog : RefreshCurve;
        status = operation==Catalog ? L"Downloading catalog…" : L"Loading frequency response…";
        work = backgroundJob([s=session,forSpeaker,entry=std::move(entry),refresh] {
            Result result;
            if (entry.empty()) {
                result.catalogs[forSpeaker] = downloadCatalog(s.get(),forSpeaker);
            } else {
                const auto method = forSpeaker ? "speakers.curve" : "headphones.curve";
                auto payload = refresh ? R"({"refresh":true,"entry":)"+entry+"}" : entry;
                const auto curve = studio::call(s.get(),method,payload).GetObject();
                result.curves[forSpeaker] = curveOf(curve,forSpeaker ? Kind::Speaker : Kind::Headphone);
            }
            return result;
        });
    }
    void setRoom(const Room& r)
    {
        roomKey = {studio::roomJson(r),r.wooferCount ? trim : 0.};
    }
    void makePreview(const Room& r, bool applyAfter)
    {
        previewAt = 0;
        operation = applyAfter ? Apply : Preview;
        status = L"Matching the measured pair to the current room…";
        std::string options = std::string(R"(,"addWoofer":)")+(r.wooferCount ? "true" : "false")+
            R"(,"crossoverHz":)"+std::to_string(r.wooferLowpassHz)+R"(,"wooferGainDb":)"+std::to_string(trim);
        auto payload = R"({"headphone":)"+curves[0].entry.json+R"(,"speaker":)"+curves[1].entry.json+options+"}";
        setRoom(r);
        work = backgroundJob([s=session,payload=std::move(payload),key=roomKey] {
            Result result;
            studio::call(s.get(),"room.set",key.json);
            result.match = curveOf(studio::call(s.get(),"speakers.match",payload).GetObject(),Kind::Match);
            result.room = key;
            return result;
        });
    }

    void storeLibrary(const HeadphoneProfile* recent, int remove = -1)
    {
        // Most recent first. Store the filters, not just a catalog reference:
        // switching must work even if the measurement cache is gone.
        std::string library;
        auto add = [&](const HeadphoneProfile& p) {
            if (library.empty()) {
                auto name = JsonValue::CreateStringValue(p.name).Stringify();
                library = "{\"name\":"+winrt::to_string(name)+",\"profiles\":[";
            } else library += ',';
            library += p.json;
        };
        if (recent) add(*recent);
        for (int i=0;i<int(saved.size());++i) {
            if (recent && recent->sameModel(saved[i])) remove=i;
            if (i!=remove) add(saved[i]);
        }
        if (library.empty()) library = "{\"profiles\":[";
        library += "]}";
        live::writeAtomic(live::dataFolder()/Correction::libraryFile,library);
        if (remove>=0) saved.erase(saved.begin()+remove);
        if (recent) saved.insert(saved.begin(),*recent);
    }

    void save(const HeadphoneProfile* profile)
    {
        const bool clear = !profile;
        HeadphoneProfile next;
        if (!clear) {
            next = profileOf(studio::call(session.get(),"headphones.apply",profile->json).GetObject());
            storeLibrary(&next);
        } else {
            storeLibrary(nullptr);
            studio::call(session.get(),"headphones.clear");
        }
        // Studio flush would also overwrite the live circuit and unrelated state.
        live::writeAtomic(live::dataFolder()/L"headphone-correction.json",clear ? "null" : next.json);
        active = std::move(next);
        status = clear ? L"Headphone correction cleared." : L"Correction saved and applied after the EQ and room mix.";
    }

    void restorePreview()
    {
        previewAt = 0;
        signature.clear();
        matchKey = {};
        match = {};
        curves[0] = {};
        curves[1] = {};
        speaker = browsingSpeaker = false;
        for (auto& list : lists) {
            list.query.clear();
            list.filter();
        }
        if (saved.empty()) return;
        operation = RestoreProfile;
        work = backgroundJob([id=saved.front().id,target=saved.front().target] {
            Result result;
            loadMeasurements(result,live::dataFolder(),id,target);
            return result;
        });
    }
};

Correction::Correction() = default;
Correction::~Correction() = default;

void Correction::start()
{
    state = std::make_unique<CorrectionState>();
    state->lists[0].start(false);
    state->lists[1].start(true);
}

void Desk::correctionTick()
{
    if (!correction.state) return;
    auto& s = *correction.state;
    if (!advanced || page!=0) s.roomKey.json.clear();
    bool updated = false;
    for (int i=0; i<2; ++i)
        if (s.lists[i].tick(i!=0,s.curves[i].entry.id) && i==int(s.browsingSpeaker)) updated = true;
    if (!updated && !ready(s.work) &&
        !(s.previewAt && !s.busy() && GetTickCount64()>=s.previewAt)) return;
    if (!attempt(s.error,[&] {
        if (ready(s.work)) {
            s.status.clear();
            auto result = s.work.get();
            if (s.operation==Retry) {
                s.session = std::move(result.session);
                s.active = std::move(result.active);
                s.saved = std::move(result.saved);
            }
            if (s.operation==Retry || s.operation==RestoreProfile) {
                s.speaker = !s.saved.empty() && s.saved.front().speaker;
                s.trim = s.saved.empty() ? 0 : s.saved.front().trim;
                for (int i=0;i<2;++i) s.curves[i] = std::move(result.curves[i]);
                s.browsingSpeaker = s.speaker && !s.curves[0].samples.empty();
                s.error = std::move(result.error);
                if (!s.error.empty()) notify(s.error);
            } else if (s.operation==Catalog) {
                auto& list = s.lists[s.loadingSpeaker];
                list.index = std::move(result.catalogs[s.loadingSpeaker]);
                list.publish(s.loadingSpeaker,s.curves[s.loadingSpeaker].entry.id);
                s.status = L"Catalog saved locally.";
            } else if (s.operation==RefreshCurve) {
                s.curves[s.loadingSpeaker] = std::move(result.curves[s.loadingSpeaker]);
                s.match = {};
                if (s.speaker && !s.pairReady()) s.browsingSpeaker = !s.loadingSpeaker;
            } else {
                s.match = std::move(result.match);
                s.matchKey = std::move(result.room);
                s.signature = s.match.profile.signature;
                s.setRoom(room);
                if (s.operation==Apply && !s.stale()) {
                    s.save(&s.preview().profile);
                    correctionChanged();
                }
            }
            if ((s.operation==Retry || s.operation==RestoreProfile || s.operation==RefreshCurve) && s.speaker && s.pairReady())
                s.makePreview(room,false);
        }
        if (!s.busy() && s.previewAt && GetTickCount64()>=s.previewAt) {
            s.previewAt = 0;
            if (s.speaker && s.pairReady()) s.makePreview(room,false);
        }
    })) { s.enterPending = false; notify(s.error); }
    if (advanced && page==0 && s.enterPending && !s.busy()) {
        const auto& list = s.lists[s.browsingSpeaker];
        if (list.count()) correctionAction(Row+list.cursor-list.first);
        else if (!list.updating.valid()) s.enterPending = false;
    }
    refresh();
}

void Desk::correctionChanged()
{
    const auto& s = *correction.state;
    headphoneId = s.active.id;
    headphoneName = s.saved.empty() ? L"" : s.saved.front().name;
    if (hearingTest.referenceReady || hearingTest.playback.busy()) {
        hearingTest.reset();
        notify(L"Headphone EQ changed. Restart the hearing test with the new reference.");
    } else if (personalCorrection()) {
        notify(L"Personal EQ follows headphone EQ. Retest for the new curve.");
    }
    updateHeadset();
    audio.reloadCorrection();
    apply();
}

void Desk::correctionAction(int index)
{
    if (!correction.state) return;
    auto& s = *correction.state;
    auto& list = s.lists[s.browsingSpeaker];
    if (!attempt(s.error,[&] {
        s.enterPending = false;
        list.query.clearSelection();
        if (index==ResetQuery) {
            list.query.clear();
            list.filter(); s.focused = true; return;
        }
        if (index==BrowseHeadphones || index==Speakers) {
            s.browsingSpeaker = index==Speakers;
            return;
        }
        if (s.busy()) return;
        s.error.clear();
        s.status.clear();
        if (index==Retry) { s.open(); return; }
        if (!s.session) return;
        if (index==AutoEq || index==Spinorama) {
            s.speaker = index==Spinorama;
            s.browsingSpeaker = s.speaker && !s.curves[0].samples.empty();
            if (s.speaker && s.pairReady() && s.match.samples.empty()) s.makePreview(room,false);
        } else if (index==Catalog && !list.updating.valid()) s.download(s.browsingSpeaker,{},true);
        else if (index>=Row) {
            const int i = list.first+index-Row;
            if (i<list.count()) {
                list.cursor = i;
                s.download(s.browsingSpeaker,list.at(i).json,false);
            }
        } else if (index==RefreshCurve) {
            const auto& entry = s.curves[s.browsingSpeaker].entry;
            if (!entry.json.empty()) s.download(s.browsingSpeaker,entry.json,true);
        } else if (index>=AddSub && index<=RaiseCutoff) {
            remember();
            if (index==AddSub) room.addSpeaker(true);
            else if (index==RemoveSub) room.removeSpeaker(room.speakerCount-1);
            else setValue(Control::Lowpass,room.wooferLowpassHz+(index==LowerCutoff?-5:5));
            if (inspector!=Room::soundTab && inspector!=Room::adjustTab)
                inspector=std::min(inspector,room.speakerCount+1);
            commit(true);
            s.setRoom(room);
            s.previewAt = GetTickCount64()+350;
        } else if (index==TrimDown || index==TrimUp || index==TrimReset) {
            const double step = GetKeyState(VK_SHIFT)<0 ? 1. : .1;
            s.trim = index==TrimReset ? 0. : std::clamp(std::round((s.trim+(index==TrimUp ? step : -step))*10)/10,-12.,6.);
            s.setRoom(room);
            s.previewAt = GetTickCount64()+350;
        } else if (index==Preview && s.pairReady()) s.makePreview(room,false);
        else if (index==Clear || index==Apply) {
            if (index==Apply) {
                if (s.preview().profile.json.empty()) return;
                if (s.speaker) {
                    s.setRoom(room);
                    if (s.stale()) { s.makePreview(room,true); return; }
                }
            }
            s.save(index==Clear ? nullptr : &s.preview().profile);
            correctionChanged();
        }
    })) notify(s.error);
    refresh();
}

void Desk::savedPhoneAction(Hit hit)
{
    if (hit.id==C::SavedPhones) {
        if (!correction.state->opened) correctionAction(Retry);
        correction.state->menuFromPanel = hit.index!=0;
        menu = C::SavedPhones;
        scroll = 0;
        return;
    }
    auto& s = *correction.state;
    if (s.busy() || !s.session || size_t(hit.index)>=s.saved.size()) return;
    const auto& profile = s.saved[hit.index];
    if (profile.sameModel(s.active)) return;
    s.error.clear();
    if (!attempt(s.error,[&] {
        if (hit.id==C::DeletePhone) {
            const auto question=profile.name+L"  ·  "+profile.source;
            if (lyraDialog(window,L"Delete saved correction?",question.c_str(),L"Delete correction",DialogTone::Warning)) {
                const bool previewing=profile.id==s.curves[0].entry.id && profile.target==(s.speaker ? s.curves[1].entry.id : L"");
                s.storeLibrary(nullptr,hit.index);
                headphoneName = s.saved.empty() ? L"" : s.saved.front().name;
                if (previewing) s.restorePreview();
                s.status = L"Saved correction deleted.";
            }
            menu = C::SavedPhones;
        } else {
            s.save(&profile);
            correctionChanged();
            s.restorePreview();
        }
    })) notify(s.error);
}

void Desk::savedPhonesMenu()
{
    const auto& s = *correction.state;
    const int count = int(s.saved.size());
    const int rows = std::min(std::max(1,count),int((height-(s.menuFromPanel ? 356 : 230))/54));
    scroll = std::clamp(scroll,0,std::max(0,count-rows));
    const float w=536, h=rows*54+104;
    const float x=s.menuFromPanel ? width-w-124 : (width-w)/2;
    const float y=s.menuFromPanel ? 169 : height-85-h;
    canvas.fill(box(x,y,w,h),panel,10);
    canvas.outline(box(x,y,w,h),border,10);
    canvas.text(L"Saved headphones",box(x+20,y+9,w-175,32),18,white,600);
    action(box(x+w-151,y+10,131,32),C::CorrectionLink,0,L"Find headphones");
    const auto none=box(x+10,y+49,w-20,38);
    if (s.busy() || !s.session) canvas.text(s.busy() ? s.status : s.error,box(x+20,y+49,w-40,38),13,muted);
    else {
        const bool off=s.active.id.empty();
        if (!off && zone(none,C::CorrectionAction,Clear)) canvas.fill(none,raised,6);
        canvas.text(L"None",box(x+20,y+49,w-136,38),14,off ? accent : white,550);
        canvas.text(off ? L"Off" : L"Turn off correction",box(x+w-176,y+49,158,38),13,off ? accent : muted,500,2);
    }
    canvas.line({x+20,y+89},{x+w-20,y+89},border);
    if (!count) canvas.text(s.busy() ? L"Loading…" : L"Apply a correction to save it here.",box(x,y+90,w,54),14,soft,500,1);
    for (int i=scroll;i<std::min(count,scroll+rows);++i) {
        const auto& p=s.saved[i];
        const bool active=p.sameModel(s.active);
        const float top=y+91+(i-scroll)*54;
        const auto r=box(x+10,top,w-100,51);
        if (!active && !s.busy() && zone(r,C::UsePhone,i)) canvas.fill(r,raised,6);
        canvas.text(p.name,box(x+20,top+3,w-119,23),14,active ? accent : white,550);
        canvas.text(p.source+L"  ·  "+p.details,box(x+20,top+25,w-119,20),12,muted);
        const auto end=box(x+w-85,top+7,69,36);
        if (active) canvas.text(bypass ? L"Bypassed" : L"Applied",end,13,accent,550,1);
        else action(end,C::DeletePhone,i,L"Delete",!s.busy());
    }
    if (count>rows) canvas.fill(box(x+w-7,y+91+54.f*rows*scroll/count,3,54.f*rows*rows/count),muted,2);
}

void Desk::focusSearch(bool focus)
{
    if (!correction.state) return;
    auto& s = *correction.state;
    s.focused = focus;
    s.enterPending = false;
    auto& query = s.lists[s.browsingSpeaker].query;
    if (focus) query.hit(canvas,14,mouse.x-s.field.left-34,GetKeyState(VK_SHIFT)<0);
    else query.clearSelection();
    refresh();
}

void Desk::scrollCorrection(int rows)
{
    if (!correction.state) return;
    auto& s = *correction.state;
    if (mouse.x<s.results.left || mouse.x>s.results.right || mouse.y<s.field.top || mouse.y>s.results.bottom) return;
    auto& list = s.lists[s.browsingSpeaker];
    list.first = std::clamp(list.first+rows,0,std::max(0,list.count()-s.rows));
    list.cursor = list.first;
    hover = {};
    refresh();
}

bool Desk::correctionKey(WPARAM key)
{
    if (!correction.state) return false;
    auto& s = *correction.state;
    auto& list = s.lists[s.browsingSpeaker];
    const bool ctrl = GetKeyState(VK_CONTROL)<0;
    if (ctrl && (key=='F' || key=='A' || key=='V' || key=='C' || key=='X')) {
        s.focused = true;
        s.enterPending = false;
    }
    if (!s.focused) return false;
    if (ctrl && key=='F') list.query.selectAll();
    else if (key==VK_ESCAPE) {
        if (list.query.empty()) focusSearch(false);
        else correctionAction(ResetQuery);
    } else if (key==VK_UP || key==VK_DOWN || key==VK_PRIOR || key==VK_NEXT) {
        const int delta = key==VK_UP ? -1 : key==VK_DOWN ? 1 : key==VK_PRIOR ? -s.rows : s.rows;
        list.cursor = std::clamp(list.cursor+delta,0,std::max(0,list.count()-1));
        list.first = std::clamp(list.first,std::max(0,list.cursor-s.rows+1),list.cursor);
    } else {
        const auto result = list.query.key(window,key,ctrl);
        if (result==ui::EditResult::Ignored) return ctrl;
        if (key==VK_BACK || (key==VK_DELETE && list.query.empty())) s.enterPending = false;
        if (result==ui::EditResult::Changed) list.filter();
        if (result==ui::EditResult::ClipboardUnavailable && key!='V') notify(L"Clipboard unavailable.");
        if (result==ui::EditResult::CopyFailed) notify(L"Could not copy to the clipboard.");
    }
    refresh();
    return true;
}

void Desk::correctionChar(wchar_t ch)
{
    if (!correction.state || (ch<32 && ch!=L'\r')) return;
    auto& s = *correction.state;
    auto& list = s.lists[s.browsingSpeaker];
    if (!s.focused && ch==L'\r') return;
    s.focused = true;
    s.enterPending = false;
    if (ch==L'\r') {
        if (!s.busy() && list.count()) correctionAction(Row+list.cursor-list.first);
        else if (list.updating.valid() || (s.busy() && (s.operation==Retry || s.operation==Catalog))) s.enterPending = true;
        return;
    }
    if (list.query.character(ch)) list.filter();
    refresh();
}

void Desk::correctionPanel()
{
    auto& s = *correction.state;
    if (!s.opened) correctionAction(Retry);
    const auto* output = audio.current();
    if (std::wstring_view(s.outputName)!=(output ? std::wstring_view(output->name) : std::wstring_view{})) {
        s.outputName = output ? output->name : L"";
        auto& phones = s.lists[0];
        phones.device = model_search::deviceQuery(s.outputName);
        if (phones.query.empty()) phones.filter();
    }
    if ((s.speaker || s.active.speaker) && s.roomKey.json.empty())
        attempt(s.error,[&] { s.setRoom(room); });
    const float bottom = height-120, right = width-28, leftWidth = std::clamp(width*.34f,326.f,426.f);
    const float x = 28+leftWidth+28, w = right-x;
    const bool idle = !s.busy() && bool(s.session);
    auto button = [&](Rect r,int command,std::wstring_view label,bool enabled=true,bool selected=false) {
        return action(r,C::CorrectionAction,command,label,enabled,selected);
    };
    check(box(28,124,110,38),{C::CorrectionAction,AutoEq},L"AutoEq",!s.speaker,true,idle);
    check(box(146,124,182,38),{C::CorrectionAction,Spinorama},L"Spinorama + room",s.speaker,true,idle);
    if (s.session) action(box(right-(s.active.json.empty()?128:224),127,128,32),C::SavedPhones,1,
                          L"Saved  ·  "+std::to_wstring(s.saved.size()),idle);
    if (!s.active.json.empty()) {
        const bool stale = s.active.speaker && !s.signature.empty() && (s.stale() || s.signature!=s.active.signature);
        const auto label = stale ? L"Room changed  ·  " : s.active.speaker && s.signature.empty() ? L"Room unchecked  ·  " : L"";
        canvas.text(std::wstring(bypass ? L"Bypassed  ·  " : L"Applied  ·  ")+s.active.name,
                    box(348,127,right-586,19),14,white,600);
        canvas.text(label+s.active.details,box(348,146,right-586,18),12,stale ? warning : muted);
        button(box(right-88,129,88,32),Clear,L"Clear",idle);
    } else if (!s.session) {
        canvas.text(s.busy() ? s.status : s.error,box(348,128,right-452,34),13,soft);
        if (!s.busy()) button(box(right-88,129,88,32),Retry,L"Retry");
    } else canvas.text(personalCorrection() ? L"Personal EQ only  ·  Choose a headphone model." :
                       L"Correction off  ·  Preview before applying.",box(348,128,right-586,34),13,muted);

    canvas.line({28,172},{right,172},border);
    canvas.line({x-21,184},{x-21,bottom-12},border);
    const float bw = leftWidth-14;
    constexpr float left = 28;
    auto& list = s.lists[s.browsingSpeaker];
    if (s.speaker) {
        tab(box(left,179,bw/2,32),{C::CorrectionAction,BrowseHeadphones},L"Headphones",!s.browsingSpeaker,211,measurementTabs);
        tab(box(left+bw/2,179,bw/2,32),{C::CorrectionAction,Speakers},L"Speakers",s.browsingSpeaker,211,measurementTabs);
    } else {
        const auto device = box(left,181,bw,33);
        if (zone(device,C::Outputs)) canvas.fill(device,raised,5);
        canvas.text(L"Output",box(left+6,181,54,33),12,muted);
        canvas.text(output ? output->name : L"No active output",box(left+62,181,bw-88,33),13,soft,550);
        icon(C::ShapeMenu,{device.right-14,198},muted);
    }
    s.field = box(left,222,bw,38);
    const bool hot = zone(s.field,C::SearchField);
    canvas.line({left,s.field.bottom},{s.field.right,s.field.bottom},s.focused ? accent : hot ? muted : border,1.5f);
    ui::draw::icon(canvas,ui::Icon::Search,{left+14,241},muted);
    const bool empty = list.query.empty();
    const auto text = box(left+34,222,bw-69,38);
    canvas.clip(text);
    const auto layout = list.query.layout(canvas,14,text.right-text.left,s.focused);
    const float start = text.left-layout.offset;
    if (list.query.hasSelection())
        canvas.fill(box(start+layout.selectionLeft,229,layout.selectionRight-layout.selectionLeft,24),faint,3);
    if (empty) canvas.text(L"Search model or source",text,14,muted);
    else canvas.text(list.query.text(),box(start,222,4096,38),14,white);
    if (s.focused && !list.query.hasSelection()) canvas.fill(box(start+layout.caret,232,1.5f,18),accent);
    canvas.unclip();
    if (!empty) {
        const auto clear=box(s.field.right-33,225,30,32);
        canvas.text(L"×",clear,18,zone(clear,C::CorrectionAction,ResetQuery) ? white : muted,500,1);
    }
    const bool loaded = list.index && !list.index->empty();
    const int count = list.count();
    const bool fetching = (!loaded && list.updating.valid()) || (s.busy() && (s.operation==Retry || s.operation==Catalog));
    const std::wstring source = s.browsingSpeaker ? L"Spinorama" : L"AutoEq";
    const auto caption = fetching ? L"Loading "+source+L"…" : list.suggested ?
        std::to_wstring(list.suggested)+L" output matches first" :
        !loaded ? source+L" unavailable" : std::to_wstring(count)+(empty ? L" measurements" : count==1 ? L" result" : L" results");
    canvas.text(caption,box(left+3,264,bw-86,30),12,list.suggested ? accent : muted,500);
    const auto reload=box(s.field.right-78,264,76,30);
    if (list.updating.valid()) canvas.text(L"Updating…",reload,12,muted,500,2);
    else if (idle) canvas.text(loaded ? L"Refresh" : L"Retry",reload,13,zone(reload,C::CorrectionAction,Catalog) ? white : soft,550,2);
    s.results = {left,298,s.field.right,bottom-10};
    s.rows = std::max(1,int((s.results.bottom-s.results.top)/43));
    list.first = std::clamp(list.first,0,std::max(0,count-s.rows));
    list.cursor = std::clamp(list.cursor,list.first,list.first+s.rows-1);
    if (!count) {
        canvas.text(fetching ? L"Getting measurements…" : !loaded ? L"Check your connection and retry." :
                    L"No matches. Try a shorter model name.",s.results,13,muted,400,1);
    }
    const auto& selection = s.curves[s.browsingSpeaker].entry;
    for (int row=0; row<s.rows && list.first+row<count; ++row) {
        const int index = list.first+row;
        const auto& item = list.at(index);
        const float at = s.results.top+43.f*row;
        const auto r = box(left,at,bw-6,41);
        const bool selected = selection.id==item.id;
        const bool over = idle && zone(r,C::CorrectionAction,Row+row);
        if (over || selected || (s.focused && index==list.cursor)) canvas.fill(r,raised,6,selected ? 1.f : .7f);
        if (selected) canvas.fill(box(left,at+7,3,27),accent,1);
        canvas.text(item.name,box(left+10,at+1,bw-22,21),14,index<list.suggested ? accent : white,550);
        canvas.text(item.description,box(left+10,at+21,bw-22,17),11,muted);
    }
    if (count>s.rows) {
        const float h=s.rows*43.f, thumb=std::max(18.f,h*s.rows/count);
        canvas.fill(box(s.results.right-3,s.results.top+(h-thumb)*list.first/(count-s.rows),3,thumb),faint,2);
    }

    for (int i=0; i<(s.speaker ? 2 : 1); ++i) {
        const auto& curve = s.curves[i];
        const float at = 184+i*32.f;
        const bool browsing = i==int(s.browsingSpeaker);
        const float available = w-(browsing ? 116 : 0);
        canvas.text(i ? L"Speakers" : L"Phones",box(x,at,65,28),12,muted,500);
        canvas.text(curve.samples.empty() ? (i ? L"Choose a measured speaker" : L"Choose your headphones") :
                    curve.entry.name+L"  ·  "+curve.entry.description,
                    box(x+66,at,available-66,28),14,curve.samples.empty() ? muted : white,550);
        if (browsing && !curve.samples.empty()) button(box(x+w-112,at,112,28),RefreshCurve,L"Refresh FR",idle);
    }
    if (s.speaker) {
        button(box(x,250,54,27),AddSub,L"+ WF",idle && room.wooferCount<4 && room.speakerCount<LYRA_MAX_SPEAKERS);
        if (room.wooferCount) {
            button(box(x+60,250,54,27),RemoveSub,L"− WF",idle);
            canvas.text(std::to_wstring(room.wooferCount)+L" WF",box(x+119,250,46,27),13,soft,500,1);
            button(box(x+169,250,28,27),LowerCutoff,L"−",idle && room.wooferLowpassHz>40);
            canvas.text(number(L"%.0f Hz",room.wooferLowpassHz),box(x+197,250,62,27),13,white,500,1);
            button(box(x+259,250,28,27),RaiseCutoff,L"+",idle && room.wooferLowpassHz<200);
            canvas.text(L"WF trim",box(x+w-238,250,65,27),12,muted,500);
            button(box(x+w-172,250,34,27),TrimDown,L"−",idle && s.trim>-12);
            button(box(x+w-132,250,92,27),TrimReset,number(L"%+.1f dB",s.trim),idle && s.trim!=0);
            button(box(x+w-34,250,34,27),TrimUp,L"+",idle && s.trim<6);
        } else canvas.text(L"Pair at the listener  ·  Add a woofer to include bass in the target.",box(x+68,249,w-68,28),12,muted);
    }
    const auto& preview = s.preview();
    const bool hasPreview = !preview.samples.empty();
    const bool showSpeaker = !hasPreview && s.curves[0].samples.empty() && s.speaker;
    const auto& displayed = hasPreview ? preview : s.curves[showSpeaker];
    Rect graph{x,s.speaker ? 284.f : 225.f,x+w,bottom-59};
    if (!displayed.samples.empty()) {
        chart(canvas,graph,displayed,showSpeaker ? Kind::Speaker : s.speaker && hasPreview ? Kind::Match : Kind::Headphone,
              !hasPreview,mouse,s.points);
    } else {
        const float cy = (graph.top+graph.bottom)/2;
        canvas.text(s.speaker ? L"Match a speaker pair at the listener" : L"Match your headphones to AutoEq",
                    box(x,cy-29,w,28),18,soft,600,1);
        canvas.text(L"Choose a measurement to preview the response and filters.",box(x,cy+1,w,24),13,muted,400,1);
    }
    const bool old = s.speaker && hasPreview && s.stale();
    canvas.text(old ? L"Preview out of date" : preview.profile.details,box(x,bottom-46,w-(s.speaker ? 265 : 146),32),
                13,old ? warning : soft);
    if (s.speaker) button(box(x+w-257,bottom-46,114,32),Preview,L"Preview",idle && s.pairReady());
    button(box(x+w-135,bottom-46,135,32),Apply,old ? L"Rematch + apply" : s.speaker ? L"Apply match" : L"Apply AutoEq",idle && hasPreview);
    auto help = old ? L"Room or woofer settings changed. Applying recomputes the match for the current room." :
                s.speaker && room.wooferCount ? L"WF and crossover change the room. Trim changes the target only. Shift-click to trim by 1 dB." :
                L"Type to search   ·   ↑ ↓ select   ·   Enter previews   ·   Only Apply changes the sound.";
    canvas.line({28,bottom-1},{right,bottom-1},border);
    canvas.text(!s.error.empty() ? s.error : !s.status.empty() ? s.status : help,
                box(30,bottom+3,width-60,26),13,!s.error.empty() ? warning : s.busy() ? green : muted);
}

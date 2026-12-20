// SPDX-License-Identifier: GPL-2.0-or-later
#include "studio.h"
#include "view.h"
#include "live_config.h"
#include <mmsystem.h>
#include <mmreg.h>
#include <shobjidl.h>
#include <bit>
#include <complex>
#include <fstream>
#include <future>
#include <numbers>
#include <stdexcept>
#undef GetObject

using namespace view;
using namespace winrt::Windows::Data::Json;
namespace {
constexpr unsigned sampleRate = 48000;
enum Action { Overview, Bands, Paths, Measure, Compute, Click, Noise, Sweep, Stop, Export, All };

// Only inputs to Studio synthesis belong in the cache key. Mix, EQ and correction
// are applied to the cached impulse when rendering, never baked into it.
bool sameRoom(const SoundRoom& a,const SoundRoom& b,bool tracking)
{
    if (a.speakerCount!=b.speakerCount || a.wooferCount!=b.wooferCount) return false;
    for (int i=0;i<a.mains();++i) {
        if (a.aim.width_deg[i]!=b.aim.width_deg[i]) return false;
        if (a.aim.width_deg[i] && (a.aim.degrees[i]!=b.aim.degrees[i] || a.aim.pitch_deg[i]!=b.aim.pitch_deg[i])) return false;
    }
    return a.width==b.width && a.depth==b.depth && a.height==b.height && a.temperature_c==b.temperature_c &&
        a.order==b.order && a.max_time_ms==b.max_time_ms && (tracking || a.facing_deg==b.facing_deg) &&
        a.listener_x==b.listener_x && a.listener_y==b.listener_y && a.wooferLowpassHz==b.wooferLowpassHz &&
        std::equal(a.autoGain.begin(),a.autoGain.begin()+a.speakerCount,b.autoGain.begin()) &&
        std::equal(std::begin(a.material),std::end(a.material),b.material) &&
        std::equal(a.speakers,a.speakers+a.speakerCount,b.speakers,[](const LyraSpeaker& l,const LyraSpeaker& r) {
            return l.x==r.x && l.y==r.y && l.z==r.z && l.gain_db==r.gain_db && l.polarity==r.polarity;
        });
}

struct Octave {
    double hz, absorption, reflection, sabine, eyring, decay, bounces;
};
struct Source {
    double distance, delay, nearest;
    int paths, reflections;
};
struct Metrics {
    double speed, head, span, quarterWave, volume, area, meanPath, rate, schroeder;
    std::vector<Octave> bands;
    std::vector<Point> ear;
    std::vector<Source> sources;
    std::vector<int> orders;
    int paths, reflections, left, leftReflections, right, rightReflections;
};

std::unique_ptr<Metrics> measure(SoundRoom room)
{
    // Image-source enumeration uses positions only, so its four extra slots
    // can count full-range sources too. Studio always expects two base slots.
    const bool mono = room.speakerCount==1;
    if (mono) {
        room.copySource(1,room,0);
        room.speakerCount = 2;
    }
    room.wooferCount = room.speakerCount-2;
    const auto json = studio::roomJson(room);
    const auto physics = studio::call(nullptr,"room.metrics",json).GetObject();
    auto m = std::make_unique<Metrics>();
    m->speed = physics.GetNamedNumber(L"soundSpeedMps");
    m->head = physics.GetNamedNumber(L"headWidthM");
    m->span = physics.GetNamedNumber(L"earToEarM");
    m->volume = physics.GetNamedNumber(L"volumeM3");
    m->area = physics.GetNamedNumber(L"surfaceAreaM2");
    m->meanPath = physics.GetNamedNumber(L"meanFreePathM");
    m->rate = physics.GetNamedNumber(L"reflectionRatePerSec");
    m->schroeder = physics.GetNamedNumber(L"schroederHz");
    for (const auto& value : physics.GetNamedArray(L"bands")) {
        const auto b = value.GetObject();
        m->bands.push_back({b.GetNamedNumber(L"frequencyHz"),b.GetNamedNumber(L"absorption"),
            b.GetNamedNumber(L"reflectionCoefficient"),b.GetNamedNumber(L"rt60Sabine"),b.GetNamedNumber(L"rt60Eyring"),
            b.GetNamedNumber(L"decayDbPerSec"),b.GetNamedNumber(L"reflectionsBefore60Db")});
    }
    const auto curve = studio::call(nullptr,"room.ear_curve",json).GetObject();
    m->quarterWave = curve.GetNamedNumber(L"quarterWaveHz");
    const auto frequencies = curve.GetNamedArray(L"frequencies"), gains = curve.GetNamedArray(L"gainDb");
    const auto count = frequencies.Size();
    m->ear.reserve(count);
    for (unsigned i=0;i<count;++i) m->ear.push_back({float(frequencies.GetNumberAt(i)),float(gains.GetNumberAt(i))});

    const auto summary = studio::call(nullptr,"room.reflection_summary",json).GetObject();
    const auto left = summary.GetNamedObject(L"earsLeft"), right = summary.GetNamedObject(L"earsRight");
    const int divisor = mono ? 2 : 1;
    m->paths = int(summary.GetNamedNumber(L"totalPaths"))/divisor;
    m->reflections = int(summary.GetNamedNumber(L"totalReflections"))/divisor;
    m->left = int(left.GetNamedNumber(L"pathCount"))/divisor;
    m->leftReflections = int(left.GetNamedNumber(L"reflectionCount"))/divisor;
    m->right = int(right.GetNamedNumber(L"pathCount"))/divisor;
    m->rightReflections = int(right.GetNamedNumber(L"reflectionCount"))/divisor;
    for (const auto& item : summary.GetNamedArray(L"byOrder"))
        m->orders.push_back(int(item.GetObject().GetNamedNumber(L"count"))/divisor);
    for (const auto& item : summary.GetNamedArray(L"speakers")) {
        const auto speaker = item.GetObject();
        const auto nearest = speaker.GetNamedValue(L"nearestReflectionMs");
        m->sources.push_back({speaker.GetNamedNumber(L"directDistanceM"),speaker.GetNamedNumber(L"directDelayMs"),
            nearest.ValueType()==JsonValueType::Null ? -1. : nearest.GetNumber(),
            int(speaker.GetNamedNumber(L"pathCount")),int(speaker.GetNamedNumber(L"reflectionCount"))});
        if (mono) break;
    }
    return m;
}

using Frame = std::array<float,2>;
struct Response {
    std::vector<Frame> samples;
    int channels = 0;
    float peak = 0;
    double times[2]{};
};

void addImpulse(Response& result,const SoundRoom& room,int slot,bool normalize)
{
    char* error = nullptr;
    using Handle = std::unique_ptr<LyraRoomResponse,decltype(&lyra_room_response_destroy)>;
    using Text = std::unique_ptr<char,decltype(&lyra_backend_string_free)>;
    Handle handle(lyra_room_synthesize(studio::roomJson(room).c_str(),sampleRate,-1,0,1,slot,normalize,&error),
                  lyra_room_response_destroy);
    Text message(error,lyra_backend_string_free);
    if (!handle) throw std::runtime_error(error ? error : "Room synthesis failed");
    Text metadata(lyra_room_response_metadata_json(handle.get()),lyra_backend_string_free);
    if (!metadata) throw std::runtime_error("Missing impulse response metadata");
    const auto info = JsonObject::Parse(winrt::to_hstring(metadata.get())).GetNamedObject(L"result");
    result.channels += int(info.GetNamedNumber(L"virtualChannels"));
    const auto count = lyra_room_response_length(handle.get());
    const auto left = lyra_room_response_left(handle.get()), right = lyra_room_response_right(handle.get());
    if (result.samples.size()<count) result.samples.resize(count);
    for (size_t i=0;i<count;++i) {
        result.samples[i][0] += left[i];
        result.samples[i][1] += right[i];
    }
}

std::shared_ptr<Response> synthesize(const SoundRoom& room,int source)
{
    auto ir = std::make_shared<Response>();
    const bool combine = source<0 && room.mains()!=2 && room.speakerCount>1;
    if (source<0 && room.mains()>=2) addImpulse(*ir,room,-1,!combine);
    // Studio's extra slots are low-passed. Render additional mains in a real
    // main slot instead, and normalize the sum once to preserve relative gains.
    for (int i=0;i<room.speakerCount;++i) {
        if (source>=0 ? i!=source : room.mains()>=2 && (i<2 || i>=room.mains())) continue;
        auto single = room;
        const bool woofer = i>=room.mains();
        single.wooferCount = woofer ? 1 : 0;
        single.speakerCount = 2+single.wooferCount;
        single.copySource(1,room,0);
        single.copySource(woofer?2:0,room,i);
        addImpulse(*ir,single,woofer?2:0,!combine);
    }
    Frame peaks{};
    for (size_t i=0;i<ir->samples.size();++i) for (int ch=0;ch<2;++ch) {
        const auto level = std::abs(ir->samples[i][ch]);
        if (level>peaks[ch]) {
            peaks[ch] = level;
            ir->times[ch] = 1000.*i/sampleRate;
        }
    }
    ir->peak = std::max(peaks[0],peaks[1]);
    if (combine && ir->peak>0) {
        const float scale = .97f/ir->peak; // Studio peak normalization
        for (auto& frame : ir->samples) for (auto& value : frame) value *= scale;
        ir->peak = .97f;
    }
    return ir;
}

// Pack the two real impulse channels into one complex transform. Multiplying
// by the mono stimulus spectrum convolves both ears with one inverse FFT.
using Complex = std::complex<double>;
void transform(std::vector<Complex>& data,bool inverse)
{
    const size_t size = data.size();
    for (size_t i=1,j=0;i<size;++i) {
        size_t bit = size>>1;
        while (j&bit) { j ^= bit; bit >>= 1; }
        j ^= bit;
        if (i<j) std::swap(data[i],data[j]);
    }
    for (size_t half=1;half<size;half*=2) {
        const auto step = std::polar(1.,(inverse?1.:-1.)*std::numbers::pi/half);
        for (size_t i=0;i<size;i+=2*half) {
            Complex w = 1.;
            for (size_t j=i;j<i+half;++j) {
                const auto odd = data[j+half]*w;
                data[j+half] = data[j]-odd;
                data[j] += odd;
                w *= step;
            }
        }
    }
}

Equalizer readCorrection()
{
    // Starting another Studio would publish its room snapshot, even in no-sync mode.
    const auto file = live::dataFolder()/L"headphone-correction.json";
    std::ifstream in(file,std::ios::binary);
    if (!in) {
        if (fs::exists(file)) throw std::runtime_error("Cannot read headphone correction");
        return {};
    }
    std::string bytes{std::istreambuf_iterator<char>(in),{}};
    const auto json = winrt::to_hstring(bytes);
    JsonObject object{nullptr};
    if (!JsonObject::TryParse(json,object)) {
        if (JsonValue::Parse(json).ValueType()==JsonValueType::Null) return {};
        throw std::runtime_error("Invalid headphone correction");
    }
    Equalizer correction;
    correction.output = float(object.GetNamedNumber(L"preampDb"));
    correction.name = object.GetNamedString(L"name").c_str();
    for (const auto& item : object.GetNamedArray(L"bands")) {
        const auto filter = item.GetObject();
        if (!filter.GetNamedBoolean(L"enabled")) continue;
        const auto code = winrt::to_string(filter.GetNamedString(L"type"));
        const auto shape = std::find_if(std::begin(shapes),std::end(shapes),[&](const Shape& s){ return code==s.code; });
        if (shape==std::end(shapes)) throw std::runtime_error("Unsupported correction filter");
        correction.bands.push_back({float(filter.GetNamedNumber(L"frequency")),float(filter.GetNamedNumber(L"gain")),
            float(filter.GetNamedNumber(L"q")),int(shape-shapes)});
    }
    return correction;
}

bool appliesTo(std::string_view channels,int ear)
{
    if (channels.empty()) return true;
    for (;;) {
        const auto end = channels.find(' ');
        const auto token = channels.substr(0,end);
        if (token=="ALL" || token==(ear?"R":"L") || token==(ear?"2":"1")) return true;
        if (end==channels.npos) return false;
        channels.remove_prefix(end+1);
    }
}

struct Filter {
    double preamp;
    std::vector<BiQuad> sections[2];
    explicit Filter(const Equalizer& curve) : preamp(std::pow(10.,curve.output/20.)) {
        for (const auto& band : curve.bands) if (band.on) {
            for (int ch=0;ch<2;++ch) {
                if (!appliesTo(band.channel,ch)) continue;
                sections[ch].emplace_back(shapes[band.shape].type,band.gain(),band.hz,sampleRate,curve.effectiveQ(band),false);
            }
        }
    }
    double apply(double value,int channel) {
        value *= preamp;
        for (auto& filter : sections[channel]) value = filter.process(value);
        return value;
    }
};

struct Mix {
    double wet, dry;
    explicit Mix(const SoundRoom& room) {
        wet = std::pow(10.,std::clamp(room.preampDb,-60.f,0.f)/20.)*(room.original ? 1. : room.mix);
        dry = room.original ? std::pow(10.,std::clamp(room.originalDb,-60.f,6.f)/20.) : 1.-room.mix;
    }
};

std::vector<short> preview(const Response& ir,int kind,const SoundRoom& room,const Equalizer& eq,const Equalizer& correction)
{
    constexpr const char* kinds[] = {"click","noise","sweep"};
    const auto json = std::string("{\"kind\":\"")+kinds[kind-Click]+"\",\"sampleRate\":"+std::to_string(sampleRate)+"}";
    const auto stimulus = studio::call(nullptr,"sound.render_stimulus",json).GetArray();
    const size_t length = stimulus.Size(), count = length+ir.samples.size()-1, size = std::bit_ceil(count);
    const Mix mix(room);
    std::vector<Complex> signal(size), ears(size);
    std::vector<float> dry;
    if (mix.dry) dry.resize(length);
    for (unsigned i=0;i<length;++i) {
        signal[i] = stimulus.GetNumberAt(i);
        if (mix.dry) dry[i] = float(signal[i].real());
    }
    for (size_t i=0;i<ir.samples.size();++i) ears[i] = Complex(ir.samples[i][0],ir.samples[i][1]);
    transform(signal,false);
    transform(ears,false);
    for (size_t i=0;i<size;++i) ears[i] *= signal[i];
    transform(ears,true);
    const double scale = mix.wet/size;
    Filter main(eq), headphones(correction);
    std::vector<short> pcm(2*count);
    for (size_t i=0;i<count;++i) for (int ch=0;ch<2;++ch) {
        double wet = (ch?ears[i].imag():ears[i].real())*scale;
        double original = i<dry.size() ? dry[i] : 0.;
        if (room.bypassEq && i<dry.size()) original = main.apply(original,ch);
        double value = wet+original*mix.dry;
        if (!room.bypassEq) value = main.apply(value,ch);
        value = headphones.apply(value,ch)*.35;
        pcm[2*i+ch] = short(std::lround(std::clamp(value,-1.,1.)*32767.));
    }
    return pcm;
}

void exportWav(const fs::path& file,const Response& ir,const Equalizer& correction)
{
    // IEEE float, little-endian stereo. The saved BRIR includes headphone
    // correction, not playback gain, channel EQ, the stimulus or the dry feed.
    const uint32_t bytes = uint32_t(ir.samples.size()*sizeof(Frame));
    struct Header {
        char riff[4] = {'R','I','F','F'};
        uint32_t size;
        char wave[8] = {'W','A','V','E','f','m','t',' '};
        uint32_t chunk = 16;
        uint16_t format = WAVE_FORMAT_IEEE_FLOAT, channels = 2;
        uint32_t rate = sampleRate, byteRate = sampleRate*8;
        uint16_t block = 8, bits = 32;
        char data[4] = {'d','a','t','a'};
        uint32_t length;
    } header;
    static_assert(sizeof(Header)==44 && sizeof(Frame)==8);
    header.size = 36+bytes;
    header.length = bytes;
    std::string wav;
    wav.reserve(sizeof header+bytes);
    wav.append(reinterpret_cast<const char*>(&header),sizeof header);
    if (correction.bands.empty() && correction.output==0) {
        wav.append(reinterpret_cast<const char*>(ir.samples.data()),bytes);
    } else {
        Filter headphones(correction);
        for (auto frame : ir.samples) {
            for (int ch=0;ch<2;++ch) frame[ch] = float(headphones.apply(frame[ch],ch));
            wav.append(reinterpret_cast<const char*>(frame.data()),sizeof frame);
        }
    }
    live::writeAtomic(file,wav);
}

fs::path savePath(HWND window,const Room& room,bool imperial,int source)
{
    Microsoft::WRL::ComPtr<IFileSaveDialog> dialog;
    winrt::check_hresult(CoCreateInstance(CLSID_FileSaveDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog)));
    const COMDLG_FILTERSPEC type{L"Stereo float WAV",L"*.wav"};
    const double factor = imperial ? 1./.3048 : 1.;
    auto name = number(L"room-brir-%.1f",room.width*factor)+number(L"x%.1f",room.depth*factor)+
        number(L"x%.1f",room.height*factor)+(imperial?L"-ft":L"-m");
    if (source>=0) name += std::wstring(L"-")+room.label(source);
    name += L".wav";
    dialog->SetTitle(L"Export room impulse response");
    dialog->SetFileTypes(1,&type);
    dialog->SetDefaultExtension(L"wav");
    dialog->SetFileName(name.c_str());
    dialog->SetOptions(FOS_OVERWRITEPROMPT|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST|FOS_NOCHANGEDIR);
    const auto result = dialog->Show(window);
    if (result==HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
    winrt::check_hresult(result);
    Microsoft::WRL::ComPtr<IShellItem> item;
    winrt::check_hresult(dialog->GetResult(&item));
    PWSTR path = nullptr;
    winrt::check_hresult(item->GetDisplayName(SIGDN_FILESYSPATH,&path));
    fs::path target(path);
    CoTaskMemFree(path);
    return target;
}

struct Result {
    std::unique_ptr<Metrics> metrics;
    std::shared_ptr<const Response> ir;
    std::vector<short> pcm;
    std::wstring status;
};
Result render(int command,SoundRoom room,int source,Equalizer eq,bool bypass,fs::path path,std::shared_ptr<const Response> cached)
{
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        struct Apartment { ~Apartment() { winrt::uninit_apartment(); } } apartment;
        Result result;
        if (command==Measure) {
            result.metrics = measure(room);
            return result;
        }
        result.ir = cached ? std::move(cached) : synthesize(room,source);
        if (command==Compute) return result;
        const auto correction = bypass ? Equalizer{} : readCorrection();
        if (command==Export) {
            exportWav(path,*result.ir,correction);
            result.status = L"Saved "+path.filename().wstring();
        } else {
            result.pcm = preview(*result.ir,command,room,eq,correction);
            result.status = command==Click ? L"Playing click" : command==Noise ? L"Playing noise burst" : L"Playing log sweep";
        }
        if (!correction.name.empty()) result.status += L"   ·   "+correction.name;
        return result;
    } catch (const winrt::hresult_error& e) { throw std::runtime_error(winrt::to_string(e.message())); }
}

std::wstring frequency(double hz) { return hz>=1000 ? number(L"%.0fk",hz/1000) : number(L"%.0f",hz); }

void earChart(Canvas& canvas,Rect r,const Metrics& m,std::vector<Point>& line)
{
    canvas.fill(r,panel,9);
    canvas.text(L"Ear resonance  /  dB",box(r.left+15,r.top+5,190,26),14,white,550);
    const auto [low,peak] = std::minmax_element(m.ear.begin(),m.ear.end(),[](Point a,Point b){ return a.y<b.y; });
    canvas.text(number(L"Peak  %+.1f dB",peak->y)+number(L" at %.0f Hz",peak->x),{r.left+205,r.top+5,r.right-15,r.top+31},12,soft,450,2);
    const float lo = std::floor(low->y), hi = std::ceil(peak->y);
    const Rect plot{r.left+45,r.top+43,r.right-26,r.bottom-27};
    auto x = [&](float hz){ return plot.left+normalized(hz,20,20000)*(plot.right-plot.left); };
    auto y = [&](float db){ return plot.bottom-(db-lo)/(hi-lo)*(plot.bottom-plot.top); };
    for (int i=0;i<=4;++i) {
        const float value = lo+(hi-lo)*i/4, py = y(value);
        canvas.line({plot.left,py},{plot.right,py},border);
        canvas.text(number(L"%.1f",value),box(r.left+3,py-10,34,20),11,muted,400,2);
    }
    for (float hz : {20.f,50.f,100.f,200.f,500.f,1000.f,2000.f,5000.f,10000.f,20000.f}) {
        const float px = x(hz);
        canvas.line({px,plot.top},{px,plot.bottom},border);
        canvas.text(frequency(hz),box(px-19,plot.bottom+2,38,20),11,muted,400,1);
    }
    line.clear();
    line.reserve(m.ear.size()+2);
    for (const auto point : m.ear) line.push_back({x(point.x),y(point.y)});
    line.push_back({plot.right,plot.bottom});
    line.push_back({plot.left,plot.bottom});
    canvas.area(line,white,plot.top,plot.bottom,.17f,.01f);
    line.resize(m.ear.size());
    canvas.path(line,white,1.9f);
    canvas.circle({x(peak->x),y(peak->y)},3.5f,white);
}

template<class Value,class Label>
void bars(Canvas& canvas,Rect r,const wchar_t* title,int count,Value value,Label label,bool seconds)
{
    canvas.fill(r,panel,9);
    canvas.text(title,box(r.left+15,r.top+5,r.right-r.left-30,26),14,white,550);
    if (!count) {
        canvas.text(L"Direct path only",r,13,soft,450,1);
        return;
    }
    double high = 0;
    for (int i=0;i<count;++i) high = std::max(high,double(value(i)));
    high = seconds ? std::ceil(high*10)/10 : std::max(high,1.);
    const Rect plot{r.left+15,r.top+49,r.right-15,r.bottom-27};
    const float slot = (plot.right-plot.left)/count;
    for (int i=0;i<=4;++i) {
        const float y = plot.top+(plot.bottom-plot.top)*i/4;
        canvas.line({plot.left,y},{plot.right,y},border);
    }
    for (int i=0;i<count;++i) {
        const float mid = plot.left+(i+.5f)*slot, bar = std::min(64.f,slot*.61f);
        const float y = plot.bottom-(plot.bottom-plot.top)*float(value(i)/high);
        if (y<plot.bottom) canvas.fill(box(mid-bar/2,y,bar,plot.bottom-y),soft,3);
        canvas.text(number(seconds?L"%.2f":L"%.0f",value(i)),box(mid-slot/2,y-19,slot,18),11.5f,white,550,1);
        canvas.text(label(i),box(mid-slot/2,plot.bottom+2,slot,20),11,muted,400,1);
    }
}

}

struct RoomAnalysis::State {
    SoundRoom snapshot{};
    std::unique_ptr<Metrics> metrics;
    std::shared_ptr<const Response> ir;
    std::future<Result> job;
    int tab = Overview, source = -1, command = Measure;
    std::wstring status;
    std::vector<Point> line;
    bool pendingPlay = false;
    HWAVEOUT output = nullptr;
    WAVEHDR buffer{};
    std::vector<short> samples;

    void stop() {
        pendingPlay = false;
        if (!output) return;
        if (!(buffer.dwFlags&WHDR_DONE)) waveOutReset(output);
        if (buffer.dwFlags&WHDR_PREPARED) waveOutUnprepareHeader(output,&buffer,sizeof buffer);
        waveOutClose(output);
        output = nullptr;
        samples.clear();
    }
    void play(std::vector<short> pcm) {
        pendingPlay = false;
        WAVEFORMATEX format{WAVE_FORMAT_PCM,2,sampleRate,sampleRate*4,4,16,0};
        if (waveOutOpen(&output,WAVE_MAPPER,&format,0,0,CALLBACK_NULL)!=MMSYSERR_NOERROR)
            throw std::runtime_error("Cannot open the default audio output");
        samples = std::move(pcm);
        buffer = {};
        buffer.lpData = reinterpret_cast<char*>(samples.data());
        buffer.dwBufferLength = DWORD(samples.size()*sizeof(short));
        if (waveOutPrepareHeader(output,&buffer,sizeof buffer)!=MMSYSERR_NOERROR ||
            waveOutWrite(output,&buffer,sizeof buffer)!=MMSYSERR_NOERROR) {
            stop();
            throw std::runtime_error("Could not play room preview");
        }
    }
    ~State() { stop(); }
};
RoomAnalysis::RoomAnalysis() = default;
RoomAnalysis::~RoomAnalysis() = default;

void Desk::analysisAction(int index)
{
    auto& state = *analysis.state;
    if (index<=Paths) { state.tab = index; refresh(); return; }
    if (index==Stop) { state.stop(); state.status = L"Stopped"; refresh(); return; }
    if (state.job.valid()) return;
    if (index>=All) {
        const int source = index-All-1;
        if (state.source!=source) {
            state.stop();
            state.source = source;
            state.ir.reset();
            state.status.clear();
            refresh();
        }
        return;
    }
    try {
        fs::path path;
        if (index==Export) {
            path = savePath(window,room,imperial,state.source);
            if (path.empty()) return;
        }
        state.stop();
        if (index==Measure) {
            if (state.source>=room.speakerCount) state.source = -1;
            state.snapshot = room;
            state.metrics.reset();
            state.ir.reset();
        }
        state.status.clear();
        state.command = index;
        const bool play = index>=Click && index<=Sweep;
        // Keep measurements, previews and exports at the same listener pose
        // while live tracking continues to move the room's audio listener.
        SoundRoom renderRoom = room;
        renderRoom.facing_deg = state.snapshot.facing_deg;
        // The default output already applies the shared chain to preview playback.
        const bool outputFilters = play && routingActive();
        state.job = std::async(std::launch::async,render,index,std::move(renderRoom),state.source,
            play && !bypass && !outputFilters ? eq : Equalizer{},bypass || outputFilters,std::move(path),state.ir);
        state.pendingPlay = play;
    } catch (const winrt::hresult_error& e) { notify(e.message().c_str()); }
    catch (const std::exception& e) { notify(winrt::to_hstring(e.what()).c_str()); }
    refresh();
}

void Desk::analysisTick()
{
    if (!analysis.state) return;
    auto& state = *analysis.state;
    const bool visible = advanced && page==2 && visibleDesk();
    if ((!visible && (state.output || state.pendingPlay)) || (state.output && (state.buffer.dwFlags&WHDR_DONE))) {
        state.stop();
        state.status.clear();
        if (visible) refresh();
    }
    if (!state.job.valid() || state.job.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
    try {
        auto result = state.job.get();
        if (state.command==Export) notify(result.status);
        if (sameRoom(room,state.snapshot,followingHead())) {
            if (result.metrics) state.metrics = std::move(result.metrics);
            if (result.ir) state.ir = std::move(result.ir);
            if (state.pendingPlay) state.play(std::move(result.pcm));
            if (state.output || state.command==Export) state.status = std::move(result.status);
        }
    } catch (const std::exception& e) {
        state.status = winrt::to_hstring(e.what()).c_str();
        notify(state.status);
    }
    state.pendingPlay = false;
    if (visible) refresh();
}

void Desk::analysisPanel()
{
    const bool first = !analysis.state;
    if (first) analysis.state = std::make_unique<RoomAnalysis::State>();
    auto& state = *analysis.state;
    const bool changedRoom = first || !sameRoom(state.snapshot,room,followingHead());
    if (changedRoom && !state.job.valid()) analysisAction(Measure);
    const bool busy = state.job.valid();
    const float end = width-28, w = end-28, top = 168, footer = height-208, bottom = footer-10;
    const auto button = [&](float x,float y,float span,int index,std::wstring_view label,bool enabled=true,bool selected=false) {
        action(box(x,y,span,30),Control::AnalysisAction,index,label,enabled,selected);
    };
    button(28,128,98,Overview,L"Overview",true,state.tab==Overview);
    button(132,128,90,Bands,L"Bands",true,state.tab==Bands);
    button(228,128,108,Paths,L"Reflections",true,state.tab==Paths);
    if (followingHead()) {
        canvas.text(number(L"Analysis pose: %+.1f°",state.snapshot.facing_deg),{346,128,end-135,158},13,soft,500,2);
        button(end-120,128,120,Measure,L"Update pose",!busy);
    } else {
        canvas.text(L"Studio model   ·   Approximate ears, listener-relative levels and standard material profiles",
            {346,128,end,158},12,muted,400,2);
    }
    if (!state.metrics || changedRoom) {
        canvas.fill({28,top,end,bottom},panel,9);
        canvas.text(busy?L"Analyzing the room…":L"Room analysis unavailable",{28,top,end,bottom},15,soft,500,1);
        if (!busy) button(width/2-52,(top+bottom)/2+22,104,Measure,L"Retry");
        return;
    }
    const auto& m = *state.metrics;
    const double unit = imperial?1./.3048:1.;
    auto length = [&](double value){ return number(L"%.3f",value*unit)+(imperial?L" ft":L" m"); };
    if (state.tab==Overview) {
        const std::wstring labels[] = {L"Room volume",L"Surface area",L"Mean free path",L"Reflection rate",L"Schroeder frequency",
            L"Sound speed",L"Head width",L"Ear spacing",L"Canal quarter-wave",L"Early reflections"};
        const std::wstring values[] = {
            number(L"%.2f",m.volume*unit*unit*unit)+(imperial?L" ft³":L" m³"),
            number(L"%.2f",m.area*unit*unit)+(imperial?L" ft²":L" m²"),length(m.meanPath),number(L"%.0f / s",m.rate),
            number(L"%.0f Hz",m.schroeder),number(L"%.1f",m.speed*unit)+(imperial?L" ft/s":L" m/s"),length(m.head),length(m.span),
            number(L"%.0f Hz",m.quarterWave),std::to_wstring(m.reflections)};
        const float row = std::clamp((bottom-top)*.18f,44.f,70.f);
        for (int i=0;i<10;++i) {
            const float x = 28+(i%5)*w/5, y = top+(i/5)*row;
            if (i%5) canvas.line({x,y+4},{x,y+row-4},border);
            canvas.text(labels[i],box(x,y,w/5,row*.42f),12,muted,450,1);
            canvas.text(values[i],box(x,y+row*.39f,w/5,row*.58f),16,white,550,1);
        }
        const float y = top+2*row+9;
        earChart(canvas,{28,y,width/2-5,bottom},m,state.line);
        bars(canvas,{width/2+5,y,end,bottom},L"RT60 by octave  /  seconds",int(m.bands.size()),
            [&](int i){ return m.bands[i].sabine; },[&](int i){ return frequency(m.bands[i].hz); },true);
    } else if (state.tab==Bands) {
        canvas.fill({28,top,end,bottom},panel,9);
        const float row = (bottom-top-14)/(m.bands.size()+1);
        const std::wstring headers[] = {L"Band (Hz)",L"Absorption",L"Reflection",L"Sabine (s)",L"Eyring (s)",L"Decay (dB/s)",L"Bounces to −60 dB"};
        tableRow(box(34,top+7,w-12,row),0,headers);
        int i = 0;
        for (const auto& b : m.bands) {
            const std::wstring cells[] = {number(L"%.0f",b.hz),number(L"%.3f",b.absorption),number(L"%.3f",b.reflection),
                number(L"%.2f",b.sabine),number(L"%.2f",b.eyring),number(L"%.1f",b.decay),number(L"%.0f",b.bounces)};
            ++i;
            tableRow(box(34,top+7+row*i,w-12,row),i,cells);
        }
    } else {
        const float cut = 28+w*.6f;
        canvas.fill({28,top,cut-5,bottom},panel,9);
        canvas.text(number(L"Listener   ·   %.0f paths",m.paths)+number(L"   ·   %.0f reflections",m.reflections)+
            number(L"   ·   %.0f / s",m.rate),box(43,top+4,cut-62,28),14,white,550);
        const float row = std::min(44.f,(bottom-top-74)/(m.sources.size()+1));
        const std::wstring headers[] = {L"Source",imperial?L"Direct (ft)":L"Direct (m)",L"Delay (ms)",L"First refl. (ms)",L"Paths",L"Reflections"};
        tableRow(box(34,top+34,cut-45,row),0,headers);
        int i = 0;
        for (const auto& s : m.sources) {
            const std::wstring cells[] = {room.label(i),number(L"%.2f",s.distance*unit),number(L"%.1f",s.delay),
                s.nearest<0?L"None":number(L"%.1f",s.nearest),std::to_wstring(s.paths),std::to_wstring(s.reflections)};
            ++i;
            tableRow(box(34,top+34+i*row,cut-45,row),i,cells);
        }
        canvas.text(number(L"Left ear   %.0f paths",m.left)+number(L" / %.0f reflections",m.leftReflections)+
            number(L"       Right ear   %.0f paths",m.right)+number(L" / %.0f reflections",m.rightReflections),
            box(40,bottom-35,cut-57,28),12,soft,450,1);
        bars(canvas,{cut+5,top,end,bottom},L"Reflections by order",int(m.orders.size()),
            [&](int n){ return m.orders[n]; },[](int n){ return std::to_wstring(n+1); },false);
    }

    canvas.fill({28,footer,end,height-90},panel,9);
    const float y = footer+10;
    canvas.text(L"BRIR",box(41,y,44,30),14,white,600);
    button(85,y,45,All,L"All",!busy,state.source<0);
    for (int i=0;i<room.speakerCount;++i)
        button(135+i*46.f,y,42,All+1+i,room.label(i),!busy,state.source==i);
    const float right = end-12;
    button(right-515,y,96,Compute,L"Compute",!busy && !state.ir);
    button(right-407,y,61,Click,L"Click",!busy);
    button(right-340,y,97,Noise,L"Noise burst",!busy);
    button(right-237,y,88,Sweep,L"Log sweep",!busy);
    button(right-143,y,54,Stop,L"Stop",state.output || state.pendingPlay);
    button(right-83,y,83,Export,L"Save WAV",!busy);
    std::wstring detail = L"Compute the stereo impulse response, or choose a test sound to preview it on the default output.";
    if (busy) detail = state.command==Export ? L"Exporting stereo impulse response…" : state.command==Compute ?
        L"Computing stereo impulse response…" : state.pendingPlay ? L"Rendering room preview…" : L"Finishing stopped preview…";
    else if (state.ir) {
        const auto& ir = *state.ir;
        detail = number(L"Peak %.3f",ir.peak)+(ir.peak>0?number(L" (%.1f dBFS)",20*std::log10(ir.peak)):L" (silent)")+
            number(L"    ·    L %.1f",ir.times[0])+number(L" / R %.1f ms",ir.times[1])+number(L"    ·    %.0f virtual channels",ir.channels)+
            number(L"    ·    %.0f paths/ear",(ir.channels+1)/2)+number(L"    ·    %.2f s",double(ir.samples.size())/sampleRate)+
            number(L" (%.0f samples at 48 kHz)",double(ir.samples.size()));
    }
    canvas.text(detail,box(42,footer+44,w-28,24),13,white,450);
    const Mix mix(room);
    const auto routing = std::wstring(L"Preview   ·   ")+(mix.wet>0?number(L"Room %+.1f dB",20*std::log10(mix.wet)):L"Room muted")+
        (mix.dry>0?number(L"   ·   Original %+.1f dB",20*std::log10(mix.dry)):L"   ·   Original off")+
        (bypass?L"   ·   EQ and correction bypassed":routingActive()?L"   ·   Shared EQ":room.bypassEq?L"   ·   EQ on original only":L"   ·   EQ on");
    canvas.text(routing,box(42,footer+68,w-28,21),12,soft,400);
    const auto hint = bypass ? L"WAV   ·   Stereo float32, uncorrected impulse only" :
        L"WAV   ·   Stereo float32 impulse with active headphone correction, without mix or main EQ";
    canvas.text(state.status.empty()?std::wstring_view(hint):std::wstring_view(state.status),box(42,footer+89,w-28,21),12,
        state.status.empty()?muted:white,450);
}

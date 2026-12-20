// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "style.h"
#include <ui/window.h>
#include "equalizer.h"
#include "audio.h"
#include "mixer.h"
#include "lyra_engine.h"
#include "scene.h"
#include "waves.h"
#include "correction.h"
#include "tracking.h"
#include "analysis.h"
#include <future>

#include <deque>
#include <string_view>

namespace fs = std::filesystem;
fs::path presetFolder();

enum class Control {
    None, Minimize, Maximize, Close, PresetMenu, Preset, OpenEq, SaveEq, Undo, Redo,
    Power, Plot, Node, Add, Reset, Previous, Next, Enable, Remove, ShapeMenu, Shape,
    Frequency, Gain, Quality, Output, Width, Depth, Height, Wet, Order, Time, Temperature,
    Facing, Pitch, PosX, PosY, Elevation, BeamWidth, OriginalDb, RoomPreamp, Lowpass, SpeakerGain, InputGain, ResetInputGain, Dismiss, Original,
    AddWoofer, BypassEq, AutoFace, ResetPlacement, Units, QMode, DeleteSaved, Advanced, Page, CorrectionAction, TrackingAction, AnalysisAction,
    Theme, CheckUpdate, Releases, BandList, SelectBand, WallMenu, AllWalls, CaptureDevice, Inputs,
    CameraMenu, SetCamera, SearchField, CorrectionLink, SavedPhones, UsePhone, DeletePhone, Listen,
    HeadsetMenu, SetHeadset,
    Outputs, Device, Monitor, Detach, UpdateRoomDriver, Refresh, Restore, Mode, Scale, Channel, Flatten,
    CopyCurve, PasteCurve, Hold, Split, Library, LoadSaved, SetChannel, SaveAs,
    EqView, RoomView, RoomPower, RoomPoint, Inspector, AddSpeaker, RemoveSpeaker, Surface, Material, Polarity,
    Face, Orbit, Dimension, Readout, Projection, Reflections, MirrorPlacement, SelectSurface, Aim, BeamEdge, Radiation, WaveMode,
    MixerView, ProfileMenu, SetProfile, EditProfile, Routing, RouteMusic, RouteMedia, RouteDevice, AppRoute, AppAuto, AppVolume,
    AppMute, ProfileCorrection, ProfileTracking, WindowsMixer
};

inline bool parameter(Control id) { return id >= Control::Frequency && id <= Control::InputGain; }

struct Range {
    float low, high, step;
    const wchar_t* format;
    bool log = false;
    float fraction(float v) const { return log ? normalized(v,low,high) : (v-low)/(high-low); }
    float at(float t) const { return log ? logarithmic(t,low,high) : low+t*(high-low); }
};

inline constexpr const char* channelNames[] = {"","L","R","C","SUB","RL","RR","SL","SR"};
struct Room : SoundRoom {
    bool enabled = false, edited = false, autoFace = false, mirrorPlacement = false;
    static constexpr int soundTab = LYRA_MAX_SPEAKERS+2;
    static constexpr int allTab = LYRA_MAX_SPEAKERS+3;
    float lastWidth[LYRA_MAX_SPEAKERS]{80,80,80,80,80,80};
    const wchar_t* label(int i) const {
        constexpr const wchar_t* names[] = {L"L",L"R",L"L2",L"R2",L"L3",L"R3"};
        constexpr const wchar_t* subs[] = {L"WF",L"WF2",L"WF3",L"WF4"};
        if (woofer(i)) return subs[i-mains()];
        return mains()==1 ? L"M" : names[i];
    }
    void addSpeaker(bool sub = false);
    void copySpeaker(int dest,int src);
    void removeSpeaker(int index);
    std::wstring name;
    const SoundRoom* active() const { return enabled ? this : nullptr; }
    float listenerBearing(int speaker) const;
    float aimOffset(int speaker) const;
    float listenerPitch(int speaker) const;
    float pitchOffset(int speaker) const { return aim.pitch_deg[speaker]-listenerPitch(speaker); }
    void setPitchOffset(int speaker, float degrees);
    void faceAllSpeakers();
    void resetPlacement();
    int mirrorPartner(int speaker) const;
    void mirrorSpeaker(int source);
    static Room preset(int index);
    static Room load(const fs::path& path);
    std::string presetText() const;
    static Room parse(std::istream& in,bool* legacy = nullptr);
    fs::path save(const fs::path& folder) const;
};

struct Snapshot {
    Equalizer eq;
    Room room;
    bool togglePower = false;
};

using Hit = ui::Hit<Control>;

class Desk : public ui::Window<Control, Canvas> {
public:
    bool start(const fs::path& path,bool noSync,bool checkUpdates);
    LRESULT message(UINT msg, WPARAM wp, LPARAM lp) override;

private:
    using Host = ui::Window<Control, Canvas>;
    view::Indicator navigation, settingsTabs, inspectorTabs, measurementTabs, deviceTabs;
    view::Tween powerKnob, roomKnob, outputArrow, correctionArrow, profileArrow, routingKnob;
    Audio audio;
    Equalizer eq = Equalizer::preset(0);
    Room room = Room::preset(0);
    std::deque<Snapshot> undo, redo;
    // The editor and its history swap as one unit. Editing never reroutes playback.
    Equalizer otherEq = Equalizer::preset(4);
    Room otherRoom = Room::preset(0);
    std::deque<Snapshot> otherUndo, otherRedo;
    AppMixer mixer;
    bool mixerView = false, routing = false, editingMedia = false;
    bool musicCorrection = true, mediaCorrection = true, musicTracking = true, mediaTracking = false;
    std::wstring musicGuid, mediaGuid, focusedApp;
    std::vector<std::wstring> simpleOutputs;
    int mixerScroll[2]{}, routeScroll = 0;
    Rect mixerDragTrack{};
    void setRouting(bool enable);
    void setRoute(Profile profile,int deviceIndex);
    void switchProfile(bool media);
    int routeIndex(bool media) const;
    void monitorProfile();
    void mixerTick(bool devicesChanged);
    void mixerPanel();
    void mixerMenu();
    void mixerActivate(Hit hit);
    void mixerDown();
    void mixerMove(Point p);
    void mixerUp();
    void mixerWheel(float delta);
    bool correctionEnabled() const { return editingMedia ? mediaCorrection : musicCorrection; }
    bool followingHead() const { return tracking.active() && (editingMedia ? mediaTracking : musicTracking); }
    void followPose(float angle);
    bool roomView = false;
    bool advanced = false, imperial = false;
    int page = 0, theme = 0;
    Correction correction;
    Headphones headsetChoice = Headphones::Auto, headset = Headphones::OverEar;
    std::wstring headphoneId, headphoneName;
    void correctionChanged();
    void updateHeadset();
    void headphoneMenu();
    Rect headsetBox{};
    Tracking tracking;
    RoomAnalysis analysis;
    std::future<std::wstring> updateCheck;
    std::wstring updateStatus;
    std::vector<fs::path> savedFiles;
    void checkUpdate(bool beta);
    void advancedPanel();
    void correctionPanel();
    void savedPhonesMenu();
    void savedPhoneAction(Hit hit);
    void correctionAction(int index);
    void correctionChar(wchar_t ch);
    bool correctionKey(WPARAM key);
    void scrollCorrection(int rows);
    void focusSearch(bool focus);
    void correctionTick();
    void trackingPanel();
    void cameraMenu();
    Rect cameraBox{};
    void trackingAction(int index);
    void trackingSpace();
    void trackingTick();
    void analysisPanel();
    void analysisAction(int index);
    void analysisTick();
    void deleteSaved(int index);
    void preferences(bool save);
    void wallMenu();
    Point wallOrigin{};
    float display(Control id,float value) const;
    float physical(Control id,float value) const;
    std::wstring reading(Control id) const;
    int inspector = 0, surface = LYRA_FRONT;
    RoomCamera camera;
    bool reflections = true;
    bool approximate = false;
    Waves waves;
    Rect surfaceBox{};
    Point dragOffset{}, dragVector{};
    float dragSize = 0;
    Hit editing;
    ui::TextEditor numeric;
    void editSize(Hit hit);
    void sizeKey(WPARAM key);
    void sizeChar(wchar_t ch);
    void finishSize(bool accept, bool keepInvalid = false);
    void drawSize(Rect r);
    bool animating() const { return roomView && !advanced && !mixerView && reflections && !IsIconic(window); }
    bool bypass = false;
    bool pending = false;
    bool split = true, modified = false;
    int scroll = 0;
    void loadSession();
    void saveSession();
    void readLibrary();
    void library();
    void loadSaved(int index);
    void clipboard(bool paste);
    bool copyText(std::wstring_view text);
    void outputBar(Rect bounds);
    void outputMenu();
    Rect profileSelector{};
    void profileMenu();
    std::vector<Equalizer> savedEq;
    std::vector<Room> savedRooms;
    ULONGLONG updateAt = 0, toastUntil = 0, wheelAt = 0;
    std::wstring toast;
    Rect plot{};
    Hit lastWheel;
    bool changed = false;
    Rect dragTrack{};
    Control menu = Control::None;
    std::vector<std::vector<Point>> traces;
    static constexpr float plotMinHz = 1;
    std::vector<Point> polygon, arc;
    bool dirty = true;

    float maxHz() const { return 20000.f; }
    float xAt(float hz) const { return plot.left + normalized(hz,plotMinHz,maxHz()) * (plot.right-plot.left); }
    float yAt(float db) const { return plot.top + (.5f-db/(2*eq.range)) * (plot.bottom-plot.top); }
    float freqAt(float x) const;
    float gainAt(float y) const;
    Range range(Control id) const;
    Point location(int point) const;
    void place(int point, Point p);
    void switchRoom(Room next);
    float value(Control id) const;
    void setValue(Control id, float value);
    void notify(const std::wstring& text);
    void remember();
    void commit(bool acoustic = false);
    void apply();
    void switchEq(Equalizer next);
    void open(const fs::path& path);
    void pick();
    void saveAs();
    void activate(Hit hit) override;
    void activate(Control id) { activate(Hit{id}); }
    void move(Point point) override;
    void wheel(float delta) override;
    void down(bool twice) override;
    void up() override;
    void add(float hz, float db);
    Hit hitAt(Point point) const override;
    void resized() override;
    void compose() override;
    void header();
    void graph(Rect bounds);
    void calculateTraces();
    void controls(Rect bounds);
    void roomPanel();
    void roomScene(float right);
    void wavefronts(int speaker, float phase, float intensity);
    void coverage(int speaker);
    void roomLighting(int face, int material);
    void drawModel(int index, int mirrorFace = -1);
    D2D1_VECTOR_3F lamp() const { return {room.width*.36f,room.depth*.42f,room.height-.14f}; }
    void surfaceMenu();
    void swatches(float x, float w);
    void assign(int face, int material);
    void track(float x, float cy, float w, Control id, bool enabled, float neutral = 0);
    void popup();
    void slider(float x, float y, float w, Control id, std::wstring_view label, bool enabled);
    void slide();
    void adjust(Hit target, float steps);
    ui::Icon symbol(Control id) const;
    void icon(Control id, Point center, Color color) { ui::draw::icon(canvas,symbol(id),center,color); }
    void button(Rect rect, Control id, std::wstring_view title = L"", bool enabled = true);
};

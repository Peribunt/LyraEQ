// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "canvas.h"
#include "equalizer.h"
#include "audio.h"
#include "lyra_engine.h"
#include "scene.h"
#include "waves.h"

#include <deque>
#include <string_view>

namespace fs = std::filesystem;
fs::path presetFolder();

enum class Control {
    None, Minimize, Maximize, Close, PresetMenu, Preset, OpenEq, SaveEq, Undo, Redo,
    Power, Plot, Node, Add, Reset, Previous, Next, Enable, Remove, ShapeMenu, Shape,
    Frequency, Gain, Quality, Output, Width, Depth, Height, Wet, Order, Time, Temperature,
    Facing, Pitch, PosX, PosY, Elevation, BeamWidth, OriginalDb, SpeakerGain, Dismiss, Original,
    Outputs, Device, Monitor, Detach, UpdateRoomDriver, Refresh, Restore, Mode, Scale, Channel, Flatten,
    CopyCurve, PasteCurve, Hold, Split, Library, LoadSaved, SetChannel, SaveAs,
    EqView, RoomView, RoomPower, RoomPoint, Inspector, Surface, Material, Polarity,
    Face, Orbit, Dimension, Readout, Projection, Reflections, SelectSurface, Aim, BeamEdge, Radiation, WaveMode
};

inline bool parameter(Control id) { return id >= Control::Frequency && id <= Control::SpeakerGain; }

struct Range {
    float low, high, step;
    const wchar_t* format;
    bool log = false;
    float fraction(float v) const { return log ? normalized(v,low,high) : (v-low)/(high-low); }
    float at(float t) const { return log ? logarithmic(t,low,high) : low+t*(high-low); }
};

inline constexpr const wchar_t* rooms[] = {L"Listening room", L"Vocal booth", L"Wood studio", L"Concert hall"};

inline constexpr const char* channelNames[] = {"","L","R","C","SUB","RL","RR","SL","SR"};
struct Room : SoundRoom {
    bool enabled = false, edited = false;
    float lastWidth[2]{80,80};
    std::wstring name;
    const SoundRoom* active() const { return enabled ? this : nullptr; }
    float listenerBearing(int speaker) const;
    float aimOffset(int speaker) const;
    float listenerPitch(int speaker) const;
    float pitchOffset(int speaker) const { return aim.pitch_deg[speaker]-listenerPitch(speaker); }
    void setPitchOffset(int speaker, float degrees);
    static Room preset(int index);
    static Room load(const fs::path& path);
    std::string presetText() const;
    static Room parse(std::istream& in);
    fs::path save(const fs::path& folder) const;
};

struct Snapshot {
    Equalizer eq;
    Room room;
};

struct Hit {
    Control id = Control::None;
    int index = 0;
    bool operator==(Hit rhs) const { return id == rhs.id && index == rhs.index; }
};

struct Zone {
    Hit hit;
    Rect rect;
};

class Desk {
public:
    HWND window = nullptr;
    float dpi = 96;
    bool start(const fs::path& path);
    LRESULT message(UINT msg, WPARAM wp, LPARAM lp);

private:
    Canvas canvas;
    Audio audio;
    Equalizer eq = Equalizer::preset(0);
    Room room = Room::preset(0);
    std::deque<Snapshot> undo, redo;
    bool roomView = false;
    int inspector = 0, surface = LYRA_FRONT;
    RoomCamera camera;
    bool reflections = true;
    bool approximate = false;
    Waves waves;
    bool receivingRoom() const;
    Rect surfaceBox{};
    Point dragOffset{}, dragVector{};
    float dragSize = 0;
    Hit editing;
    std::wstring digits;
    size_t caret = 0;
    bool selectAll = false;
    void editSize(Hit hit);
    void sizeKey(WPARAM key);
    void sizeChar(wchar_t ch);
    void finishSize(bool accept, bool keepInvalid = false);
    void drawSize(Rect r);
    bool animating() const { return roomView && reflections && !IsIconic(window); }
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
    void outputBar();
    void outputMenu();
    std::vector<Equalizer> savedEq;
    std::vector<Room> savedRooms;
    ULONGLONG updateAt = 0, toastUntil = 0, wheelAt = 0;
    std::wstring toast;
    float width = 0, height = 0;
    Rect plot{};
    Point mouse{-1, -1}, origin{};
    Hit hover, pressed, lastWheel;
    bool changed = false;
    Rect dragTrack{};
    Control menu = Control::None;
    std::vector<Zone> zones;
    size_t popupStart = 0;
    std::vector<std::vector<Point>> traces;
    float plotMinHz = 20;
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
    void refresh() const { InvalidateRect(window, nullptr, FALSE); }
    void notify(const std::wstring& text);
    void remember();
    void commit(bool acoustic = false);
    void apply();
    void switchEq(Equalizer next);
    void open(const fs::path& path);
    void pick();
    void saveAs();
    void activate(Hit hit);
    void activate(Control id) { activate(Hit{id}); }
    void move(Point point);
    void wheel(float delta);
    void down(bool twice);
    void up();
    void add(float hz, float db);
    Hit hitAt(Point point) const;
    bool zone(Rect r, Control control, int index = 0);
    bool paint();
    void header();
    void graph();
    void calculateTraces();
    void controls();
    void roomPanel();
    void roomScene(float right);
    void wavefronts(int speaker, float phase, float intensity);
    void coverage(int speaker);
    void roomLighting(int face, int material);
    void drawModel(int index, int mirrorFace = -1);
    D2D1_VECTOR_3F lamp() const { return {room.width*.36f,room.depth*.42f,room.height-.14f}; }
    void surfaceMenu();
    void swatches(float x, float w, float row);
    void assign(int face, int material);
    void track(float x, float cy, float w, Control id, bool enabled, float neutral = 0);
    void popup();
    void slider(float x, float y, float w, Control id, std::wstring_view label, bool enabled);
    void slide();
    void adjust(Hit target, float steps);
    void icon(Control id, Point center, Color color);
    void button(Rect rect, Control id, std::wstring_view title = L"", bool enabled = true);
};

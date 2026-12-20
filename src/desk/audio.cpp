// SPDX-License-Identifier: GPL-2.0-or-later
#include "audio.h"
#include "app_routing.h"
#include <roapi.h>
#include "equalizer.h"
#include "effects.h"
#include "live_config.h"
#include "circuit.h"
#include "setup/diagnostics.h"
#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <future>
#include <optional>
#include <utility>

namespace {
struct Update {
    std::vector<Endpoint> targets;
    Equalizer eq;
    Effects effects;
    bool bypass = false;
    std::optional<SoundRoom> room;
    bool appRouting = false;
    bool claim = false;
    bool reload = false;
};
struct Result { bool connected; std::wstring error; };

template<class T> bool ready(std::future<T>& job)
{
    return job.valid() && job.wait_for(std::chrono::seconds(0))==std::future_status::ready;
}

bool sameDevice(const Endpoint& a,const Endpoint& b)
{
    return a.id==b.id && a.vb==b.vb && a.needsNameUpdate==b.needsNameUpdate && a.needsCableRepair==b.needsCableRepair &&
           a.attached==b.attached && a.normal==b.normal && a.name==b.name &&
           a.rate==b.rate && a.channels==b.channels && a.frontLR==b.frontLR && a.effectsOff==b.effectsOff;
}
}

struct Audio::State {
    Circuit circuit;
    live::Publisher publisher;
    bool rescanAfterSetup = false;
    std::future<Endpoints> scan;
    std::future<Result> publish;
    std::optional<Update> queued;
    std::wstring attaching;
    HANDLE driver = nullptr;
    ULONGLONG nextScan = 0;
    bool claim = false, routed = false, reload = false, appRouting = false;

    Result write(const Update& change)
    {
        try {
            const auto dir = live::configDirectory();
            if (change.targets.empty()) {
                live::restore(dir);
                circuit.disconnect();
                publisher = {};
                return {false,{}};
            }
            if (dir.empty()) return {false,L"Equalizer APO has no configuration folder. Check the device installation."};
            std::vector<std::wstring> ids;
            for (const auto& d : change.targets) ids.push_back(d.guid);
            const auto data = live::dataFolder();
            if (change.reload) circuit.reloadCorrection(data);
            const auto* room = change.room ? &*change.room : nullptr;
            const auto body = change.appRouting
                ? circuit.buildRouted(data,change.targets[0],change.targets[1],change.eq,change.bypass,room,true,change.effects)
                : circuit.build(data,change.targets,change.eq,change.bypass,room,{},nullptr,nullptr,true,true,change.effects);
            publisher.configure(dir,ids,body,change.claim);
            return {true,{}};
        } catch (const std::exception& e) { return {false,std::filesystem::path(e.what()).wstring()}; }
    }
    void start()
    {
        publish = std::async(std::launch::async,[this,change=std::move(*queued)] {
            if (FAILED(RoInitialize(RO_INIT_MULTITHREADED))) return Result{false,L"Could not initialize audio worker."};
            struct Apartment { ~Apartment() { RoUninitialize(); } } apartment;
            return write(change);
        });
        queued.reset();
    }
    ~State()
    {
        if (driver) CloseHandle(driver);
        if (publish.valid()) publish.wait();
        if (queued) write(*queued);
    }
};

Audio::Audio() : needsRoomUpdate(live::roomUpdateRequired()), state(std::make_unique<State>()) { scan(); }
Audio::~Audio() = default;
bool Audio::installing() const { return state->driver || state->rescanAfterSetup; }
bool Audio::updating() const { return state->publish.valid(); }

bool Audio::chosen(const Endpoint& output) const
{
    return std::find(selected.begin(),selected.end(),output.guid)!=selected.end();
}

bool Audio::canListen() const
{
    const auto* target = current();
    return !noSync && !installing() && connected && failure.empty() &&
           target && chosen(*target) && target->attached;
}

void Audio::watch(int index)
{
    monitored = index;
    const auto* device = current();
    if (!device || monitorInput.destination()!=device->id) monitorInput.stop();
    rate = device && device->rate>=8000 ? device->rate : 48000;
    monitor(device);
}

void Audio::select(int index)
{
    const auto& output = devices[index];
    const auto it = std::find(selected.begin(),selected.end(),output.guid);
    if (it!=selected.end()) {
        selected.erase(it);
        state->routed = true;
    } else if (output.effectsOff) {
        ShellExecuteW(nullptr,L"open",L"ms-settings:sound",nullptr,nullptr,SW_SHOWNORMAL);
        message = L"Turn on Device Default Effects under Audio enhancements, then refresh Outputs.";
    } else if (!output.attached) setup(index,true);
    else {
        selected.push_back(output.guid);
        state->claim = true;
        watch(index);
    }
}

void Audio::setOutputs(std::vector<std::wstring> guids,bool appRouting)
{
    state->appRouting = appRouting;
    selected = std::move(guids);
    state->claim = !selected.empty();
    if (selected.empty()) state->routed = true;
    if (!monitorInput.destination().empty() && (!current() || !chosen(*current()))) monitorInput.stop();
}

void Audio::disconnect()
{
    setOutputs({});
}

void Audio::setup(int index,bool attach)
{
    if (installing() || updating()) { message = L"Wait for the current output change to finish."; return; }
    const auto& output = devices[index];
    if (!attach && chosen(output)) { message = L"Deselect the output before disconnecting its audio component."; return; }
    runHelper(std::wstring(attach ? L"--attach " : L"--detach ")+output.guid);
    if (installing()) state->attaching = attach ? output.guid : L"";
}

void Audio::setupRouting(const Endpoint& music,const Endpoint& output)
{
    // Attach missing endpoints in one transaction without changing the
    // user's ordinary selection while Windows Audio restarts.
    if (installing() || updating()) return;
    runHelper(L"--route "+music.guid+L" "+output.guid);
}

void Audio::setupInput(const std::wstring& guid,bool attach)
{
    if (installing() || updating()) { message = L"Wait for the current device change to finish."; return; }
    runHelper(std::wstring(attach ? L"--attach-input " : L"--detach ")+guid);
}

void Audio::updateRoomDriver()
{
    if (!needsRoomUpdate || installing()) return;
    if (updating()) { message = L"Wait for the current output change to finish."; return; }
    runHelper(L"--ensure-engine");
}

void Audio::runHelper(const std::wstring& args)
{
    monitorInput.stop();
    if (noSync) { message = L"Audio setup is disabled in preview mode."; return; }
    wchar_t module[32768];
    GetModuleFileNameW(nullptr,module,32768);
    const auto path = std::filesystem::path(module).parent_path()/L"LyraLive.exe";
    SHELLEXECUTEINFOW run{sizeof run};
    run.fMask = SEE_MASK_NOCLOSEPROCESS|SEE_MASK_NOASYNC|SEE_MASK_FLAG_NO_UI;
    run.lpVerb = L"runas";
    run.lpFile = path.c_str();
    run.lpParameters = args.c_str();
    run.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&run)) {
        const auto code = GetLastError();
        if (code==ERROR_CANCELLED) message = L"Audio setup cancelled.";
        else setup::showError(GetActiveWindow(),setup::windowsError(L"Could not start the audio setup helper.\n"+path.native(),code));
        return;
    }
    state->driver = run.hProcess;
    setupExit = 0;
}

void Audio::reloadCorrection() { state->reload = true; }

void Audio::apply(const Equalizer& eq,bool bypass,const SoundRoom* room,const Effects& effects)
{
    if (bypass) monitorInput.stop();
    // A fresh scan after setup will apply the latest controls to the new
    // endpoints. Never publish to the old service while it is restarting.
    if (noSync || installing()) return;
    Update change;
    if (state->appRouting) {
        if (!current()) return;
        const lyra::routing::Path path(devices,inputs,current()->id);
        if (!path.attached() || !chosen(*path.music) || !chosen(*path.output)) return;
        change.appRouting = true;
        change.targets.reserve(2);
        change.targets.push_back(*path.music);
        change.targets.push_back(*path.output);
    } else {
        for (const auto& d : devices) if (d.physical() && chosen(d) && d.attached) change.targets.push_back(d);
        // On routing shutdown the saved outputs may all have disappeared.
        // Release the temporary pair even if none of those GUIDs is active.
        if (change.targets.empty() && (!state->routed || (!selected.empty() && !state->claim))) return;
    }
    state->routed = !change.targets.empty();
    change.bypass = bypass;
    change.effects = effects;
    if (!bypass && state->routed) {
        change.eq = eq;
        if (room && !needsRoomUpdate) change.room = *room;
    }
    change.claim = std::exchange(state->claim,false) || (state->queued && state->queued->claim);
    change.reload = std::exchange(state->reload,false) || (state->queued && state->queued->reload);
    state->queued = std::move(change);
    if (!updating()) state->start();
}

void Audio::scan()
{
    if (state->scan.valid() || state->driver) return;
    state->scan = std::async(std::launch::async,scanEndpoints);
    state->nextScan = GetTickCount64()+(state->appRouting ? 1000 : 5000);
}

bool Audio::tick(bool trackBeats)
{
    Meter::tick(trackBeats);
    if (!monitorInput.source().empty()) {
        if (!canListen()) monitorInput.stop();
        else if (auto error=monitorInput.poll(); !error.empty()) message = std::move(error);
    }
    if (ready(state->publish)) {
        auto result = state->publish.get();
        connected = result.connected;
        failure = std::move(result.error);
        if (state->queued) state->start();
        else if (!failure.empty()) message = failure;
    }
    if (state->driver) {
        if (WaitForSingleObject(state->driver,0)!=WAIT_OBJECT_0) return false;
        DWORD code = 1;
        GetExitCodeProcess(state->driver,&code);
        setupExit = code;
        CloseHandle(std::exchange(state->driver,nullptr));
        if (code && code!=ERROR_SUCCESS_REBOOT_REQUIRED) {
            state->attaching.clear();
            // Exit 1 follows the helper's own detailed error dialog.
            if (code==ERROR_CANCELLED) message = L"Audio setup cancelled.";
            else if (code==1) message = L"Audio setup failed. Retry to reopen the error report.";
            else if (code==ERROR_ELEVATION_REQUIRED || code==ERROR_INVALID_PARAMETER)
                setup::showError(GetActiveWindow(),setup::windowsError(L"LyraLive.exe could not start audio setup.",code));
            else setup::showError(GetActiveWindow(),L"Audio setup stopped unexpectedly.\nLyraLive.exe exit code: "+std::to_wstring(code));
        }
        if (state->scan.valid()) state->scan = {};
        needsRoomUpdate = live::roomUpdateRequired();
        if (!code || code==ERROR_SUCCESS_REBOOT_REQUIRED) {
            // Setup never starts during publication. Reopen the shared maps
            // and reload the saved correction on the first post-update write.
            state->circuit.disconnect();
            state->publisher = {};
            connected = false;
        }
        state->rescanAfterSetup = true;
        scan();
    }
    if (GetTickCount64()>=state->nextScan) scan();
    if (!ready(state->scan)) return false;
    Endpoints scanResult;
    try { scanResult = state->scan.get(); }
    catch (const std::exception&) {
        state->rescanAfterSetup = false;
        message = L"Windows audio devices unavailable.";
        return false;
    }
    if (!std::equal(scanResult.inputs.begin(),scanResult.inputs.end(),inputs.begin(),inputs.end(),sameDevice)) {
        inputs = std::move(scanResult.inputs);
        ++inputRevision;
        if (!monitorInput.source().empty() && std::none_of(inputs.begin(),inputs.end(),
              [&](const Endpoint& e){ return e.id==monitorInput.source(); })) {
            monitorInput.stop();
            message = L"Input disconnected. Listening stopped.";
        }
    }
    auto& next = scanResult.playback;
    // A service restart can leave every GUID and format unchanged while
    // invalidating the meter and both filters. Rebind after the new scan.
    if (!std::exchange(state->rescanAfterSetup,false) && state->attaching.empty() &&
        std::equal(next.begin(),next.end(),devices.begin(),devices.end(),sameDevice)) return false;
    auto previous = current() ? current()->guid : L"";
    devices = std::move(next);
    if (!state->attaching.empty()) {
        previous = std::exchange(state->attaching,{});
        auto it = std::find_if(devices.begin(),devices.end(),[&](const auto& d) {return d.guid==previous && d.attached;});
        if (it!=devices.end()) {
            if (!chosen(*it)) selected.push_back(it->guid);
            state->claim = true;
        } else message = L"Audio component not active. Enable device effects in Windows and refresh Outputs.";
    }
    auto it = std::find_if(devices.begin(),devices.end(),[&](const auto& d) {return d.physical() && d.guid==previous;});
    if (it==devices.end()) it = std::find_if(devices.begin(),devices.end(),[&](const auto& d) {return d.physical() && chosen(d);});
    if (it==devices.end()) it = std::find_if(devices.begin(),devices.end(),[](const auto& d) {return d.physical();});
    watch(it==devices.end() ? -1 : int(it-devices.begin()));
    return true;
}

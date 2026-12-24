// SPDX-License-Identifier: GPL-2.0-or-later
#include "view.h"
#include "dialog.h"
#include "circuit.h"
#include "live_config.h"

using namespace view;
using C = Control;
namespace {
enum Command { Reference, Begin, Continue, Skip, TogglePause, Resume, Cancel, Apply, Retest, Toggle, Forget };
constexpr int bands = int(hearing::frequencies.size());

bool adjusted(const hearing::Gains& gains) { return gains!=hearing::Gains{}; }

std::wstring frequency(int band)
{
    const int hz = hearing::frequencies[band];
    return hz<1000 ? std::to_wstring(hz)+L" Hz" : std::to_wstring(hz/1000)+L" kHz";
}
}

void Desk::HearingSession::reset()
{
    playback.stop();
    referenceReady = false;
    level = hearing::silenceDb;
    test = hearing::Test{};
    stage = saved ? Saved : Setup;
    gains = saved ? hearing::correction(saved->thresholds) : hearing::Gains{};
}

void Desk::HearingSession::playBand()
{
    level = hearing::silenceDb;
    bandReady = false;
    paused = false;
    if (test.done()) {
        gains = hearing::correction(test.thresholds());
        stage = Review;
        return;
    }
    stage = Testing;
    playback.playBand(endpoint,test.band(),test.ear());
}

bool Desk::personalCorrection() const
{
    const auto* output = audio.current();
    return output && hearingTest.endpoint==output->id && hearingTest.saved && hearingTest.saved->enabled;
}

void Desk::hearingTick()
{
    auto& s = hearingTest;
    const auto* output = audio.current();
    if (output && !hearing::supported(*output)) output = nullptr;
    if (output ? output->id!=s.endpoint : !s.endpoint.empty()) {
        s.endpoint = output ? output->id : L"";
        s.saved.reset();
        if (output) {
            try { s.saved = hearing::load(live::dataFolder(),*output); }
            catch (const std::exception&) { notify(L"Cannot read the hearing profile for this output."); }
        }
        s.reset();
        refresh();
    }
    if (!s.playback.busy()) return;
    if (!advanced || page!=hearingPage || !visibleDesk() || audio.installing() || menu!=C::None) {
        s.playback.stop();
        refresh();
        return;
    }
    const auto error = s.playback.poll();
    if (s.playback.busy()) {
        if (s.stage==HearingSession::Testing && !s.bandReady && s.playback.running()) {
            s.bandReady = true;
            refresh();
        }
        return;
    }
    if (!error.empty()) notify(error);
    else if (s.stage==HearingSession::Setup) s.referenceReady = true;
    refresh();
}

void Desk::hearingAction(int command)
{
    auto& s = hearingTest;
    using S = HearingSession;
    if (command==Cancel) { s.reset(); return; }
    const auto* output = audio.current();
    if (!advanced || page!=hearingPage || !output || output->id!=s.endpoint || !hearing::supported(*output) ||
        audio.installing()) return;
    if (s.stage==S::Testing) {
        if (command==TogglePause && s.playback.busy()) {
            s.paused = !s.paused;
            s.updateSound();
            return;
        }
        if (command==Continue && s.canContinue()) s.test.heard(s.level);
        else if (command==Skip && s.playback.busy()) s.test.skip();
        else if (command!=Resume || s.playback.busy()) return;
        s.playback.stop();
        s.playBand();
        return;
    }
    if (s.playback.busy()) return;
    if (command==Retest) {
        s.reset();
        s.stage = S::Setup;
        return;
    }
    if (command==Apply || command==Toggle || command==Forget) {
        auto next = s.saved;
        if (command==Apply) {
            if (s.stage!=S::Review || !adjusted(s.gains)) return;
            next = hearing::Profile{s.test.thresholds(),true};
        } else {
            if (s.stage!=S::Saved || !next) return;
            if (command==Toggle) next->enabled = !next->enabled;
            else {
                const auto requested = s.endpoint;
                if (!lyraDialog(window,L"Delete hearing profile?",L"This removes the results and personal correction for this output.",
                                L"Delete profile",DialogTone::Warning)) return;
                output = audio.current();
                if (!output || output->id!=requested || s.endpoint!=requested) return;
                next.reset();
            }
        }
        try { hearing::save(live::dataFolder(),*output,next); }
        catch (const std::exception&) { notify(L"Could not save hearing profile. Check folder permissions."); return; }
        s.saved = next;
        s.reset();
        audio.reloadCorrection();
        apply();
        return;
    }
    if (s.stage!=S::Setup) return;
    if (command==Reference) {
        s.referenceReady = false;
        try { s.playback.reference(s.endpoint,readHeadphoneCorrection(live::dataFolder())); }
        catch (const std::exception&) { notify(L"Cannot read headphone correction. Reapply or clear it before testing."); }
    } else if (command==Begin && s.referenceReady) s.playBand();
}

void Desk::hearingPanel()
{
    const auto& s = hearingTest;
    const auto& test = s.test;
    using S = HearingSession;
    const bool testing = s.stage==S::Testing, saved = s.stage==S::Saved;
    const bool results = saved || s.stage==S::Review;
    const auto* output = audio.current();
    const bool available = output && output->id==s.endpoint && !audio.installing();
    const bool busy = s.playback.busy();
    const bool ready = available && !busy;
    const float left = 34, right = width-34, split = std::clamp(width*.45f,446.f,580.f);
    const float w = split-left-32, bottom = height-94, center = (bottom+166)/2;
    const float x = split+29, table = right-x;
    canvas.text(L"Hearing test",box(left,124,w,34),21,white,600);
    canvas.text(L"Headphones + ears    /    Not a medical hearing test",box(left,157,w,24),14,muted);
    canvas.line({split,140},{split,bottom-10},border);
    auto text = [&](float y,std::wstring_view label,Color ink=view::soft) {
        canvas.text(label,box(left,y,w,24),14,ink,450);
    };
    auto heading = [&](std::wstring_view label) {
        canvas.text(label,box(left,center-118,w,42),25,white,600);
    };
    auto pair = [&](float y,int a,std::wstring_view first,bool firstOn,int b,std::wstring_view second,bool secondOn) {
        const float half = (w-12)/2;
        action(box(left,y,half,43),C::HearingAction,a,first,firstOn);
        Host::button(box(left+half+12,y,half,43),{C::HearingAction,b},second,ui::ButtonStyle::Primary,secondOn);
    };
    auto secondary = [&](int index,std::wstring_view label,int slot,bool enabled=true) {
        Host::button(box(left+slot*w/3,center+94,w/3,36),{C::HearingAction,index},label,ui::ButtonStyle::Quiet,enabled);
    };
    if (s.stage==S::Setup) {
        heading(L"Set a quiet reference");
        text(center-68,L"Wear headphones. Pause other audio and start low.");
        text(center-42,L"Play the reference until it sounds soft but clear.");
        text(center-16,L"Use the slider to find each sound’s quietest level.");
        pair(center+28,Reference,busy ? L"Playing…" : s.referenceReady ? L"Replay reference" : L"Play reference",ready,
             Begin,L"Start test",ready && s.referenceReady);
        if (busy || s.saved) secondary(Cancel,busy ? L"Stop" : L"Cancel",0);
        if (!busy && !s.saved) text(center+87,headphoneId.empty() ? L"7 bands per ear   ·   Take your time" :
                                    L"7 bands per ear   ·   Headphone EQ included",muted);
    } else if (testing) {
        const int done = test.completed();
        heading(std::wstring(test.ear() ? L"Right ear" : L"Left ear")+L"   /   "+frequency(test.band()));
        text(center-76,L"Band "+std::to_wstring(done+1)+L" of "+std::to_wstring(2*bands),muted);
        if (busy) {
            text(center-50,s.paused ? L"Paused. Resume to hear the selected level." :
                                     L"Move the slider until you can just hear the sound.",white);
            track(left,center-3,w,C::HearingLevel,true);
            canvas.text(L"Silent",box(left,center+14,w/3,22),13,muted);
            canvas.text(s.level==hearing::silenceDb ? L"Muted" : number(L"%.0f dB",s.level),
                        box(left+w/3,center+14,w/3,22),14,white,600,1);
            canvas.text(L"Reference",box(left+2*w/3,center+14,w/3,22),13,muted,450,2);
            pair(center+45,Skip,L"Skip band",available,Continue,L"Continue",available && s.canContinue());
            secondary(TogglePause,s.paused ? L"Resume sound" : L"Pause sound",0);
        } else {
            text(center-50,L"Paused. Resume to restart this band from silence.",white);
            Host::button(box(left,center+45,w,43),{C::HearingAction,Resume},L"Resume band",ui::ButtonStyle::Primary,available);
        }
        secondary(Cancel,L"Stop test",2);
    } else {
        const bool change = adjusted(s.gains);
        heading(saved ? (s.saved->enabled ? L"Personal correction on" : L"Personal correction off") : L"Your results");
        text(center-68,L"More negative means you heard a quieter sound.");
        text(center-42,change ? L"Personal EQ follows headphone correction." : L"No clear adjustment from the available readings.");
        const float trim = hearing::headroom(s.gains);
        if (trim>0) text(center-16,number(L"Shared preamp: −%.1f dB for boost headroom.",trim),muted);
        else text(center-16,L"Retest after changing headphone correction.",muted);
        if (saved) {
            pair(center+28,Retest,L"Retest",ready,Toggle,s.saved->enabled ? L"Turn off" : L"Turn on",ready);
            secondary(Forget,L"Delete profile",0,ready);
        } else {
            pair(center+28,Retest,L"Retest",ready,Apply,s.saved ? L"Replace profile" : L"Save & enable",ready && change);
            secondary(Cancel,L"Discard",0);
        }
    }
    const wchar_t* hint = !available ? L"Choose a stereo output below (22.05 kHz or higher)." :
        !results ? L"Keep volume fixed during the test. Stop if uncomfortable." :
        audio.noSync ? L"Preview only. Live EQ is disabled." :
        !audio.canListen() ? L"Select or set up this output below for live EQ." :
        bypass ? L"Processing bypassed. Turn on EQ to hear changes." :
        saved ? L"Saved locally for this output." : L"Only saved results change your sound.";
    text(bottom-32,hint,muted);

    canvas.text(L"Sensitivity",box(x,124,150,34),19,white,550);
    canvas.text(L"dB relative to the reference",box(x+152,124,table-152,34),13,muted,450,2);
    const auto& thresholds = saved ? s.saved->thresholds : test.thresholds();
    const float col = table/5, row = std::min(56.f,(bottom-241)/bands);
    constexpr const wchar_t* headers[] = {L"Band",L"Left",L"Right",L"EQ · L",L"EQ · R"};
    for (int i=0;i<5;++i) canvas.text(headers[i],box(x+i*col,169,col,29),13,muted,500,i ? 1 : 0);
    for (int i=0;i<bands;++i) {
        const float y = 201+i*row;
        const bool current = testing && test.band()==i;
        if (current) canvas.fill(box(x-10,y,table+20,row),accent,6,.07f);
        canvas.line({x,y},{right,y},border);
        canvas.text(frequency(i),box(x,y,col,row),14,current ? accent : soft,550);
        for (int ear=0;ear<2;++ear) {
            const int db = thresholds[ear][i];
            const bool valid = db!=hearing::missing, active = current && test.ear()==ear;
            const float cell = x+(1+ear)*col;
            const auto value = valid ? (db==hearing::floorDb ? L"≤" : L"")+std::to_wstring(db) : active ? L"…" : L"—";
            canvas.text(value,box(cell,y,col,row),15,active ? accent : valid ? white : muted,550,1);
            if (valid && db<0) canvas.fill(box(cell+10,y+row-5,(col-20)*db/hearing::floorDb,2),accent,1,.65f);
            const float gain = s.gains[ear][i];
            canvas.text(!results || !valid ? L"—" : gain!=0 ? number(L"%+.1f",gain) : L"0",
                        box(cell+2*col,y,col,row),14,results && gain!=0 ? accent : muted,500,1);
        }
    }
    canvas.text(L"Longer bar = more sensitive    ·    —  Not measured or unheard",box(x,204+bands*row,table,32),13,muted);
}

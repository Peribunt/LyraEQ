// SPDX-License-Identifier: GPL-2.0-or-later
#include <ui/ui.h>
#include <cmath>

// No Desk includes or audio components. A command is stable across frames and
// the optional index identifies a row, a tab, or a slider's stepper.
enum class Key { None, Tab, Divider, Dock, Filter, Clear, Level, Curve, Grid, Accent, Reset, Theme, Sample, Run };
using namespace ui;

class Gallery final : public Window<Key> {
    Workspace workspace;
    TextEditor filter{96};
    bool grid = true, smooth = true, joined = false, chooser = false;
    float level = .65f, scroll = 0;
    int selected = 0, tone = 0;
    Rect samples{}, picker{};
    Tween knob;
    static constexpr Color colors[] = {0x57dce9,0xc1a1ff,0xffa366};
    static constexpr const wchar_t* names[] = {L"Cyan",L"Violet",L"Ember"};
    static constexpr Command<Key> commands[] = {
        {{Key::Reset},L"Reset level",{'R',true}}, {{Key::Grid},L"Toggle grid",{'G',true}},
        {{Key::Curve},L"Change waveform",{'W',true}}, {{Key::Dock},L"Join or split panels",{'J',true}}
    };

public:
    Gallery()
    {
        accent=colors[tone];
        workspace.dock(1);
        workspace.dock(2,1,Dock::Right,.59f);
        workspace.dock(3,2);
        workspace.activate(2);
    }

    void compose() override
    {
        Layout page(inset(bounds(),20));
        Layout bar(page.top(38));
        button(bar.right(142),{Key::Dock},joined?L"Split panels":L"Join panels");
        canvas.text(L"Lyra UI   /   Playground",bar.rest(),20,white,600);
        page.top(16);
        label(page.bottom(28),L"Drag a divider to resize   ·   Tab to focus   ·   Enter to activate   ·   Ctrl+J to change layout");
        page.bottom(8);
        workspace.layout(page.rest(),14,280,250);
        workspace.visit([&](const DockPane& pane) {
            card(pane.bounds,10);
            Layout column(inset(pane.bounds,16));
            const auto strip=column.top(32);
            constexpr const wchar_t* titles[]={L"Controls",L"Signal",L"Samples"};
            for (int i=0;i<int(pane.tabs.size());++i) {
                const auto id=pane.tabs[i];
                action(cell(strip,i,int(pane.tabs.size()),1,6),Key::Tab,int(id),titles[id-1],true,id==pane.active);
            }
            column.top(16);
            clipped(column.rest(),[&]{
                if (pane.active==1) controls(column);
                if (pane.active==2) signal(column);
                if (pane.active==3) sampleList(column);
            });
        },[&](const DockSplit& split) {
            const auto r=split.divider;
            const bool hot=zone(r,Key::Divider,int(split.id),false);
            const float x=(r.left+r.right)/2, y=(r.top+r.bottom)/2;
            canvas.fill(box(x-1.5f,y-18,3,36),hot || pressed.id==Key::Divider ? accent : faint,2);
        });
        if (chooser) {
            beginOverlay();
            const auto x=picker.left, y=picker.bottom+5;
            card(box(x,y,widthOf(picker),110));
            for (int i=0;i<3;++i) menuItem(box(x+5,y+4+34*i,widthOf(picker)-10,34),{Key::Theme,i},names[i],i==tone);
        }
    }

    void controls(Layout column)
    {
        label(column.top(24),L"Accent");
        picker=column.top(34);
        combo(picker,{Key::Accent},names[tone],chooser);
        column.top(12);
        auto r=column.top(34);
        label(r,L"Smooth waveform");
        toggle(r,{Key::Curve},{r.right-42,r.top+6},knob,smooth);
        check(column.top(34),{Key::Grid},L"Show grid",grid);
        column.top(12);
        r=column.top(24);
        label(r,L"Level");
        canvas.text(std::to_wstring(int(std::round(100*level)))+L"%",r,14,white,600,2);
        r=column.top(44);
        sliderTrack(r.left,r.top+20,widthOf(r),Key::Level,level);
        column.top(12);
        Layout search(column.top(36));
        button(search.right(40),{Key::Clear},L"",ButtonStyle::Quiet,!filter.empty(),false,Icon::Close);
        field(search.rest(),{Key::Filter},filter,L"Find a command");
        column.top(6);
        int matches=0;
        for (int i=0;i<int(std::size(commands));++i) {
            if (!commands[i].matches(filter.text())) continue;
            button(column.top(31),{Key::Run,i},commands[i].label,ButtonStyle::Quiet);
            ++matches;
        }
        if (!matches) label(column.top(31),L"No matching commands");
    }

    float sample(int i) const
    {
        const float phase=float(i%72)/72;
        return level*(smooth ? std::sin(phase*6.2831853f) : 1-4*std::abs(phase-.5f));
    }
    void signal(Layout column)
    {
        canvas.text(smooth?L"Sine wave":L"Triangle wave",column.top(42),19,white,600);
        column.top(10);
        const auto caption=column.bottom(42);
        label(caption,L"Amplitude");
        canvas.text(std::to_wstring(int(std::round(100*level)))+L"%",caption,14,accent,600,2);
        progressBar(column.bottom(6),level);
        column.bottom(24);
        const auto plot=column.rest();
        canvas.fill(plot,background,7);
        if (grid) for (int i=1;i<8;++i) {
            const float x=plot.left+widthOf(plot)*i/8, y=plot.top+heightOf(plot)*i/8;
            canvas.line({x,plot.top},{x,plot.bottom},border);
            canvas.line({plot.left,y},{plot.right,y},i==4?faint:border);
        }
        float values[217];
        for (int i=0;i<217;++i) values[i]=sample(i+selected);
        draw::sparkline(canvas,plot,values,std::size(values),-1,1,accent,2);
    }
    void sampleList(Layout column)
    {
        const wchar_t* headings[]={L"Sample",L"Value"};
        tableRow(column.top(34),0,headings);
        samples=column.rest();
        list(samples,10000,32,scroll,[&](Rect r,int i){
            row(r,{Key::Sample,i},selected==i);
            const std::wstring cells[]={std::to_wstring(i),std::to_wstring(sample(i))};
            tableRow(r,i+1,cells);
        });
    }

    TextEditor* editorFor(Target hit) override { return hit.id==Key::Filter ? &filter : nullptr; }
    void activate(Target hit) override
    {
        if (hit.id==Key::Run) hit=commands[hit.index].target;
        switch (hit.id) {
        case Key::Dock:
            joined=!joined;
            workspace.dock(1,2,joined?Dock::Tab:Dock::Left,.41f);
            break;
        case Key::Tab: workspace.activate(hit.index); break;
        case Key::Reset: level=.65f; break;
        case Key::Clear: filter.clear(); focus={Key::Filter}; break;
        case Key::Level: level=std::clamp(level+hit.index*.05f,0.f,1.f); break;
        case Key::Curve: smooth=!smooth; break;
        case Key::Grid: grid=!grid; break;
        case Key::Accent: chooser=true; break;
        case Key::Theme: tone=hit.index; accent=colors[tone]; chooser=false; break;
        case Key::Sample: selected=hit.index; workspace.activate(2); break;
        default: break;
        }
        refresh();
    }
    void wheel(float delta) override
    {
        if (!chooser && workspace.pane(3)->active==3 && contains(samples,mouse)) { scroll-=delta*96; refresh(); }
    }
    void down(bool twice) override
    {
        if (chooser && !pick(mouse)) { chooser=false; refresh(); return; }
        Window::down(twice);
        move(mouse);
    }
    void move(Point p) override
    {
        Window::move(p);
        if (pressed.id==Key::Divider) workspace.resize(pressed.index,p);
        if (pressed==Target{Key::Level}) if (auto r=findRegion(pressed))
            level=std::clamp((p.x-r->rect.left)/widthOf(r->rect),0.f,1.f);
    }
    LRESULT message(UINT msg,WPARAM wp,LPARAM lp) override
    {
        if (msg==WM_KEYDOWN) {
            if (wp==VK_ESCAPE) { chooser=false; focus={}; refresh(); return 0; }
            if (!chooser) {
                if (auto command=shortcut(commands,Chord::current(wp))) { activate(command); return 0; }
                if (focus.id==Key::Level && (wp==VK_LEFT || wp==VK_RIGHT)) {
                    activate({Key::Level,wp==VK_LEFT?-1:1}); return 0;
                }
            }
        }
        return Window::message(msg,wp,lp);
    }
};

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int show)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Gallery demo;
    if (!demo.create(instance,{L"LyraUIGallery",L"Lyra UI",960,680,700,660})) return 1;
    return demo.run(show);
}

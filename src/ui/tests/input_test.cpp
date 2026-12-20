// SPDX-License-Identifier: GPL-2.0-or-later
#include <ui/commands.h>
#include <cassert>

using namespace ui;
enum class Key { None, Body, Action, Plot, Tab };

int main()
{
    Input<Key> input;
    input.beginInput(100);
    input.zone(box(0,0,100,100),Key::Body);
    input.zone(box(10,10,20,20),Key::Action,1);
    input.zone(box(30,10,20,20),Key::Action,2);
    constexpr Hit<Key> left{Key::Action,1},right{Key::Action,2};
    assert(input.pick({29,10})==left && input.pick({30,10})==right);
    input.mouse={28,11};
    input.press(left);
    input.mouse={35,11};
    assert(input.dragged(5) && !input.release(input.pick(input.mouse)));
    input.press(right);
    assert(input.release(input.pick(input.mouse))==right);
    input.beginOverlay();
    assert(!input.pick({35,11}));
    input.zone(box(0,0,80,80),Key::Plot,0,false);
    input.zone(box(10,10,20,20),Key::Tab,2);
    input.zone(box(40,10,20,20),Key::Tab,3);
    input.traverse(false);
    assert(input.focus.id==Key::Tab && input.focus.index==2);
    input.traverse(true);
    assert(input.focus.index==3);
    input.beginInput(200);
    input.zone(box(0,0,80,80),Key::Body);
    assert(!input.finishInput() && !input.focus);
    input.zone(box(4,4,12,12),Key::Action,1);
    input.zone(box(20,4,12,12),Key::Action,2);
    input.zone(box(36,4,12,12),Key::Action,1);
    input.traverse(true);
    assert(input.focus==left);
    input.traverse(true);
    assert(input.focus==right);
    input.traverse(true);
    assert(input.focus.id==Key::Body);

    Motion motion;
    Tween slide;
    motion.begin(1000);
    motion.sample(slide,0);
    motion.sample(slide,8,100);
    motion.begin(1050);
    assert(motion.sample(slide,8,100)==7);
    assert(motion.sample(slide,0,100)==7);
    motion.enabled=FALSE;
    motion.begin(1051);
    assert(motion.sample(slide,0,100)==0 && !motion.active);

    constexpr Command<Key> bindings[]={{left,L"Move left",{'L',true},false},{right,L"Move right",{'L',true,true}}};
    assert(!shortcut(bindings,{'L',true}));
    assert(shortcut(bindings,{'L',true,true})==right);
    assert(bindings[1].matches(L"RiG") && !bindings[0].matches(L"RiG"));
}

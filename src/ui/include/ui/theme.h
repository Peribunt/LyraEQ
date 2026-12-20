// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <ui/canvas.h>

namespace ui {
// A value, not a process-wide style. Copy once per window or override individual tokens.
struct Theme {
    Color background = 0x151514, panel = 0x20201f, raised = 0x30302e, border = 0x333331;
    Color white = 0xf7f6f2, soft = 0xc5c4c0, muted = 0x989894, faint = 0x61615e;
    Color accent = white;
    float radius = 6, bodySize = 13, tabSize = 14;
    int buttonWeight = 550;
};

struct Tween {
    float from = 0, value = 0, target = 0;
    ULONGLONG started = 0;
    bool initialized = false;
};
struct Indicator { Tween left, right; };

struct Motion {
    BOOL enabled = TRUE;
    bool active = false;
    ULONGLONG now = 0;
    void preferences() { SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&enabled,0); }
    void begin(ULONGLONG time = GetTickCount64()) { now = time; active = false; }

    // Reverse from the last displayed value; the target may change during a frame.
    float sample(Tween& t, float target, unsigned duration = 165)
    {
        if (!enabled || !t.initialized || !duration) {
            t = {target,target,target,now,true};
        } else if (target!=t.target) {
            t.from = t.value;
            t.target = target;
            t.started = now;
        }
        if (t.value!=target) {
            const float remaining = 1.f-float(now-t.started)/duration;
            if (remaining<=0) t.value = target;
            else {
                active = true;
                t.value = target+(t.from-target)*remaining*remaining*remaining;
            }
        }
        return t.value;
    }
};
}

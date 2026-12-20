// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "canvas.h"

namespace portrait {
struct Vec { float x,y,z; };
inline Vec operator+(Vec a,Vec b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
inline Vec operator*(Vec a,float k) { return {a.x*k,a.y*k,a.z*k}; }
inline float dot(Vec a,Vec b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
constexpr int pixels = 144;
using Bitmap = unsigned[pixels][pixels];
void render(Bitmap& image,Vec right,Vec down,Vec eye,Vec light,Headphones style);
}

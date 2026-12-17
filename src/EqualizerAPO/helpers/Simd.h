/*
    This file is part of EqualizerAPO, a system-wide equalizer.
    Copyright (C) 2026

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License along
    with this program; if not, write to the Free Software Foundation, Inc.,
    51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#pragma once

#include <cstddef>

class BiQuad;

enum class SimdLevel
{
	Scalar = 0,
	Sse2 = 1,
	Avx2 = 2,
	Avx512 = 3
};

// The selected level is initialized once. EAPO_SIMD_LEVEL can cap it to
// scalar/0, sse2/1, avx2/2 or avx512/3 for differential testing.
SimdLevel getSimdLevel();
const char* getSimdLevelName();

void scaleFloat(float* data, unsigned count, float factor);
void scaleCopyFloat(float* output, const float* input, unsigned count, float factor);
void fillFloat(float* output, unsigned count, float value);
void addFloat(float* output, const float* input, unsigned count);
void addConstantFloat(float* output, unsigned count, float value);
void addScaledFloat(float* output, const float* input, unsigned count, float factor);
bool anyAbsGreaterThanFloat(const float* input, unsigned count, float threshold = 1e-10f);

void deinterleave2Float(float* first, float* second, const float* input, unsigned frameCount);
void interleave2Float(float* output, const float* first, const float* second, unsigned frameCount);

// Recursive kernels operate across independent channels. State remains double.
void processBiQuad(float** output, float** input, unsigned frameCount, size_t channelCount, BiQuad* biquads);
void processIIR(float** output, float** input, unsigned frameCount, size_t channelCount,
	unsigned order, const double* a, const double* b, double b0, double* x, double* y);

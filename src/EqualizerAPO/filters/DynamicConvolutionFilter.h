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

#include <string>
#include <vector>

#include "IFilter.h"
#include "../../engine/room_materials.h"

struct ROOM_PARAMS_SHARED;

#pragma AVRT_VTABLES_BEGIN
class DynamicConvolutionFilter : public IFilter
{
public:
	DynamicConvolutionFilter(float dryGainLinear, const acoustics::SurfaceOverrides& surfaces, int fullRange, bool media);
	virtual ~DynamicConvolutionFilter();
	bool getInPlace() override { return true; }
	bool getSelectChannels() override { return true; }
	std::vector<std::wstring> initialize(float sampleRate, unsigned maxFrameCount, std::vector<std::wstring> channelNames) override;
	void process(float** output, float** input, unsigned frameCount) override;

private:
	struct Engine;

	void cleanup();

	Engine* engine;
	acoustics::SurfaceOverrides surfaces;
	int fullRange;
	float dryGain;
	unsigned channelCount;
	bool directStereoMode;
	bool media;
	unsigned leftInputChannel;
	unsigned rightInputChannel;

	void* fileHandle;
	void* mappingHandle;
	void* sharedView;
	ROOM_PARAMS_SHARED* sharedHeader;
};
#pragma AVRT_VTABLES_END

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

#include "stdafx.h"
#include <cmath>
#include <new>

#include "helpers/LogHelper.h"
#include "helpers/MemoryHelper.h"
#include "DynamicConvolutionFilter.h"
#include "DynamicConvolutionFilterFactory.h"

using namespace std;

vector<IFilter*> DynamicConvolutionFilterFactory::createFilter(const wstring& configPath, wstring& command, wstring& parameters)
{
	(void)configPath;

	if (command == L"DynamicConvolution")
	{
		wstring value = parameters;
		while (!value.empty() && iswspace(value.front()))
			value.erase(value.begin());
		while (!value.empty() && iswspace(value.back()))
			value.pop_back();

		// Only fixed locations are selectable; never accept a path from config.
		constexpr wchar_t profile[] = L" profile=";
		const size_t profilePos = value.find(profile);
		const bool media = profilePos != wstring::npos;
		if (media)
		{
			if (value.compare(profilePos, wstring::npos, L" profile=media") != 0)
			{
				LogF(L"Invalid room profile: %s", parameters.c_str());
				return {};
			}
			value.resize(profilePos);
		}

		// A missing suffix leaves all six surfaces under shared-memory control.
		acoustics::SurfaceOverrides surfaces{};
		constexpr wchar_t prefix[] = L" surfaces=";
		const size_t suffix = value.find(prefix);
		if (suffix != wstring::npos)
		{
			const wchar_t* next = value.c_str() + suffix + std::size(prefix) - 1;
			for (int face = 0; face < LYRA_SURFACES; ++face)
			{
				wchar_t* end;
				const long id = wcstol(next, &end, 10);
				if (end == next || (id != 0 && (id < LYRA_BRICK || id >= LYRA_MATERIAL_COUNT))
					|| *end != (face + 1 == LYRA_SURFACES ? L'\0' : L','))
				{
					LogF(L"Invalid room surfaces: %s", parameters.c_str());
					return {};
				}
				surfaces[face] = id;
				next = end + 1;
			}
			value.resize(suffix);
		}

		int fullRange = 2; // No layout suffix: Studio's stereo pair plus low-passed woofers.
		constexpr wchar_t layout[] = L" speakers=";
		const size_t pos = value.find(layout);
		if (pos != wstring::npos)
		{
			wchar_t* end;
			const long count = wcstol(value.c_str() + pos + std::size(layout) - 1, &end, 10);
			if (*end || count < 1 || count > LYRA_MAX_SPEAKERS)
			{
				LogF(L"Invalid room speaker count: %s", parameters.c_str());
				return {};
			}
			fullRange = count;
			value.resize(pos);
		}

		float dryGainLinear = 0.0f;
		if (!value.empty())
		{
			bool parsed = false;
			size_t position = 0;
			while (position < value.size())
			{
				wchar_t* end = NULL;
				const wchar_t* start = value.c_str() + position;
				double dryDb = wcstod(start, &end);
				if (end != start && isfinite(dryDb))
				{
					if (dryDb < -60.0)
						dryDb = -60.0;
					if (dryDb > 6.0)
						dryDb = 6.0;
					dryGainLinear = (float)pow(10.0, dryDb / 20.0);
					parsed = true;
					break;
				}
				while (position < value.size() && !iswspace(value[position]))
					position++;
				while (position < value.size() && iswspace(value[position]))
					position++;
			}
			if (!parsed && value != L"LyraEQRoom")
				LogF(L"Invalid DynamicConvolution original mix level: %s", parameters.c_str());
		}

		void* mem = MemoryHelper::alloc(sizeof(DynamicConvolutionFilter));
		if (mem != NULL)
		{
			DynamicConvolutionFilter* filter = new(mem) DynamicConvolutionFilter(dryGainLinear, surfaces, fullRange, media);
			return vector<IFilter*>(1, filter);
		}
	}

	return vector<IFilter*>(0);
}

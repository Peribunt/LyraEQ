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
			DynamicConvolutionFilter* filter = new(mem) DynamicConvolutionFilter(dryGainLinear);
			return vector<IFilter*>(1, filter);
		}
	}

	return vector<IFilter*>(0);
}

/*
    This file is part of EqualizerAPO, a system-wide equalizer.
    Copyright (C) 2014  Jonas Thedering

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
#include <algorithm>
#if defined(_M_IX86) || defined(_M_X64)
#include <immintrin.h>
#endif

#include "FilterEngine.h"
#include "helpers/MemoryHelper.h"
#include "helpers/Simd.h"
#include "FilterConfiguration.h"

using namespace std;

FilterConfiguration::FilterConfiguration(FilterEngine* engine, const vector<FilterInfo*>& filterInfos, unsigned allChannelCount)
{
	this->allChannelCount = allChannelCount;
	realChannelCount = engine->getRealChannelCount();
	outputChannelCount = engine->getOutputChannelCount();
	unsigned maxFrameCount = engine->getMaxFrameCount();

	allSamples = (float**)MemoryHelper::alloc(allChannelCount * sizeof(float*));
	for (size_t i = 0; i < allChannelCount; i++)
		allSamples[i] = (float*)MemoryHelper::alloc(maxFrameCount * sizeof(float));
	allSamples2 = (float**)MemoryHelper::alloc(allChannelCount * sizeof(float*));
	for (size_t i = 0; i < allChannelCount; i++)
		allSamples2[i] = (float*)MemoryHelper::alloc(maxFrameCount * sizeof(float));
	currentSamples = (float**)MemoryHelper::alloc(allChannelCount * sizeof(float*));
	currentSamples2 = (float**)MemoryHelper::alloc(allChannelCount * sizeof(float*));

	filterCount = (unsigned)filterInfos.size();
	this->filterInfos = (FilterInfo**)MemoryHelper::alloc(filterCount * sizeof(FilterInfo*));
	for (size_t i = 0; i < filterCount; i++)
		this->filterInfos[i] = filterInfos[i];
}

FilterConfiguration::~FilterConfiguration()
{
	MemoryHelper::free(currentSamples2);
	MemoryHelper::free(currentSamples);

	for (size_t i = 0; i < allChannelCount; i++)
		MemoryHelper::free(allSamples2[i]);
	MemoryHelper::free(allSamples2);

	for (size_t i = 0; i < allChannelCount; i++)
		MemoryHelper::free(allSamples[i]);
	MemoryHelper::free(allSamples);

	for (size_t i = 0; i < filterCount; i++)
	{
		filterInfos[i]->filter->~IFilter();
		MemoryHelper::free(filterInfos[i]->filter);
		if (filterInfos[i]->inChannels != NULL)
			MemoryHelper::free(filterInfos[i]->inChannels);
		if (filterInfos[i]->outChannels != NULL)
			MemoryHelper::free(filterInfos[i]->outChannels);
		MemoryHelper::free(filterInfos[i]);
	}
	MemoryHelper::free(filterInfos);
}

#pragma AVRT_CODE_BEGIN
void FilterConfiguration::read(float* input, unsigned frameCount)
{
#define DEINTERLEAVE_MACRO(ccount)\
	{\
		for (size_t c = 0; c < ccount; c++)\
		{\
			float* sampleChannel = allSamples[c];\
			float* i2 = input + c;\
			for (size_t i = 0; i < frameCount; i++)\
			{\
				sampleChannel[i] = i2[i * ccount];\
			}\
		}\
	}

	switch (realChannelCount)
	{
	case 1:
		memcpy(allSamples[0], input, frameCount * sizeof(float));
		break;
	case 2:
		deinterleave2Float(allSamples[0], allSamples[1], input, frameCount);
		break;
	default:
		DEINTERLEAVE_MACRO(realChannelCount)
	}
}

void FilterConfiguration::read(float** input, unsigned frameCount)
{
	for (unsigned c = 0; c < realChannelCount; c++)
		memcpy(allSamples[c], input[c], frameCount * sizeof(float));
}

void FilterConfiguration::process(unsigned frameCount)
{
	for (unsigned c = realChannelCount; c < allChannelCount; c++)
		memset(allSamples[c], 0, frameCount * sizeof(float));

	// for real mono input and >= stereo output, upmix to stereo as the Windows audio system would do automatically if no APO was present
	if (realChannelCount == 1 && outputChannelCount >= 2)
		memcpy(allSamples[1], allSamples[0], frameCount * sizeof(float));

	for (size_t i = 0; i < filterCount; i++)
	{
		FilterInfo* filterInfo = filterInfos[i];
		for (size_t j = 0; j < filterInfo->inChannelCount; j++)
			currentSamples[j] = allSamples[filterInfo->inChannels[j]];
		if (filterInfo->inPlace)
		{
			for (size_t j = 0; j < filterInfo->outChannelCount; j++)
				currentSamples2[j] = allSamples[filterInfo->outChannels[j]];
		}
		else
		{
			for (size_t j = 0; j < filterInfo->outChannelCount; j++)
				currentSamples2[j] = allSamples2[filterInfo->outChannels[j]];
		}

		filterInfo->filter->process(currentSamples2, currentSamples, frameCount);

		if (!filterInfo->inPlace)
		{
			for (size_t j = 0; j < filterInfo->outChannelCount; j++)
				swap(allSamples[filterInfo->outChannels[j]], allSamples2[filterInfo->outChannels[j]]);
			swap(currentSamples, currentSamples2);
		}
	}
}

unsigned FilterConfiguration::doTransition(FilterConfiguration* nextConfig, unsigned frameCount, unsigned transitionCounter, unsigned transitionLength)
{
	float** currentSamples = allSamples;
	float** nextSamples = nextConfig->allSamples;

	constexpr unsigned transitionChunkSize = 64;
	float factors[transitionChunkSize];
	float inverseFactors[transitionChunkSize];
#if defined(_M_IX86) || defined(_M_X64)
	const SimdLevel simdLevel = getSimdLevel();
#endif

	for (unsigned f = 0; f < frameCount;)
	{
		unsigned chunkFrameCount = min(transitionChunkSize, frameCount - f);
		for (unsigned i = 0; i < chunkFrameCount; i++)
		{
			float factor = 0.5f * (1.0f - cos((transitionCounter + i) * (float)M_PI / transitionLength));
			if (transitionCounter + i >= transitionLength)
				factor = 1.0f;
			factors[i] = factor;
			inverseFactors[i] = 1.0f - factor;
		}

		for (unsigned c = 0; c < outputChannelCount; c++)
		{
			unsigned i = 0;
#if defined(_M_IX86) || defined(_M_X64)
			if (simdLevel >= SimdLevel::Avx2)
			{
				for (; i + 8 <= chunkFrameCount; i += 8)
				{
					__m256 nextFactor = _mm256_loadu_ps(factors + i);
					__m256 currentFactor = _mm256_loadu_ps(inverseFactors + i);
					__m256 current = _mm256_loadu_ps(currentSamples[c] + f + i);
					__m256 next = _mm256_loadu_ps(nextSamples[c] + f + i);
					__m256 result = _mm256_add_ps(_mm256_mul_ps(current, currentFactor), _mm256_mul_ps(next, nextFactor));
					_mm256_storeu_ps(currentSamples[c] + f + i, result);
				}
			}
			if (simdLevel >= SimdLevel::Sse2)
			{
				for (; i + 4 <= chunkFrameCount; i += 4)
				{
					__m128 nextFactor = _mm_loadu_ps(factors + i);
					__m128 currentFactor = _mm_loadu_ps(inverseFactors + i);
					__m128 current = _mm_loadu_ps(currentSamples[c] + f + i);
					__m128 next = _mm_loadu_ps(nextSamples[c] + f + i);
					__m128 result = _mm_add_ps(_mm_mul_ps(current, currentFactor), _mm_mul_ps(next, nextFactor));
					_mm_storeu_ps(currentSamples[c] + f + i, result);
				}
			}
#endif
			for (; i < chunkFrameCount; i++)
				currentSamples[c][f + i] = currentSamples[c][f + i] * inverseFactors[i] + nextSamples[c][f + i] * factors[i];
		}

		f += chunkFrameCount;
		transitionCounter += chunkFrameCount;
	}

	return transitionCounter;
}

void FilterConfiguration::write(float* output, unsigned frameCount)
{
#define INTERLEAVE_MACRO(ccount)\
	for (size_t c = 0; c < ccount; c++)\
	{\
		float* sampleChannel = allSamples[c];\
		float* o2 = output + c;\
		for (unsigned i = 0; i < frameCount; i++)\
		{\
			o2[i * ccount] = sampleChannel[i];\
		}\
	}

	switch (outputChannelCount)
	{
	case 1:
		memcpy(output, allSamples[0], frameCount * sizeof(float));
		break;
	case 2:
		interleave2Float(output, allSamples[0], allSamples[1], frameCount);
		break;
	default:
		INTERLEAVE_MACRO(outputChannelCount)
	}
}

void FilterConfiguration::write(float** output, unsigned frameCount)
{
	for (unsigned i = 0; i < outputChannelCount; i++)
		memcpy(output[i], allSamples[i], frameCount * sizeof(float));
}
#pragma AVRT_CODE_END

bool FilterConfiguration::isEmpty()
{
	return filterCount == 0;
}

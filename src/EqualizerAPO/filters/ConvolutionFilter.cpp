/*
	This file is part of EqualizerAPO, a system-wide equalizer.
	Copyright (C) 2015  Jonas Thedering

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
#include <cmath>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define ENABLE_SNDFILE_WINDOWS_PROTOTYPES 1
#include <sndfile.h>
#include <fftw3.h>

#include "helpers/LogHelper.h"
#include "helpers/MemoryHelper.h"
#include "helpers/Simd.h"
#include "ConvolutionFilter.h"

using namespace std;

ConvolutionFilter::ConvolutionFilter(wstring filename)
{
	this->filename = filename;
	filters = NULL;
	sampleRate = 0;
	channelCount = 0;
	useHybridFilters = false;
	initializedFilterCount = 0;
	internalFrameCount = 0;
	inputBuffer = NULL;
	outputBuffer = NULL;
	maxFrameCount = 0;
	beforeFirstProcess = false;
}

ConvolutionFilter::~ConvolutionFilter()
{
	cleanup();
}

vector<wstring> ConvolutionFilter::initialize(float sampleRate, unsigned maxFrameCount, vector<wstring> channelNames)
{
	cleanup();

	this->sampleRate = sampleRate;
	this->maxFrameCount = maxFrameCount;
	channelCount = (unsigned)channelNames.size();
	beforeFirstProcess = true;

	initializeFilters(maxFrameCount);

	return channelNames;
}

#pragma AVRT_CODE_BEGIN
void ConvolutionFilter::process(float** output, float** input, unsigned frameCount)
{
	if (filters == NULL)
		return;

	if (beforeFirstProcess && frameCount != maxFrameCount)
	{
		// should hopefully not happen, but happens with merged Bluetooth devices on Windows 11
		cleanup();
		initializeFilters(frameCount);
	}

	// only allow reinitialization before first process call
	beforeFirstProcess = false;

	if (filters == NULL || internalFrameCount == 0)
		return;

	for (unsigned i = 0; i < channelCount; i++)
	{
		float* inputChannel = input[i];
		float* outputChannel = output[i];
		unsigned remaining = frameCount;

		// Full blocks are processed directly in place. Only a trailing partial
		// block needs the zero-padded staging buffers.
		while (remaining >= internalFrameCount)
		{
			if (useHybridFilters)
			{
				hcProcessDual(&((HConvDual*)filters)[i], inputChannel, outputChannel);
			}
			else
			{
				HConvSingle* filter = &((HConvSingle*)filters)[i];
				hcPutSingle(filter, inputChannel);
				hcProcessSingle(filter);
				hcGetSingle(filter, outputChannel);
			}

			inputChannel += internalFrameCount;
			outputChannel += internalFrameCount;
			remaining -= internalFrameCount;
		}

		if (remaining > 0)
		{
			memcpy(inputBuffer, inputChannel, remaining * sizeof(float));
			memset(inputBuffer + remaining, 0, (internalFrameCount - remaining) * sizeof(float));

			if (useHybridFilters)
			{
				hcProcessDual(&((HConvDual*)filters)[i], inputBuffer, outputBuffer);
			}
			else
			{
				HConvSingle* filter = &((HConvSingle*)filters)[i];
				hcPutSingle(filter, inputBuffer);
				hcProcessSingle(filter);
				hcGetSingle(filter, outputBuffer);
			}

			memcpy(outputChannel, outputBuffer, remaining * sizeof(float));
		}
	}
}
#pragma AVRT_CODE_END

void ConvolutionFilter::cleanup()
{
	if (filters != NULL)
	{
		for (unsigned i = 0; i < initializedFilterCount; i++)
		{
			if (useHybridFilters)
				hcCloseDual(&((HConvDual*)filters)[i]);
			else
				hcCloseSingle(&((HConvSingle*)filters)[i]);
		}

		MemoryHelper::free(filters);
		filters = NULL;
	}

	initializedFilterCount = 0;
	useHybridFilters = false;
	internalFrameCount = 0;

	if (inputBuffer != NULL)
	{
		MemoryHelper::free(inputBuffer);
		inputBuffer = NULL;
	}
	if (outputBuffer != NULL)
	{
		MemoryHelper::free(outputBuffer);
		outputBuffer = NULL;
	}
}

void ConvolutionFilter::initializeFilterBank(float** impulseResponses, unsigned impulseResponseChannelCount, unsigned impulseResponseLength, unsigned frameCount)
{
	if (frameCount == 0 || impulseResponseChannelCount == 0)
		return;

	// Minimize the per-block complex MAC cost 2*M*S + (H - 2*M*S)/M of the
	// dual partition (S = short frame count, M = long/short ratio, H = IR
	// length). The optimum is M = sqrt(H / (2*S)).
	unsigned steps = (unsigned)llround(sqrt((double)impulseResponseLength / (2.0 * frameCount)));
	if (steps < 2)
		steps = 2;
	while (steps > 2 && 2ull * steps * frameCount >= impulseResponseLength)
		steps--;

	// A single filter only runs one FFT stage per callback and wins for short
	// responses; the dual partition pays for a second (long) FFT stage and only
	// wins once the response exceeds roughly this many short frames. The
	// crossover is lower when the complex MAC runs slower.
	unsigned minimumBlocks;
	const SimdLevel simdLevel = getSimdLevel();
	if (simdLevel == SimdLevel::Scalar)
		minimumBlocks = 22;
	else if (simdLevel == SimdLevel::Sse2)
		minimumBlocks = 28;
	else
		minimumBlocks = 60;

	const unsigned longFrameCount = frameCount * steps;
	useHybridFilters = (unsigned long long)impulseResponseLength > (unsigned long long)minimumBlocks * frameCount
		&& 2ull * longFrameCount < impulseResponseLength;
	internalFrameCount = frameCount;

	size_t filterSize = useHybridFilters ? sizeof(HConvDual) : sizeof(HConvSingle);
	filters = MemoryHelper::alloc(filterSize * channelCount);
	if (filters == NULL)
		return;

	memset(filters, 0, filterSize * channelCount);
	inputBuffer = (float*)MemoryHelper::alloc(internalFrameCount * sizeof(float));
	outputBuffer = (float*)MemoryHelper::alloc(internalFrameCount * sizeof(float));
	if (inputBuffer == NULL || outputBuffer == NULL)
	{
		cleanup();
		return;
	}

	memset(inputBuffer, 0, internalFrameCount * sizeof(float));
	memset(outputBuffer, 0, internalFrameCount * sizeof(float));

	for (unsigned i = 0; i < channelCount; i++)
	{
		float* impulseResponse = impulseResponses[i % impulseResponseChannelCount];
		if (useHybridFilters)
			hcInitDual(&((HConvDual*)filters)[i], impulseResponse, impulseResponseLength, frameCount, longFrameCount);
		else
			hcInitSingle(&((HConvSingle*)filters)[i], impulseResponse, impulseResponseLength, frameCount, 1);
		initializedFilterCount++;
	}
}

void ConvolutionFilter::initializeFilters(unsigned frameCount)
{
	SF_INFO info;

	SNDFILE* inFile = sf_wchar_open(filename.c_str(), SFM_READ, &info);
	if (inFile == NULL)
	{
		LogF(L"Error while reading impulse response file: %S", sf_strerror(inFile));
	}
	else if (abs(sampleRate - info.samplerate) > 1.0f)
	{
		LogF(L"Impulse response sample rate (%d Hz) does not match device sample rate (%f Hz)", info.samplerate, sampleRate);
		sf_close(inFile);
	}
	else
	{
		TraceF(L"Convolving using impulse response file %s", filename.c_str());
		unsigned fileChannelCount = info.channels;
		unsigned fileFrameCount = (unsigned)info.frames;

		float* interleavedBuf = new float[fileFrameCount * fileChannelCount];

		sf_count_t numRead = 0;
		while (numRead < fileFrameCount)
			numRead += sf_readf_float(inFile, interleavedBuf + numRead * fileChannelCount, fileFrameCount - numRead);

		sf_close(inFile);
		inFile = NULL;

		float** bufs = new float* [fileChannelCount];
		for (unsigned i = 0; i < fileChannelCount; i++)
		{
			float* buf = new float[fileFrameCount];
			float* p = interleavedBuf + i;
			for (unsigned j = 0; j < fileFrameCount; j++)
			{
				buf[j] = p[j * fileChannelCount];
			}

			bufs[i] = buf;
		}

		fftwf_make_planner_thread_safe();
		initializeFilterBank(bufs, fileChannelCount, fileFrameCount, frameCount);

		for (unsigned i = 0; i < fileChannelCount; i++)
		{
			delete[] bufs[i];
		}
		delete[] bufs;
		delete[] interleavedBuf;
	}
}

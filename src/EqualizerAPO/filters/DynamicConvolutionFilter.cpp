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
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <thread>
#include <vector>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <fftw3.h>

#include "libHybridConv-0.1.1/libHybridConv_eapo.h"
#include "helpers/LogHelper.h"
#include "helpers/MemoryHelper.h"
#include "helpers/Simd.h"
#include "DynamicConvolutionFilter.h"
#include "../../engine/room_geometry.h"
#include "ReflectionDiffuser.h"

using namespace std;

namespace
{
	const int ROOM_PARAMS_VERSION = 2;
	const size_t ROOM_PARAMS_BYTES = 512;
	const int ROOM_BAND_COUNT = 7;
	const int EARLY_MAX_ORDER = 4;
	const int MAX_IMAGE_CELLS = 129;
	// One material combo per image cell (90 unique surface-bounce tuples for
	// order <= 4); reserve room for every cell so lookup can never drop one.
	const int MATERIAL_COMBOS = MAX_IMAGE_CELLS;
	const int MATERIAL_KERNEL_BINS = 128;
	const int MATERIAL_KERNEL_HALF_BASE = 12;
	const int MATERIAL_MAX_HALF = 24;
	const int MATERIAL_MAX_KERNEL_LEN = MATERIAL_MAX_HALF * 2 + 1;
	const unsigned CONTROL_BLOCK = 64;
	const int MATERIAL_HISTORY_LEN = MATERIAL_MAX_KERNEL_LEN - 1;
	const int MATERIAL_WINDOW_LEN = MATERIAL_HISTORY_LEN + CONTROL_BLOCK;
	const double BAND_CENTERS_HZ[ROOM_BAND_COUNT] = { 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0 };
	const int HEAD_KERNEL_BINS = 64;
	const int HEAD_MAX_HALF = 16;
	const int PINNA_KERNEL_BINS = 256;
	const int PINNA_MAX_HALF = 32;
	const int DIRECT_KERNEL_MAX_LEN = 128;
	const unsigned DIRECT_HISTORY_SIZE = 128;
	const unsigned DIRECT_HISTORY_MASK = DIRECT_HISTORY_SIZE - 1;
	const double PINNA_FRONT_HZ = 4800.0;
	const double PINNA_REAR_HZ = 9500.0;
	const double PINNA_FRONT_GAIN_DB = 1.5;
	const double PINNA_REAR_GAIN_DB = 1.2;
	const double PINNA_FRONT_LOG_WIDTH = 0.28;
	const double PINNA_REAR_LOG_WIDTH = 0.24;
	const int ROOM_MAIN_SPEAKERS = 2;
	const int ROOM_EXTRA_SPEAKERS = 4;
	const int ROOM_SPEAKERS = ROOM_MAIN_SPEAKERS + ROOM_EXTRA_SPEAKERS;
	static_assert(ROOM_SPEAKERS == LYRA_MAX_SPEAKERS, "Desk layout exceeds shared speaker slots");
	const int ROOM_EARS = 2;
	const int ROOM_TAIL_CHANNELS = ROOM_SPEAKERS * ROOM_EARS;
	const int FDN_LINES = 8;
	const double ROOM_PI = 3.14159265358979323846;
	const double EAR_TO_EAR_M = 0.175;
	const double SPEAKER_DIRECTIVITY = 0.5;
	const double SOUND_SPEED_20C = 343.215;
	const double GEOMETRY_TAU_SEC = 0.008;
	const double PATH_TAU_SEC = 0.006;
	const double FDN_TAU_SEC = 0.020;
	const unsigned EAR_HISTORY_SIZE = 256;
	const unsigned EAR_HISTORY_MASK = EAR_HISTORY_SIZE - 1;
	const float ROOM_FADE_SECONDS = 0.100f;
	const float FDN_INPUT_BASE = 0.80f;
	const double HEAD_BASE_ATTENUATION_DB = 1.5;
	const double HEAD_HF_ATTENUATION_DB = 11.0;
	const double EAR_BASE_MIX = 0.12;
	const int BINAURAL_AMOUNT_STEPS = 101;
}

struct ROOM_SPEAKER_SHARED
{
	volatile FLOAT X;
	volatile FLOAT Y;
	volatile FLOAT Z;
	volatile FLOAT GainDb;
	volatile LONG Polarity;
};

struct ROOM_PARAMS_SHARED
{
	volatile LONG Version;
	volatile LONG Sequence;
	volatile LONG Ready;
	volatile FLOAT RoomPreampDb;
	volatile FLOAT RoomWidth;
	volatile FLOAT RoomDepth;
	volatile FLOAT RoomHeight;
	volatile FLOAT TemperatureC;
	volatile LONG ReflectionOrder;
	volatile FLOAT MaxReflectionTimeMs;
	volatile FLOAT ListenerX;
	volatile FLOAT ListenerY;
	volatile FLOAT ListenerFacingDeg;
	ROOM_SPEAKER_SHARED Speaker[ROOM_MAIN_SPEAKERS];
	volatile FLOAT LeftWallAbsorption[ROOM_BAND_COUNT];
	volatile FLOAT FloorAbsorption[ROOM_BAND_COUNT];
	volatile FLOAT CeilingAbsorption[ROOM_BAND_COUNT];
	volatile FLOAT RightWallAbsorption[ROOM_BAND_COUNT];
	volatile FLOAT FrontWallAbsorption[ROOM_BAND_COUNT];
	volatile FLOAT BackWallAbsorption[ROOM_BAND_COUNT];
	ROOM_SPEAKER_SHARED ExtraSpeaker[ROOM_EXTRA_SPEAKERS];
	volatile LONG ExtraSpeakerCount;
	volatile FLOAT WooferLowpassHz;
	volatile FLOAT PreDelayMs;
	volatile FLOAT EarlyGainDb;
	volatile FLOAT TailGainDb;
	volatile FLOAT Clarity;
	volatile FLOAT HfDampingDb;
	volatile FLOAT TailDecayScale;
	volatile FLOAT WetWidth;
	volatile FLOAT BassMonoHz;
	volatile FLOAT DuckingDb;
	volatile FLOAT PresenceDuckDb;
	volatile LONG Limiter;
	volatile FLOAT SpeakerAimDeg[ROOM_SPEAKERS];
	volatile FLOAT SpeakerAimPitchDeg[ROOM_SPEAKERS];
	volatile FLOAT SpeakerBeamWidthDeg[ROOM_SPEAKERS];
	volatile FLOAT ReflectionBandHz[6];
	volatile LONG ReflectionBandQRate[6];
};

static_assert(sizeof(ROOM_SPEAKER_SHARED) == 20, "room speaker shared layout mismatch");
static_assert(sizeof(ROOM_PARAMS_SHARED) == ROOM_PARAMS_BYTES, "room params shared layout mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, Speaker) == 52, "room params speaker offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, Speaker) + 20 == 72, "room params second speaker offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, LeftWallAbsorption) == 92, "room params left wall absorption offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, FloorAbsorption) == 120, "room params floor absorption offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, CeilingAbsorption) == 148, "room params ceiling absorption offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, RightWallAbsorption) == 176, "room params right wall absorption offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, FrontWallAbsorption) == 204, "room params front wall absorption offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, BackWallAbsorption) == 232, "room params back wall absorption offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, ExtraSpeaker) == 260, "room params extra speaker offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, ExtraSpeakerCount) == 340, "room params extra speaker count offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, WooferLowpassHz) == 344, "room params woofer lowpass offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, PreDelayMs) == 348, "room params pre-delay offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, EarlyGainDb) == 352, "room params early gain offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, TailGainDb) == 356, "room params tail gain offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, Clarity) == 360, "room params clarity offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, HfDampingDb) == 364, "room params HF damping offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, TailDecayScale) == 368, "room params tail decay offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, WetWidth) == 372, "room params wet width offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, BassMonoHz) == 376, "room params bass mono offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, DuckingDb) == 380, "room params ducking offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, PresenceDuckDb) == 384, "room params presence ducking offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, Limiter) == 388, "room params limiter offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, SpeakerAimDeg) == 392, "room params speaker aim offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, SpeakerAimPitchDeg) == 416, "room params speaker pitch offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, SpeakerBeamWidthDeg) == 440, "room params speaker beam offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, ReflectionBandHz) == 464, "room params reflection band hz offset mismatch");
static_assert(offsetof(ROOM_PARAMS_SHARED, ReflectionBandQRate) == 488, "room params reflection band q/rate offset mismatch");

namespace
{
	inline double clampDouble(double value, double minValue, double maxValue)
	{
		if (!isfinite(value))
			return minValue;
		if (value < minValue)
			return minValue;
		if (value > maxValue)
			return maxValue;
		return value;
	}

	inline float finiteFloat(float value, float fallback)
	{
		return isfinite(value) ? value : fallback;
	}

	inline double image1D(double source, double length, int index)
	{
		if ((index & 1) == 0)
			return (double)index * length + source;
		return (double)(index + 1) * length - source;
	}

	inline float sampleHistoryLinear(const float* ring, unsigned mask, unsigned long long currentIndex, float delaySamples)
	{
		double position = (double)currentIndex - (double)delaySamples;
		double floored = floor(position);
		float fraction = (float)(position - floored);
		unsigned indexA = (unsigned)((unsigned long long)(long long)floored & (unsigned long long)mask);
		unsigned indexB = (indexA + 1) & mask;
		return ring[indexA] + (ring[indexB] - ring[indexA]) * fraction;
	}

	constexpr int DRY_SINC_HALF = 12;
	constexpr int DRY_SINC_TAPS = DRY_SINC_HALF * 2;
	constexpr int DRY_SINC_PHASES = 256;

	void buildDrySincTable(float* table)
	{
		for (int phase = 0; phase < DRY_SINC_PHASES; phase++)
		{
			const double fraction = (double)phase / (double)DRY_SINC_PHASES;
			double sum = 0.0;
			for (int tap = 0; tap < DRY_SINC_TAPS; tap++)
			{
				const double offset = (double)(tap - DRY_SINC_HALF + 1) - fraction;
				const double sinc = fabs(offset) < 1e-9 ? 1.0 : sin(ROOM_PI * offset) / (ROOM_PI * offset);
				const double window = 0.5 + 0.5 * cos(ROOM_PI * offset / (double)DRY_SINC_HALF);
				const double value = sinc * window;
				table[phase * DRY_SINC_TAPS + tap] = (float)value;
				sum += value;
			}
			const double scale = 1.0 / sum;
			for (int tap = 0; tap < DRY_SINC_TAPS; tap++)
				table[phase * DRY_SINC_TAPS + tap] = (float)(table[phase * DRY_SINC_TAPS + tap] * scale);
		}
	}

	inline float sampleHistorySinc(const float* ring, unsigned mask,
		unsigned long long currentIndex, float delaySamples, const float* table)
	{
		const double position = (double)currentIndex - (double)delaySamples;
		const double floored = floor(position);
		const float fraction = (float)(position - floored);
		const float phase = fraction * (float)DRY_SINC_PHASES;
		int phase0 = (int)phase;
		if (phase0 >= DRY_SINC_PHASES)
			phase0 = DRY_SINC_PHASES - 1;
		const float phaseMix = phase - (float)phase0;
		const int phase1 = (phase0 + 1) % DRY_SINC_PHASES;
		const float* weights0 = table + phase0 * DRY_SINC_TAPS;
		const float* weights1 = table + phase1 * DRY_SINC_TAPS;
		const unsigned long long base = (unsigned long long)(long long)floored;
		float value = 0.0f;
		for (int tap = 0; tap < DRY_SINC_TAPS; tap++)
		{
			const float weight = weights0[tap] + (weights1[tap] - weights0[tap]) * phaseMix;
			const unsigned index = (unsigned)((base + (unsigned long long)(long long)(tap - DRY_SINC_HALF + 1)) & (unsigned long long)mask);
			value += ring[index] * weight;
		}
		return value;
	}

	inline void sampleHistorySinc2(const float* left, const float* right, unsigned mask,
		unsigned long long currentIndex, float delaySamples, const float* table,
		float& outLeft, float& outRight)
	{
		const double position = (double)currentIndex - (double)delaySamples;
		const double floored = floor(position);
		const float fraction = (float)(position - floored);
		const float phase = fraction * (float)DRY_SINC_PHASES;
		int phase0 = (int)phase;
		if (phase0 >= DRY_SINC_PHASES)
			phase0 = DRY_SINC_PHASES - 1;
		const float phaseMix = phase - (float)phase0;
		const int phase1 = (phase0 + 1) % DRY_SINC_PHASES;
		const float* weights0 = table + phase0 * DRY_SINC_TAPS;
		const float* weights1 = table + phase1 * DRY_SINC_TAPS;
		const unsigned long long base = (unsigned long long)(long long)floored;
		float leftValue = 0.0f;
		float rightValue = 0.0f;
		for (int tap = 0; tap < DRY_SINC_TAPS; tap++)
		{
			const float weight = weights0[tap] + (weights1[tap] - weights0[tap]) * phaseMix;
			const unsigned index = (unsigned)((base + (unsigned long long)(long long)(tap - DRY_SINC_HALF + 1)) & (unsigned long long)mask);
			leftValue += left[index] * weight;
			rightValue += right[index] * weight;
		}
		outLeft = leftValue;
		outRight = rightValue;
	}

	inline double modalGainDb(double frequencyHz, double centerHz, double q, double peakGainDb)
	{
		const double ratio = frequencyHz / centerHz - centerHz / frequencyHz;
		return peakGainDb / (1.0 + (q * ratio) * (q * ratio));
	}

	struct RoomParams
	{
		double width;
		double depth;
		double height;
		double temperatureC;
		double reflectionOrder;
		double maxReflectionTimeMs;
		double listenerX;
		double listenerY;
		double listenerFacingDeg;
		int speakerCount;
		double speakerX[ROOM_SPEAKERS];
		double speakerY[ROOM_SPEAKERS];
		double speakerZ[ROOM_SPEAKERS];
		double speakerGainDb[ROOM_SPEAKERS];
		double speakerPolarity[ROOM_SPEAKERS];
		double wooferLowpassHz;
		double wallAbsorption[4][ROOM_BAND_COUNT];
		double floorAbsorption[ROOM_BAND_COUNT];
		double ceilingAbsorption[ROOM_BAND_COUNT];
		double roomPreampDb;
		double preDelayMs;
		double earlyGainDb;
		double tailGainDb;
		double clarity;
		double hfDampingDb;
		double tailDecayScale;
		double wetWidth;
		double bassMonoHz;
		double duckingDb;
		double presenceDuckDb;
		bool limiter;
		int sourceMode;
		double binauralAmount;
		double speakerAimDeg[ROOM_SPEAKERS];
		double speakerAimPitchDeg[ROOM_SPEAKERS];
		double speakerBeamWidthDeg[ROOM_SPEAKERS];
		double reflectionBandHz[6];
		double reflectionBandQ[6];
		double reflectionBandRate[6];
		int reflectionBandShape[6];
		bool reflectionBandEnabled[6];
	};

	static RoomParams defaultRoomParams()
	{
		RoomParams params;
		memset(&params, 0, sizeof(params));
		params.width = 5.0;
		params.depth = 4.0;
		params.height = 2.7;
		params.temperatureC = 20.0;
		params.reflectionOrder = 4.0;
		params.maxReflectionTimeMs = 250.0;
		params.listenerX = 2.5;
		params.listenerY = 2.0;
		params.listenerFacingDeg = 0.0;
		params.wooferLowpassHz = 80.0;
		params.speakerCount = ROOM_MAIN_SPEAKERS;
		params.speakerX[0] = 1.25;
		params.speakerY[0] = 1.0;
		params.speakerZ[0] = 1.2;
		params.speakerGainDb[0] = 0.0;
		params.speakerPolarity[0] = 1.0;
		params.speakerX[1] = 3.75;
		params.speakerY[1] = 1.0;
		params.speakerZ[1] = 1.2;
		params.speakerGainDb[1] = 0.0;
		params.speakerPolarity[1] = 1.0;
		for (int speaker = ROOM_MAIN_SPEAKERS; speaker < ROOM_SPEAKERS; speaker++)
		{
			params.speakerX[speaker] = 2.5;
			params.speakerY[speaker] = 1.0;
			params.speakerZ[speaker] = 0.3;
			params.speakerGainDb[speaker] = 0.0;
			params.speakerPolarity[speaker] = 1.0;
		}
		for (int wall = 0; wall < 4; wall++)
		{
			for (int i = 0; i < ROOM_BAND_COUNT; i++)
				params.wallAbsorption[wall][i] = 0.1;
		}
		for (int i = 0; i < ROOM_BAND_COUNT; i++)
		{
			params.floorAbsorption[i] = 0.3;
			params.ceilingAbsorption[i] = 0.1;
		}
		params.roomPreampDb = 0.0;
		params.preDelayMs = 0.0;
		params.earlyGainDb = 0.0;
		params.tailGainDb = 0.0;
		params.clarity = 0.0;
		params.hfDampingDb = 0.0;
		params.tailDecayScale = 1.0;
		params.wetWidth = 1.0;
		params.bassMonoHz = 0.0;
		params.duckingDb = 0.0;
		params.presenceDuckDb = 0.0;
		params.limiter = false;
		params.sourceMode = 0;
		params.binauralAmount = 1.0;
		for (int band = 0; band < 6; band++)
		{
			params.reflectionBandHz[band] = 0.0;
			params.reflectionBandQ[band] = 1.0;
			params.reflectionBandRate[band] = 100.0;
			params.reflectionBandShape[band] = 0;
			params.reflectionBandEnabled[band] = false;
		}
		return params;
	}

	const double* absorptionCurveForSurface(const RoomParams& params, int surface)
	{
		if (surface < 4)
			return params.wallAbsorption[surface];
		if (surface == 4)
			return params.floorAbsorption;
		return params.ceilingAbsorption;
	}

	struct ImageCell
	{
		int ix;
		int iy;
		int iz;
		int order;
		int hitsWall;
		int hitsLeft;
		int hitsRight;
		int hitsFront;
		int hitsBack;
		int hitsFloor;
		int hitsCeiling;
		int comboIndex;
	};

	struct MaterialCombo
	{
		int left;
		int right;
		int front;
		int back;
		int floor;
		int ceiling;
		int order;
	};

	struct EarlyPath
	{
		float delayStart;
		float delayEnd;
		float gainStart;
		float gainEnd;
		float lpStart;
		float lpEnd;
		float lpState;
		bool isDirect;
		int comboIndex;
	};

	struct ReflectionBiquad
	{
		float b0;
		float b1;
		float b2;
		float a1;
		float a2;
		float x1[2];
		float x2[2];
		float y1[2];
		float y2[2];
		bool active;
	};

	inline double absorptionAtFrequency(const double* absorption, double frequencyHz)
	{
		if (!isfinite(frequencyHz) || frequencyHz <= 0.0)
			frequencyHz = 1.0;
		if (frequencyHz <= BAND_CENTERS_HZ[0])
			return absorption[0];
		if (frequencyHz >= BAND_CENTERS_HZ[ROOM_BAND_COUNT - 1])
			return absorption[ROOM_BAND_COUNT - 1];
		for (int index = 0; index < ROOM_BAND_COUNT - 1; index++)
		{
			const double low = BAND_CENTERS_HZ[index];
			const double high = BAND_CENTERS_HZ[index + 1];
			if (frequencyHz <= high)
			{
				const double t = clampDouble(log(frequencyHz / low) / log(high / low), 0.0, 1.0);
				return absorption[index] + (absorption[index + 1] - absorption[index]) * t;
			}
		}
		return absorption[ROOM_BAND_COUNT - 1];
	}
}

class TailConvolutionBank
{
public:
	TailConvolutionBank()
		: filters(NULL), useHybridFilters(false), initializedFilterCount(0), internalFrameCount(0),
		  channelCount(0), filterSize(0), inputBuffer(NULL), outputBuffer(NULL), retiredNext(NULL)
	{
	}

	~TailConvolutionBank()
	{
		cleanup();
	}

	bool initialize(unsigned frameCount, float* const* impulseResponses, unsigned impulseResponseChannelCount, unsigned impulseResponseLength, unsigned channelCountInput)
	{
		cleanup();
		if (frameCount == 0 || impulseResponses == NULL || impulseResponseChannelCount == 0 || impulseResponseLength == 0 || channelCountInput == 0)
			return false;

		unsigned steps = (unsigned)llround(sqrt((double)impulseResponseLength / (2.0 * frameCount)));
		if (steps < 2)
			steps = 2;
		while (steps > 2 && 2ull * steps * frameCount >= impulseResponseLength)
			steps--;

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
		channelCount = channelCountInput;
		filterSize = useHybridFilters ? sizeof(HConvDual) : sizeof(HConvSingle);

		filters = MemoryHelper::alloc(filterSize * channelCount);
		if (filters == NULL)
		{
			cleanup();
			return false;
		}
		memset(filters, 0, filterSize * channelCount);
		inputBuffer = (float*)MemoryHelper::alloc(internalFrameCount * sizeof(float));
		outputBuffer = (float*)MemoryHelper::alloc(internalFrameCount * sizeof(float));
		if (inputBuffer == NULL || outputBuffer == NULL)
		{
			cleanup();
			return false;
		}
		memset(inputBuffer, 0, internalFrameCount * sizeof(float));
		memset(outputBuffer, 0, internalFrameCount * sizeof(float));

		for (unsigned i = 0; i < channelCount; i++)
		{
			float* impulseResponse = impulseResponses[i % impulseResponseChannelCount];
			if (impulseResponse == NULL)
			{
				cleanup();
				return false;
			}
			if (useHybridFilters)
				hcInitDual(&((HConvDual*)filters)[i], impulseResponse, (int)impulseResponseLength, (int)frameCount, (int)longFrameCount);
			else
				hcInitSingle(&((HConvSingle*)filters)[i], impulseResponse, (int)impulseResponseLength, (int)frameCount, 1);
			initializedFilterCount++;
		}
		return true;
	}

	unsigned activeChannelCount() const
	{
		return channelCount;
	}

	void processChannel(unsigned channel, const float* input, float* output, unsigned frameCount)
	{
		if (filters == NULL || channel >= channelCount || frameCount == 0)
			return;
		if (frameCount > internalFrameCount)
			frameCount = internalFrameCount;

		void* filter = (char*)filters + (size_t)channel * filterSize;
		if (frameCount == internalFrameCount)
		{
			if (useHybridFilters)
			{
				hcProcessDual((HConvDual*)filter, (float*)input, output);
			}
			else
			{
				HConvSingle* single = (HConvSingle*)filter;
				hcPutSingle(single, (float*)input);
				hcProcessSingle(single);
				hcGetSingle(single, output);
			}
			return;
		}

		memcpy(inputBuffer, input, frameCount * sizeof(float));
		memset(inputBuffer + frameCount, 0, (internalFrameCount - frameCount) * sizeof(float));
		if (useHybridFilters)
		{
			hcProcessDual((HConvDual*)filter, inputBuffer, outputBuffer);
		}
		else
		{
			HConvSingle* single = (HConvSingle*)filter;
			hcPutSingle(single, inputBuffer);
			hcProcessSingle(single);
			hcGetSingle(single, outputBuffer);
		}
		if (output != outputBuffer)
			memcpy(output, outputBuffer, frameCount * sizeof(float));
	}

	TailConvolutionBank* retiredNext;

private:
	void cleanup()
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
		channelCount = 0;
		filterSize = 0;
		retiredNext = NULL;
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

	void* filters;
	bool useHybridFilters;
	unsigned initializedFilterCount;
	unsigned internalFrameCount;
	unsigned channelCount;
	size_t filterSize;
	float* inputBuffer;
	float* outputBuffer;
};

namespace
{
	inline double nextTailRandom(uint32_t& state)
	{
		state += 0x6d2b79f5u;
		uint32_t t = state;
		t = (t ^ (t >> 15)) * (t | 1u);
		t ^= t + (t ^ (t >> 7)) * 61u;
		return (double)(t ^ (t >> 14)) / 4294967296.0;
	}

	struct TailBandDesign
	{
		double b0;
		double b2;
		double a1;
		double a2;
		double decay;
		double weight;
	};

	static bool generateTailChannels(
		const RoomParams& params,
		double sampleRate,
		std::vector<float> outputChannels[ROOM_TAIL_CHANNELS],
		unsigned& outputLength
		)
	{
		const double width = params.width;
		const double depth = params.depth;
		const double height = params.height;
		const double soundSpeed = 331.3 * sqrt(1.0 + params.temperatureC / 273.15);
		const double volume = width * depth * height;
		const double leftWallArea = depth * height;
		const double rightWallArea = depth * height;
		const double frontWallArea = width * height;
		const double backWallArea = width * height;
		const double wallArea = leftWallArea + rightWallArea + frontWallArea + backWallArea;
		const double floorArea = width * depth;
		const double ceilingArea = floorArea;
		const double surfaceArea = wallArea + floorArea + ceilingArea;
		if (!(surfaceArea > 0.0) || !(soundSpeed > 0.0) || !(sampleRate > 0.0))
			return false;

		double absorptionBand[ROOM_BAND_COUNT];
		double rt60SabineBand[ROOM_BAND_COUNT];
		const double sabineNumerator = 24.0 * log(10.0) * volume;
		for (int band = 0; band < ROOM_BAND_COUNT; band++)
		{
			double absorption = (
				leftWallArea * params.wallAbsorption[0][band]
				+ rightWallArea * params.wallAbsorption[1][band]
				+ frontWallArea * params.wallAbsorption[2][band]
				+ backWallArea * params.wallAbsorption[3][band]
				+ floorArea * params.floorAbsorption[band]
				+ ceilingArea * params.ceilingAbsorption[band]) / surfaceArea;
			absorption = clampDouble(absorption, 0.001, 0.99);
			absorptionBand[band] = absorption;
			rt60SabineBand[band] = sabineNumerator / (soundSpeed * surfaceArea * absorption);
		}
		static const double decayExponent[ROOM_BAND_COUNT] = { 1.2, 1.15, 1.05, 1.0, 0.9, 0.8, 0.7 };
		const double decayScale = clampDouble(params.tailDecayScale, 0.5, 1.5);
		for (int band = 0; band < ROOM_BAND_COUNT; band++)
			rt60SabineBand[band] *= pow(decayScale, decayExponent[band]);

		const double maxTimeSec = clampDouble(params.maxReflectionTimeMs * 0.001, 0.001, 3.0);
		double maxRtDuration = 0.3;
		for (int band = 0; band < ROOM_BAND_COUNT; band++)
			maxRtDuration = max(maxRtDuration, clampDouble(rt60SabineBand[band], 0.05, 20.0));
		const double durationSec = clampDouble(max(maxTimeSec + 0.1, maxRtDuration * 1.05), 0.25, 3.0);
		const unsigned lengthSamples = (unsigned)llround(durationSec * sampleRate);
		unsigned tailStartSample = (unsigned)floor(min(maxTimeSec * 0.1, 0.01) * sampleRate);
		if (tailStartSample > lengthSamples)
			tailStartSample = lengthSamples;
		const unsigned tailLength = lengthSamples - tailStartSample;
		if (tailLength == 0)
			return false;

		double maxRtTail = 1.0e-9;
		for (int band = 0; band < ROOM_BAND_COUNT; band++)
			maxRtTail = max(maxRtTail, clampDouble(rt60SabineBand[band], 0.02, 30.0));

		TailBandDesign design[ROOM_BAND_COUNT];
		for (int band = 0; band < ROOM_BAND_COUNT; band++)
		{
			const double frequency = clampDouble(BAND_CENTERS_HZ[band], 20.0, sampleRate * 0.45);
			const double omega = 2.0 * ROOM_PI * frequency / sampleRate;
			const double alpha = sin(omega) / (2.0 * 1.4);
			const double a0 = 1.0 + alpha;
			const double rt = clampDouble(rt60SabineBand[band], 0.02, 30.0);
			const double reflection = clampDouble(sqrt(clampDouble(1.0 - absorptionBand[band], 0.0, 1.0)), 0.05, 1.0);
			design[band].b0 = alpha / a0;
			design[band].b2 = -alpha / a0;
			design[band].a1 = (-2.0 * cos(omega)) / a0;
			design[band].a2 = (1.0 - alpha) / a0;
			design[band].decay = exp(-6.9078 / (rt * sampleRate));
			design[band].weight = reflection * sqrt(rt / maxRtTail) / sqrt(max(frequency, 100.0) / 1000.0);
		}

		const unsigned fadeSamples = max(1u, min((unsigned)llround(sampleRate * 0.01), max(1u, tailLength / 4)));
		const int activeSpeakers = max(1, min(params.speakerCount, ROOM_SPEAKERS));
		for (int speaker = 0; speaker < activeSpeakers; speaker++)
		{
			const uint32_t salt = ((uint32_t)(speaker + 1) * 0x13579bdfu) & 0x7fffffffu;
			const uint32_t seeds[2] = { 0x1a2b3c4du + salt, 0x5e6f7a8bu + salt };
			std::vector<double> rawEar[2];
			for (int ear = 0; ear < ROOM_EARS; ear++)
			{
				rawEar[ear].assign(tailLength, 0.0);
				uint32_t randomState = seeds[ear];
				double x1[ROOM_BAND_COUNT] = { 0.0 };
				double x2[ROOM_BAND_COUNT] = { 0.0 };
				double y1[ROOM_BAND_COUNT] = { 0.0 };
				double y2[ROOM_BAND_COUNT] = { 0.0 };
				double envelope[ROOM_BAND_COUNT];
				for (int band = 0; band < ROOM_BAND_COUNT; band++)
					envelope[band] = 1.0;
				for (unsigned n = 0; n < tailLength; n++)
				{
					const double white = nextTailRandom(randomState) * 2.0 - 1.0;
					double sample = 0.0;
					for (int band = 0; band < ROOM_BAND_COUNT; band++)
					{
						const double y = design[band].b0 * white + design[band].b2 * x2[band]
							- design[band].a1 * y1[band] - design[band].a2 * y2[band];
						sample += y * envelope[band] * design[band].weight;
						envelope[band] *= design[band].decay;
						x2[band] = x1[band];
						x1[band] = white;
						y2[band] = y1[band];
						y1[band] = y;
					}
					rawEar[ear][n] = sample;
				}
				for (unsigned n = 0; n < fadeSamples; n++)
				{
					const double factor = (double)n / (double)fadeSamples;
					rawEar[ear][n] *= factor;
					rawEar[ear][tailLength - 1 - n] *= factor;
				}
			}

			double pairEnergy = 0.0;
			for (int ear = 0; ear < ROOM_EARS; ear++)
			{
				for (unsigned n = 0; n < tailLength; n++)
					pairEnergy += rawEar[ear][n] * rawEar[ear][n];
			}
			const double pairScale = (pairEnergy > 0.0 && isfinite(pairEnergy)) ? 1.0 / sqrt(pairEnergy) : 0.0;
			for (int ear = 0; ear < ROOM_EARS; ear++)
			{
				std::vector<float>& channel = outputChannels[speaker * ROOM_EARS + ear];
				channel.assign(lengthSamples, 0.0f);
				for (unsigned n = 0; n < tailLength; n++)
					channel[tailStartSample + n] = (float)(rawEar[ear][n] * pairScale);
			}
		}
		outputLength = lengthSamples;
		return true;
	}

	static void copySharedParams(volatile ROOM_PARAMS_SHARED* sharedHeader, RoomParams& snapshot,
		const acoustics::SurfaceOverrides& surfaces, int fullRange)
	{
		snapshot.width = clampDouble(finiteFloat(sharedHeader->RoomWidth, 5.0f), 1.5, 50.0);
		snapshot.depth = clampDouble(finiteFloat(sharedHeader->RoomDepth, 4.0f), 1.5, 50.0);
		snapshot.height = clampDouble(finiteFloat(sharedHeader->RoomHeight, 2.7f), 1.5, 25.0);
		snapshot.temperatureC = clampDouble(finiteFloat(sharedHeader->TemperatureC, 20.0f), 0.0, 40.0);
		snapshot.reflectionOrder = clampDouble((double)sharedHeader->ReflectionOrder, 0.0, 6.0);
		snapshot.maxReflectionTimeMs = clampDouble(finiteFloat(sharedHeader->MaxReflectionTimeMs, 250.0f), 20.0, 1000.0);
		snapshot.listenerX = clampDouble(finiteFloat(sharedHeader->ListenerX, 2.5f), 0.0, snapshot.width);
		snapshot.listenerY = clampDouble(finiteFloat(sharedHeader->ListenerY, 2.0f), 0.0, snapshot.depth);
		snapshot.listenerFacingDeg = clampDouble(finiteFloat(sharedHeader->ListenerFacingDeg, 0.0f), -360.0, 720.0);
		const int limiterBits = (int)sharedHeader->Limiter;
		snapshot.limiter = (limiterBits & 1) != 0;
		snapshot.sourceMode = (limiterBits & 2) != 0 ? 1 : 0;
		const RoomParams speakerDefaults = defaultRoomParams();
		for (int speaker = 0; speaker < ROOM_MAIN_SPEAKERS; speaker++)
		{
			snapshot.speakerX[speaker] = clampDouble(finiteFloat(sharedHeader->Speaker[speaker].X, (float)speakerDefaults.speakerX[speaker]), 0.0, snapshot.width);
			snapshot.speakerY[speaker] = clampDouble(finiteFloat(sharedHeader->Speaker[speaker].Y, (float)speakerDefaults.speakerY[speaker]), 0.0, snapshot.depth);
			snapshot.speakerZ[speaker] = clampDouble(finiteFloat(sharedHeader->Speaker[speaker].Z, (float)speakerDefaults.speakerZ[speaker]), 0.0, snapshot.height);
			snapshot.speakerGainDb[speaker] = clampDouble(finiteFloat(sharedHeader->Speaker[speaker].GainDb, 0.0f), -24.0, 24.0);
			snapshot.speakerPolarity[speaker] = sharedHeader->Speaker[speaker].Polarity < 0 ? -1.0 : 1.0;
		}
		const int extraCount = (int)clampDouble((double)sharedHeader->ExtraSpeakerCount, 0.0, (double)ROOM_EXTRA_SPEAKERS);
		for (int extra = 0; extra < ROOM_EXTRA_SPEAKERS; extra++)
		{
			// In mono layouts the publisher's second main is unused.
			const int speaker = min(fullRange, ROOM_MAIN_SPEAKERS) + extra;
			volatile ROOM_SPEAKER_SHARED* source = &sharedHeader->ExtraSpeaker[extra];
			const float fallbackX = (float)speakerDefaults.speakerX[speaker];
			const float fallbackY = (float)speakerDefaults.speakerY[speaker];
			const float fallbackZ = (float)speakerDefaults.speakerZ[speaker];
			snapshot.speakerX[speaker] = clampDouble(finiteFloat(source->X, fallbackX), 0.0, snapshot.width);
			snapshot.speakerY[speaker] = clampDouble(finiteFloat(source->Y, fallbackY), 0.0, snapshot.depth);
			snapshot.speakerZ[speaker] = clampDouble(finiteFloat(source->Z, fallbackZ), 0.0, snapshot.height);
			snapshot.speakerGainDb[speaker] = clampDouble(finiteFloat(source->GainDb, 0.0f), -24.0, 24.0);
			snapshot.speakerPolarity[speaker] = source->Polarity < 0 ? -1.0 : 1.0;
		}
		snapshot.speakerCount = min(fullRange, ROOM_MAIN_SPEAKERS) + extraCount;
		if (snapshot.sourceMode != 0)
			snapshot.speakerCount = max(1, min(fullRange, ROOM_MAIN_SPEAKERS));
		snapshot.wooferLowpassHz = clampDouble(finiteFloat(sharedHeader->WooferLowpassHz, 80.0f), 40.0, 200.0);
		for (int band = 0; band < ROOM_BAND_COUNT; band++)
		{
			auto loss = [&](int face, const volatile float* published, float fallback) {
				return surfaces[face] ? acoustics::absorption[surfaces[face]][band]
					: clampDouble(finiteFloat(published[band], fallback), 0.001, 0.99);
			};
			snapshot.wallAbsorption[0][band] = loss(LYRA_LEFT, sharedHeader->LeftWallAbsorption, 0.1f);
			snapshot.wallAbsorption[1][band] = loss(LYRA_RIGHT, sharedHeader->RightWallAbsorption, 0.1f);
			snapshot.wallAbsorption[2][band] = loss(LYRA_FRONT, sharedHeader->FrontWallAbsorption, 0.1f);
			snapshot.wallAbsorption[3][band] = loss(LYRA_BACK, sharedHeader->BackWallAbsorption, 0.1f);
			snapshot.floorAbsorption[band] = loss(LYRA_FLOOR, sharedHeader->FloorAbsorption, 0.3f);
			snapshot.ceilingAbsorption[band] = loss(LYRA_CEILING, sharedHeader->CeilingAbsorption, 0.1f);
		}
		snapshot.roomPreampDb = clampDouble(finiteFloat(sharedHeader->RoomPreampDb, 0.0f), -60.0, 0.0);
		snapshot.preDelayMs = clampDouble(finiteFloat(sharedHeader->PreDelayMs, 0.0f), 0.0, 60.0);
		snapshot.earlyGainDb = clampDouble(finiteFloat(sharedHeader->EarlyGainDb, 0.0f), -12.0, 6.0);
		snapshot.tailGainDb = clampDouble(finiteFloat(sharedHeader->TailGainDb, 0.0f), -12.0, 6.0);
		snapshot.clarity = clampDouble(finiteFloat(sharedHeader->Clarity, 0.0f), 0.0, 100.0);
		snapshot.hfDampingDb = clampDouble(finiteFloat(sharedHeader->HfDampingDb, 0.0f), 0.0, 12.0);
		snapshot.tailDecayScale = clampDouble(finiteFloat(sharedHeader->TailDecayScale, 1.0f), 0.5, 1.5);
		snapshot.wetWidth = clampDouble(finiteFloat(sharedHeader->WetWidth, 1.0f), 0.0, 1.5);
		snapshot.bassMonoHz = clampDouble(finiteFloat(sharedHeader->BassMonoHz, 0.0f), 0.0, 200.0);
		snapshot.duckingDb = clampDouble(finiteFloat(sharedHeader->DuckingDb, 0.0f), 0.0, 9.0);
		snapshot.presenceDuckDb = clampDouble(finiteFloat(sharedHeader->PresenceDuckDb, 0.0f), 0.0, 9.0);
		const LONG amount0 = sharedHeader->ReflectionBandQRate[0];
		const LONG amount1 = sharedHeader->ReflectionBandQRate[1];
		const LONG amount2 = sharedHeader->ReflectionBandQRate[2];
		const LONG amount3 = sharedHeader->ReflectionBandQRate[3];
		const int amountRaw = (int)(((amount0 >> 28) & 0x7)
			| (((amount1 >> 28) & 0x7) << 3)
			| (((amount2 >> 28) & 0x7) << 6)
			| (((amount3 >> 28) & 0x7) << 9));
		snapshot.binauralAmount = amountRaw == 0 ? 1.0
			: clampDouble((double)(amountRaw - 1) / 1000.0, 0.0, 1.0);
		for (int speaker = 0; speaker < ROOM_SPEAKERS; speaker++)
		{
			snapshot.speakerAimDeg[speaker] = clampDouble(finiteFloat(sharedHeader->SpeakerAimDeg[speaker], 0.0f), -360.0, 360.0);
			snapshot.speakerAimPitchDeg[speaker] = clampDouble(finiteFloat(sharedHeader->SpeakerAimPitchDeg[speaker], 0.0f), -90.0, 90.0);
			snapshot.speakerBeamWidthDeg[speaker] = clampDouble(finiteFloat(sharedHeader->SpeakerBeamWidthDeg[speaker], 0.0f), 0.0, 160.0);
			if (snapshot.speakerBeamWidthDeg[speaker] > 0.0 && snapshot.speakerBeamWidthDeg[speaker] < 30.0)
				snapshot.speakerBeamWidthDeg[speaker] = 30.0;
		}
		for (int band = 0; band < 6; band++)
		{
			const double hz = clampDouble(finiteFloat(sharedHeader->ReflectionBandHz[band], 0.0f), 0.0, 20000.0);
			const LONG packed = sharedHeader->ReflectionBandQRate[band];
			const double q = clampDouble((double)(packed & 0x7FF) / 100.0, 0.1, 20.0);
			const double rate = clampDouble((double)((packed >> 11) & 0x3FFF) / 100.0, 0.0, 100.0);
			const int shape = (int)((packed >> 25) & 0x7);
			snapshot.reflectionBandHz[band] = hz;
			snapshot.reflectionBandQ[band] = hz > 0.0 ? q : 1.0;
			snapshot.reflectionBandRate[band] = hz > 0.0 ? rate : 100.0;
			snapshot.reflectionBandShape[band] = hz > 0.0 ? shape : 0;
			snapshot.reflectionBandEnabled[band] = hz > 0.0 && packed >= 0;
		}
	}
}

struct DynamicConvolutionFilter::Engine
{
	Engine(float sampleRateInput, unsigned maxFrameCountInput, float dryGainLinear, volatile ROOM_PARAMS_SHARED* sharedHeaderInput,
		const acoustics::SurfaceOverrides& surfaces, int fullRange);
	~Engine();

	void process(float* outLeft, float* outRight, const float* inLeft, const float* inRight, unsigned frameCount, volatile ROOM_PARAMS_SHARED* sharedHeader);
	void readSnapshot(volatile ROOM_PARAMS_SHARED* sharedHeader, RoomParams& destination);
	void updateControl(unsigned chunkFrames, bool firstBlock, const float* inLeft, const float* inRight);
	void processChunk(float* outLeft, float* outRight, const float* inLeft, const float* inRight, unsigned chunkFrames, const float* tailLeft, const float* tailRight);
	void rebuildMaterialKernels();
	void rebuildDirectKernel(int speaker, int ear, double frontness, double shadowStrength, double binauralAmount);
	void updateWooferLowpassCoefficients();
	float processWooferLowpass(float input, float* state1, float* state2);

	TailConvolutionBank* buildTailBank(const RoomParams& params);
	void tailThreadProc();
	void stopTailThread();
	void drainRetiredTail();
	void retireTail(TailConvolutionBank* bank);
	void processTailBank(TailConvolutionBank* bank, const float* inLeft, const float* inRight, const float* monoInput, unsigned frameCount, float* outLeft, float* outRight);

	volatile ROOM_PARAMS_SHARED* sharedHeader;
	float sampleRate;
	float dryGain;
	unsigned maxFrameCount;

	LONG lastSequence;
	bool hasParams;
	bool controlInitialized;

	RoomParams targetParams;
	RoomParams smoothParams;

	unsigned historyCapacity;
	unsigned historyMask;
	std::vector<float> historyLeft;
	std::vector<float> historyRight;
	std::vector<float> historyMono;
	std::vector<float> historyCenter;
	unsigned long long historyWritePos;

	ImageCell cells[MAX_IMAGE_CELLS];
	int cellCount;

	const acoustics::SurfaceOverrides surfaces;
	const int fullRange;
	const float* source(int speaker, const float* left, const float* right, const float* mono, const float* center) const
	{
		if (speaker >= fullRange) return mono;
		if (fullRange == 1) return center;
		return speaker % 2 ? right : left;
	}
	ReflectionDiffuser diffusers[ROOM_EARS][MATERIAL_COMBOS];
	MaterialCombo materialCombos[MATERIAL_COMBOS];
	int materialComboCount;
	int materialKernelHalf;
	int materialKernelLength;
	int materialActiveMaxOrder;
	bool materialKernelsValid;
	float materialKernel[MATERIAL_COMBOS][MATERIAL_MAX_KERNEL_LEN];
	double materialCos[MATERIAL_KERNEL_BINS / 2 + 1][MATERIAL_MAX_HALF + 1];
	float materialHistory[ROOM_EARS][MATERIAL_COMBOS][MATERIAL_HISTORY_LEN];
	double materialKernelAbs[6][ROOM_BAND_COUNT];
	float materialKernelEnergy[MATERIAL_COMBOS];

	EarlyPath paths[ROOM_SPEAKERS][ROOM_EARS][MAX_IMAGE_CELLS];
	float lowpassTable[129];

	std::vector<float> earKernels;
	unsigned earKernelLength;
	std::vector<float> earHistoryLeft;
	std::vector<float> earHistoryRight;
	unsigned earHistoryPosition;

	TailConvolutionBank* currentTail;
	TailConvolutionBank* nextTail;
	std::atomic<TailConvolutionBank*> pendingTail;
	std::atomic<TailConvolutionBank*> retiredTail;
	std::thread tailThread;
	std::atomic<bool> tailThreadStop;
	RoomParams builtTailParams;
	bool tailBuilt;
	float tailGain[ROOM_SPEAKERS];
	unsigned tailFadeLength;
	unsigned tailFadePos;
	std::vector<float> tailChannelScratch;
	std::vector<float> tailMonoScratch;
	std::vector<float> tailCenter;
	std::vector<float> tailCurrentLeft;
	std::vector<float> tailCurrentRight;
	std::vector<float> tailNextLeft;
	std::vector<float> tailNextRight;

	int headHalf;
	int pinnaHalf;
	double headCos[HEAD_KERNEL_BINS / 2 + 1][HEAD_MAX_HALF + 1];
	double pinnaCos[PINNA_KERNEL_BINS / 2 + 1][PINNA_MAX_HALF + 1];
	float directKernel[ROOM_SPEAKERS][ROOM_EARS][DIRECT_KERNEL_MAX_LEN];
	float directKernelEnergy[ROOM_SPEAKERS][ROOM_EARS];
	int directKernelLength[ROOM_SPEAKERS][ROOM_EARS];
	float directHistory[ROOM_SPEAKERS][ROOM_EARS][DIRECT_HISTORY_SIZE];
	unsigned directHistoryPos[ROOM_SPEAKERS][ROOM_EARS];
	float directFrontness[ROOM_SPEAKERS][ROOM_EARS];
	float directShadow[ROOM_SPEAKERS][ROOM_EARS];
	float directBinauralAmount[ROOM_SPEAKERS][ROOM_EARS];
	bool directKernelValid[ROOM_SPEAKERS][ROOM_EARS];
	float dryDelayStart;
	float dryDelayEnd;
	float drySincTable[DRY_SINC_PHASES * DRY_SINC_TAPS];

	float wooferLpB0;
	float wooferLpB1;
	float wooferLpB2;
	float wooferLpA1;
	float wooferLpA2;
	float wooferEarlyZ1[2];
	float wooferEarlyZ2[2];
	float wooferTailZ1[2];
	float wooferTailZ2[2];

	float tailDampLp;
	float tailDampZ[2];
	std::vector<float> tailDelayLeft;
	std::vector<float> tailDelayRight;
	unsigned tailDelayMask;
	unsigned tailDelayWrite;
	float bassMonoCoeff;
	float bassMonoState;
	float transientLp;
	float transientFast;
	float transientSlow;
	float duckGain;
	float presenceDryLp1;
	float presenceDryLp5;
	float presenceFast;
	float presenceGain;
	float presenceWetLp1[2];
	float presenceWetLp5[2];
	float limiterGain;
	ReflectionBiquad reflectionBiquads[6];

	float roomFade;
	float fadeStep;
};

DynamicConvolutionFilter::Engine::Engine(float sampleRateInput, unsigned maxFrameCountInput, float dryGainLinear,
	volatile ROOM_PARAMS_SHARED* sharedHeaderInput, const acoustics::SurfaceOverrides& surfaceOverrides, int layout)
	: sharedHeader(sharedHeaderInput), sampleRate(sampleRateInput), dryGain(dryGainLinear), maxFrameCount(maxFrameCountInput),
	  lastSequence(0), hasParams(false), controlInitialized(false),
	  historyCapacity(0), historyMask(0), historyWritePos(0), cellCount(0),
	  surfaces(surfaceOverrides), fullRange(layout), materialComboCount(0), materialKernelHalf(0), materialKernelLength(0),
	  materialActiveMaxOrder(EARLY_MAX_ORDER), materialKernelsValid(false),
	  earKernelLength(0), earHistoryPosition(0),
	  currentTail(NULL), nextTail(NULL), pendingTail(NULL), retiredTail(NULL), tailThreadStop(false), tailBuilt(false),
	  tailFadeLength(0), tailFadePos(0),
	  headHalf(0), pinnaHalf(0),
	  dryDelayStart(0.0f), dryDelayEnd(0.0f),
	  wooferLpB0(1.0f), wooferLpB1(0.0f), wooferLpB2(0.0f), wooferLpA1(0.0f), wooferLpA2(0.0f),
	  tailDampLp(0.0f), tailDelayMask(0), tailDelayWrite(0), bassMonoCoeff(0.0f), bassMonoState(0.0f),
	  transientLp(0.0f), transientFast(0.0f), transientSlow(0.0f), duckGain(1.0f),
	  presenceDryLp1(0.0f), presenceDryLp5(0.0f), presenceFast(0.0f), presenceGain(1.0f),
	  limiterGain(1.0f), roomFade(0.0f), fadeStep(0.0f)
{
	targetParams = defaultRoomParams();
	smoothParams = targetParams;
	buildDrySincTable(drySincTable);

	memset(tailDampZ, 0, sizeof(tailDampZ));
	memset(presenceWetLp1, 0, sizeof(presenceWetLp1));
	memset(presenceWetLp5, 0, sizeof(presenceWetLp5));
	memset(reflectionBiquads, 0, sizeof(reflectionBiquads));
	for (int band = 0; band < 6; band++)
	{
		reflectionBiquads[band].b0 = 1.0f;
		reflectionBiquads[band].active = false;
	}
	memset(wooferEarlyZ1, 0, sizeof(wooferEarlyZ1));
	memset(wooferEarlyZ2, 0, sizeof(wooferEarlyZ2));
	memset(wooferTailZ1, 0, sizeof(wooferTailZ1));
	memset(wooferTailZ2, 0, sizeof(wooferTailZ2));
	memset(paths, 0, sizeof(paths));
	memset(cells, 0, sizeof(cells));
	memset(tailGain, 0, sizeof(tailGain));
	memset(materialKernel, 0, sizeof(materialKernel));
	memset(materialCos, 0, sizeof(materialCos));
	memset(materialHistory, 0, sizeof(materialHistory));
	memset(materialKernelAbs, 0, sizeof(materialKernelAbs));
	memset(materialKernelEnergy, 0, sizeof(materialKernelEnergy));
	memset(directKernelEnergy, 0, sizeof(directKernelEnergy));
	memset(headCos, 0, sizeof(headCos));
	memset(pinnaCos, 0, sizeof(pinnaCos));
	memset(directKernel, 0, sizeof(directKernel));
	memset(directKernelLength, 0, sizeof(directKernelLength));
	memset(directHistory, 0, sizeof(directHistory));
	memset(directHistoryPos, 0, sizeof(directHistoryPos));
	memset(directFrontness, 0, sizeof(directFrontness));
	memset(directShadow, 0, sizeof(directShadow));
	memset(directBinauralAmount, 0, sizeof(directBinauralAmount));
	memset(directKernelValid, 0, sizeof(directKernelValid));

	// Combo 0 is the direct/no-reflection path. Other combos are created only
	// for surface-bounce tuples that actually occur in the image-cell grid.
	MaterialCombo& directCombo = materialCombos[materialComboCount++];
	directCombo.left = 0;
	directCombo.right = 0;
	directCombo.front = 0;
	directCombo.back = 0;
	directCombo.floor = 0;
	directCombo.ceiling = 0;
	directCombo.order = 0;

	// Enumerate the image-source cells for the early-reflection order cap.
	for (int ix = -EARLY_MAX_ORDER; ix <= EARLY_MAX_ORDER; ix++)
	{
		for (int iy = -EARLY_MAX_ORDER; iy <= EARLY_MAX_ORDER; iy++)
		{
			for (int iz = -EARLY_MAX_ORDER; iz <= EARLY_MAX_ORDER; iz++)
			{
				const int order = abs(ix) + abs(iy) + abs(iz);
				if (order > EARLY_MAX_ORDER || cellCount >= MAX_IMAGE_CELLS)
					continue;
				ImageCell& cell = cells[cellCount++];
				cell.ix = ix;
				cell.iy = iy;
				cell.iz = iz;
				cell.order = order;
				cell.hitsWall = abs(ix) + abs(iy);
				if (ix == 0)
				{
					cell.hitsLeft = 0;
					cell.hitsRight = 0;
				}
				else
				{
					const int magnitude = abs(ix);
					const int lower = magnitude / 2;
					const int upper = (magnitude + 1) / 2;
					if (ix < 0)
					{
						cell.hitsLeft = upper;
						cell.hitsRight = lower;
					}
					else
					{
						cell.hitsLeft = lower;
						cell.hitsRight = upper;
					}
				}
				if (iy == 0)
				{
					cell.hitsFront = 0;
					cell.hitsBack = 0;
				}
				else
				{
					const int magnitude = abs(iy);
					const int lower = magnitude / 2;
					const int upper = (magnitude + 1) / 2;
					if (iy < 0)
					{
						cell.hitsFront = upper;
						cell.hitsBack = lower;
					}
					else
					{
						cell.hitsFront = lower;
						cell.hitsBack = upper;
					}
				}
				if (iz == 0)
				{
					cell.hitsFloor = 0;
					cell.hitsCeiling = 0;
				}
				else
				{
					const int magnitude = abs(iz);
					const int lower = magnitude / 2;
					const int upper = (magnitude + 1) / 2;
					if (iz < 0)
					{
						cell.hitsFloor = upper;
						cell.hitsCeiling = lower;
					}
					else
					{
						cell.hitsFloor = lower;
						cell.hitsCeiling = upper;
					}
				}
				cell.comboIndex = 0;
				for (int comboIndex = 1; comboIndex < materialComboCount; comboIndex++)
				{
					const MaterialCombo& combo = materialCombos[comboIndex];
					if (combo.left == cell.hitsLeft && combo.right == cell.hitsRight
						&& combo.front == cell.hitsFront && combo.back == cell.hitsBack
						&& combo.floor == cell.hitsFloor && combo.ceiling == cell.hitsCeiling)
					{
						cell.comboIndex = comboIndex;
						break;
					}
				}
				if (cell.comboIndex == 0 && order > 0 && materialComboCount < MATERIAL_COMBOS)
				{
					MaterialCombo& combo = materialCombos[materialComboCount];
					combo.left = cell.hitsLeft;
					combo.right = cell.hitsRight;
					combo.front = cell.hitsFront;
					combo.back = cell.hitsBack;
					combo.floor = cell.hitsFloor;
					combo.ceiling = cell.hitsCeiling;
					combo.order = order;
					cell.comboIndex = materialComboCount++;
				}
			}
		}
	}

	// Independent bounces multiply the fraction still in the mirror path.
	// Delay storage is allocated here, never on the audio thread.
	for (int i = 1; i < materialComboCount; ++i)
	{
		const auto& c = materialCombos[i];
		const int hits[] = {c.left, c.right, c.front, c.back, c.floor, c.ceiling};
		double specular = 1;
		for (int face = 0; face < LYRA_SURFACES; ++face)
			for (int hit = 0; hit < hits[face]; ++hit)
				specular *= 1 - acoustics::scattering(surfaces[face]);
		for (int ear = 0; ear < ROOM_EARS; ++ear)
			diffusers[ear][i].initialize(specular, sampleRate, i, ear);
	}

	materialKernelHalf = (int)llround((double)MATERIAL_KERNEL_HALF_BASE * (double)sampleRate / 48000.0);
	if (materialKernelHalf < 8)
		materialKernelHalf = 8;
	if (materialKernelHalf > MATERIAL_MAX_HALF)
		materialKernelHalf = MATERIAL_MAX_HALF;
	materialKernelLength = materialKernelHalf * 2 + 1;
	for (int bin = 0; bin <= MATERIAL_KERNEL_BINS / 2; bin++)
	{
		for (int offset = 0; offset <= materialKernelHalf; offset++)
		{
			materialCos[bin][offset] = cos(2.0 * ROOM_PI * (double)bin * (double)offset / (double)MATERIAL_KERNEL_BINS);
		}
	}

	// Lookup table mapping a desired 4 kHz magnitude ratio to a one-pole lowpass coefficient.
	const double tableFrequency = (sampleRate * 0.45 < 4000.0) ? (double)sampleRate * 0.45 : 4000.0;
	const double tableOmega = 2.0 * ROOM_PI * tableFrequency / sampleRate;
	for (int index = 0; index < 129; index++)
	{
		const double ratio = (double)index / 128.0;
		if (ratio >= 0.9999)
		{
			lowpassTable[index] = 0.0f;
			continue;
		}
		double low = 0.0;
		double high = 0.999;
		for (int iteration = 0; iteration < 24; iteration++)
		{
			const double mid = 0.5 * (low + high);
			const double magnitude = (1.0 - mid) / sqrt(1.0 - 2.0 * mid * cos(tableOmega) + mid * mid);
			if (magnitude > ratio)
				low = mid;
			else
				high = mid;
		}
		lowpassTable[index] = (float)(0.5 * (low + high));
	}

	// Input history ring long enough for the maximum reflection time (1 s) plus margin.
	const unsigned requiredHistory = (unsigned)ceil((double)sampleRate * 1.25) + CONTROL_BLOCK * 4;
	unsigned capacity = 1;
	while (capacity < requiredHistory)
		capacity <<= 1;
	historyCapacity = capacity;
	historyMask = capacity - 1;
	historyLeft.assign(capacity, 0.0f);
	historyRight.assign(capacity, 0.0f);
	historyMono.assign(capacity, 0.0f);
	if (fullRange == 1) historyCenter.assign(capacity, 0.0f);

	// Ear-resonance FIRs for every binaural amount step (0% flat to 100% full).
	const unsigned earHalfRaw = (unsigned)llround(32.0 * (double)sampleRate / 48000.0);
	unsigned earHalf = earHalfRaw < 16 ? 16 : earHalfRaw;
	if (earHalf > 64)
		earHalf = 64;
	const int earBins = 512;
	const int halfBins = earBins / 2;
	const double quarterWaveHz = SOUND_SPEED_20C / (4.0 * 0.025);
	std::vector<double> earGainDb((size_t)halfBins + 1, 0.0);
	for (int bin = 0; bin <= halfBins; bin++)
	{
		const double frequency = (double)bin * (double)sampleRate / (double)earBins;
		double gainDb = 0.0;
		if (frequency > 0.0)
		{
			gainDb += modalGainDb(frequency, quarterWaveHz, 2.0, 10.5);
			gainDb += modalGainDb(frequency, 4800.0, 2.4, 4.5);
			gainDb += modalGainDb(frequency, 8200.0, 1.8, 2.5);
			if (frequency > 12000.0)
				gainDb -= 4.0 * log(frequency / 12000.0) / log(2.0);
			gainDb = clampDouble(gainDb, -24.0, 18.0);
		}
		earGainDb[bin] = gainDb;
	}
	earKernelLength = earHalf * 2 + 1;
	earKernels.assign((size_t)BINAURAL_AMOUNT_STEPS * earKernelLength, 0.0f);
	std::vector<double> magnitudes((size_t)halfBins + 1, 1.0);
	std::vector<double> kernelDouble(earKernelLength, 0.0);
	for (int step = 0; step < BINAURAL_AMOUNT_STEPS; step++)
	{
		const double amount = (double)step / (double)(BINAURAL_AMOUNT_STEPS - 1);
		for (int bin = 0; bin <= halfBins; bin++)
		{
			const double scaledDb = clampDouble(earGainDb[bin] * EAR_BASE_MIX * amount, -60.0, 40.0);
			magnitudes[bin] = pow(10.0, scaledDb / 20.0);
		}
		for (unsigned offset = 0; offset <= earHalf; offset++)
		{
			double accumulator = magnitudes[0];
			for (int bin = 1; bin < halfBins; bin++)
			{
				accumulator += 2.0 * magnitudes[bin] * cos(2.0 * ROOM_PI * (double)bin * (double)offset / (double)earBins);
			}
			accumulator += magnitudes[halfBins] * ((offset & 1u) == 0u ? 1.0 : -1.0);
			double value = (accumulator / (double)earBins) * 0.5 * (1.0 + cos(ROOM_PI * (double)offset / (double)earHalf));
			kernelDouble[earHalf + offset] = value;
			kernelDouble[earHalf - offset] = value;
		}
		double kernelSum = 0.0;
		for (unsigned i = 0; i < earKernelLength; i++)
			kernelSum += kernelDouble[i];
		if (fabs(kernelSum) > 1e-12 && fabs(magnitudes[0]) > 1e-12)
		{
			const double scale = magnitudes[0] / kernelSum;
			for (unsigned i = 0; i < earKernelLength; i++)
				kernelDouble[i] *= scale;
		}
		for (unsigned i = 0; i < earKernelLength; i++)
			earKernels[(size_t)step * earKernelLength + i] = (float)kernelDouble[i];
	}
	earHistoryLeft.assign(EAR_HISTORY_SIZE, 0.0f);
	earHistoryRight.assign(EAR_HISTORY_SIZE, 0.0f);

	headHalf = (int)llround(4.0 * (double)sampleRate / 48000.0);
	if (headHalf < 4) headHalf = 4;
	if (headHalf > HEAD_MAX_HALF) headHalf = HEAD_MAX_HALF;
	pinnaHalf = (int)llround(16.0 * (double)sampleRate / 48000.0);
	if (pinnaHalf < 16) pinnaHalf = 16;
	if (pinnaHalf > PINNA_MAX_HALF) pinnaHalf = PINNA_MAX_HALF;
	for (int bin = 0; bin <= HEAD_KERNEL_BINS / 2; bin++)
	{
		for (int offset = 0; offset <= headHalf; offset++)
			headCos[bin][offset] = cos(2.0 * ROOM_PI * (double)bin * (double)offset / (double)HEAD_KERNEL_BINS);
	}
	for (int bin = 0; bin <= PINNA_KERNEL_BINS / 2; bin++)
	{
		for (int offset = 0; offset <= pinnaHalf; offset++)
			pinnaCos[bin][offset] = cos(2.0 * ROOM_PI * (double)bin * (double)offset / (double)PINNA_KERNEL_BINS);
	}
	fadeStep = 1.0f / (sampleRate * ROOM_FADE_SECONDS);
	if (fadeStep <= 0.0f)
		fadeStep = 1.0f;
	tailFadeLength = (unsigned)llround((double)sampleRate * 0.100);
	if (tailFadeLength < 1)
		tailFadeLength = 1;
	tailChannelScratch.assign((size_t)4 * maxFrameCount, 0.0f);
	tailMonoScratch.assign(maxFrameCount, 0.0f);
	if (fullRange == 1) tailCenter.assign(maxFrameCount, 0.0f);
	tailCurrentLeft.assign(maxFrameCount, 0.0f);
	tailCurrentRight.assign(maxFrameCount, 0.0f);
	tailNextLeft.assign(maxFrameCount, 0.0f);
	tailNextRight.assign(maxFrameCount, 0.0f);
	unsigned delayCapacity = 1;
	const unsigned requiredDelay = (unsigned)ceil((double)sampleRate * 0.08) + 4;
	while (delayCapacity < requiredDelay)
		delayCapacity <<= 1;
	tailDelayMask = delayCapacity - 1;
	tailDelayLeft.assign(delayCapacity, 0.0f);
	tailDelayRight.assign(delayCapacity, 0.0f);

	fftwf_make_planner_thread_safe();
	memset(&builtTailParams, 0, sizeof(builtTailParams));
	if (sharedHeader != NULL && sharedHeader->Version == ROOM_PARAMS_VERSION && sharedHeader->Ready != 0)
	{
		const LONG seq1 = sharedHeader->Sequence;
		if (seq1 >= 2 && (seq1 & 1) == 0)
		{
			RoomParams initialParams;
			copySharedParams(sharedHeader, initialParams, surfaces, fullRange);
			MemoryBarrier();
			if (sharedHeader->Sequence == seq1)
			{
				currentTail = buildTailBank(initialParams);
				if (currentTail != NULL)
				{
					builtTailParams = initialParams;
					tailBuilt = true;
				}
			}
		}
	}
	tailThreadStop.store(false, std::memory_order_release);
	if (sharedHeader != NULL)
	{
		try
		{
			tailThread = std::thread(&DynamicConvolutionFilter::Engine::tailThreadProc, this);
		}
		catch (...)
		{
			LogF(L"Failed to start room tail thread");
		}
	}
}

DynamicConvolutionFilter::Engine::~Engine()
{
	stopTailThread();
	TailConvolutionBank* pending = pendingTail.exchange(NULL, std::memory_order_acq_rel);
	if (pending != NULL)
		delete pending;
	delete nextTail;
	delete currentTail;
	nextTail = NULL;
	currentTail = NULL;
	drainRetiredTail();
}

void DynamicConvolutionFilter::Engine::stopTailThread()
{
	tailThreadStop.store(true, std::memory_order_release);
	if (tailThread.joinable())
		tailThread.join();
}

void DynamicConvolutionFilter::Engine::drainRetiredTail()
{
	TailConvolutionBank* list = retiredTail.exchange(NULL, std::memory_order_acq_rel);
	while (list != NULL)
	{
		TailConvolutionBank* nextBank = list->retiredNext;
		delete list;
		list = nextBank;
	}
}

void DynamicConvolutionFilter::Engine::retireTail(TailConvolutionBank* bank)
{
	if (bank == NULL)
		return;
	TailConvolutionBank* head = retiredTail.load(std::memory_order_relaxed);
	do
	{
		bank->retiredNext = head;
	} while (!retiredTail.compare_exchange_weak(head, bank, std::memory_order_release, std::memory_order_relaxed));
}

TailConvolutionBank* DynamicConvolutionFilter::Engine::buildTailBank(const RoomParams& params)
{
	std::vector<float> channels[ROOM_TAIL_CHANNELS];
	unsigned length = 0;
	if (!generateTailChannels(params, (double)sampleRate, channels, length))
		return NULL;

	const int activeSpeakers = max(1, min(params.speakerCount, ROOM_SPEAKERS));
	const int activeChannels = activeSpeakers * ROOM_EARS;
	float* pointers[ROOM_TAIL_CHANNELS] = { NULL };
	for (int channel = 0; channel < activeChannels; channel++)
		pointers[channel] = channels[channel].data();
	TailConvolutionBank* bank = new (std::nothrow) TailConvolutionBank();
	if (bank == NULL)
		return NULL;
	if (!bank->initialize(maxFrameCount, pointers, activeChannels, length, activeChannels))
	{
		delete bank;
		return NULL;
	}
	return bank;
}

static bool tailShapeMatches(const RoomParams& a, const RoomParams& b)
{
	if (a.speakerCount != b.speakerCount)
		return false;
	if (fabs(a.width - b.width) > 1e-4 || fabs(a.depth - b.depth) > 1e-4 || fabs(a.height - b.height) > 1e-4
		|| fabs(a.temperatureC - b.temperatureC) > 1e-3 || fabs(a.maxReflectionTimeMs - b.maxReflectionTimeMs) > 1e-3
		|| fabs(a.tailDecayScale - b.tailDecayScale) > 1e-4)
		return false;
	for (int wall = 0; wall < 4; wall++)
	{
		for (int band = 0; band < ROOM_BAND_COUNT; band++)
		{
			if (fabs(a.wallAbsorption[wall][band] - b.wallAbsorption[wall][band]) > 1e-4)
				return false;
		}
	}
	for (int band = 0; band < ROOM_BAND_COUNT; band++)
	{
		if (fabs(a.floorAbsorption[band] - b.floorAbsorption[band]) > 1e-4
			|| fabs(a.ceilingAbsorption[band] - b.ceilingAbsorption[band]) > 1e-4)
			return false;
	}
	return true;
}

void DynamicConvolutionFilter::Engine::tailThreadProc()
{
	RoomParams lastBuilt = builtTailParams;
	bool hasBuilt = tailBuilt;
	RoomParams candidate;
	memset(&candidate, 0, sizeof(candidate));
	bool hasCandidate = false;
	ULONGLONG candidateSince = 0;
	while (!tailThreadStop.load(std::memory_order_acquire))
	{
		drainRetiredTail();
		if (sharedHeader == NULL || sharedHeader->Version != ROOM_PARAMS_VERSION || sharedHeader->Ready == 0)
		{
			Sleep(10);
			continue;
		}
		const LONG seq1 = sharedHeader->Sequence;
		if (seq1 < 2 || (seq1 & 1))
		{
			Sleep(2);
			continue;
		}
		RoomParams snapshot;
		copySharedParams(sharedHeader, snapshot, surfaces, fullRange);
		MemoryBarrier();
		const LONG seq2 = sharedHeader->Sequence;
		if (seq2 != seq1)
			continue;

		if (hasBuilt && tailShapeMatches(lastBuilt, snapshot))
		{
			hasCandidate = false;
			Sleep(10);
			continue;
		}
		if (!hasCandidate || !tailShapeMatches(candidate, snapshot))
		{
			candidate = snapshot;
			hasCandidate = true;
			candidateSince = GetTickCount64();
		}
		const ULONGLONG now = GetTickCount64();
		if (!hasBuilt || now - candidateSince >= 80)
		{
			TailConvolutionBank* bank = buildTailBank(candidate);
			if (bank != NULL)
			{
				TailConvolutionBank* oldPending = pendingTail.exchange(bank, std::memory_order_acq_rel);
				if (oldPending != NULL)
					delete oldPending;
				lastBuilt = candidate;
				builtTailParams = candidate;
				tailBuilt = true;
				hasBuilt = true;
				hasCandidate = false;
			}
		}
		Sleep(5);
	}
	drainRetiredTail();
}

void DynamicConvolutionFilter::Engine::processTailBank(
	TailConvolutionBank* bank,
	const float* inLeft,
	const float* inRight,
	const float* monoInput,
	unsigned frameCount,
	float* outLeft,
	float* outRight
	)
{
	if (bank == NULL || frameCount == 0)
		return;
	memset(outLeft, 0, frameCount * sizeof(float));
	memset(outRight, 0, frameCount * sizeof(float));
	const unsigned bankSpeakers = bank->activeChannelCount() / ROOM_EARS;
	const unsigned activeSpeakers = (unsigned)max(0, min(smoothParams.speakerCount, (int)bankSpeakers));
	float* channelLeft = tailChannelScratch.data();
	float* channelRight = channelLeft + maxFrameCount;
	for (unsigned speaker = 0; speaker < activeSpeakers; speaker++)
	{
		const float* input = source(speaker, inLeft, inRight, monoInput, tailCenter.data());
		bank->processChannel(speaker * ROOM_EARS, input, channelLeft, frameCount);
		bank->processChannel(speaker * ROOM_EARS + 1, input, channelRight, frameCount);
		const float gain = tailGain[speaker];
		for (unsigned i = 0; i < frameCount; i++)
		{
			outLeft[i] += gain * channelLeft[i];
			outRight[i] += gain * channelRight[i];
		}
	}
}

inline float lowpassCoefficientForRatio(const float* table, double ratio)
{
	double scaled = clampDouble(ratio, 0.0, 1.0) * 128.0;
	int index = (int)scaled;
	if (index >= 128)
		return table[128];
	const float fraction = (float)(scaled - (double)index);
	return table[index] + (table[index + 1] - table[index]) * fraction;
}

void DynamicConvolutionFilter::Engine::rebuildMaterialKernels()
{
	const int half = materialKernelHalf;
	const int halfBins = MATERIAL_KERNEL_BINS / 2;
	double surfaceMagnitude[6][MATERIAL_KERNEL_BINS / 2 + 1];
	for (int surface = 0; surface < 6; surface++)
	{
		const double* absorption = absorptionCurveForSurface(smoothParams, surface);
		for (int bin = 0; bin <= halfBins; bin++)
		{
			double frequency = (double)bin * (double)sampleRate / (double)MATERIAL_KERNEL_BINS;
			if (frequency < 1.0)
				frequency = 1.0;
			surfaceMagnitude[surface][bin] = sqrt(clampDouble(1.0 - absorptionAtFrequency(absorption, frequency), 0.0001, 1.0));
		}
	}

	for (int comboIndex = 0; comboIndex < materialComboCount; comboIndex++)
	{
		const MaterialCombo& combo = materialCombos[comboIndex];
		double magnitudes[MATERIAL_KERNEL_BINS / 2 + 1];
		for (int bin = 0; bin <= halfBins; bin++)
		{
			magnitudes[bin] =
				pow(surfaceMagnitude[0][bin], (double)combo.left) *
				pow(surfaceMagnitude[1][bin], (double)combo.right) *
				pow(surfaceMagnitude[2][bin], (double)combo.front) *
				pow(surfaceMagnitude[3][bin], (double)combo.back) *
				pow(surfaceMagnitude[4][bin], (double)combo.floor) *
				pow(surfaceMagnitude[5][bin], (double)combo.ceiling);
		}
		double data[MATERIAL_MAX_KERNEL_LEN];
		for (int i = 0; i < MATERIAL_MAX_KERNEL_LEN; i++)
			data[i] = 0.0;
		for (int offset = 0; offset <= half; offset++)
		{
			double accumulator = magnitudes[0];
			for (int bin = 1; bin < halfBins; bin++)
				accumulator += 2.0 * magnitudes[bin] * materialCos[bin][offset];
			accumulator += magnitudes[halfBins] * ((offset & 1) == 0 ? 1.0 : -1.0);
			double value = (accumulator / (double)MATERIAL_KERNEL_BINS) * 0.5 * (1.0 + cos(ROOM_PI * (double)offset / (double)half));
			data[half + offset] = value;
			data[half - offset] = value;
		}
		double sum = 0.0;
		for (int i = 0; i < materialKernelLength; i++)
			sum += data[i];
		const double targetDc = magnitudes[0];
		const double scale = (fabs(sum) > 1e-12 && fabs(targetDc) > 1e-12) ? targetDc / sum : 1.0;
		for (int i = 0; i < materialKernelLength; i++)
			materialKernel[comboIndex][i] = (float)(data[i] * scale);
		for (int i = materialKernelLength; i < MATERIAL_MAX_KERNEL_LEN; i++)
			materialKernel[comboIndex][i] = 0.0f;
		double kernelEnergy = 0.0;
		for (int i = 0; i < materialKernelLength; i++)
			kernelEnergy += (double)materialKernel[comboIndex][i] * (double)materialKernel[comboIndex][i];
		materialKernelEnergy[comboIndex] = (float)kernelEnergy;
	}

	for (int surface = 0; surface < 6; surface++)
	{
		const double* absorption = absorptionCurveForSurface(smoothParams, surface);
		for (int band = 0; band < ROOM_BAND_COUNT; band++)
			materialKernelAbs[surface][band] = absorption[band];
	}
	materialKernelsValid = true;
}

void DynamicConvolutionFilter::Engine::rebuildDirectKernel(int speaker, int ear, double frontness, double shadowStrength, double binauralAmount)
{
	const int headBins = HEAD_KERNEL_BINS;
	const int headHalfBins = headBins / 2;
	double headMagnitude[HEAD_KERNEL_BINS / 2 + 1];
	for (int bin = 0; bin <= headHalfBins; bin++)
	{
		const double frequency = (double)bin * (double)sampleRate / (double)headBins;
		const double hf = (frequency * frequency) / (frequency * frequency + 2500.0 * 2500.0);
		const double attenuationDb = clampDouble(shadowStrength, 0.0, 1.0) * (HEAD_BASE_ATTENUATION_DB + HEAD_HF_ATTENUATION_DB * hf) * clampDouble(binauralAmount, 0.0, 1.0);
		headMagnitude[bin] = pow(10.0, -attenuationDb / 20.0);
	}
	double headData[HEAD_MAX_HALF * 2 + 1];
	for (int i = 0; i < HEAD_MAX_HALF * 2 + 1; i++)
		headData[i] = 0.0;
	for (int offset = 0; offset <= headHalf; offset++)
	{
		double accumulator = headMagnitude[0];
		for (int bin = 1; bin < headHalfBins; bin++)
			accumulator += 2.0 * headMagnitude[bin] * headCos[bin][offset];
		accumulator += headMagnitude[headHalfBins] * ((offset & 1) == 0 ? 1.0 : -1.0);
		const double value = (accumulator / (double)headBins) * 0.5 * (1.0 + cos(ROOM_PI * (double)offset / (double)(headHalf > 0 ? headHalf : 1)));
		headData[headHalf + offset] = value;
		headData[headHalf - offset] = value;
	}
	const int headLength = headHalf * 2 + 1;
	double headSum = 0.0;
	for (int i = 0; i < headLength; i++)
		headSum += headData[i];
	if (fabs(headSum) > 1e-12 && fabs(headMagnitude[0]) > 1e-12)
	{
		const double scale = headMagnitude[0] / headSum;
		for (int i = 0; i < headLength; i++)
			headData[i] *= scale;
	}

	const int pinnaBins = PINNA_KERNEL_BINS;
	const int pinnaHalfBins = pinnaBins / 2;
	double pinnaMagnitude[PINNA_KERNEL_BINS / 2 + 1];
	for (int bin = 0; bin <= pinnaHalfBins; bin++)
	{
		double frequency = (double)bin * (double)sampleRate / (double)pinnaBins;
		if (frequency < 1.0)
			frequency = 1.0;
		const double frontCue = exp(-0.5 * pow(log(frequency / PINNA_FRONT_HZ) / PINNA_FRONT_LOG_WIDTH, 2.0)) * PINNA_FRONT_GAIN_DB;
		const double rearCue = exp(-0.5 * pow(log(frequency / PINNA_REAR_HZ) / PINNA_REAR_LOG_WIDTH, 2.0)) * PINNA_REAR_GAIN_DB;
		const double directionalDb = frontness * (frontCue + rearCue) * clampDouble(binauralAmount, 0.0, 1.0);
		pinnaMagnitude[bin] = pow(10.0, clampDouble(directionalDb, -6.0, 6.0) / 20.0);
	}
	double pinnaData[PINNA_MAX_HALF * 2 + 1];
	for (int i = 0; i < PINNA_MAX_HALF * 2 + 1; i++)
		pinnaData[i] = 0.0;
	for (int offset = 0; offset <= pinnaHalf; offset++)
	{
		double accumulator = pinnaMagnitude[0];
		for (int bin = 1; bin < pinnaHalfBins; bin++)
			accumulator += 2.0 * pinnaMagnitude[bin] * pinnaCos[bin][offset];
		accumulator += pinnaMagnitude[pinnaHalfBins] * ((offset & 1) == 0 ? 1.0 : -1.0);
		const double value = (accumulator / (double)pinnaBins) * 0.5 * (1.0 + cos(ROOM_PI * (double)offset / (double)(pinnaHalf > 0 ? pinnaHalf : 1)));
		pinnaData[pinnaHalf + offset] = value;
		pinnaData[pinnaHalf - offset] = value;
	}
	const int pinnaLength = pinnaHalf * 2 + 1;
	double pinnaSum = 0.0;
	for (int i = 0; i < pinnaLength; i++)
		pinnaSum += pinnaData[i];
	if (fabs(pinnaSum) > 1e-12 && fabs(pinnaMagnitude[0]) > 1e-12)
	{
		const double scale = pinnaMagnitude[0] / pinnaSum;
		for (int i = 0; i < pinnaLength; i++)
			pinnaData[i] *= scale;
	}

	const int combinedLength = headLength + pinnaLength - 1;
	if (combinedLength > DIRECT_KERNEL_MAX_LEN)
	{
		directKernelLength[speaker][ear] = DIRECT_KERNEL_MAX_LEN;
	}
	else
	{
		directKernelLength[speaker][ear] = combinedLength;
	}
	double combined[DIRECT_KERNEL_MAX_LEN];
	for (int i = 0; i < DIRECT_KERNEL_MAX_LEN; i++)
		combined[i] = 0.0;
	for (int i = 0; i < headLength; i++)
	{
		for (int j = 0; j < pinnaLength && i + j < DIRECT_KERNEL_MAX_LEN; j++)
			combined[i + j] += headData[i] * pinnaData[j];
	}
	double kernelEnergy = 0.0;
	for (int i = 0; i < DIRECT_KERNEL_MAX_LEN; i++)
	{
		directKernel[speaker][ear][i] = (float)combined[i];
		kernelEnergy += combined[i] * combined[i];
	}
	directKernelEnergy[speaker][ear] = (float)kernelEnergy;
	directFrontness[speaker][ear] = (float)frontness;
	directShadow[speaker][ear] = (float)shadowStrength;
	directBinauralAmount[speaker][ear] = (float)binauralAmount;
	directKernelValid[speaker][ear] = true;
}

void DynamicConvolutionFilter::Engine::readSnapshot(volatile ROOM_PARAMS_SHARED* sharedHeader, RoomParams& destination)
{
	if (sharedHeader == NULL || sharedHeader->Version != ROOM_PARAMS_VERSION || sharedHeader->Ready == 0)
		return;

	const LONG seq1 = sharedHeader->Sequence;
	if (seq1 < 2 || (seq1 & 1))
		return;
	if (seq1 == lastSequence)
	{
		hasParams = true;
		return;
	}

	RoomParams snapshot;
	copySharedParams(sharedHeader, snapshot, surfaces, fullRange);
	MemoryBarrier();
	const LONG seq2 = sharedHeader->Sequence;
	if (seq2 != seq1)
		return;

	destination = snapshot;
	lastSequence = seq1;
	hasParams = true;
}

void DynamicConvolutionFilter::Engine::updateWooferLowpassCoefficients()
{
	const double cutoff = clampDouble(smoothParams.wooferLowpassHz, 40.0, 200.0);
	const double omega = 2.0 * ROOM_PI * cutoff / max((double)sampleRate, 1.0);
	const double sn = sin(omega);
	const double cs = cos(omega);
	const double alpha = sn / (2.0 * 0.7071067811865476);
	const double a0 = 1.0 + alpha;
	wooferLpB0 = (float)((1.0 - cs) * 0.5 / a0);
	wooferLpB1 = (float)((1.0 - cs) / a0);
	wooferLpB2 = (float)((1.0 - cs) * 0.5 / a0);
	wooferLpA1 = (float)(-2.0 * cs / a0);
	wooferLpA2 = (float)((1.0 - alpha) / a0);
}

float DynamicConvolutionFilter::Engine::processWooferLowpass(float input, float* state1, float* state2)
{
	float sample = input;
	for (int stage = 0; stage < 2; stage++)
	{
		const float output = wooferLpB0 * sample + state1[stage];
		state1[stage] = wooferLpB1 * sample - wooferLpA1 * output + state2[stage];
		state2[stage] = wooferLpB2 * sample - wooferLpA2 * output;
		sample = output;
	}
	return sample;
}

void DynamicConvolutionFilter::Engine::updateControl(unsigned chunkFrames, bool firstBlock, const float* inLeft, const float* inRight)
{
	(void)inLeft;
	(void)inRight;
	const double dt = (double)chunkFrames / (double)sampleRate;
	const double geometryAlpha = firstBlock ? 1.0 : (1.0 - exp(-dt / GEOMETRY_TAU_SEC));
	const double pathAlpha = firstBlock ? 1.0 : (1.0 - exp(-dt / PATH_TAU_SEC));
	const double fdnAlpha = firstBlock ? 1.0 : (1.0 - exp(-dt / FDN_TAU_SEC));

	RoomParams& smooth = smoothParams;
	const RoomParams& target = targetParams;
	if (firstBlock)
	{
		smooth = target;
	}
	else
	{
		smooth.width += (target.width - smooth.width) * geometryAlpha;
		smooth.depth += (target.depth - smooth.depth) * geometryAlpha;
		smooth.height += (target.height - smooth.height) * geometryAlpha;
		smooth.temperatureC += (target.temperatureC - smooth.temperatureC) * geometryAlpha;
		smooth.reflectionOrder += (target.reflectionOrder - smooth.reflectionOrder) * geometryAlpha;
		smooth.maxReflectionTimeMs += (target.maxReflectionTimeMs - smooth.maxReflectionTimeMs) * geometryAlpha;
		smooth.roomPreampDb += (target.roomPreampDb - smooth.roomPreampDb) * geometryAlpha;
		smooth.wooferLowpassHz += (target.wooferLowpassHz - smooth.wooferLowpassHz) * geometryAlpha;
		smooth.preDelayMs += (target.preDelayMs - smooth.preDelayMs) * pathAlpha;
		smooth.earlyGainDb += (target.earlyGainDb - smooth.earlyGainDb) * pathAlpha;
		smooth.tailGainDb += (target.tailGainDb - smooth.tailGainDb) * pathAlpha;
		smooth.clarity += (target.clarity - smooth.clarity) * pathAlpha;
		smooth.hfDampingDb += (target.hfDampingDb - smooth.hfDampingDb) * pathAlpha;
		smooth.tailDecayScale += (target.tailDecayScale - smooth.tailDecayScale) * pathAlpha;
		smooth.wetWidth += (target.wetWidth - smooth.wetWidth) * pathAlpha;
		smooth.bassMonoHz += (target.bassMonoHz - smooth.bassMonoHz) * pathAlpha;
		smooth.duckingDb += (target.duckingDb - smooth.duckingDb) * pathAlpha;
		smooth.presenceDuckDb += (target.presenceDuckDb - smooth.presenceDuckDb) * pathAlpha;
		smooth.binauralAmount += (target.binauralAmount - smooth.binauralAmount) * pathAlpha;
		for (int speaker = 0; speaker < ROOM_SPEAKERS; speaker++)
		{
			double aimDelta = target.speakerAimDeg[speaker] - smooth.speakerAimDeg[speaker];
			while (aimDelta > 180.0) aimDelta -= 360.0;
			while (aimDelta < -180.0) aimDelta += 360.0;
			smooth.speakerAimDeg[speaker] += aimDelta * geometryAlpha;
			smooth.speakerAimPitchDeg[speaker] += (target.speakerAimPitchDeg[speaker] - smooth.speakerAimPitchDeg[speaker]) * geometryAlpha;
			smooth.speakerBeamWidthDeg[speaker] += (target.speakerBeamWidthDeg[speaker] - smooth.speakerBeamWidthDeg[speaker]) * geometryAlpha;
		}
		for (int band = 0; band < 6; band++)
		{
			if (target.reflectionBandHz[band] <= 0.0)
			{
				smooth.reflectionBandHz[band] = 0.0;
				smooth.reflectionBandQ[band] = 1.0;
				smooth.reflectionBandRate[band] = 100.0;
				smooth.reflectionBandShape[band] = 0;
				smooth.reflectionBandEnabled[band] = false;
			}
			else if (smooth.reflectionBandHz[band] <= 0.0)
			{
				smooth.reflectionBandHz[band] = target.reflectionBandHz[band];
				smooth.reflectionBandQ[band] = target.reflectionBandQ[band];
				smooth.reflectionBandRate[band] = target.reflectionBandRate[band];
				smooth.reflectionBandShape[band] = target.reflectionBandShape[band];
				smooth.reflectionBandEnabled[band] = target.reflectionBandEnabled[band];
			}
			else
			{
				smooth.reflectionBandHz[band] += (target.reflectionBandHz[band] - smooth.reflectionBandHz[band]) * pathAlpha;
				smooth.reflectionBandQ[band] += (target.reflectionBandQ[band] - smooth.reflectionBandQ[band]) * pathAlpha;
				smooth.reflectionBandRate[band] += (target.reflectionBandRate[band] - smooth.reflectionBandRate[band]) * pathAlpha;
				smooth.reflectionBandShape[band] = target.reflectionBandShape[band];
				smooth.reflectionBandEnabled[band] = target.reflectionBandEnabled[band];
			}
		}
		smooth.listenerX += (target.listenerX - smooth.listenerX) * geometryAlpha;
		smooth.listenerY += (target.listenerY - smooth.listenerY) * geometryAlpha;
		double facingDelta = target.listenerFacingDeg - smooth.listenerFacingDeg;
		while (facingDelta > 180.0) facingDelta -= 360.0;
		while (facingDelta < -180.0) facingDelta += 360.0;
		smooth.listenerFacingDeg += facingDelta * geometryAlpha;
		while (smooth.listenerFacingDeg >= 360.0) smooth.listenerFacingDeg -= 360.0;
		while (smooth.listenerFacingDeg < 0.0) smooth.listenerFacingDeg += 360.0;
		const int previousSpeakerCount = smooth.speakerCount;
		smooth.speakerCount = target.speakerCount;
		for (int speaker = 0; speaker < target.speakerCount; speaker++)
		{
			if (speaker >= previousSpeakerCount)
			{
				smooth.speakerX[speaker] = target.speakerX[speaker];
				smooth.speakerY[speaker] = target.speakerY[speaker];
				smooth.speakerZ[speaker] = target.speakerZ[speaker];
				smooth.speakerGainDb[speaker] = target.speakerGainDb[speaker];
				smooth.speakerPolarity[speaker] = target.speakerPolarity[speaker];
				continue;
			}
			smooth.speakerX[speaker] += (target.speakerX[speaker] - smooth.speakerX[speaker]) * geometryAlpha;
			smooth.speakerY[speaker] += (target.speakerY[speaker] - smooth.speakerY[speaker]) * geometryAlpha;
			smooth.speakerZ[speaker] += (target.speakerZ[speaker] - smooth.speakerZ[speaker]) * geometryAlpha;
			smooth.speakerGainDb[speaker] += (target.speakerGainDb[speaker] - smooth.speakerGainDb[speaker]) * geometryAlpha;
			smooth.speakerPolarity[speaker] += (target.speakerPolarity[speaker] - smooth.speakerPolarity[speaker]) * geometryAlpha;
		}
		for (int band = 0; band < ROOM_BAND_COUNT; band++)
		{
			for (int wall = 0; wall < 4; wall++)
				smooth.wallAbsorption[wall][band] += (target.wallAbsorption[wall][band] - smooth.wallAbsorption[wall][band]) * geometryAlpha;
			smooth.floorAbsorption[band] += (target.floorAbsorption[band] - smooth.floorAbsorption[band]) * geometryAlpha;
			smooth.ceilingAbsorption[band] += (target.ceilingAbsorption[band] - smooth.ceilingAbsorption[band]) * geometryAlpha;
		}
	}
	smooth.limiter = target.limiter;
	smooth.sourceMode = target.sourceMode;
	updateWooferLowpassCoefficients();

	const double clarityAmount = clampDouble(smooth.clarity, 0.0, 100.0) / 100.0;
	const double clarityTrimDb = -6.0 * clarityAmount;
	const double earlyGainLinear = pow(10.0, (clampDouble(smooth.earlyGainDb, -12.0, 6.0) + clarityTrimDb) / 20.0);
	const double tailGainLinear = pow(10.0, (clampDouble(smooth.tailGainDb, -12.0, 6.0) + clarityTrimDb) / 20.0);
	const double effectiveDampingDb = clampDouble(smooth.hfDampingDb, 0.0, 12.0) + 6.0 * clarityAmount;
	const double dampingRatio = pow(10.0, -effectiveDampingDb / 20.0);
	const double preDelaySamples = clampDouble(smooth.preDelayMs, 0.0, 60.0) * 0.001 * (double)sampleRate;
	tailDampLp = lowpassCoefficientForRatio(lowpassTable, dampingRatio);
	const double bassMono = clampDouble(smooth.bassMonoHz, 0.0, 200.0);
	bassMonoCoeff = bassMono > 0.0 ? (float)exp(-2.0 * ROOM_PI * bassMono / (double)sampleRate) : 0.0f;

	for (int band = 0; band < 6; band++)
	{
		ReflectionBiquad& biquad = reflectionBiquads[band];
		const int shape = (int)clampDouble((double)smooth.reflectionBandShape[band], 0.0, 7.0);
		const bool gainShape = shape <= 2;
		if (smooth.reflectionBandHz[band] <= 0.0 || !smooth.reflectionBandEnabled[band]
			|| (gainShape && smooth.reflectionBandRate[band] >= 99.99))
		{
			biquad.active = false;
			memset(biquad.x1, 0, sizeof(biquad.x1));
			memset(biquad.x2, 0, sizeof(biquad.x2));
			memset(biquad.y1, 0, sizeof(biquad.y1));
			memset(biquad.y2, 0, sizeof(biquad.y2));
			continue;
		}
		const double frequency = clampDouble(smooth.reflectionBandHz[band], 20.0, min(20000.0, (double)sampleRate * 0.45));
		const double q = clampDouble(smooth.reflectionBandQ[band], 0.1, 20.0);
		const double rate = clampDouble(smooth.reflectionBandRate[band], 0.0, 100.0);
		const double gainDb = gainShape ? 20.0 * log10(max(rate, 0.001) / 100.0) : 0.0;
		const double A = pow(10.0, gainShape ? gainDb / 40.0 : gainDb / 20.0);
		const double omega = 2.0 * ROOM_PI * frequency / (double)sampleRate;
		const double sn = sin(omega);
		const double cs = cos(omega);
		const double alpha = sn / (2.0 * q);
		const double beta = 2.0 * sqrt(A) * alpha;
		double b0;
		double b1;
		double b2;
		double a0;
		double a1;
		double a2;
		switch (shape)
		{
		case 1: // low shelf
			b0 = A * ((A + 1.0) - (A - 1.0) * cs + beta);
			b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cs);
			b2 = A * ((A + 1.0) - (A - 1.0) * cs - beta);
			a0 = (A + 1.0) + (A - 1.0) * cs + beta;
			a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cs);
			a2 = (A + 1.0) + (A - 1.0) * cs - beta;
			break;
		case 2: // high shelf
			b0 = A * ((A + 1.0) + (A - 1.0) * cs + beta);
			b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cs);
			b2 = A * ((A + 1.0) + (A - 1.0) * cs - beta);
			a0 = (A + 1.0) - (A - 1.0) * cs + beta;
			a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cs);
			a2 = (A + 1.0) - (A - 1.0) * cs - beta;
			break;
		case 3: // high pass (low cut)
			b0 = (1.0 + cs) / 2.0;
			b1 = -(1.0 + cs);
			b2 = (1.0 + cs) / 2.0;
			a0 = 1.0 + alpha;
			a1 = -2.0 * cs;
			a2 = 1.0 - alpha;
			break;
		case 4: // low pass (high cut)
			b0 = (1.0 - cs) / 2.0;
			b1 = 1.0 - cs;
			b2 = (1.0 - cs) / 2.0;
			a0 = 1.0 + alpha;
			a1 = -2.0 * cs;
			a2 = 1.0 - alpha;
			break;
		case 5: // notch
			b0 = 1.0;
			b1 = -2.0 * cs;
			b2 = 1.0;
			a0 = 1.0 + alpha;
			a1 = -2.0 * cs;
			a2 = 1.0 - alpha;
			break;
		case 6: // band pass
			b0 = alpha;
			b1 = 0.0;
			b2 = -alpha;
			a0 = 1.0 + alpha;
			a1 = -2.0 * cs;
			a2 = 1.0 - alpha;
			break;
		case 7: // all pass
			b0 = 1.0 - alpha;
			b1 = -2.0 * cs;
			b2 = 1.0 + alpha;
			a0 = 1.0 + alpha;
			a1 = -2.0 * cs;
			a2 = 1.0 - alpha;
			break;
		default: // peaking bell
			b0 = 1.0 + alpha * A;
			b1 = -2.0 * cs;
			b2 = 1.0 - alpha * A;
			a0 = 1.0 + alpha / A;
			a1 = -2.0 * cs;
			a2 = 1.0 - alpha / A;
			break;
		}
		biquad.b0 = (float)(b0 / a0);
		biquad.b1 = (float)(b1 / a0);
		biquad.b2 = (float)(b2 / a0);
		biquad.a1 = (float)(a1 / a0);
		biquad.a2 = (float)(a2 / a0);
		biquad.active = true;
	}

	bool kernelsNeedUpdate = !materialKernelsValid;
	if (!kernelsNeedUpdate)
	{
		for (int surface = 0; surface < 6 && !kernelsNeedUpdate; surface++)
		{
			const double* current = absorptionCurveForSurface(smoothParams, surface);
			for (int band = 0; band < ROOM_BAND_COUNT; band++)
			{
				if (fabs(current[band] - materialKernelAbs[surface][band]) > 0.0005)
				{
					kernelsNeedUpdate = true;
					break;
				}
			}
		}
	}
	if (kernelsNeedUpdate)
		rebuildMaterialKernels();

	const double soundSpeed = 331.3 * sqrt(1.0 + smooth.temperatureC / 273.15);
	const double facingRad = smooth.listenerFacingDeg * ROOM_PI / 180.0;
	const double rightX = cos(facingRad);
	const double rightY = sin(facingRad);
	const double frontX = sin(facingRad);
	const double frontY = -cos(facingRad);
	const double halfEar = EAR_TO_EAR_M * 0.5;
	const double earX[ROOM_EARS] = { smooth.listenerX - rightX * halfEar, smooth.listenerX + rightX * halfEar };
	const double earY[ROOM_EARS] = { smooth.listenerY - rightY * halfEar, smooth.listenerY + rightY * halfEar };
	const double earZ = acoustics::earHeight;
	const double maxTimeSec = smooth.maxReflectionTimeMs * 0.001;
	int effectiveOrder = (int)llround(clampDouble(smooth.reflectionOrder, 0.0, (double)EARLY_MAX_ORDER));
	if (sampleRate >= 150000.0f)
	{
		if (effectiveOrder > 2)
			effectiveOrder = 2;
	}
	else if (sampleRate >= 90000.0f && effectiveOrder > 3)
	{
		effectiveOrder = 3;
	}
	if (effectiveOrder < materialActiveMaxOrder)
		for (int i = 1; i < materialComboCount; ++i)
			if (materialCombos[i].order > effectiveOrder && materialCombos[i].order <= materialActiveMaxOrder)
				for (int ear = 0; ear < ROOM_EARS; ++ear)
					diffusers[ear][i].clear();
	materialActiveMaxOrder = effectiveOrder;

	const double hfFrac1k = 1.0e6 / (1.0e6 + 2500.0 * 2500.0);
	const double hfFrac4k = 16.0e6 / (16.0e6 + 2500.0 * 2500.0);
	const double headHfExponent = HEAD_HF_ATTENUATION_DB * (hfFrac4k - hfFrac1k);
	const double binauralAmount = clampDouble(smooth.binauralAmount, 0.0, 1.0);
	const bool headSource = smooth.sourceMode != 0;
	double nearestCenterDistance = 1.0e30;

	for (int speaker = 0; speaker < smooth.speakerCount; speaker++)
	{
		const double speakerGain = headSource ? 1.0 : pow(10.0, smooth.speakerGainDb[speaker] / 20.0) * smooth.speakerPolarity[speaker];
		const double sourceX = headSource ? smooth.listenerX : smooth.speakerX[speaker];
		const double sourceY = headSource ? smooth.listenerY : smooth.speakerY[speaker];
		const double sourceZ = headSource ? acoustics::earHeight : smooth.speakerZ[speaker];
		const double centerDx = smooth.listenerX - sourceX;
		const double centerDy = smooth.listenerY - sourceY;
		const double centerDz = acoustics::earHeight - sourceZ;
		const double centerDistance = max(acoustics::minDirectDistance, sqrt(centerDx * centerDx + centerDy * centerDy + centerDz * centerDz));
		if (centerDistance < nearestCenterDistance)
			nearestCenterDistance = centerDistance;

		const double aimRadians = headSource ? 0.0 : smooth.speakerAimDeg[speaker] * ROOM_PI / 180.0;
		const double aimPitch = headSource ? 0.0 : smooth.speakerAimPitchDeg[speaker] * ROOM_PI / 180.0;
		const double beamX = sin(aimRadians) * cos(aimPitch);
		const double beamY = -cos(aimRadians) * cos(aimPitch);
		const double beamZ = sin(aimPitch);
		const double beamWidth = headSource ? 0.0 : clampDouble(smooth.speakerBeamWidthDeg[speaker], 0.0, 160.0);
		double beamExponent = 0.0;
		if (beamWidth > 0.0)
		{
			const double halfBeam = beamWidth * ROOM_PI / 180.0 * 0.5;
			const double edge = max(1e-6, 0.5 + 0.5 * cos(halfBeam));
			beamExponent = log(3.0 / 7.0) / log(edge);
		}
		auto beamGain = [&](double dx, double dy, double dz) -> double
		{
			if (beamExponent == 0.0)
				return 1.0;
			const double distance = sqrt(dx * dx + dy * dy + dz * dz);
			if (!(distance > 1e-12))
				return 1.0;
			const double cosine = clampDouble((beamX * dx + beamY * dy + beamZ * dz) / distance, -1.0, 1.0);
			return 0.125 + 0.875 * pow(clampDouble(0.5 + 0.5 * cosine, 0.0, 1.0), beamExponent);
		};

		for (int ear = 0; ear < ROOM_EARS; ear++)
		{
			double directFrontnessTarget = 0.0;
			double directShadowTarget = 0.0;
			bool haveDirect = false;
			for (int cellIndex = 0; cellIndex < cellCount; cellIndex++)
			{
				const ImageCell& cell = cells[cellIndex];
				EarlyPath& path = paths[speaker][ear][cellIndex];
				path.isDirect = cell.order == 0 && !headSource;
				path.comboIndex = cell.comboIndex;

				double desiredDelay = (double)path.delayStart;
				double desiredGain = 0.0;
				double desiredLp = (double)path.lpStart;
				double frontness = 0.0;

				if (cell.order <= effectiveOrder && !(headSource && cell.order == 0))
				{
					const double imageX = image1D(sourceX, smooth.width, cell.ix);
					const double imageY = image1D(sourceY, smooth.depth, cell.iy);
					const double imageZ = image1D(sourceZ, smooth.height, cell.iz);
					const double dx = earX[ear] - imageX;
					const double dy = earY[ear] - imageY;
					const double dz = earZ - imageZ;
					double distance = sqrt(dx * dx + dy * dy + dz * dz);
					if (!isfinite(distance) || distance < 0.05)
						distance = 0.05;
					const double delaySec = distance / soundSpeed;
					const double delaySamples = delaySec * (double)sampleRate;
					desiredDelay = delaySamples + (cell.order > 0 ? preDelaySamples : 0.0);
					if (delaySamples > (double)(historyCapacity - 8))
						desiredDelay = (double)(historyCapacity - 8);
					if (desiredDelay > (double)(historyCapacity - 8))
						desiredDelay = (double)(historyCapacity - 8);

					if (!(cell.order > 0 && delaySec > maxTimeSec) && delaySamples < (double)(historyCapacity - 8))
					{
						const double centerDx = imageX - smooth.listenerX;
						const double centerDy = imageY - smooth.listenerY;
						const double horizontal = sqrt(centerDx * centerDx + centerDy * centerDy);
						double lateral = 0.0;
						if (horizontal > 1e-9)
							lateral = (centerDx * rightX + centerDy * rightY) / horizontal;
						const double sameSide = (ear == 0 ? -1.0 : 1.0) * lateral;
						const double shadowStrength = clampDouble(-sameSide, 0.0, 1.0);
						const double headAttenuationDb = shadowStrength * (HEAD_BASE_ATTENUATION_DB + HEAD_HF_ATTENUATION_DB * hfFrac1k) * binauralAmount;
						const double headScalar = pow(10.0, -headAttenuationDb / 20.0);
						const double headHf = pow(10.0, -shadowStrength * headHfExponent * binauralAmount / 20.0);
						if (cell.order == 0)
						{
							if (horizontal > 1e-9)
								frontness = clampDouble((centerDx * frontX + centerDy * frontY) / horizontal, -1.0, 1.0);
							directFrontnessTarget = frontness;
							directShadowTarget = shadowStrength;
							haveDirect = true;
						}

						const double distanceGain = acoustics::directGain(distance);
						const double spread = headSource ? 1.0 : (cell.order == 0 ? 1.0 : pow(SPEAKER_DIRECTIVITY, (double)cell.order));
						const double pressure = headSource ? 1.0 : (cell.order == 0
							? beamGain(earX[ear] - sourceX, earY[ear] - sourceY, earZ - sourceZ)
							: beamGain(imageX - earX[ear], imageY - earY[ear], imageZ - earZ));
						if (cell.order == 0)
							desiredGain = speakerGain * distanceGain * pressure;
						else
							desiredGain = speakerGain * spread * distanceGain * headScalar * pressure * earlyGainLinear;
						const double hfRatio = clampDouble(cell.order == 0 ? headHf : headHf * dampingRatio, 0.02, 1.0);
						desiredLp = (double)lowpassCoefficientForRatio(lowpassTable, hfRatio);
					}
				}

				if (firstBlock)
				{
					path.delayStart = path.delayEnd = (float)clampDouble(desiredDelay, 0.0, (double)(historyCapacity - 8));
					path.gainStart = path.gainEnd = (float)desiredGain;
					path.lpStart = path.lpEnd = (float)desiredLp;
				}
				else
				{
					const float delayTarget = (float)clampDouble(desiredDelay, 0.0, (double)(historyCapacity - 8));
					path.delayEnd = path.delayStart + (delayTarget - path.delayStart) * (float)pathAlpha;
					path.gainEnd = path.gainStart + ((float)desiredGain - path.gainStart) * (float)pathAlpha;
					path.lpEnd = path.lpStart + ((float)desiredLp - path.lpStart) * (float)pathAlpha;
				}

			}
			if (haveDirect && (!directKernelValid[speaker][ear]
				|| fabs(directFrontnessTarget - (double)directFrontness[speaker][ear]) > 0.002
				|| fabs(directShadowTarget - (double)directShadow[speaker][ear]) > 0.004
				|| fabs(binauralAmount - (double)directBinauralAmount[speaker][ear]) > 0.002))
			{
				rebuildDirectKernel(speaker, ear, directFrontnessTarget, directShadowTarget, binauralAmount);
			}
		}
	}

	const double earHalfDelay = (double)((earKernelLength - 1) / 2);
	const double directKernelDelay = (double)(headHalf + pinnaHalf);
	const double dryDelayTarget = clampDouble(
		nearestCenterDistance / soundSpeed * (double)sampleRate + earHalfDelay + directKernelDelay,
		0.0, (double)(historyCapacity - 8));
	if (firstBlock)
	{
		dryDelayStart = dryDelayEnd = (float)dryDelayTarget;
	}
	else
	{
		dryDelayEnd = dryDelayStart + ((float)dryDelayTarget - dryDelayStart) * (float)pathAlpha;
	}

	// Tail level: same 25% energy ratio relative to each speaker's early response as the 0.0.8 synth.
	for (int speaker = 0; speaker < smooth.speakerCount; speaker++)
	{
		double earlyEnergy = 0.0;
		for (int ear = 0; ear < ROOM_EARS; ear++)
		{
			for (int cellIndex = 0; cellIndex < cellCount; cellIndex++)
			{
				const ImageCell& cell = cells[cellIndex];
				if (cell.order > effectiveOrder)
					continue;
				const EarlyPath& path = paths[speaker][ear][cellIndex];
				const double gain = (double)path.gainEnd;
				if (fabs(gain) < 1.0e-9)
					continue;
				const double baseGain = cell.order == 0 || fabs(earlyGainLinear) < 1e-6
					? gain
					: gain / earlyGainLinear;
				const double kernelEnergy = cell.order == 0
					? (double)directKernelEnergy[speaker][ear]
					: (double)materialKernelEnergy[cell.comboIndex];
				earlyEnergy += baseGain * baseGain * kernelEnergy;
			}
		}
		const float target = (float)(0.5 * sqrt(earlyEnergy > 0.0 ? earlyEnergy : 0.0) * tailGainLinear);
		if (firstBlock)
			tailGain[speaker] = target;
		else
			tailGain[speaker] += (target - tailGain[speaker]) * (float)fdnAlpha;
	}
	for (int speaker = smooth.speakerCount; speaker < ROOM_SPEAKERS; speaker++)
		tailGain[speaker] = 0.0f;
}

void DynamicConvolutionFilter::Engine::processChunk(
	float* outLeft,
	float* outRight,
	const float* inLeft,
	const float* inRight,
	unsigned chunkFrames,
	const float* tailLeft,
	const float* tailRight
	)
{
	float inputLeft[CONTROL_BLOCK];
	float inputRight[CONTROL_BLOCK];
	float directLeft[CONTROL_BLOCK];
	float directRight[CONTROL_BLOCK];
	float earlyLeft[CONTROL_BLOCK];
	float earlyRight[CONTROL_BLOCK];
	float roomLeft[CONTROL_BLOCK];
	float roomRight[CONTROL_BLOCK];
	float materialBusLeft[MATERIAL_COMBOS][CONTROL_BLOCK];
	float materialBusRight[MATERIAL_COMBOS][CONTROL_BLOCK];

	if (chunkFrames > CONTROL_BLOCK)
		chunkFrames = CONTROL_BLOCK;
	memset(materialBusLeft, 0, sizeof(materialBusLeft));
	memset(materialBusRight, 0, sizeof(materialBusRight));
	for (unsigned i = 0; i < chunkFrames; i++)
	{
		inputLeft[i] = inLeft[i];
		inputRight[i] = inRight[i];
		directLeft[i] = 0.0f;
		directRight[i] = 0.0f;
		earlyLeft[i] = 0.0f;
		earlyRight[i] = 0.0f;
	}

	const unsigned long long chunkStart = historyWritePos;
	for (unsigned i = 0; i < chunkFrames; i++)
	{
		const unsigned index = (unsigned)((chunkStart + (unsigned long long)i) & (unsigned long long)historyMask);
		historyLeft[index] = inputLeft[i];
		historyRight[index] = inputRight[i];
		if (fullRange == 1)
			historyCenter[index] = 0.5f * (inputLeft[i] + inputRight[i]);
		if (smoothParams.speakerCount > fullRange)
			historyMono[index] = processWooferLowpass(0.5f * (inputLeft[i] + inputRight[i]), wooferEarlyZ1, wooferEarlyZ2);
	}

	// Render the fractional-delay direct and early-reflection image paths.
	for (int speaker = 0; speaker < smoothParams.speakerCount; speaker++)
	{
		const float* ring = source(speaker, historyLeft.data(), historyRight.data(), historyMono.data(), historyCenter.data());
		for (int ear = 0; ear < ROOM_EARS; ear++)
		{
			float* early = ear == 0 ? earlyLeft : earlyRight;
			float* directBuffer = ear == 0 ? directLeft : directRight;
			float (*buses)[CONTROL_BLOCK] = ear == 0 ? materialBusLeft : materialBusRight;
			for (int cellIndex = 0; cellIndex < cellCount; cellIndex++)
			{
				EarlyPath& path = paths[speaker][ear][cellIndex];
				if (path.gainStart == 0.0f && path.gainEnd == 0.0f && path.lpState == 0.0f)
				{
					path.gainStart = path.gainEnd;
					path.delayStart = path.delayEnd;
					path.lpStart = path.lpEnd;
					continue;
				}
				const float gainStart = path.gainStart;
				const float gainEnd = path.gainEnd;
				const float delayStart = path.delayStart;
				const float delayEnd = path.delayEnd;
				const float lpStart = path.lpStart;
				const float lpEnd = path.lpEnd;
				float lpState = path.lpState;
				const bool direct = path.isDirect;
				const float invChunk = 1.0f / (float)chunkFrames;

				if (direct)
				{
					float* history = directHistory[speaker][ear];
					unsigned historyPosition = directHistoryPos[speaker][ear];
					const float* kernel = directKernel[speaker][ear];
					const int kernelLength = directKernelLength[speaker][ear];
					for (unsigned i = 0; i < chunkFrames; i++)
					{
						const float t = (float)(i + 1) * invChunk;
						const float delay = delayStart + (delayEnd - delayStart) * t;
						const unsigned long long currentIndex = chunkStart + (unsigned long long)i;
						const float raw = sampleHistorySinc(ring, historyMask, currentIndex, delay, drySincTable);
						history[historyPosition] = raw;
						float filtered = 0.0f;
						unsigned tapIndex = historyPosition;
						for (int tap = 0; tap < kernelLength; tap++)
						{
							filtered += kernel[tap] * history[tapIndex];
							tapIndex = (tapIndex - 1) & DIRECT_HISTORY_MASK;
						}
						const float gain = gainStart + (gainEnd - gainStart) * t;
						directBuffer[i] += filtered * gain;
						historyPosition = (historyPosition + 1) & DIRECT_HISTORY_MASK;
					}
					directHistoryPos[speaker][ear] = historyPosition;
					path.lpState = 0.0f;
				}
				else
				{
					for (unsigned i = 0; i < chunkFrames; i++)
					{
						const float t = (float)(i + 1) * invChunk;
						const float delay = delayStart + (delayEnd - delayStart) * t;
						double position = (double)(chunkStart + (unsigned long long)i) - (double)delay;
						const double floored = floor(position);
						const float fraction = (float)(position - floored);
						const unsigned indexA = (unsigned)((unsigned long long)(long long)floored & (unsigned long long)historyMask);
						const unsigned indexB = (indexA + 1) & historyMask;
						const float raw = ring[indexA] + (ring[indexB] - ring[indexA]) * fraction;
						const float lp = lpStart + (lpEnd - lpStart) * t;
						lpState = lp * lpState + (1.0f - lp) * raw;
						const float gain = gainStart + (gainEnd - gainStart) * t;
						buses[path.comboIndex][i] += lpState * gain;
					}
					path.lpState = lpState;
				}
				path.gainStart = gainEnd;
				path.delayStart = delayEnd;
				path.lpStart = lpEnd;
			}
			(void)ring;
		}
	}

	// Apply the material absorption FIR for each surface-bounce combination.
	// Each combo uses a contiguous history window and runtime-dispatched SIMD
	// accumulation across the chunk, replacing scalar ring-buffer tap loops
	// that caused audio dropouts on non-AVX-512 machines.
	float window[MATERIAL_WINDOW_LEN];
	float filtered[CONTROL_BLOCK];
	for (int ear = 0; ear < ROOM_EARS; ear++)
	{
		float* early = ear == 0 ? earlyLeft : earlyRight;
		float (*buses)[CONTROL_BLOCK] = ear == 0 ? materialBusLeft : materialBusRight;
		for (int comboIndex = 1; comboIndex < materialComboCount; comboIndex++)
		{
			float* history = materialHistory[ear][comboIndex];
			if (materialCombos[comboIndex].order > materialActiveMaxOrder)
			{
				memset(history, 0, sizeof(float) * MATERIAL_HISTORY_LEN);
				continue;
			}
			const float* kernel = materialKernel[comboIndex];
			memcpy(window, history, sizeof(float) * MATERIAL_HISTORY_LEN);
			for (unsigned i = 0; i < chunkFrames; i++)
				window[MATERIAL_HISTORY_LEN + i] = buses[comboIndex][i];
			for (unsigned i = 0; i < chunkFrames; i++)
				filtered[i] = 0.0f;
			for (int tap = 0; tap < materialKernelLength; tap++)
				addScaledFloat(filtered, window + (MATERIAL_HISTORY_LEN - tap), chunkFrames, kernel[tap]);
			diffusers[ear][comboIndex].process(filtered, chunkFrames);
			for (unsigned i = 0; i < chunkFrames; i++)
				early[i] += filtered[i];
			memcpy(history, window + chunkFrames, sizeof(float) * MATERIAL_HISTORY_LEN);
		}
	}

	if (tailLeft != NULL && tailRight != NULL)
	{
		for (unsigned i = 0; i < chunkFrames; i++)
		{
			earlyLeft[i] += tailLeft[i];
			earlyRight[i] += tailRight[i];
		}
	}

	// Reflection-rate filters shape only the reflected/tail field. The direct
	// path is kept separate so the original transient is never equalized here.
	for (int band = 0; band < 6; band++)
	{
		ReflectionBiquad& biquad = reflectionBiquads[band];
		if (!biquad.active)
			continue;
		for (int ear = 0; ear < ROOM_EARS; ear++)
		{
			float* buffer = ear == 0 ? earlyLeft : earlyRight;
			float x1 = biquad.x1[ear];
			float x2 = biquad.x2[ear];
			float y1 = biquad.y1[ear];
			float y2 = biquad.y2[ear];
			for (unsigned i = 0; i < chunkFrames; i++)
			{
				const float x = buffer[i];
				const float y = biquad.b0 * x + biquad.b1 * x1 + biquad.b2 * x2
					- biquad.a1 * y1 - biquad.a2 * y2;
				x2 = x1;
				x1 = x;
				y2 = y1;
				y1 = y;
				buffer[i] = y;
			}
			biquad.x1[ear] = x1;
			biquad.x2[ear] = x2;
			biquad.y1[ear] = y1;
			biquad.y2[ear] = y2;
		}
	}

	const float wetWidth = (float)clampDouble(smoothParams.wetWidth, 0.0, 1.5);
	const float duckingDb = (float)clampDouble(smoothParams.duckingDb, 0.0, 9.0);
	const float presenceDb = (float)clampDouble(smoothParams.presenceDuckDb, 0.0, 9.0);
	const float transientLpCoeff = (float)exp(-2.0 * ROOM_PI * 200.0 / (double)sampleRate);
	const float transientFastCoeff = (float)(1.0 - exp(-1.0 / ((double)sampleRate * 0.005)));
	const float transientSlowCoeff = (float)(1.0 - exp(-1.0 / ((double)sampleRate * 0.120)));
	const float duckAttack = (float)(1.0 - exp(-1.0 / ((double)sampleRate * 0.002)));
	const float duckRelease = (float)(1.0 - exp(-1.0 / ((double)sampleRate * 0.080)));
	const float presenceLow1 = (float)exp(-2.0 * ROOM_PI * 1000.0 / (double)sampleRate);
	const float presenceLow5 = (float)exp(-2.0 * ROOM_PI * 5000.0 / (double)sampleRate);
	const float presenceAlpha1 = 1.0f - presenceLow1;
	const float presenceAlpha5 = 1.0f - presenceLow5;
	const float presenceAttack = (float)(1.0 - exp(-1.0 / ((double)sampleRate * 0.005)));
	const float presenceRelease = (float)(1.0 - exp(-1.0 / ((double)sampleRate * 0.080)));
	auto clampUnit = [](float value) { return value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value); };
	const int earStep = (int)llround(clampDouble(smoothParams.binauralAmount, 0.0, 1.0) * (double)(BINAURAL_AMOUNT_STEPS - 1));
	const float* earKernel = earKernels.data() + (size_t)earStep * earKernelLength;

	// Shape reflections and tail only; the direct path stays unprocessed and
	// time-aligned while the wet field is widened, bass-monoed and ducked.
	for (unsigned i = 0; i < chunkFrames; i++)
	{
		float wetLeft = earlyLeft[i];
		float wetRight = earlyRight[i];
		const float mid = 0.5f * (wetLeft + wetRight);
		float side = 0.5f * (wetLeft - wetRight) * wetWidth;
		if (bassMonoCoeff > 0.0f)
		{
			bassMonoState += (side - bassMonoState) * bassMonoCoeff;
			side -= bassMonoState;
		}
		else
		{
			bassMonoState = 0.0f;
		}
		wetLeft = mid + side;
		wetRight = mid - side;

		const float monoInput = 0.5f * (inputLeft[i] + inputRight[i]);
		transientLp += (monoInput - transientLp) * transientLpCoeff;
		const float highPassed = monoInput - transientLp;
		transientFast += (fabs(highPassed) - transientFast) * transientFastCoeff;
		transientSlow += (transientFast - transientSlow) * transientSlowCoeff;
		const float transientAmount = clampUnit((transientFast - transientSlow * 1.15f) / (transientSlow + 0.03f));
		const float duckTarget = duckingDb > 0.0f ? (float)pow(10.0, -(double)duckingDb / 20.0 * (double)transientAmount) : 1.0f;
		duckGain += (duckTarget - duckGain) * (duckTarget < duckGain ? duckAttack : duckRelease);
		duckGain = clampUnit(duckGain);
		wetLeft *= duckGain;
		wetRight *= duckGain;

		presenceDryLp1 += (monoInput - presenceDryLp1) * presenceAlpha1;
		presenceDryLp5 += (monoInput - presenceDryLp5) * presenceAlpha5;
		const float presenceBand = presenceDryLp5 - presenceDryLp1;
		presenceFast += (fabs(presenceBand) - presenceFast) * presenceAttack;
		const float presenceAmount = clampUnit(presenceFast / 0.08f);
		const float presenceTarget = presenceDb > 0.0f ? (float)pow(10.0, -(double)presenceDb / 20.0 * (double)presenceAmount) : 1.0f;
		presenceGain += (presenceTarget - presenceGain) * (presenceTarget < presenceGain ? presenceAttack : presenceRelease);
		presenceGain = clampUnit(presenceGain);
		if (presenceDb > 0.0f)
		{
			presenceWetLp1[0] += (wetLeft - presenceWetLp1[0]) * presenceAlpha1;
			presenceWetLp5[0] += (wetLeft - presenceWetLp5[0]) * presenceAlpha5;
			presenceWetLp1[1] += (wetRight - presenceWetLp1[1]) * presenceAlpha1;
			presenceWetLp5[1] += (wetRight - presenceWetLp5[1]) * presenceAlpha5;
			const float wetBandLeft = presenceWetLp5[0] - presenceWetLp1[0];
			const float wetBandRight = presenceWetLp5[1] - presenceWetLp1[1];
			const float cut = 1.0f - presenceGain;
			wetLeft -= wetBandLeft * cut;
			wetRight -= wetBandRight * cut;
		}

		earHistoryLeft[earHistoryPosition] = directLeft[i] + wetLeft;
		earHistoryRight[earHistoryPosition] = directRight[i] + wetRight;
		float left = 0.0f;
		float right = 0.0f;
		unsigned index = earHistoryPosition;
		for (unsigned tap = 0; tap < earKernelLength; tap++)
		{
			const float coefficient = earKernel[tap];
			left += earHistoryLeft[index] * coefficient;
			right += earHistoryRight[index] * coefficient;
			index = (index - 1) & EAR_HISTORY_MASK;
		}
		roomLeft[i] = left;
		roomRight[i] = right;
		earHistoryPosition = (earHistoryPosition + 1) & EAR_HISTORY_MASK;
	}

	const float preampGain = (float)pow(10.0, clampDouble(smoothParams.roomPreampDb, -60.0, 0.0) / 20.0);
	const float limiterRelease = (float)(1.0 - exp(-1.0 / ((double)sampleRate * 0.120)));
	const bool headSource = smoothParams.sourceMode != 0;
	for (unsigned i = 0; i < chunkFrames; i++)
	{
		if (roomFade < 1.0f)
		{
			roomFade += fadeStep;
			if (roomFade > 1.0f)
				roomFade = 1.0f;
		}
		const float fade = roomFade;
		float dryLeft = 0.0f;
		float dryRight = 0.0f;
		if (dryGain != 0.0f && !headSource)
		{
			const float t = (float)(i + 1) / (float)chunkFrames;
			const float dryDelay = dryDelayStart + (dryDelayEnd - dryDelayStart) * t;
			const unsigned long long currentIndex = chunkStart + (unsigned long long)i;
			float originalLeft = 0.0f;
			float originalRight = 0.0f;
			sampleHistorySinc2(historyLeft.data(), historyRight.data(), historyMask,
				currentIndex, dryDelay, drySincTable, originalLeft, originalRight);
			dryLeft = dryGain * originalLeft;
			dryRight = dryGain * originalRight;
		}
		float wetRoomLeft = roomLeft[i] * preampGain;
		float wetRoomRight = roomRight[i] * preampGain;
		if (smoothParams.limiter)
		{
			const float peak = max(fabs(wetRoomLeft), fabs(wetRoomRight));
			const float target = peak > 0.95f ? 0.95f / peak : 1.0f;
			if (target < limiterGain)
				limiterGain = target;
			else
				limiterGain += (target - limiterGain) * limiterRelease;
			limiterGain = limiterGain < 0.0f ? 0.0f : (limiterGain > 1.0f ? 1.0f : limiterGain);
			wetRoomLeft *= limiterGain;
			wetRoomRight *= limiterGain;
		}
		else
		{
			limiterGain += (1.0f - limiterGain) * limiterRelease;
		}
		const float wetLeft = wetRoomLeft + dryLeft + (headSource ? inputLeft[i] : 0.0f);
		const float wetRight = wetRoomRight + dryRight + (headSource ? inputRight[i] : 0.0f);
		float outputLeft = inputLeft[i] * (1.0f - fade) + wetLeft * fade;
		float outputRight = inputRight[i] * (1.0f - fade) + wetRight * fade;
		if (!isfinite(outputLeft))
			outputLeft = 0.0f;
		if (!isfinite(outputRight))
			outputRight = 0.0f;
		outLeft[i] = outputLeft;
		outRight[i] = outputRight;
	}
	dryDelayStart = dryDelayEnd;
}

void DynamicConvolutionFilter::Engine::process(
	float* outLeft,
	float* outRight,
	const float* inLeft,
	const float* inRight,
	unsigned frameCount,
	volatile ROOM_PARAMS_SHARED* sharedHeader
	)
{
	if (frameCount == 0)
		return;
	if (frameCount > maxFrameCount)
		frameCount = maxFrameCount;

	readSnapshot(sharedHeader, targetParams);

	if (nextTail == NULL)
	{
		TailConvolutionBank* pending = pendingTail.exchange(NULL, std::memory_order_acq_rel);
		if (pending != NULL)
		{
			if (currentTail == NULL)
			{
				currentTail = pending;
			}
			else
			{
				nextTail = pending;
				tailFadePos = 0;
			}
		}
	}

	bool haveTail = false;
	if (currentTail != NULL)
	{
		if (fullRange == 1 || smoothParams.speakerCount > fullRange)
		{
			for (unsigned i = 0; i < frameCount; i++)
			{
				const float mono = 0.5f * (inLeft[i] + inRight[i]);
				if (fullRange == 1) tailCenter[i] = mono;
				if (smoothParams.speakerCount > fullRange)
					tailMonoScratch[i] = processWooferLowpass(mono, wooferTailZ1, wooferTailZ2);
			}
		}
		processTailBank(currentTail, inLeft, inRight, tailMonoScratch.data(), frameCount, tailCurrentLeft.data(), tailCurrentRight.data());
		haveTail = true;
		if (nextTail != NULL)
		{
			processTailBank(nextTail, inLeft, inRight, tailMonoScratch.data(), frameCount, tailNextLeft.data(), tailNextRight.data());
			for (unsigned i = 0; i < frameCount; i++)
			{
				const unsigned position = tailFadePos + i;
				if (position < tailFadeLength && tailFadeLength > 1)
				{
					const float t = (float)position / (float)(tailFadeLength - 1);
					const float smooth = t * t * (3.0f - 2.0f * t);
					tailCurrentLeft[i] = tailCurrentLeft[i] * (1.0f - smooth) + tailNextLeft[i] * smooth;
					tailCurrentRight[i] = tailCurrentRight[i] * (1.0f - smooth) + tailNextRight[i] * smooth;
				}
				else
				{
					tailCurrentLeft[i] = tailNextLeft[i];
					tailCurrentRight[i] = tailNextRight[i];
				}
			}
			tailFadePos += frameCount;
			if (tailFadePos >= tailFadeLength)
			{
				retireTail(currentTail);
				currentTail = nextTail;
				nextTail = NULL;
				tailFadePos = 0;
			}
		}
	}

	if (haveTail)
	{
		const double tailDelay = clampDouble(targetParams.preDelayMs, 0.0, 60.0) * 0.001 * (double)sampleRate;
		for (unsigned i = 0; i < frameCount; i++)
		{
			const unsigned writeIndex = tailDelayWrite & tailDelayMask;
			tailDelayLeft[writeIndex] = tailCurrentLeft[i];
			tailDelayRight[writeIndex] = tailCurrentRight[i];
			if (tailDelay > 0.0001)
			{
				const double position = (double)tailDelayWrite - tailDelay;
				const double floored = floor(position);
				const float fraction = (float)(position - floored);
				const unsigned indexA = (unsigned)((unsigned long long)(long long)floored & (unsigned long long)tailDelayMask);
				const unsigned indexB = (indexA + 1) & tailDelayMask;
				tailCurrentLeft[i] = tailDelayLeft[indexA] + (tailDelayLeft[indexB] - tailDelayLeft[indexA]) * fraction;
				tailCurrentRight[i] = tailDelayRight[indexA] + (tailDelayRight[indexB] - tailDelayRight[indexA]) * fraction;
			}
			const float dampedLeft = tailDampLp * tailDampZ[0] + (1.0f - tailDampLp) * tailCurrentLeft[i];
			const float dampedRight = tailDampLp * tailDampZ[1] + (1.0f - tailDampLp) * tailCurrentRight[i];
			tailDampZ[0] = dampedLeft;
			tailDampZ[1] = dampedRight;
			tailCurrentLeft[i] = dampedLeft;
			tailCurrentRight[i] = dampedRight;
			tailDelayWrite++;
		}
	}

	unsigned offset = 0;
	while (offset < frameCount)
	{
		unsigned chunk = frameCount - offset;
		if (chunk > CONTROL_BLOCK)
			chunk = CONTROL_BLOCK;

		const bool previouslyInitialized = controlInitialized;
		readSnapshot(sharedHeader, targetParams);
		const bool firstBlock = hasParams && !previouslyInitialized;
		if (!hasParams)
		{
			if (outLeft != inLeft)
				memcpy(outLeft + offset, inLeft + offset, chunk * sizeof(float));
			if (outRight != inRight)
				memcpy(outRight + offset, inRight + offset, chunk * sizeof(float));
			offset += chunk;
			continue;
		}

		if (firstBlock)
		{
			roomFade = 0.0f;
			controlInitialized = true;
			for (int speaker = 0; speaker < ROOM_SPEAKERS; speaker++)
				for (int ear = 0; ear < ROOM_EARS; ear++)
					for (int cell = 0; cell < cellCount; cell++)
					{
						EarlyPath& path = paths[speaker][ear][cell];
						path.lpState = 0.0f;
					}
			memset(directHistory, 0, sizeof(directHistory));
			memset(directHistoryPos, 0, sizeof(directHistoryPos));
			memset(directKernelValid, 0, sizeof(directKernelValid));
			memset(earHistoryLeft.data(), 0, earHistoryLeft.size() * sizeof(float));
			memset(earHistoryRight.data(), 0, earHistoryRight.size() * sizeof(float));
			earHistoryPosition = 0;
			memset(materialHistory, 0, sizeof(materialHistory));
			memset(wooferEarlyZ1, 0, sizeof(wooferEarlyZ1));
			memset(wooferEarlyZ2, 0, sizeof(wooferEarlyZ2));
			memset(wooferTailZ1, 0, sizeof(wooferTailZ1));
			memset(wooferTailZ2, 0, sizeof(wooferTailZ2));
			memset(tailDampZ, 0, sizeof(tailDampZ));
			memset(presenceWetLp1, 0, sizeof(presenceWetLp1));
			memset(presenceWetLp5, 0, sizeof(presenceWetLp5));
			for (int band = 0; band < 6; band++)
			{
				memset(reflectionBiquads[band].x1, 0, sizeof(reflectionBiquads[band].x1));
				memset(reflectionBiquads[band].x2, 0, sizeof(reflectionBiquads[band].x2));
				memset(reflectionBiquads[band].y1, 0, sizeof(reflectionBiquads[band].y1));
				memset(reflectionBiquads[band].y2, 0, sizeof(reflectionBiquads[band].y2));
			}
			memset(tailDelayLeft.data(), 0, tailDelayLeft.size() * sizeof(float));
			memset(tailDelayRight.data(), 0, tailDelayRight.size() * sizeof(float));
			tailDelayWrite = 0;
			bassMonoState = 0.0f;
			transientLp = 0.0f;
			transientFast = 0.0f;
			transientSlow = 0.0f;
			duckGain = 1.0f;
			presenceDryLp1 = 0.0f;
			presenceDryLp5 = 0.0f;
			presenceFast = 0.0f;
			presenceGain = 1.0f;
			limiterGain = 1.0f;
		}

		updateControl(chunk, firstBlock, inLeft + offset, inRight + offset);
		processChunk(
			outLeft + offset,
			outRight + offset,
			inLeft + offset,
			inRight + offset,
			chunk,
			haveTail ? tailCurrentLeft.data() + offset : NULL,
			haveTail ? tailCurrentRight.data() + offset : NULL);
		historyWritePos += chunk;
		offset += chunk;
	}
}

DynamicConvolutionFilter::DynamicConvolutionFilter(float dryGainLinear, const acoustics::SurfaceOverrides& surfaceOverrides, int layout, bool mediaProfile)
	: engine(NULL), surfaces(surfaceOverrides), fullRange(layout), dryGain(dryGainLinear), channelCount(0), directStereoMode(false), media(mediaProfile),
	  leftInputChannel(0), rightInputChannel(0), fileHandle(NULL), mappingHandle(NULL),
	  sharedView(NULL), sharedHeader(NULL)
{
}

DynamicConvolutionFilter::~DynamicConvolutionFilter()
{
	cleanup();
}

vector<wstring> DynamicConvolutionFilter::initialize(float sampleRate, unsigned maxFrameCount, vector<wstring> channelNames)
{
	cleanup();

	if (channelNames.size() < 2)
	{
		channelCount = (unsigned)channelNames.size();
		return channelNames;
	}

	directStereoMode = true;
	channelCount = 2;
	unsigned foundLeft = (unsigned)channelNames.size();
	unsigned foundRight = (unsigned)channelNames.size();
	for (unsigned i = 0; i < channelNames.size(); i++)
	{
		if (channelNames[i] == L"L" && foundLeft == channelNames.size())
			foundLeft = i;
		if (channelNames[i] == L"R" && foundRight == channelNames.size())
			foundRight = i;
	}
	if (foundLeft < channelNames.size() && foundRight < channelNames.size() && foundLeft != foundRight)
	{
		leftInputChannel = foundLeft;
		rightInputChannel = foundRight;
	}
	else
	{
		leftInputChannel = 0;
		rightInputChannel = 1;
	}
	vector<wstring> outputNames;
	outputNames.push_back(channelNames[leftInputChannel]);
	outputNames.push_back(channelNames[rightInputChannel]);

	SECURITY_DESCRIPTOR securityDescriptor;
	if (!InitializeSecurityDescriptor(&securityDescriptor, SECURITY_DESCRIPTOR_REVISION))
	{
		LogF(L"Failed to initialize security descriptor for direct room parameters");
		return outputNames;
	}
	if (!SetSecurityDescriptorDacl(&securityDescriptor, TRUE, NULL, FALSE))
	{
		LogF(L"Failed to set security descriptor DACL for direct room parameters");
		return outputNames;
	}

	SECURITY_ATTRIBUTES securityAttributes;
	securityAttributes.nLength = sizeof(securityAttributes);
	securityAttributes.lpSecurityDescriptor = &securityDescriptor;
	securityAttributes.bInheritHandle = FALSE;

	wchar_t publicDir[32768];
	DWORD publicDirLength = GetEnvironmentVariableW(L"PUBLIC", publicDir, (DWORD)(sizeof(publicDir) / sizeof(publicDir[0])));
	wstring sharedDirectory = (publicDirLength > 0 && publicDirLength < sizeof(publicDir) / sizeof(publicDir[0]))
		? wstring(publicDir) : wstring(L"C:\\Users\\Public");
	if (!sharedDirectory.empty() && (sharedDirectory.back() == L'\\' || sharedDirectory.back() == L'/'))
		sharedDirectory.pop_back();
	sharedDirectory += media ? L"\\LyraEQ-Media\\LyraEQ" : L"\\LyraEQ";

	if (!CreateDirectoryW(sharedDirectory.c_str(), &securityAttributes))
	{
		const DWORD createError = GetLastError();
		if (createError != ERROR_ALREADY_EXISTS)
		{
			LogF(L"Failed to create direct room shared directory %s (error %u)", sharedDirectory.c_str(), (unsigned)createError);
			return outputNames;
		}
	}

	const wstring sharedFilePath = sharedDirectory + L"\\room-params-v2.bin";
	HANDLE file = CreateFileW(sharedFilePath.c_str(), GENERIC_READ | GENERIC_WRITE,
		FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &securityAttributes,
		OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE)
	{
		LogF(L"Failed to open direct room shared file %s (error %u)", sharedFilePath.c_str(), (unsigned)GetLastError());
		return outputNames;
	}

	HANDLE mapping = CreateFileMappingW(file, NULL, PAGE_READWRITE, 0, (DWORD)ROOM_PARAMS_BYTES, NULL);
	if (mapping == NULL)
	{
		LogF(L"Failed to create direct room parameter mapping for %s (error %u)", sharedFilePath.c_str(), (unsigned)GetLastError());
		CloseHandle(file);
		return outputNames;
	}

	void* view = MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, ROOM_PARAMS_BYTES);
	if (view == NULL)
	{
		LogF(L"Failed to map direct room parameters %s (error %u)", sharedFilePath.c_str(), (unsigned)GetLastError());
		CloseHandle(mapping);
		CloseHandle(file);
		return outputNames;
	}

	ROOM_PARAMS_SHARED* header = (ROOM_PARAMS_SHARED*)view;
	if (header->Version == 0)
	{
		if (InterlockedCompareExchange(&header->Version, -1, 0) == 0)
		{
			header->Sequence = 0;
			header->Ready = 0;
			header->RoomPreampDb = 0.0f;
			const RoomParams defaults = defaultRoomParams();
			header->RoomWidth = (float)defaults.width;
			header->RoomDepth = (float)defaults.depth;
			header->RoomHeight = (float)defaults.height;
			header->TemperatureC = (float)defaults.temperatureC;
			header->ReflectionOrder = (LONG)defaults.reflectionOrder;
			header->MaxReflectionTimeMs = (float)defaults.maxReflectionTimeMs;
			header->ListenerX = (float)defaults.listenerX;
			header->ListenerY = (float)defaults.listenerY;
			header->ListenerFacingDeg = (float)defaults.listenerFacingDeg;
			for (int speaker = 0; speaker < ROOM_MAIN_SPEAKERS; speaker++)
			{
				header->Speaker[speaker].X = (float)defaults.speakerX[speaker];
				header->Speaker[speaker].Y = (float)defaults.speakerY[speaker];
				header->Speaker[speaker].Z = (float)defaults.speakerZ[speaker];
				header->Speaker[speaker].GainDb = (float)defaults.speakerGainDb[speaker];
				header->Speaker[speaker].Polarity = (LONG)defaults.speakerPolarity[speaker];
			}
			for (int extra = 0; extra < ROOM_EXTRA_SPEAKERS; extra++)
			{
				const int speaker = ROOM_MAIN_SPEAKERS + extra;
				header->ExtraSpeaker[extra].X = (float)defaults.speakerX[speaker];
				header->ExtraSpeaker[extra].Y = (float)defaults.speakerY[speaker];
				header->ExtraSpeaker[extra].Z = (float)defaults.speakerZ[speaker];
				header->ExtraSpeaker[extra].GainDb = (float)defaults.speakerGainDb[speaker];
				header->ExtraSpeaker[extra].Polarity = (LONG)defaults.speakerPolarity[speaker];
			}
			header->ExtraSpeakerCount = 0;
			header->WooferLowpassHz = (float)defaults.wooferLowpassHz;
			for (int band = 0; band < ROOM_BAND_COUNT; band++)
			{
				header->LeftWallAbsorption[band] = (float)defaults.wallAbsorption[0][band];
				header->RightWallAbsorption[band] = (float)defaults.wallAbsorption[1][band];
				header->FrontWallAbsorption[band] = (float)defaults.wallAbsorption[2][band];
				header->BackWallAbsorption[band] = (float)defaults.wallAbsorption[3][band];
				header->FloorAbsorption[band] = (float)defaults.floorAbsorption[band];
				header->CeilingAbsorption[band] = (float)defaults.ceilingAbsorption[band];
			}
			for (int band = 0; band < 6; band++)
			{
				header->ReflectionBandHz[band] = 0.0f;
				header->ReflectionBandQRate[band] = 0;
			}
			header->TailDecayScale = 1.0f;
			header->WetWidth = 1.0f;
			MemoryBarrier();
			InterlockedExchange(&header->Version, ROOM_PARAMS_VERSION);
		}
	}
	if (header->Version == -1)
	{
		for (int i = 0; i < 200 && header->Version == -1; i++)
			Sleep(1);
	}

	fileHandle = file;
	mappingHandle = mapping;
	sharedView = view;
	sharedHeader = header;

	engine = new (std::nothrow) Engine(sampleRate, maxFrameCount == 0 ? 1 : maxFrameCount, dryGain, header, surfaces, fullRange);
	if (engine == NULL)
	{
		LogF(L"Failed to allocate direct room simulation engine");
	}

	return outputNames;
}

void DynamicConvolutionFilter::cleanup()
{
	delete engine;
	engine = NULL;

	if (sharedView != NULL)
	{
		UnmapViewOfFile(sharedView);
		sharedView = NULL;
	}
	sharedHeader = NULL;
	if (mappingHandle != NULL)
	{
		CloseHandle((HANDLE)mappingHandle);
		mappingHandle = NULL;
	}
	if (fileHandle != NULL)
	{
		CloseHandle((HANDLE)fileHandle);
		fileHandle = NULL;
	}
	channelCount = 0;
	directStereoMode = false;
	leftInputChannel = 0;
	rightInputChannel = 0;
}

#pragma AVRT_CODE_BEGIN
void DynamicConvolutionFilter::process(float** output, float** input, unsigned frameCount)
{
	if (frameCount == 0)
		return;

	if (engine == NULL || !directStereoMode || channelCount != 2)
	{
		for (unsigned c = 0; c < channelCount; c++)
		{
			if (output[c] != input[c])
				memcpy(output[c], input[c], frameCount * sizeof(float));
		}
		return;
	}

	engine->process(output[0], output[1], input[leftInputChannel], input[rightInputChannel], frameCount, sharedHeader);
}
#pragma AVRT_CODE_END

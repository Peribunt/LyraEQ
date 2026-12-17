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
#include "helpers/Simd.h"
#include "filters/BiQuad.h"

#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <cstring>

#if defined(_M_IX86) || defined(_M_X64)
#include <immintrin.h>
#include <intrin.h>
#endif

namespace
{
struct SimdFeatures
{
	SimdLevel level;
	bool fma;
};

SimdLevel getSimdLevelCap()
{
	const char* value = std::getenv("EAPO_SIMD_LEVEL");
	if (value == NULL)
		return SimdLevel::Avx512;

	if (_stricmp(value, "scalar") == 0 || std::strcmp(value, "0") == 0)
		return SimdLevel::Scalar;
	if (_stricmp(value, "sse2") == 0 || std::strcmp(value, "1") == 0)
		return SimdLevel::Sse2;
	if (_stricmp(value, "avx2") == 0 || std::strcmp(value, "2") == 0)
		return SimdLevel::Avx2;
	if (_stricmp(value, "avx512") == 0 || std::strcmp(value, "3") == 0)
		return SimdLevel::Avx512;

	return SimdLevel::Avx512;
}

SimdFeatures detectSimdFeatures()
{
	SimdFeatures features = {SimdLevel::Scalar, false};

#if defined(_M_IX86) || defined(_M_X64)
	int info[4];
	__cpuid(info, 0);
	const int maxLeaf = info[0];

	__cpuid(info, 1);
	const bool sse2 = (info[3] & (1 << 26)) != 0;
	const bool osxsave = (info[2] & (1 << 27)) != 0;
	const bool avx = (info[2] & (1 << 28)) != 0;
	const bool fma = (info[2] & (1 << 12)) != 0;

	bool avx2 = false;
	bool avx512f = false;
	if (maxLeaf >= 7)
	{
		__cpuidex(info, 7, 0);
		avx2 = (info[1] & (1 << 5)) != 0;
		avx512f = (info[1] & (1 << 16)) != 0;
	}

	if (sse2)
		features.level = SimdLevel::Sse2;

	if (avx && osxsave)
	{
		const unsigned long long xcr0 = _xgetbv(0);
		const bool avxState = (xcr0 & 0x6) == 0x6;
		if (avxState)
		{
			features.fma = fma;
			if (avx2 && fma)
				features.level = SimdLevel::Avx2;
			if (avx2 && fma && avx512f && (xcr0 & 0xe6) == 0xe6)
				features.level = SimdLevel::Avx512;
		}
	}
#endif

	const SimdLevel cap = getSimdLevelCap();
	if (cap < features.level)
		features.level = cap;
	return features;
}

const SimdFeatures& simdFeatures()
{
	static const SimdFeatures features = detectSimdFeatures();
	return features;
}
}

SimdLevel getSimdLevel()
{
	return simdFeatures().level;
}

const char* getSimdLevelName()
{
	switch (getSimdLevel())
	{
	case SimdLevel::Scalar:
		return "scalar";
	case SimdLevel::Sse2:
		return "sse2";
	case SimdLevel::Avx2:
		return "avx2";
	case SimdLevel::Avx512:
		return "avx512";
	default:
		return "unknown";
	}
}

void scaleFloat(float* data, unsigned count, float factor)
{
	unsigned i = 0;
#if defined(_M_IX86) || defined(_M_X64)
	if (getSimdLevel() == SimdLevel::Avx512)
	{
		const __m512 f = _mm512_set1_ps(factor);
		for (; count - i >= 16; i += 16)
			_mm512_storeu_ps(data + i, _mm512_mul_ps(_mm512_loadu_ps(data + i), f));
	}
	if (getSimdLevel() >= SimdLevel::Avx2)
	{
		const __m256 f = _mm256_set1_ps(factor);
		for (; count - i >= 8; i += 8)
			_mm256_storeu_ps(data + i, _mm256_mul_ps(_mm256_loadu_ps(data + i), f));
	}
	if (getSimdLevel() >= SimdLevel::Sse2)
	{
		const __m128 f = _mm_set1_ps(factor);
		for (; count - i >= 4; i += 4)
			_mm_storeu_ps(data + i, _mm_mul_ps(_mm_loadu_ps(data + i), f));
	}
#endif
	for (; i < count; i++)
		data[i] *= factor;
}

void scaleCopyFloat(float* output, const float* input, unsigned count, float factor)
{
	unsigned i = 0;
#if defined(_M_IX86) || defined(_M_X64)
	if (getSimdLevel() == SimdLevel::Avx512)
	{
		const __m512 f = _mm512_set1_ps(factor);
		for (; count - i >= 16; i += 16)
			_mm512_storeu_ps(output + i, _mm512_mul_ps(_mm512_loadu_ps(input + i), f));
	}
	if (getSimdLevel() >= SimdLevel::Avx2)
	{
		const __m256 f = _mm256_set1_ps(factor);
		for (; count - i >= 8; i += 8)
			_mm256_storeu_ps(output + i, _mm256_mul_ps(_mm256_loadu_ps(input + i), f));
	}
	if (getSimdLevel() >= SimdLevel::Sse2)
	{
		const __m128 f = _mm_set1_ps(factor);
		for (; count - i >= 4; i += 4)
			_mm_storeu_ps(output + i, _mm_mul_ps(_mm_loadu_ps(input + i), f));
	}
#endif
	for (; i < count; i++)
		output[i] = input[i] * factor;
}

void fillFloat(float* output, unsigned count, float value)
{
	unsigned i = 0;
#if defined(_M_IX86) || defined(_M_X64)
	if (getSimdLevel() == SimdLevel::Avx512)
	{
		const __m512 v = _mm512_set1_ps(value);
		for (; count - i >= 16; i += 16)
			_mm512_storeu_ps(output + i, v);
	}
	if (getSimdLevel() >= SimdLevel::Avx2)
	{
		const __m256 v = _mm256_set1_ps(value);
		for (; count - i >= 8; i += 8)
			_mm256_storeu_ps(output + i, v);
	}
	if (getSimdLevel() >= SimdLevel::Sse2)
	{
		const __m128 v = _mm_set1_ps(value);
		for (; count - i >= 4; i += 4)
			_mm_storeu_ps(output + i, v);
	}
#endif
	for (; i < count; i++)
		output[i] = value;
}

void addFloat(float* output, const float* input, unsigned count)
{
	unsigned i = 0;
#if defined(_M_IX86) || defined(_M_X64)
	if (getSimdLevel() == SimdLevel::Avx512)
	{
		for (; count - i >= 16; i += 16)
			_mm512_storeu_ps(output + i, _mm512_add_ps(_mm512_loadu_ps(output + i), _mm512_loadu_ps(input + i)));
	}
	if (getSimdLevel() >= SimdLevel::Avx2)
	{
		for (; count - i >= 8; i += 8)
			_mm256_storeu_ps(output + i, _mm256_add_ps(_mm256_loadu_ps(output + i), _mm256_loadu_ps(input + i)));
	}
	if (getSimdLevel() >= SimdLevel::Sse2)
	{
		for (; count - i >= 4; i += 4)
			_mm_storeu_ps(output + i, _mm_add_ps(_mm_loadu_ps(output + i), _mm_loadu_ps(input + i)));
	}
#endif
	for (; i < count; i++)
		output[i] += input[i];
}

void addConstantFloat(float* output, unsigned count, float value)
{
	unsigned i = 0;
#if defined(_M_IX86) || defined(_M_X64)
	if (getSimdLevel() == SimdLevel::Avx512)
	{
		const __m512 v = _mm512_set1_ps(value);
		for (; count - i >= 16; i += 16)
			_mm512_storeu_ps(output + i, _mm512_add_ps(_mm512_loadu_ps(output + i), v));
	}
	if (getSimdLevel() >= SimdLevel::Avx2)
	{
		const __m256 v = _mm256_set1_ps(value);
		for (; count - i >= 8; i += 8)
			_mm256_storeu_ps(output + i, _mm256_add_ps(_mm256_loadu_ps(output + i), v));
	}
	if (getSimdLevel() >= SimdLevel::Sse2)
	{
		const __m128 v = _mm_set1_ps(value);
		for (; count - i >= 4; i += 4)
			_mm_storeu_ps(output + i, _mm_add_ps(_mm_loadu_ps(output + i), v));
	}
#endif
	for (; i < count; i++)
		output[i] += value;
}

void addScaledFloat(float* output, const float* input, unsigned count, float factor)
{
	unsigned i = 0;
#if defined(_M_IX86) || defined(_M_X64)
	if (getSimdLevel() == SimdLevel::Avx512)
	{
		const __m512 f = _mm512_set1_ps(factor);
		for (; count - i >= 16; i += 16)
			_mm512_storeu_ps(output + i, _mm512_fmadd_ps(_mm512_loadu_ps(input + i), f, _mm512_loadu_ps(output + i)));
	}
	if (getSimdLevel() >= SimdLevel::Avx2)
	{
		const __m256 f = _mm256_set1_ps(factor);
		if (simdFeatures().fma)
		{
			for (; count - i >= 8; i += 8)
				_mm256_storeu_ps(output + i, _mm256_fmadd_ps(_mm256_loadu_ps(input + i), f, _mm256_loadu_ps(output + i)));
		}
		else
		{
			for (; count - i >= 8; i += 8)
				_mm256_storeu_ps(output + i, _mm256_add_ps(_mm256_loadu_ps(output + i),
					_mm256_mul_ps(_mm256_loadu_ps(input + i), f)));
		}
	}
	if (getSimdLevel() >= SimdLevel::Sse2)
	{
		const __m128 f = _mm_set1_ps(factor);
		for (; count - i >= 4; i += 4)
			_mm_storeu_ps(output + i, _mm_add_ps(_mm_loadu_ps(output + i), _mm_mul_ps(_mm_loadu_ps(input + i), f)));
	}
#endif
	for (; i < count; i++)
		output[i] += input[i] * factor;
}

bool anyAbsGreaterThanFloat(const float* input, unsigned count, float threshold)
{
	unsigned i = 0;
#if defined(_M_IX86) || defined(_M_X64)
	if (getSimdLevel() == SimdLevel::Avx512)
	{
		const __m512 t = _mm512_set1_ps(threshold);
		const __m512i absMask = _mm512_set1_epi32(0x7fffffff);
		for (; count - i >= 16; i += 16)
		{
			const __m512 values = _mm512_castsi512_ps(_mm512_and_si512(absMask,
				_mm512_castps_si512(_mm512_loadu_ps(input + i))));
			if (_mm512_cmp_ps_mask(values, t, _CMP_GT_OQ) != 0)
				return true;
		}
	}
	if (getSimdLevel() >= SimdLevel::Avx2)
	{
		const __m256 t = _mm256_set1_ps(threshold);
		const __m256 signMask = _mm256_set1_ps(-0.0f);
		for (; count - i >= 8; i += 8)
		{
			const __m256 values = _mm256_andnot_ps(signMask, _mm256_loadu_ps(input + i));
			if (_mm256_movemask_ps(_mm256_cmp_ps(values, t, _CMP_GT_OQ)) != 0)
				return true;
		}
	}
	if (getSimdLevel() >= SimdLevel::Sse2)
	{
		const __m128 t = _mm_set1_ps(threshold);
		const __m128 signMask = _mm_set1_ps(-0.0f);
		for (; count - i >= 4; i += 4)
		{
			const __m128 values = _mm_andnot_ps(signMask, _mm_loadu_ps(input + i));
			if (_mm_movemask_ps(_mm_cmpgt_ps(values, t)) != 0)
				return true;
		}
	}
#endif
	for (; i < count; i++)
	{
		if (std::fabs(input[i]) > threshold)
			return true;
	}
	return false;
}

void deinterleave2Float(float* first, float* second, const float* input, unsigned frameCount)
{
	unsigned i = 0;
#if defined(_M_IX86) || defined(_M_X64)
	if (getSimdLevel() >= SimdLevel::Avx2)
	{
		const __m256i order = _mm256_setr_epi32(0, 1, 4, 5, 2, 3, 6, 7);
		for (; frameCount - i >= 8; i += 8)
		{
			const __m256 a = _mm256_loadu_ps(input + 2 * (size_t)i);
			const __m256 b = _mm256_loadu_ps(input + 2 * (size_t)i + 8);
			const __m256 left = _mm256_shuffle_ps(a, b, _MM_SHUFFLE(2, 0, 2, 0));
			const __m256 right = _mm256_shuffle_ps(a, b, _MM_SHUFFLE(3, 1, 3, 1));
			_mm256_storeu_ps(first + i, _mm256_permutevar8x32_ps(left, order));
			_mm256_storeu_ps(second + i, _mm256_permutevar8x32_ps(right, order));
		}
	}
	if (getSimdLevel() >= SimdLevel::Sse2)
	{
		for (; frameCount - i >= 4; i += 4)
		{
			const __m128 a = _mm_loadu_ps(input + 2 * (size_t)i);
			const __m128 b = _mm_loadu_ps(input + 2 * (size_t)i + 4);
			_mm_storeu_ps(first + i, _mm_shuffle_ps(a, b, _MM_SHUFFLE(2, 0, 2, 0)));
			_mm_storeu_ps(second + i, _mm_shuffle_ps(a, b, _MM_SHUFFLE(3, 1, 3, 1)));
		}
	}
#endif
	for (; i < frameCount; i++)
	{
		first[i] = input[2 * (size_t)i];
		second[i] = input[2 * (size_t)i + 1];
	}
}

void interleave2Float(float* output, const float* first, const float* second, unsigned frameCount)
{
	unsigned i = 0;
#if defined(_M_IX86) || defined(_M_X64)
	if (getSimdLevel() >= SimdLevel::Avx2)
	{
		for (; frameCount - i >= 8; i += 8)
		{
			const __m256 left = _mm256_loadu_ps(first + i);
			const __m256 right = _mm256_loadu_ps(second + i);
			const __m256 low = _mm256_unpacklo_ps(left, right);
			const __m256 high = _mm256_unpackhi_ps(left, right);
			_mm256_storeu_ps(output + 2 * (size_t)i, _mm256_permute2f128_ps(low, high, 0x20));
			_mm256_storeu_ps(output + 2 * (size_t)i + 8, _mm256_permute2f128_ps(low, high, 0x31));
		}
	}
	if (getSimdLevel() >= SimdLevel::Sse2)
	{
		for (; frameCount - i >= 4; i += 4)
		{
			const __m128 left = _mm_loadu_ps(first + i);
			const __m128 right = _mm_loadu_ps(second + i);
			_mm_storeu_ps(output + 2 * (size_t)i, _mm_unpacklo_ps(left, right));
			_mm_storeu_ps(output + 2 * (size_t)i + 4, _mm_unpackhi_ps(left, right));
		}
	}
#endif
	for (; i < frameCount; i++)
	{
		output[2 * (size_t)i] = first[i];
		output[2 * (size_t)i + 1] = second[i];
	}
}

void processBiQuad(float** output, float** input, unsigned frameCount, size_t channelCount, BiQuad* biquads)
{
	size_t i = 0;
#if defined(_M_IX86) || defined(_M_X64)
	if (getSimdLevel() >= SimdLevel::Avx2)
	{
		for (; channelCount - i >= 4; i += 4)
		{
			const __m256d coeff0 = _mm256_set1_pd(biquads[i].a0);
			const __m256d coeff1 = _mm256_set1_pd(biquads[i].a[0]);
			const __m256d coeff2 = _mm256_set1_pd(biquads[i].a[1]);
			const __m256d coeff3 = _mm256_set1_pd(biquads[i].a[2]);
			const __m256d coeff4 = _mm256_set1_pd(biquads[i].a[3]);

			__m256d x1 = _mm256_set_pd(biquads[i + 3].x1, biquads[i + 2].x1,
				biquads[i + 1].x1, biquads[i].x1);
			__m256d x2 = _mm256_set_pd(biquads[i + 3].x2, biquads[i + 2].x2,
				biquads[i + 1].x2, biquads[i].x2);
			__m256d y1 = _mm256_set_pd(biquads[i + 3].y1, biquads[i + 2].y1,
				biquads[i + 1].y1, biquads[i].y1);
			__m256d y2 = _mm256_set_pd(biquads[i + 3].y2, biquads[i + 2].y2,
				biquads[i + 1].y2, biquads[i].y2);

			float* inputChannels[4] = {input[i], input[i + 1], input[i + 2], input[i + 3]};
			float* outputChannels[4] = {output[i], output[i + 1], output[i + 2], output[i + 3]};
			float outputLanes[4];
			for (unsigned j = 0; j < frameCount; j++)
			{
				const __m256d sample = _mm256_cvtps_pd(_mm_setr_ps(inputChannels[0][j], inputChannels[1][j],
					inputChannels[2][j], inputChannels[3][j]));
				__m256d result = _mm256_mul_pd(coeff0, sample);
				result = _mm256_add_pd(result, _mm256_mul_pd(coeff2, x2));
				result = _mm256_add_pd(result, _mm256_mul_pd(coeff1, x1));
				result = _mm256_sub_pd(result, _mm256_mul_pd(coeff4, y2));
				result = _mm256_sub_pd(result, _mm256_mul_pd(coeff3, y1));

				x2 = x1;
				x1 = sample;
				y2 = y1;
				y1 = result;

				_mm_storeu_ps(outputLanes, _mm256_cvtpd_ps(result));
				for (unsigned channel = 0; channel < 4; channel++)
					outputChannels[channel][j] = outputLanes[channel];
			}

			double lanes[4];
			_mm256_storeu_pd(lanes, x1);
			biquads[i].x1 = lanes[0];
			biquads[i + 1].x1 = lanes[1];
			biquads[i + 2].x1 = lanes[2];
			biquads[i + 3].x1 = lanes[3];
			_mm256_storeu_pd(lanes, x2);
			biquads[i].x2 = lanes[0];
			biquads[i + 1].x2 = lanes[1];
			biquads[i + 2].x2 = lanes[2];
			biquads[i + 3].x2 = lanes[3];
			_mm256_storeu_pd(lanes, y1);
			biquads[i].y1 = lanes[0];
			biquads[i + 1].y1 = lanes[1];
			biquads[i + 2].y1 = lanes[2];
			biquads[i + 3].y1 = lanes[3];
			_mm256_storeu_pd(lanes, y2);
			biquads[i].y2 = lanes[0];
			biquads[i + 1].y2 = lanes[1];
			biquads[i + 2].y2 = lanes[2];
			biquads[i + 3].y2 = lanes[3];

			for (size_t channel = i; channel < i + 4; channel++)
				biquads[channel].removeDenormals();
		}
	}
	if (getSimdLevel() >= SimdLevel::Sse2)
	{
		for (; channelCount - i >= 2; i += 2)
		{
			const __m128d coeff0 = _mm_set1_pd(biquads[i].a0);
			const __m128d coeff1 = _mm_set1_pd(biquads[i].a[0]);
			const __m128d coeff2 = _mm_set1_pd(biquads[i].a[1]);
			const __m128d coeff3 = _mm_set1_pd(biquads[i].a[2]);
			const __m128d coeff4 = _mm_set1_pd(biquads[i].a[3]);

			__m128d x1 = _mm_set_pd(biquads[i + 1].x1, biquads[i].x1);
			__m128d x2 = _mm_set_pd(biquads[i + 1].x2, biquads[i].x2);
			__m128d y1 = _mm_set_pd(biquads[i + 1].y1, biquads[i].y1);
			__m128d y2 = _mm_set_pd(biquads[i + 1].y2, biquads[i].y2);

			float* inputChannels[2] = {input[i], input[i + 1]};
			float* outputChannels[2] = {output[i], output[i + 1]};
			float outputLanes[2];
			for (unsigned j = 0; j < frameCount; j++)
			{
				const __m128d sample = _mm_cvtps_pd(_mm_setr_ps(inputChannels[0][j], inputChannels[1][j], 0.0f, 0.0f));
				__m128d result = _mm_mul_pd(coeff0, sample);
				result = _mm_add_pd(result, _mm_mul_pd(coeff2, x2));
				result = _mm_add_pd(result, _mm_mul_pd(coeff1, x1));
				result = _mm_sub_pd(result, _mm_mul_pd(coeff4, y2));
				result = _mm_sub_pd(result, _mm_mul_pd(coeff3, y1));

				x2 = x1;
				x1 = sample;
				y2 = y1;
				y1 = result;

				_mm_storel_epi64((__m128i*)outputLanes, _mm_castps_si128(_mm_cvtpd_ps(result)));
				for (unsigned channel = 0; channel < 2; channel++)
					outputChannels[channel][j] = outputLanes[channel];
			}

			double lanes[2];
			_mm_storeu_pd(lanes, x1);
			biquads[i].x1 = lanes[0];
			biquads[i + 1].x1 = lanes[1];
			_mm_storeu_pd(lanes, x2);
			biquads[i].x2 = lanes[0];
			biquads[i + 1].x2 = lanes[1];
			_mm_storeu_pd(lanes, y1);
			biquads[i].y1 = lanes[0];
			biquads[i + 1].y1 = lanes[1];
			_mm_storeu_pd(lanes, y2);
			biquads[i].y2 = lanes[0];
			biquads[i + 1].y2 = lanes[1];

			for (size_t channel = i; channel < i + 2; channel++)
				biquads[channel].removeDenormals();
		}
	}
#endif
	for (; i < channelCount; i++)
	{
		BiQuad bq = biquads[i];
		float* inputChannel = input[i];
		float* outputChannel = output[i];
		for (unsigned j = 0; j < frameCount; j++)
			outputChannel[j] = (float)bq.process(inputChannel[j]);
		bq.removeDenormals();
		biquads[i] = bq;
	}
}

void processIIR(float** output, float** input, unsigned frameCount, size_t channelCount,
	unsigned order, const double* a, const double* b, double b0, double* x, double* y)
{
	size_t i = 0;
#if defined(_M_IX86) || defined(_M_X64)
	if (getSimdLevel() >= SimdLevel::Avx2)
	{
		for (; channelCount - i >= 4; i += 4)
		{
			float* inputChannels[4] = {input[i], input[i + 1], input[i + 2], input[i + 3]};
			float* outputChannels[4] = {output[i], output[i + 1], output[i + 2], output[i + 3]};
			float outputLanes[4];
			const __m256d b0v = _mm256_set1_pd(b0);
			for (unsigned j = 0; j < frameCount; j++)
			{
				const __m256d sample = _mm256_cvtps_pd(_mm_setr_ps(inputChannels[0][j], inputChannels[1][j],
					inputChannels[2][j], inputChannels[3][j]));
				__m256d sum = _mm256_mul_pd(b0v, sample);

				for (unsigned k = order - 1; k > 0; k--)
				{
					double* const xk = x + k * channelCount + i;
					sum = _mm256_add_pd(sum, _mm256_mul_pd(_mm256_set1_pd(b[k]), _mm256_loadu_pd(xk)));
					_mm256_storeu_pd(xk, _mm256_loadu_pd(xk - channelCount));
				}
				sum = _mm256_add_pd(sum, _mm256_mul_pd(_mm256_set1_pd(b[0]), _mm256_loadu_pd(x + i)));

				for (unsigned k = order - 1; k > 0; k--)
				{
					double* const yk = y + k * channelCount + i;
					sum = _mm256_add_pd(sum, _mm256_mul_pd(_mm256_set1_pd(a[k]), _mm256_loadu_pd(yk)));
					_mm256_storeu_pd(yk, _mm256_loadu_pd(yk - channelCount));
				}
				sum = _mm256_add_pd(sum, _mm256_mul_pd(_mm256_set1_pd(a[0]), _mm256_loadu_pd(y + i)));

				_mm256_storeu_pd(x + i, sample);
				_mm256_storeu_pd(y + i, sum);
				_mm_storeu_ps(outputLanes, _mm256_cvtpd_ps(sum));
				for (unsigned channel = 0; channel < 4; channel++)
					outputChannels[channel][j] = outputLanes[channel];
			}
		}
	}
	if (getSimdLevel() >= SimdLevel::Sse2)
	{
		for (; channelCount - i >= 2; i += 2)
		{
			float* inputChannels[2] = {input[i], input[i + 1]};
			float* outputChannels[2] = {output[i], output[i + 1]};
			float outputLanes[2];
			const __m128d b0v = _mm_set1_pd(b0);
			for (unsigned j = 0; j < frameCount; j++)
			{
				const __m128d sample = _mm_cvtps_pd(_mm_setr_ps(inputChannels[0][j], inputChannels[1][j], 0.0f, 0.0f));
				__m128d sum = _mm_mul_pd(b0v, sample);

				for (unsigned k = order - 1; k > 0; k--)
				{
					double* const xk = x + k * channelCount + i;
					sum = _mm_add_pd(sum, _mm_mul_pd(_mm_set1_pd(b[k]), _mm_loadu_pd(xk)));
					_mm_storeu_pd(xk, _mm_loadu_pd(xk - channelCount));
				}
				sum = _mm_add_pd(sum, _mm_mul_pd(_mm_set1_pd(b[0]), _mm_loadu_pd(x + i)));

				for (unsigned k = order - 1; k > 0; k--)
				{
					double* const yk = y + k * channelCount + i;
					sum = _mm_add_pd(sum, _mm_mul_pd(_mm_set1_pd(a[k]), _mm_loadu_pd(yk)));
					_mm_storeu_pd(yk, _mm_loadu_pd(yk - channelCount));
				}
				sum = _mm_add_pd(sum, _mm_mul_pd(_mm_set1_pd(a[0]), _mm_loadu_pd(y + i)));

				_mm_storeu_pd(x + i, sample);
				_mm_storeu_pd(y + i, sum);
				_mm_storel_epi64((__m128i*)outputLanes, _mm_castps_si128(_mm_cvtpd_ps(sum)));
				for (unsigned channel = 0; channel < 2; channel++)
					outputChannels[channel][j] = outputLanes[channel];
			}
		}
	}
#endif
	for (; i < channelCount; i++)
	{
		float* inputChannel = input[i];
		float* outputChannel = output[i];
		for (unsigned j = 0; j < frameCount; j++)
		{
			const double sample = inputChannel[j];
			double sum = b0 * sample;

			for (unsigned k = order - 1; k > 0; k--)
			{
				double* const xk = x + k * channelCount + i;
				sum += b[k] * xk[0];
				xk[0] = xk[-(ptrdiff_t)channelCount];
			}
			sum += b[0] * x[i];

			for (unsigned k = order - 1; k > 0; k--)
			{
				double* const yk = y + k * channelCount + i;
				sum += a[k] * yk[0];
				yk[0] = yk[-(ptrdiff_t)channelCount];
			}
			sum += a[0] * y[i];

			x[i] = sample;
			y[i] = sum;
			outputChannel[j] = (float)sum;
		}
	}

	const size_t stateCount = channelCount * order;
	for (size_t index = 0; index < stateCount; index++)
	{
		if (std::fabs(x[index]) < DBL_MIN)
			x[index] = 0.0;
		if (std::fabs(y[index]) < DBL_MIN)
			y[index] = 0.0;
	}
}

/*
  ==============================================================================

    RepitchEngine.cpp
    WaveEdit - Professional Audio Editor
    Copyright (C) 2025 ZQ SFX

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    Band-limited varispeed resampler (Kaiser-windowed sinc).

  ==============================================================================
*/

#include "RepitchEngine.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace
{
    // Kernel length in zero crossings of the (cutoff-scaled) sinc, each side.
    // 32 gives a transition band of about 3% of the cutoff.
    constexpr int kZeroCrossings = 32;
    // Kaiser window shape: ~90 dB stopband.
    constexpr double kKaiserBeta = 9.0;
    // Cutoff as a fraction of the lower of the input / output Nyquist, leaving
    // room for the transition band so it does not fold back as aliasing.
    constexpr double kPassband = 0.955;
    // Kernel table points per input sample (linearly interpolated between).
    constexpr int kTableResolution = 512;
    // Output samples between progress callbacks.
    constexpr int kProgressInterval = 16384;

    // Modified Bessel function of the first kind, order 0 (power series).
    double besselI0(double x)
    {
        double sum = 1.0, term = 1.0;
        const double halfXSq = 0.25 * x * x;
        for (int k = 1; k < 64; ++k)
        {
            term *= halfXSq / (static_cast<double>(k) * static_cast<double>(k));
            sum += term;
            if (term < sum * 1.0e-16)
                break;
        }
        return sum;
    }

    // Kernel h(t) = fc * sinc(fc * t) * kaiser(t / halfLength), sampled at
    // t = 0, 1/R, 2/R, ... halfLength (+2 guard points).
    std::vector<float> buildKernelTable(double cutoff, double halfLength)
    {
        const auto size = static_cast<size_t>(std::ceil(halfLength * kTableResolution)) + 2;
        std::vector<float> table(size, 0.0f);
        const double i0Beta = besselI0(kKaiserBeta);

        for (size_t i = 0; i < size; ++i)
        {
            const double t = static_cast<double>(i) / kTableResolution;
            if (t >= halfLength)
                break;

            const double x = cutoff * t;
            const double sinc = (x == 0.0) ? 1.0
                                           : std::sin(juce::MathConstants<double>::pi * x)
                                                 / (juce::MathConstants<double>::pi * x);
            const double r = t / halfLength;
            const double window = besselI0(kKaiserBeta * std::sqrt(1.0 - r * r)) / i0Beta;
            table[i] = static_cast<float>(cutoff * sinc * window);
        }
        return table;
    }
}

namespace RepitchEngine
{

double speedRatio(double semitones) noexcept
{
    semitones = juce::jlimit(-kMaxSemitones, kMaxSemitones, semitones);
    return std::pow(2.0, semitones / 12.0);
}

juce::int64 outputLength(juce::int64 inputSamples, double semitones) noexcept
{
    if (inputSamples <= 0)
        return 0;
    return std::max<juce::int64>(
        1, static_cast<juce::int64>(std::llround(static_cast<double>(inputSamples)
                                                 / speedRatio(semitones))));
}

double snapToLoopLength(double semitones, juce::int64 loopLength, double maxCents) noexcept
{
    semitones = juce::jlimit(-kMaxSemitones, kMaxSemitones, semitones);
    if (loopLength <= 0 || std::abs(semitones) < 1.0e-9)
        return semitones;

    const double exactNewLength = static_cast<double>(loopLength) / speedRatio(semitones);
    const double wholeNewLength = std::round(exactNewLength);
    if (wholeNewLength < 1.0)
        return semitones;

    const double snapped = 12.0 * std::log2(static_cast<double>(loopLength) / wholeNewLength);
    return std::abs(snapped - semitones) * 100.0 <= maxCents ? snapped : semitones;
}

juce::AudioBuffer<float> apply(const juce::AudioBuffer<float>& input,
                               double semitones,
                               std::function<bool(float)> onProgress)
{
    const int numChannels = input.getNumChannels();
    const int numInput = input.getNumSamples();
    if (numChannels <= 0 || numInput <= 0)
        return {};

    semitones = juce::jlimit(-kMaxSemitones, kMaxSemitones, semitones);
    if (std::abs(semitones) < 1.0e-9)
    {
        juce::AudioBuffer<float> copy;
        copy.makeCopyOf(input);
        return copy;
    }

    const double ratio = speedRatio(semitones);   // input samples per output sample
    const auto numOutput64 = outputLength(numInput, semitones);
    if (numOutput64 > std::numeric_limits<int>::max())
        return {};
    const int numOutput = static_cast<int>(numOutput64);

    // Pitching up reads the input faster, so the content must first be limited
    // to the output's Nyquist (cutoff < 1). Pitching down needs no band limit
    // beyond the input's own.
    const double cutoff = kPassband * std::min(1.0, 1.0 / ratio);
    const double halfLength = kZeroCrossings / cutoff;   // in input samples
    const auto table = buildKernelTable(cutoff, halfLength);
    const int reach = static_cast<int>(std::ceil(halfLength));

    std::vector<float> weights(static_cast<size_t>(2 * reach + 2));
    std::vector<const float*> in(static_cast<size_t>(numChannels));
    std::vector<float*> out(static_cast<size_t>(numChannels));

    juce::AudioBuffer<float> result(numChannels, numOutput);
    for (int ch = 0; ch < numChannels; ++ch)
    {
        in[static_cast<size_t>(ch)] = input.getReadPointer(ch);
        out[static_cast<size_t>(ch)] = result.getWritePointer(ch);
    }

    const int lastInput = numInput - 1;

    for (int j = 0; j < numOutput; ++j)
    {
        const double pos = static_cast<double>(j) * ratio;
        const auto base = static_cast<juce::int64>(std::floor(pos));
        const juce::int64 first = base - reach + 1;
        const juce::int64 last = base + reach;

        // Kernel weights for this output sample (shared by all channels).
        double weightSum = 0.0;
        int count = 0;
        for (juce::int64 k = first; k <= last; ++k, ++count)
        {
            const double t = std::abs(pos - static_cast<double>(k)) * kTableResolution;
            const auto ti = static_cast<size_t>(t);
            float w = 0.0f;
            if (ti + 1 < table.size())
            {
                const float frac = static_cast<float>(t - static_cast<double>(ti));
                w = table[ti] + frac * (table[ti + 1] - table[ti]);
            }
            weights[static_cast<size_t>(count)] = w;
            weightSum += w;
        }
        // Normalise so the DC gain is exactly 1 at every fractional position.
        const float norm = weightSum != 0.0 ? static_cast<float>(1.0 / weightSum) : 0.0f;

        const bool interior = first >= 0 && last <= lastInput;
        for (int ch = 0; ch < numChannels; ++ch)
        {
            const float* x = in[static_cast<size_t>(ch)];
            float acc = 0.0f;
            if (interior)
            {
                const float* src = x + first;
                for (int i = 0; i < count; ++i)
                    acc += weights[static_cast<size_t>(i)] * src[i];
            }
            else
            {
                // At the edges, hold the first / last sample rather than
                // padding with silence, so the edges do not dip.
                for (int i = 0; i < count; ++i)
                {
                    const auto idx = juce::jlimit<juce::int64>(0, lastInput, first + i);
                    acc += weights[static_cast<size_t>(i)] * x[idx];
                }
            }
            out[static_cast<size_t>(ch)][j] = acc * norm;
        }

        if (onProgress && (j % kProgressInterval) == kProgressInterval - 1
            && ! onProgress(static_cast<float>(j + 1) / static_cast<float>(numOutput)))
            return {};
    }

    if (onProgress && ! onProgress(1.0f))
        return {};

    return result;
}

}  // namespace RepitchEngine

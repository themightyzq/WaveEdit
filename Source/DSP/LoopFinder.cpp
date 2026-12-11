/*
  ==============================================================================

    LoopFinder.cpp
    WaveEdit - Professional Audio Editor
    Copyright (C) 2025 ZQ SFX

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    Automatic loop-point search implementation.

  ==============================================================================
*/

#include "LoopFinder.h"
#include "LoopEngine.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace
{
    // Coarse pass runs at roughly this rate (box-filtered decimation).
    constexpr double kCoarseRateHz = 4000.0;
    // Upper bound on coarse samples so very long selections stay fast.
    constexpr int64_t kMaxCoarseSamples = 240000;
    // Start points tried in the coarse pass.
    constexpr int kMinStartPoints = 32;
    // Best end points kept per start point in the coarse pass.
    constexpr int kPeaksPerStart = 3;
    // Coarse pairs that go on to sample-accurate refinement, per wanted result.
    constexpr int kRefinePerResult = 3;
    // Window used for the sample-accurate refinement and the seam metric.
    constexpr double kFineWindowMs = 10.0;
    // How far the zero-crossing snap may move both points together.
    constexpr double kZeroCrossingShiftMs = 2.5;
    // Ranking bonus (dB of seam error) for a loop as long as the selection,
    // so that between two equally clean loops the longer one wins.
    constexpr float kLengthBonusDb = 1.0f;
    constexpr double kSilenceEnergy = 1.0e-12;
    // Loudness contour: block size and how far either side of a point it is
    // compared, so slow changes (tremolo, swells, rhythm) line up too.
    constexpr double kEnvelopeBlockMs = 10.0;
    constexpr double kEnvelopeContextMs = 200.0;
    // Ranking penalty (dB) for a loudness contour that does not match at all.
    // Kept moderate: when no loop length suits both the waveform and the slow
    // loudness changes, the cleanest waveform join still ranks first and the
    // contour-matched loops follow it in the list.
    constexpr float kContourPenaltyDb = 10.0f;

    struct CoarsePair
    {
        int64_t startIdx;
        int64_t endIdx;
        float score;
        float contour;
    };

    struct Moments
    {
        double sum = 0.0;
        double sumSq = 0.0;
    };
}

//==============================================================================
int64_t LoopFinder::msToSamples(double ms, double sampleRate)
{
    return static_cast<int64_t>(std::llround(ms * sampleRate / 1000.0));
}

//==============================================================================
float LoopFinder::measureSeamErrorDb(const juce::AudioBuffer<float>& buffer,
                                     int64_t startSample,
                                     int64_t endSample,
                                     int halfWindow)
{
    const int64_t numSamples = buffer.getNumSamples();
    const int64_t kLo = std::max<int64_t>(-halfWindow, -std::min(startSample, endSample));
    const int64_t kHi = std::min<int64_t>(halfWindow,
                                          numSamples - std::max(startSample, endSample));
    if (kHi <= kLo)
        return 0.0f;

    double diffEnergy = 0.0;
    double energy = 0.0;

    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
    {
        const float* x = buffer.getReadPointer(ch);
        for (int64_t k = kLo; k < kHi; ++k)
        {
            const double a = x[startSample + k];
            const double b = x[endSample + k];
            diffEnergy += (a - b) * (a - b);
            energy += 0.5 * (a * a + b * b);
        }
    }

    const double n = static_cast<double>(kHi - kLo) * buffer.getNumChannels();
    if (energy / n < kSilenceEnergy)
        return -120.0f;

    return static_cast<float>(10.0 * std::log10(std::max(diffEnergy / energy, 1.0e-12)));
}

//==============================================================================
std::vector<LoopCandidate> LoopFinder::findCandidates(
    const juce::AudioBuffer<float>& sourceBuffer,
    double sampleRate,
    int64_t selectionStart,
    int64_t selectionEnd,
    const LoopRecipe& recipe)
{
    std::vector<LoopCandidate> results;

    const int numChannels = sourceBuffer.getNumChannels();
    const int64_t numSamples = sourceBuffer.getNumSamples();
    if (numChannels == 0 || numSamples == 0 || sampleRate <= 0.0)
        return results;

    selectionStart = juce::jlimit<int64_t>(0, numSamples, selectionStart);
    selectionEnd = juce::jlimit<int64_t>(0, numSamples, selectionEnd);
    const int64_t selLen = selectionEnd - selectionStart;

    // Match window: audio compared around each candidate point.
    const int64_t window = std::max<int64_t>(16, msToSamples(recipe.autoFindMatchWindowMs, sampleRate));
    const int64_t halfWindow = window / 2;

    const float minPercent = juce::jlimit(1.0f, 99.0f, recipe.autoFindMinLengthPercent);
    const int64_t minLen = std::max<int64_t>(
        static_cast<int64_t>(static_cast<double>(selLen) * minPercent / 100.0), window);

    if (selLen <= minLen || selLen < 2 * window)
        return results;

    //--------------------------------------------------------------------------
    // 1. Decimated mono copy of the selection plus half a window either side
    //--------------------------------------------------------------------------
    const int64_t regionStart = std::max<int64_t>(0, selectionStart - halfWindow);
    const int64_t regionEnd = std::min<int64_t>(numSamples, selectionEnd + halfWindow);

    int64_t decim = std::max<int64_t>(1, static_cast<int64_t>(std::llround(sampleRate / kCoarseRateHz)));
    decim = std::max(decim, (regionEnd - regionStart + kMaxCoarseSamples - 1) / kMaxCoarseSamples);

    const int64_t coarseLen = (regionEnd - regionStart) / decim;
    const int64_t coarseWindow = std::max<int64_t>(8, window / decim);
    const int64_t coarseHalf = coarseWindow / 2;

    std::vector<float> coarse(static_cast<size_t>(coarseLen));
    {
        const float scale = 1.0f / static_cast<float>(decim * numChannels);
        for (int64_t i = 0; i < coarseLen; ++i)
        {
            float acc = 0.0f;
            const int64_t base = regionStart + i * decim;
            for (int ch = 0; ch < numChannels; ++ch)
            {
                const float* x = sourceBuffer.getReadPointer(ch);
                for (int64_t j = 0; j < decim; ++j)
                    acc += x[base + j];
            }
            coarse[static_cast<size_t>(i)] = acc * scale;
        }
    }

    // Prefix sums so each window's mean and energy cost O(1).
    std::vector<double> prefix(static_cast<size_t>(coarseLen + 1), 0.0);
    std::vector<double> prefixSq(static_cast<size_t>(coarseLen + 1), 0.0);
    for (int64_t i = 0; i < coarseLen; ++i)
    {
        const double v = coarse[static_cast<size_t>(i)];
        prefix[static_cast<size_t>(i + 1)] = prefix[static_cast<size_t>(i)] + v;
        prefixSq[static_cast<size_t>(i + 1)] = prefixSq[static_cast<size_t>(i)] + v * v;
    }

    // Loudness contour: RMS per block of the coarse signal.
    const int64_t envBlock = std::max<int64_t>(
        1, std::llround(kEnvelopeBlockMs * sampleRate / 1000.0 / static_cast<double>(decim)));
    const int64_t numBlocks = coarseLen / envBlock;
    std::vector<float> envelope(static_cast<size_t>(numBlocks));
    for (int64_t j = 0; j < numBlocks; ++j)
    {
        const auto lo = static_cast<size_t>(j * envBlock);
        const auto hi = static_cast<size_t>((j + 1) * envBlock);
        envelope[static_cast<size_t>(j)] = static_cast<float>(
            std::sqrt(std::max(0.0, (prefixSq[hi] - prefixSq[lo]) / static_cast<double>(envBlock))));
    }
    // Context reaches at most a tenth of the selection either side.
    const int64_t contextBlocks = std::max<int64_t>(1, std::min<int64_t>(
        std::llround(kEnvelopeContextMs / kEnvelopeBlockMs),
        selLen / 10 / std::max<int64_t>(1, envBlock * decim)));

    // 1 when the loudness around both points rises and falls the same way, towards 0 when not.
    auto contourSimilarity = [&](int64_t startCoarse, int64_t endCoarse) -> float
    {
        const int64_t bs = startCoarse / envBlock;
        const int64_t be = endCoarse / envBlock;
        const int64_t kLo = std::max({ -contextBlocks, -bs, -be });
        const int64_t kHi = std::min({ contextBlocks, numBlocks - 1 - bs, numBlocks - 1 - be });
        if (kHi < kLo)
            return 1.0f;

        double diff = 0.0, energy = 0.0;
        for (int64_t k = kLo; k <= kHi; ++k)
        {
            const double ea = envelope[static_cast<size_t>(bs + k)];
            const double eb = envelope[static_cast<size_t>(be + k)];
            diff += (ea - eb) * (ea - eb);
            energy += 0.5 * (ea * ea + eb * eb);
        }
        if (energy < kSilenceEnergy * static_cast<double>(kHi - kLo + 1))
            return 1.0f;
        return static_cast<float>(std::max(0.0, 1.0 - std::sqrt(diff / energy)));
    };

    auto windowMoments = [&](int64_t centre) -> Moments
    {
        const auto lo = static_cast<size_t>(centre - coarseHalf);
        const auto hi = static_cast<size_t>(centre - coarseHalf + coarseWindow);
        return { prefix[hi] - prefix[lo], prefixSq[hi] - prefixSq[lo] };
    };

    // Coarse index of a full-rate sample, and the valid range of window centres.
    auto toCoarse = [&](int64_t sample) { return (sample - regionStart) / decim; };
    const int64_t centreMin = coarseHalf;
    const int64_t centreMax = coarseLen - (coarseWindow - coarseHalf);   // inclusive

    const int64_t minLenCoarse = (minLen + decim - 1) / decim;
    const int64_t startLo = std::max(toCoarse(selectionStart), centreMin);
    const int64_t endHi = std::min(toCoarse(selectionEnd), centreMax);
    const int64_t startHi = endHi - minLenCoarse;
    if (startHi < startLo)
        return results;

    //--------------------------------------------------------------------------
    // 2. Coarse search: Pearson correlation x level match for every end point
    //--------------------------------------------------------------------------
    const int maxResults = std::max(1, recipe.autoFindMaxCandidates);
    const int64_t numStarts = std::min<int64_t>(
        std::max(kMinStartPoints, 2 * maxResults), startHi - startLo + 1);

    const double n = static_cast<double>(coarseWindow);
    std::vector<CoarsePair> pairs;
    std::vector<float> scores;

    for (int64_t si = 0; si < numStarts; ++si)
    {
        const int64_t is = (numStarts == 1)
            ? startLo
            : startLo + (startHi - startLo) * si / (numStarts - 1);

        const float* a = coarse.data() + (is - coarseHalf);
        const Moments ma = windowMoments(is);
        const double varA = ma.sumSq - ma.sum * ma.sum / n;

        const int64_t endLo = is + minLenCoarse;
        if (endLo > endHi)
            continue;

        scores.assign(static_cast<size_t>(endHi - endLo + 1), -1.0f);

        for (int64_t ie = endLo; ie <= endHi; ++ie)
        {
            const float* b = coarse.data() + (ie - coarseHalf);
            const Moments mb = windowMoments(ie);
            const double varB = mb.sumSq - mb.sum * mb.sum / n;

            double score;
            const bool silentA = ma.sumSq / n < kSilenceEnergy;
            const bool silentB = mb.sumSq / n < kSilenceEnergy;
            if (silentA || silentB)
            {
                score = (silentA && silentB) ? 1.0 : 0.0;
            }
            else
            {
                double dot = 0.0;
                for (int64_t k = 0; k < coarseWindow; ++k)
                    dot += static_cast<double>(a[k]) * b[k];

                const double cov = dot - ma.sum * mb.sum / n;
                const double denom = std::sqrt(std::max(varA, 0.0) * std::max(varB, 0.0));
                const double pearson = denom > 0.0 ? cov / denom : 0.0;
                const double levelRatio = std::sqrt(std::min(ma.sumSq, mb.sumSq)
                                                    / std::max(ma.sumSq, mb.sumSq));
                score = pearson * levelRatio;
            }
            // Contour only softens the score, so strong local matches stay in
            // the pool alongside loops that follow the slow loudness changes.
            if (score > 0.0)
                score *= 0.5 + 0.5 * contourSimilarity(is, ie);
            scores[static_cast<size_t>(ie - endLo)] = static_cast<float>(score);
        }

        // Keep the best few local peaks for this start, at least a window apart.
        for (int p = 0; p < kPeaksPerStart; ++p)
        {
            auto best = std::max_element(scores.begin(), scores.end());
            if (best == scores.end() || *best <= 0.0f)
                break;

            const int64_t bestIdx = std::distance(scores.begin(), best);
            pairs.push_back({ is, endLo + bestIdx, *best, contourSimilarity(is, endLo + bestIdx) });

            const int64_t clearLo = std::max<int64_t>(0, bestIdx - coarseWindow);
            const int64_t clearHi = std::min<int64_t>(static_cast<int64_t>(scores.size()),
                                                      bestIdx + coarseWindow + 1);
            std::fill(scores.begin() + clearLo, scores.begin() + clearHi, -1.0f);
        }
    }

    if (pairs.empty())
        return results;

    std::sort(pairs.begin(), pairs.end(),
              [](const CoarsePair& x, const CoarsePair& y) { return x.score > y.score; });
    pairs.resize(std::min(pairs.size(), static_cast<size_t>(maxResults * kRefinePerResult)));

    //--------------------------------------------------------------------------
    // 3. Sample-accurate refinement of the end point on all channels
    //--------------------------------------------------------------------------
    const int fineHalf = static_cast<int>(std::max<int64_t>(8, msToSamples(kFineWindowMs, sampleRate) / 2));
    const int64_t fullEndMax = std::min(selectionEnd, numSamples - fineHalf);

    std::vector<LoopCandidate> refined;
    std::vector<float> contours;
    refined.reserve(pairs.size());

    for (const auto& pair : pairs)
    {
        const int64_t start = juce::jlimit(selectionStart, selectionEnd - 1,
                                           regionStart + pair.startIdx * decim + decim / 2);
        const int64_t coarseEnd = regionStart + pair.endIdx * decim + decim / 2;

        const int64_t searchLo = std::max(coarseEnd - 2 * decim, start + minLen);
        const int64_t searchHi = std::min(coarseEnd + 2 * decim, fullEndMax);
        if (searchHi < searchLo)
            continue;

        const int64_t kLo = std::max<int64_t>(-fineHalf, -start);
        const int64_t kHi = std::min<int64_t>(fineHalf, numSamples - searchHi);
        if (kHi <= kLo)
            continue;

        int64_t bestEnd = searchLo;
        double bestErr = std::numeric_limits<double>::max();

        for (int64_t end = searchLo; end <= searchHi; ++end)
        {
            double err = 0.0;
            for (int ch = 0; ch < numChannels && err < bestErr; ++ch)
            {
                const float* x = sourceBuffer.getReadPointer(ch);
                for (int64_t k = kLo; k < kHi; ++k)
                {
                    const double d = static_cast<double>(x[start + k]) - x[end + k];
                    err += d * d;
                }
            }
            if (err < bestErr)
            {
                bestErr = err;
                bestEnd = end;
            }
        }

        LoopCandidate candidate;
        candidate.startSample = start;
        candidate.endSample = bestEnd;
        candidate.matchScore = juce::jlimit(0.0f, 1.0f, pair.score);
        candidate.seamErrorDb = measureSeamErrorDb(sourceBuffer, start, bestEnd, fineHalf);
        refined.push_back(candidate);
        contours.push_back(pair.contour);
    }

    //--------------------------------------------------------------------------
    // 4. Rank by seam error, penalising a mismatched loudness contour (longer
    //    loops win ties), and drop near-duplicates
    //--------------------------------------------------------------------------
    std::vector<std::pair<float, size_t>> ranked;
    for (size_t i = 0; i < refined.size(); ++i)
    {
        const auto& c = refined[i];
        const float lengthFraction = static_cast<float>(c.endSample - c.startSample)
                                   / static_cast<float>(selLen);
        ranked.push_back({ c.seamErrorDb
                           + kContourPenaltyDb * (1.0f - contours[i])
                           - kLengthBonusDb * lengthFraction, i });
    }
    std::sort(ranked.begin(), ranked.end());

    for (const auto& entry : ranked)
    {
        const auto& c = refined[entry.second];
        const bool duplicate = std::any_of(results.begin(), results.end(),
            [&](const LoopCandidate& kept)
            {
                return std::abs(kept.startSample - c.startSample) < window
                    && std::abs(kept.endSample - c.endSample) < window;
            });

        if (!duplicate)
            results.push_back(c);

        if (static_cast<int>(results.size()) >= maxResults)
            break;
    }

    return results;
}

//==============================================================================
juce::AudioBuffer<float> LoopFinder::crossfadeLoopEnd(const juce::AudioBuffer<float>& sourceBuffer,
                                                      int64_t start,
                                                      int64_t end,
                                                      int64_t crossfadeLength,
                                                      LoopRecipe::CrossfadeCurve curve)
{
    const int64_t numSamples = sourceBuffer.getNumSamples();
    if (start < 0 || end > numSamples || end <= start)
        return {};

    const int64_t length = std::min({ crossfadeLength, start, (end - start) / 2 });
    if (length < 1)
        return {};

    const int numChannels = sourceBuffer.getNumChannels();
    juce::AudioBuffer<float> out(numChannels, static_cast<int>(length));
    for (int ch = 0; ch < numChannels; ++ch)
    {
        const float* x = sourceBuffer.getReadPointer(ch);
        float* y = out.getWritePointer(ch);
        for (int64_t i = 0; i < length; ++i)
        {
            const float t = length > 1 ? static_cast<float>(i) / static_cast<float>(length - 1) : 0.5f;
            const auto [fadeOut, fadeIn] = LoopEngine::getCrossfadeGains(t, curve);
            // Starts as the loop's own end audio, finishes as the audio that
            // leads into the loop start, so end -> start continues naturally.
            y[i] = fadeOut * x[end - length + i] + fadeIn * x[start - length + i];
        }
    }
    return out;
}

//==============================================================================
LoopResult LoopFinder::renderLoop(const juce::AudioBuffer<float>& sourceBuffer,
                                  double sampleRate,
                                  const LoopCandidate& candidate,
                                  const LoopRecipe& recipe)
{
    LoopResult result;

    const int numChannels = sourceBuffer.getNumChannels();
    const int64_t numSamples = sourceBuffer.getNumSamples();
    int64_t start = candidate.startSample;
    int64_t end = candidate.endSample;

    if (numChannels == 0 || numSamples == 0)
    {
        result.errorMessage = "Source buffer is empty";
        return result;
    }
    if (start < 0 || end > numSamples || end - start < 2)
    {
        result.errorMessage = "Loop points are outside the audio";
        return result;
    }

    //--------------------------------------------------------------------------
    // 1. Optional zero-crossing snap: move both points together
    //--------------------------------------------------------------------------
    bool zcMoved = false;
    if (recipe.zeroCrossingEnabled)
    {
        const int64_t maxShift = std::min<int64_t>(recipe.zeroCrossingSearchWindowSamples,
                                                   msToSamples(kZeroCrossingShiftMs, sampleRate));
        const int64_t shiftLo = std::max(-maxShift, -start);
        const int64_t shiftHi = std::min(maxShift, numSamples - end);

        int64_t bestShift = 0;
        float bestAmp = std::numeric_limits<float>::max();
        for (int64_t d = shiftLo; d <= shiftHi; ++d)
        {
            float amp = 0.0f;
            for (int ch = 0; ch < numChannels; ++ch)
            {
                amp += std::abs(sourceBuffer.getSample(ch, static_cast<int>(start + d)));
                if (end + d < numSamples)
                    amp += std::abs(sourceBuffer.getSample(ch, static_cast<int>(end + d)));
            }
            // Prefer the smallest move among (near-)equal amplitudes.
            if (amp < bestAmp - 1.0e-6f
                || (amp <= bestAmp + 1.0e-6f && std::abs(d) < std::abs(bestShift)))
            {
                bestAmp = amp;
                bestShift = d;
            }
        }

        if (bestShift != 0)
        {
            start += bestShift;
            end += bestShift;
            zcMoved = true;
        }
    }

    const int64_t loopLen = end - start;
    const int fineHalf = static_cast<int>(std::max<int64_t>(8, msToSamples(kFineWindowMs, sampleRate) / 2));
    const float seamDb = measureSeamErrorDb(sourceBuffer, start, end, fineHalf);

    //--------------------------------------------------------------------------
    // 2. Copy the loop as-is
    //--------------------------------------------------------------------------
    juce::AudioBuffer<float> loopBuffer(numChannels, static_cast<int>(loopLen));
    for (int ch = 0; ch < numChannels; ++ch)
        loopBuffer.copyFrom(ch, 0, sourceBuffer, ch, static_cast<int>(start), static_cast<int>(loopLen));

    float discBefore = 0.0f;
    for (int ch = 0; ch < numChannels; ++ch)
        discBefore = std::max(discBefore,
                              std::abs(sourceBuffer.getSample(ch, static_cast<int>(end - 1))
                                       - sourceBuffer.getSample(ch, static_cast<int>(start))));

    //--------------------------------------------------------------------------
    // 3. Crossfade the seam if needed
    //--------------------------------------------------------------------------
    bool wantCrossfade = false;
    switch (recipe.autoCrossfade)
    {
        case LoopRecipe::AutoCrossfade::Always:     wantCrossfade = true; break;
        case LoopRecipe::AutoCrossfade::Never:      wantCrossfade = false; break;
        case LoopRecipe::AutoCrossfade::WhenNeeded: wantCrossfade = seamDb > recipe.seamlessThresholdDb; break;
    }

    int64_t xfadeLen = 0;
    bool atEnd = false;

    if (wantCrossfade)
    {
        if (recipe.crossfadeMode == LoopRecipe::CrossfadeMode::Milliseconds)
            xfadeLen = msToSamples(recipe.crossfadeLengthMs, sampleRate);
        else
            xfadeLen = static_cast<int64_t>(static_cast<double>(loopLen) * recipe.crossfadePercent / 100.0);

        xfadeLen = std::min(xfadeLen, msToSamples(recipe.maxCrossfadeMs, sampleRate));
        xfadeLen = std::min(xfadeLen, loopLen / 2);
        xfadeLen = std::max<int64_t>(xfadeLen, 1);

        // Blend material: audio after the end (preferred), else audio before the start.
        const int64_t after = numSamples - end;
        const int64_t before = start;
        if (after >= xfadeLen)
            atEnd = false;
        else if (before >= xfadeLen)
            atEnd = true;
        else
        {
            atEnd = before > after;
            xfadeLen = std::max(after, before);
        }

        for (int ch = 0; ch < numChannels && xfadeLen > 0; ++ch)
        {
            const float* x = sourceBuffer.getReadPointer(ch);
            float* out = loopBuffer.getWritePointer(ch);

            for (int64_t i = 0; i < xfadeLen; ++i)
            {
                const float t = xfadeLen > 1 ? static_cast<float>(i) / static_cast<float>(xfadeLen - 1) : 0.5f;
                const auto [fadeOut, fadeIn] = LoopEngine::getCrossfadeGains(t, recipe.crossfadeCurve);

                if (!atEnd)
                    // Starts as the continuation of the loop end, becomes the loop start.
                    out[i] = fadeOut * x[end + i] + fadeIn * x[start + i];
                else
                    // Starts as the loop end, becomes the audio leading into the start.
                    out[loopLen - xfadeLen + i] = fadeOut * x[end - xfadeLen + i]
                                                + fadeIn * x[start - xfadeLen + i];
            }
        }
    }

    //--------------------------------------------------------------------------
    // 4. Result
    //--------------------------------------------------------------------------
    result.success = true;
    result.discontinuityAfter = LoopEngine::measureDiscontinuity(loopBuffer);
    result.loopBuffer = std::move(loopBuffer);
    result.loopStartSample = start;
    result.loopEndSample = end;
    result.crossfadeLengthSamples = xfadeLen;
    result.zeroCrossingFound = zcMoved;
    result.discontinuityBefore = discBefore;
    result.autoFound = true;
    result.crossfadeAtEnd = atEnd;
    result.matchScore = candidate.matchScore;
    result.seamErrorDb = seamDb;
    return result;
}

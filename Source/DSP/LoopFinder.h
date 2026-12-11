/*
  ==============================================================================

    LoopFinder.h
    WaveEdit - Professional Audio Editor
    Copyright (C) 2025 ZQ SFX

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    Automatic loop-point search. Given a selection, finds the start/end
    pairs inside it where the audio around both points matches best, so
    that playback can wrap from end back to start without a jump. Renders
    a found loop, crossfading the seam only when it is not already clean.
    Pure DSP -- no UI, no undo.

  ==============================================================================
*/

#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include "LoopRecipe.h"
#include <vector>

class LoopFinder
{
public:
    /**
     * Search the selection for loop points.
     *
     * Two passes:
     *   1. Coarse: a decimated mono copy of the selection is scanned with
     *      normalised cross-correlation. For a set of start points spread
     *      over the first part of the selection, every possible end point
     *      at least recipe.autoFindMinLengthPercent later is scored by how
     *      alike the audio around the two points is (shape and level).
     *   2. Fine: the best coarse pairs are refined to the exact sample on
     *      all channels by minimising the difference between the audio
     *      that follows the end point and the audio that follows the start.
     *
     * @return Up to recipe.autoFindMaxCandidates distinct loops, best first.
     *         Empty if the selection is too short to hold a loop of the
     *         minimum length plus the match window.
     */
    static std::vector<LoopCandidate> findCandidates(
        const juce::AudioBuffer<float>& sourceBuffer,
        double sampleRate,
        int64_t selectionStart,
        int64_t selectionEnd,
        const LoopRecipe& recipe);

    /**
     * Render one found loop to a buffer of exactly (end - start) samples
     * (a crossfade does not shorten it).
     *
     * If recipe.zeroCrossingEnabled, both points are first moved together
     * by up to 2.5 ms to sit near a zero crossing, which keeps the loop
     * length (and so the match) intact.
     *
     * Crossfade (per recipe.autoCrossfade): blends the audio that follows
     * the loop end into the loop start, so both signals being blended are
     * the matched, in-phase material. When the file has no audio after the
     * loop end, the audio before the start is blended into the loop end
     * instead (result.crossfadeAtEnd).
     */
    static LoopResult renderLoop(
        const juce::AudioBuffer<float>& sourceBuffer,
        double sampleRate,
        const LoopCandidate& candidate,
        const LoopRecipe& recipe);

    /**
     * In-file loop crossfade, for loop points kept in the file (a sampler
     * loop) rather than rendered to a new one: returns the @p crossfadeLength
     * samples that should replace [end - length, end) so that the audio just
     * before the loop end fades into the audio just before the loop start.
     * Playback then wraps seamlessly from end back to start, while the audio
     * up to the crossfade (attack, first pass) is unchanged.
     *
     * The length is shortened to the audio available before @p start and to
     * half the loop. Empty if nothing can be crossfaded.
     */
    static juce::AudioBuffer<float> crossfadeLoopEnd(
        const juce::AudioBuffer<float>& sourceBuffer,
        int64_t start,
        int64_t end,
        int64_t crossfadeLength,
        LoopRecipe::CrossfadeCurve curve);

    /**
     * Seam error in dB: energy of the difference between the audio around
     * startSample and around endSample (+/- halfWindow samples, all
     * channels), relative to the energy of that audio. -120 dB for silence.
     */
    static float measureSeamErrorDb(
        const juce::AudioBuffer<float>& buffer,
        int64_t startSample,
        int64_t endSample,
        int halfWindow);

private:
    static int64_t msToSamples(double ms, double sampleRate);
};

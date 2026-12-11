/*
  ==============================================================================

    RepitchEngine.h
    WaveEdit - Professional Audio Editor
    Copyright (C) 2025 ZQ SFX

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    Repitch (varispeed): changes pitch and length together, like changing
    the speed of tape or of a sampler voice. Up 12 semitones plays twice as
    fast and half as long; down 12 plays half as fast and twice as long.

    Unlike Pitch Shift (SoundTouch), nothing is time-stretched, so there are
    no stretch artifacts (phasiness, smeared transients, grain). The audio is
    resampled with a band-limited windowed-sinc interpolator; when pitching
    up, its cutoff drops to the new Nyquist so nothing aliases.

    Pure DSP -- no UI, no undo, no SoundTouch.

  ==============================================================================
*/

#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <functional>

namespace RepitchEngine
{
    /** Largest repitch either way, in semitones (4 octaves). */
    constexpr double kMaxSemitones = 48.0;

    /** Playback-speed ratio for a repitch: 2^(semitones / 12). */
    double speedRatio(double semitones) noexcept;

    /** Output length in samples for an input of @p inputSamples. */
    juce::int64 outputLength(juce::int64 inputSamples, double semitones) noexcept;

    /**
     * Repitch @p input by @p semitones (fractional: 0.01 = 1 cent).
     *
     * @param input       Source audio (any channel count).
     * @param semitones   Pitch change, clamped to +/- kMaxSemitones.
     * @param onProgress  Optional; called with 0..1. Return false to cancel,
     *                    which returns an empty buffer.
     * @return            outputLength(input length) samples, same channel
     *                    count. A copy of the input for 0 semitones; empty on
     *                    empty input or cancel.
     */
    juce::AudioBuffer<float> apply(const juce::AudioBuffer<float>& input,
                                   double semitones,
                                   std::function<bool(float)> onProgress = {});
}

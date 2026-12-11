/*
  ==============================================================================

    LoopRecipe.h
    WaveEdit - Professional Audio Editor
    Copyright (C) 2025 ZQ SFX

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    Settings and result types for the Loop Engine.
    Pure data structures -- no logic, no UI, no undo.

  ==============================================================================
*/

#pragma once

#include <juce_core/juce_core.h>
#include <juce_audio_basics/juce_audio_basics.h>

struct LoopRecipe
{
    // Crossfade settings
    enum class CrossfadeMode { Milliseconds, Percentage };
    CrossfadeMode crossfadeMode = CrossfadeMode::Milliseconds;
    float crossfadeLengthMs = 50.0f;
    float crossfadePercent = 10.0f;
    float maxCrossfadeMs = 500.0f;

    enum class CrossfadeCurve { Linear, EqualPower, SCurve };
    CrossfadeCurve crossfadeCurve = CrossfadeCurve::EqualPower;

    // Zero-crossing settings
    bool zeroCrossingEnabled = true;
    int zeroCrossingSearchWindowSamples = 1000;
    bool fallbackToMinAmplitude = true;

    // Multi-variation output
    int loopCount = 1;
    float offsetStepMs = 0.0f;
    int shuffleSeed = 0;

    // Shepard Tone Mode
    bool shepardEnabled = false;
    float shepardSemitones = 1.0f;
    enum class ShepardDirection { Up, Down };
    ShepardDirection shepardDirection = ShepardDirection::Up;
    enum class ShepardRampShape { Linear, Exponential };
    ShepardRampShape shepardRampShape = ShepardRampShape::Linear;

    // Auto-find loop points (LoopFinder)
    // When enabled, the selection is treated as a search range: LoopFinder
    // looks for the start/end pair inside it whose surrounding audio matches
    // best, then crossfades the seam only when it would not already be clean.
    bool autoFindEnabled = false;
    float autoFindMinLengthPercent = 50.0f;   // Shortest loop, as % of the selection
    float autoFindMatchWindowMs = 30.0f;      // Audio compared around each loop point
    int autoFindMaxCandidates = 16;           // Distinct loops returned, best first

    enum class AutoCrossfade { WhenNeeded, Always, Never };
    AutoCrossfade autoCrossfade = AutoCrossfade::WhenNeeded;
    // Seam error (dB, relative to the signal level around the seam) at or
    // below which a loop counts as seamless and is left without a crossfade.
    float seamlessThresholdDb = -30.0f;
};

/** One loop found by LoopFinder: sample positions in the source buffer. */
struct LoopCandidate
{
    int64_t startSample = 0;      // Inclusive
    int64_t endSample = 0;        // Exclusive: playback wraps from end-1 to start
    float matchScore = 0.0f;      // 0..1, how alike the audio around both points is
    float seamErrorDb = 0.0f;     // Mismatch at the seam, relative to signal level
};

struct LoopResult
{
    bool success = false;
    juce::String errorMessage;
    juce::AudioBuffer<float> loopBuffer;
    int64_t loopStartSample = 0;
    int64_t loopEndSample = 0;
    int64_t crossfadeLengthSamples = 0;
    bool zeroCrossingFound = false;
    float discontinuityBefore = 0.0f;
    float discontinuityAfter = 0.0f;

    // Set by LoopFinder::renderLoop
    bool autoFound = false;
    bool crossfadeAtEnd = false;  // Crossfade sits at the end of loopBuffer instead of the start
    float matchScore = 0.0f;
    float seamErrorDb = 0.0f;
};

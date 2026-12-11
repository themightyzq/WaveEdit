/*
  ==============================================================================

    SamplerLoops.h
    WaveEdit - Professional Audio Editor
    Copyright (C) 2025 ZQ SFX

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    Sampler loops from / to the WAV "smpl" chunk (and the "inst" chunk's
    root note and key range), via the metadata keys juce::WavAudioFormat
    uses: "MidiUnityNote", "NumSampleLoops", "Loop0Start", ...

    In WaveEdit a sampler loop is a Region with isSamplerLoop() set, so it
    is shown, edited, exported, undone and moved by edits like any region.
    The rest of the chunk (root note, tuning, key range, manufacturer...)
    is carried through a save unchanged.

  ==============================================================================
*/

#pragma once

#include <juce_core/juce_core.h>
#include <juce_audio_basics/juce_audio_basics.h>

class RegionManager;

namespace SamplerLoops
{
    /** One loop, as WaveEdit holds it: end is EXCLUSIVE (smpl's End + 1). */
    struct Loop
    {
        juce::int64 start = 0;
        juce::int64 end = 0;
        int type = 0;   // 0 forward, 1 alternating, 2 backward
    };

    /**
     * The smpl / inst values other than the loops (root note, pitch fraction,
     * key and velocity range, ...) present in a file's metadata, to write
     * back unchanged. Empty if the file had neither chunk.
     */
    juce::StringPairArray headerFrom(const juce::StringPairArray& fileMetadata);

    /**
     * The loops in a file's metadata, clamped to the audio and with empty or
     * invalid loops dropped.
     */
    juce::Array<Loop> loopsFrom(const juce::StringPairArray& fileMetadata,
                                juce::int64 totalSamples);

    /**
     * Add smpl / inst keys to @p metadata for writing a WAV: @p header
     * unchanged (except SamplePeriod, which follows @p sampleRate), then
     * @p loops. Loops are clamped to @p totalSamples and to the 32-bit
     * positions smpl can hold; at most 64 are written.
     */
    void addToMetadata(juce::StringPairArray& metadata,
                       const juce::StringPairArray& header,
                       const juce::Array<Loop>& loops,
                       double sampleRate,
                       juce::int64 totalSamples);

    /** The sampler loops among @p regions, in region order. */
    juce::Array<Loop> loopsFromRegions(const RegionManager& regions);

    /**
     * Mark the regions that are these loops, or add a region "Loop N" for a
     * loop no region covers exactly. Returns the number of regions added.
     */
    int applyToRegions(RegionManager& regions, const juce::Array<Loop>& loops);

    /**
     * Fine-tune a loop end after its position was scaled (time stretch,
     * pitch shift, repitch): within +/- @p radius samples, pick the end whose
     * following audio best matches the audio following the start, so the
     * wrap from end back to start stays seamless despite rounding.
     */
    juce::int64 refineLoopEnd(const juce::AudioBuffer<float>& buffer,
                              juce::int64 start, juce::int64 end, int radius = 2);

    /** refineLoopEnd() for every sampler loop that overlaps [rangeStart, rangeEnd). */
    void refineLoopsInRange(RegionManager& regions,
                            const juce::AudioBuffer<float>& buffer,
                            juce::int64 rangeStart, juce::int64 rangeEnd);
}

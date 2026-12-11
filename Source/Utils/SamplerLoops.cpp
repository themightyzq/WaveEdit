/*
  ==============================================================================

    SamplerLoops.cpp
    WaveEdit - Professional Audio Editor
    Copyright (C) 2025 ZQ SFX

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

  ==============================================================================
*/

#include "SamplerLoops.h"
#include "RegionManager.h"
#include "SidecarPolicy.h"
#include <cmath>
#include <limits>

namespace
{
    // smpl header fields and inst fields, as named by juce::WavAudioFormat.
    const char* const kHeaderKeys[] = {
        "Manufacturer", "Product", "SamplePeriod", "MidiUnityNote", "MidiPitchFraction",
        "SmpteFormat", "SmpteOffset", "SamplerData",
        "Detune", "Gain", "LowNote", "HighNote", "LowVelocity", "HighVelocity"
    };

    // A smpl chunk can describe up to 64 loops in JUCE's reader/writer.
    constexpr int kMaxLoops = 64;
    // smpl positions are unsigned 32-bit.
    constexpr juce::int64 kMaxPosition = std::numeric_limits<juce::uint32>::max();
    // Audio compared either side of the points when refining a loop end.
    constexpr int kRefineHalfWindow = 256;

    juce::String key(int loop, const char* field)
    {
        return "Loop" + juce::String(loop) + field;
    }
}

namespace SamplerLoops
{

juce::StringPairArray headerFrom(const juce::StringPairArray& fileMetadata)
{
    juce::StringPairArray header;
    // Only meaningful if the file had a smpl or inst chunk; both set MidiUnityNote.
    if (! fileMetadata.containsKey("MidiUnityNote"))
        return header;

    for (const auto* k : kHeaderKeys)
        if (fileMetadata.containsKey(k))
            header.set(k, fileMetadata[k]);
    return header;
}

juce::Array<Loop> loopsFrom(const juce::StringPairArray& fileMetadata, juce::int64 totalSamples)
{
    juce::Array<Loop> loops;
    const int count = juce::jlimit(0, kMaxLoops, fileMetadata["NumSampleLoops"].getIntValue());

    for (int i = 0; i < count; ++i)
    {
        if (! fileMetadata.containsKey(key(i, "Start")) || ! fileMetadata.containsKey(key(i, "End")))
            continue;

        // Values are unsigned 32-bit; parse wide so large positions are not negative.
        const juce::int64 start = fileMetadata[key(i, "Start")].getLargeIntValue();
        const juce::int64 endInclusive = fileMetadata[key(i, "End")].getLargeIntValue();

        Loop loop;
        loop.start = juce::jlimit<juce::int64>(0, totalSamples, start);
        loop.end = juce::jlimit<juce::int64>(0, totalSamples, endInclusive + 1);
        loop.type = juce::jlimit(0, 2, fileMetadata[key(i, "Type")].getIntValue());

        if (loop.end > loop.start)
            loops.add(loop);
    }
    return loops;
}

void addToMetadata(juce::StringPairArray& metadata,
                   const juce::StringPairArray& header,
                   const juce::Array<Loop>& loops,
                   double sampleRate,
                   juce::int64 totalSamples)
{
    for (const auto& k : header.getAllKeys())
        metadata.set(k, header[k]);

    // Sample period (ns) describes the audio as written, so it follows the rate.
    if (header.containsKey("SamplePeriod") && header["SamplePeriod"].getLargeIntValue() != 0
        && sampleRate > 0.0)
        metadata.set("SamplePeriod", juce::String(juce::roundToInt(1.0e9 / sampleRate)));

    const juce::int64 limit = std::min(totalSamples, kMaxPosition + 1);
    int written = 0;
    for (const auto& loop : loops)
    {
        if (written >= kMaxLoops)
            break;
        const juce::int64 start = juce::jlimit<juce::int64>(0, limit, loop.start);
        const juce::int64 end = juce::jlimit<juce::int64>(0, limit, loop.end);
        if (end <= start)
            continue;

        metadata.set(key(written, "Identifier"), juce::String(written));
        metadata.set(key(written, "Type"), juce::String(juce::jlimit(0, 2, loop.type)));
        metadata.set(key(written, "Start"), juce::String(start));
        metadata.set(key(written, "End"), juce::String(end - 1));   // smpl End is inclusive
        metadata.set(key(written, "Fraction"), "0");
        metadata.set(key(written, "PlayCount"), "0");             // 0 = loop forever
        ++written;
    }
    metadata.set("NumSampleLoops", juce::String(written));
}

juce::Array<Loop> loopsFromRegions(const RegionManager& regions)
{
    juce::Array<Loop> loops;
    const auto& all = regions.getAllRegions();
    for (int i = 0; i < all.size(); ++i)
    {
        const auto& r = all.getReference(i);
        if (r.isSamplerLoop() && r.getEndSample() > r.getStartSample())
            loops.add({ r.getStartSample(), r.getEndSample(), r.getSamplerLoopType() });
    }
    return loops;
}

int applyToRegions(RegionManager& regions, const juce::Array<Loop>& loops)
{
    int added = 0;
    int loopNumber = 0;
    for (const auto& loop : loops)
    {
        ++loopNumber;
        bool matched = false;
        for (int i = 0; i < regions.getNumRegions(); ++i)
        {
            Region* r = regions.getRegion(i);
            if (r != nullptr && r->getStartSample() == loop.start && r->getEndSample() == loop.end)
            {
                r->setSamplerLoopType(loop.type);
                matched = true;
                break;
            }
        }
        if (matched)
            continue;

        // Auto colours keep the region embeddable as a WAV cue (no forced sidecar).
        Region region("Loop " + juce::String(loopNumber), loop.start, loop.end);
        region.setColor(SidecarPolicy::autoRegionColor(regions.getNumRegions()));
        region.setSamplerLoopType(loop.type);
        regions.addRegion(region);
        ++added;
    }
    return added;
}

juce::int64 refineLoopEnd(const juce::AudioBuffer<float>& buffer,
                          juce::int64 start, juce::int64 end, int radius)
{
    const juce::int64 numSamples = buffer.getNumSamples();
    if (numSamples <= 0 || start < 0 || end <= start || end > numSamples || radius <= 0)
        return end;

    const juce::int64 lo = std::max<juce::int64>(start + 1, end - radius);
    const juce::int64 hi = std::min<juce::int64>(numSamples, end + radius);

    // Compare the audio around the start with the audio around each candidate
    // end; only offsets valid for every candidate, so all are scored alike.
    const juce::int64 kLo = std::max<juce::int64>(-kRefineHalfWindow, -start);
    const juce::int64 kHi = std::min<juce::int64>(kRefineHalfWindow, numSamples - hi);
    if (kHi <= kLo)
        return end;

    juce::int64 best = end;
    double bestErr = std::numeric_limits<double>::max();
    for (juce::int64 candidate = lo; candidate <= hi; ++candidate)
    {
        double err = 0.0;
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        {
            const float* x = buffer.getReadPointer(ch);
            for (juce::int64 k = kLo; k < kHi; ++k)
            {
                const double d = static_cast<double>(x[start + k]) - x[candidate + k];
                err += d * d;
            }
        }
        // Ties keep the scaled position (smallest move).
        if (err < bestErr - 1.0e-12
            || (err <= bestErr + 1.0e-12 && std::abs(candidate - end) < std::abs(best - end)))
        {
            bestErr = err;
            best = candidate;
        }
    }
    return best;
}

void refineLoopsInRange(RegionManager& regions,
                        const juce::AudioBuffer<float>& buffer,
                        juce::int64 rangeStart, juce::int64 rangeEnd)
{
    for (int i = 0; i < regions.getNumRegions(); ++i)
    {
        Region* r = regions.getRegion(i);
        if (r == nullptr || ! r->isSamplerLoop())
            continue;
        if (r->getEndSample() <= rangeStart || r->getStartSample() >= rangeEnd)
            continue;
        r->setEndSample(refineLoopEnd(buffer, r->getStartSample(), r->getEndSample()));
    }
}

}  // namespace SamplerLoops

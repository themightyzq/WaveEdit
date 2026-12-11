/*
  ==============================================================================

    SamplerLoopsTests.cpp
    WaveEdit - Professional Audio Editor
    Copyright (C) 2025 ZQ SFX

    Sampler loops (WAV smpl chunk) are kept through open / save, and follow
    the audio through time stretch, pitch shift and repitch.

  ==============================================================================
*/

#include <juce_core/juce_core.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "Utils/SamplerLoops.h"
#include "Utils/RegionManager.h"
#include "Utils/MarkerManager.h"
#include "Utils/UndoActions/TimelineShift.h"
#include "DSP/RepitchEngine.h"
#include <cmath>

class SamplerLoopsTests : public juce::UnitTest
{
public:
    SamplerLoopsTests() : juce::UnitTest("SamplerLoops", "Regions") {}

    void runTest() override
    {
        testReadLoopsFromMetadata();
        testHeaderKeptAndLoopsWritten();
        testWavFileRoundTrip();
        testRegionsMarkedOrAdded();
        testRegionJsonKeepsLoopFlag();
        testStretchMapping();
        testStretchMovesRegionsAndMarkers();
        testRefineFindsSeamlessEnd();
        testSnapToLoopLength();
        testRepitchedLoopStaysSeamless();
    }

private:
    static constexpr double kRate = 44100.0;

    static juce::Array<SamplerLoops::Loop> loopsOf(std::initializer_list<SamplerLoops::Loop> list)
    {
        juce::Array<SamplerLoops::Loop> a;
        for (const auto& l : list) a.add(l);
        return a;
    }

    // Periodic test tone: exactly 400-sample period (110.25 Hz) with harmonics.
    static juce::AudioBuffer<float> periodicTone(int numSamples)
    {
        juce::AudioBuffer<float> b(1, numSamples);
        for (int i = 0; i < numSamples; ++i)
        {
            const double ph = 2.0 * juce::MathConstants<double>::pi * i / 400.0;
            b.setSample(0, i, static_cast<float>(0.4 * std::sin(ph) + 0.2 * std::sin(3 * ph + 0.5)
                                                 + 0.1 * std::sin(7 * ph + 1.0)));
        }
        return b;
    }

    // Jump at the wrap (last loop sample -> first) relative to the largest
    // sample-to-sample step inside the loop: <= ~1 means no click.
    static float wrapRoughness(const juce::AudioBuffer<float>& b, juce::int64 start, juce::int64 end)
    {
        const float* x = b.getReadPointer(0);
        float maxStep = 1.0e-9f;
        for (auto i = start + 1; i < end; ++i)
            maxStep = std::max(maxStep, std::abs(x[i] - x[i - 1]));
        return std::abs(x[start] - x[end - 1]) / maxStep;
    }

    //==========================================================================
    void testReadLoopsFromMetadata()
    {
        beginTest("Loops are read from smpl metadata (inclusive end, clamped, invalid dropped)");

        juce::StringPairArray md;
        md.set("MidiUnityNote", "57");
        md.set("NumSampleLoops", "3");
        md.set("Loop0Start", "1000"); md.set("Loop0End", "4999"); md.set("Loop0Type", "0");
        md.set("Loop1Start", "6000"); md.set("Loop1End", "99999"); md.set("Loop1Type", "1");
        md.set("Loop2Start", "7000"); md.set("Loop2End", "6000");   // end before start

        auto loops = SamplerLoops::loopsFrom(md, 10000);
        expectEquals(loops.size(), 2);
        expectEquals(static_cast<int>(loops[0].start), 1000);
        expectEquals(static_cast<int>(loops[0].end), 5000, "smpl End is inclusive");
        expectEquals(static_cast<int>(loops[1].end), 10000, "clamped to the audio");
        expectEquals(loops[1].type, 1, "ping-pong type kept");

        expect(SamplerLoops::loopsFrom({}, 10000).isEmpty());
        expect(SamplerLoops::headerFrom({}).size() == 0, "no smpl, no header");
    }

    //==========================================================================
    void testHeaderKeptAndLoopsWritten()
    {
        beginTest("Root note and key range are kept; loops are written back");

        juce::StringPairArray file;
        file.set("MidiUnityNote", "62");
        file.set("MidiPitchFraction", "214748364");
        file.set("LowNote", "60"); file.set("HighNote", "64");
        file.set("SamplePeriod", "22676");
        file.set("bwav description", "not a sampler key");
        const auto header = SamplerLoops::headerFrom(file);
        expectEquals(header["MidiUnityNote"], juce::String("62"));
        expectEquals(header["HighNote"], juce::String("64"));
        expect(! header.containsKey("bwav description"));

        juce::StringPairArray out;
        out.set("bwav description", "kept");
        auto loops = loopsOf({ { 100, 2100, 0 }, { 50, 40, 0 } });
        SamplerLoops::addToMetadata(out, header, loops, 48000.0, 5000);

        expectEquals(out["bwav description"], juce::String("kept"));
        expectEquals(out["MidiUnityNote"], juce::String("62"), "root note unchanged");
        expectEquals(out["MidiPitchFraction"], juce::String("214748364"));
        expectEquals(out["SamplePeriod"], juce::String(juce::roundToInt(1.0e9 / 48000.0)),
                     "sample period follows the written rate");
        expectEquals(out["NumSampleLoops"], juce::String("1"), "empty loop skipped");
        expectEquals(out["Loop0Start"], juce::String("100"));
        expectEquals(out["Loop0End"], juce::String("2099"), "written as inclusive end");
    }

    //==========================================================================
    void testWavFileRoundTrip()
    {
        beginTest("A real WAV keeps its loop and root note through JUCE's writer and reader");

        auto audio = periodicTone(20000);
        juce::StringPairArray md;
        juce::StringPairArray header;
        header.set("MidiUnityNote", "45");
        SamplerLoops::addToMetadata(md, header, loopsOf({ { 4000, 16000, 0 } }), kRate, audio.getNumSamples());

        juce::TemporaryFile temp(".wav");
        {
            std::unordered_map<juce::String, juce::String> map;
            for (auto& k : md.getAllKeys()) map[k] = md[k];
            std::unique_ptr<juce::OutputStream> os(temp.getFile().createOutputStream());
            juce::WavAudioFormat wav;
            auto writer = wav.createWriterFor(os, juce::AudioFormatWriterOptions()
                                                      .withSampleRate(kRate).withNumChannels(1)
                                                      .withBitsPerSample(24).withMetadataValues(map));
            expect(writer != nullptr);
            if (writer == nullptr) return;
            writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples());
        }

        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatReader> reader(
            wav.createReaderFor(temp.getFile().createInputStream().release(), true));
        expect(reader != nullptr);
        if (reader == nullptr) return;

        const juce::StringPairArray readBack = reader->metadataValues;
        auto loops = SamplerLoops::loopsFrom(readBack, static_cast<juce::int64>(reader->lengthInSamples));
        expectEquals(loops.size(), 1);
        if (loops.size() == 1)
        {
            expectEquals(static_cast<int>(loops[0].start), 4000);
            expectEquals(static_cast<int>(loops[0].end), 16000);
        }
        expectEquals(SamplerLoops::headerFrom(readBack)["MidiUnityNote"], juce::String("45"));
    }

    //==========================================================================
    void testRegionsMarkedOrAdded()
    {
        beginTest("Loops mark matching regions, or are added as regions");

        RegionManager regions;
        regions.addRegion(Region("Sustain", 1000, 5000));   // same range as a loop (from the cue chunk)
        regions.addRegion(Region("Other", 0, 500));

        const int added = SamplerLoops::applyToRegions(regions, loopsOf({ { 1000, 5000, 0 }, { 6000, 9000, 2 } }));
        expectEquals(added, 1, "only the uncovered loop is added");
        expectEquals(regions.getNumRegions(), 3);
        expect(regions.getRegion(0)->isSamplerLoop() && regions.getRegion(0)->getName() == "Sustain",
               "matching region keeps its name and becomes the loop");
        expect(! regions.getRegion(1)->isSamplerLoop());
        expectEquals(regions.getRegion(2)->getSamplerLoopType(), 2);

        // Applying again (e.g. sidecar already has them) adds nothing.
        expectEquals(SamplerLoops::applyToRegions(regions, loopsOf({ { 1000, 5000, 0 }, { 6000, 9000, 2 } })), 0);

        auto loops = SamplerLoops::loopsFromRegions(regions);
        expectEquals(loops.size(), 2);
    }

    //==========================================================================
    void testRegionJsonKeepsLoopFlag()
    {
        beginTest("Region JSON keeps the loop flag; old sidecars load as ordinary regions");

        Region loop("Loop 1", 10, 20);
        loop.setSamplerLoopType(1);
        expectEquals(Region::fromJSON(loop.toJSON()).getSamplerLoopType(), 1);

        Region plain("Plain", 10, 20);
        expect(! plain.toJSON().getDynamicObject()->hasProperty("samplerLoopType"),
               "ordinary regions are written exactly as before");
        expect(! Region::fromJSON(plain.toJSON()).isSamplerLoop());

        loop.setSamplerLoopType(7);
        expect(! loop.isSamplerLoop(), "invalid type clears the flag");
    }

    //==========================================================================
    void testStretchMapping()
    {
        beginTest("Positions map through a stretched range");

        using TimelineShift::mapThroughStretch;
        // [1000, 3000) stretched to 4000 samples.
        expectEquals(static_cast<int>(mapThroughStretch(500, 1000, 2000, 4000)), 500, "before: unchanged");
        expectEquals(static_cast<int>(mapThroughStretch(1000, 1000, 2000, 4000)), 1000);
        expectEquals(static_cast<int>(mapThroughStretch(2000, 1000, 2000, 4000)), 3000, "inside: scaled");
        expectEquals(static_cast<int>(mapThroughStretch(3000, 1000, 2000, 4000)), 5000, "range end");
        expectEquals(static_cast<int>(mapThroughStretch(3500, 1000, 2000, 4000)), 5500, "after: shifted");
        // Squeezed to half.
        expectEquals(static_cast<int>(mapThroughStretch(2000, 1000, 2000, 1000)), 1500);
        expectEquals(static_cast<int>(mapThroughStretch(9000, 1000, 2000, 1000)), 8000);
    }

    //==========================================================================
    void testStretchMovesRegionsAndMarkers()
    {
        beginTest("Stretch scales regions and markers instead of dropping or stranding them");

        RegionManager regions;
        regions.addRegion(Region("Inside", 1500, 2500));
        regions.addRegion(Region("Overlaps", 500, 1500));
        regions.addRegion(Region("After", 4000, 5000));
        MarkerManager markers;
        markers.addMarker(Marker("m", 2000));

        // Whole file up an octave: [0, 10000) -> 5000 samples.
        TimelineShift::stretchRange(&regions, &markers, 0, 10000, 5000);
        expectEquals(static_cast<int>(regions.getRegion(0)->getStartSample()), 750);
        expectEquals(static_cast<int>(regions.getRegion(0)->getEndSample()), 1250);
        expectEquals(static_cast<int>(regions.getRegion(2)->getStartSample()), 2000);
        expectEquals(static_cast<int>(markers.getMarker(0)->getPosition()), 1000);

        // Selection [1000, 2000) slowed to 3000 samples: overlapping region is
        // scaled where it overlaps and shifted after.
        RegionManager r2;
        r2.addRegion(Region("Overlaps", 500, 1500));
        r2.addRegion(Region("After", 4000, 5000));
        TimelineShift::stretchRange(&r2, nullptr, 1000, 1000, 3000);
        expectEquals(r2.getNumRegions(), 2, "nothing removed");
        expectEquals(static_cast<int>(r2.getRegion(0)->getStartSample()), 500);
        expectEquals(static_cast<int>(r2.getRegion(0)->getEndSample()), 2500);
        expectEquals(static_cast<int>(r2.getRegion(1)->getStartSample()), 6000);
        expectEquals(static_cast<int>(r2.getRegion(1)->getEndSample()), 7000);
    }

    //==========================================================================
    void testRefineFindsSeamlessEnd()
    {
        beginTest("Loop end refinement finds the seamless end nearby");

        auto audio = periodicTone(20000);
        // True seamless loop [2000, 10000) (20 periods); start from an end 2 off.
        expectEquals(static_cast<int>(SamplerLoops::refineLoopEnd(audio, 2000, 10002)), 10000);
        expectEquals(static_cast<int>(SamplerLoops::refineLoopEnd(audio, 2000, 9998)), 10000);
        expectEquals(static_cast<int>(SamplerLoops::refineLoopEnd(audio, 2000, 10000)), 10000,
                     "an already seamless end stays put");
        // Bad input is left alone.
        expectEquals(static_cast<int>(SamplerLoops::refineLoopEnd(audio, 2000, 1000)), 1000);
    }

    //==========================================================================
    void testSnapToLoopLength()
    {
        beginTest("Repitch amount snaps so a loop becomes whole samples, within a limit");

        const double snapped = RepitchEngine::snapToLoopLength(7.0, 20000);
        const double newLength = 20000.0 / RepitchEngine::speedRatio(snapped);
        expectWithinAbsoluteError(newLength, std::round(newLength), 1.0e-6);
        expect(std::abs(snapped - 7.0) * 100.0 < 0.1);

        // A 50-sample loop would need a large nudge: left alone.
        expectEquals(RepitchEngine::snapToLoopLength(0.3, 50), 0.3);
        expectEquals(RepitchEngine::snapToLoopLength(0.0, 20000), 0.0, "no repitch, no nudge");
        expectEquals(RepitchEngine::snapToLoopLength(5.0, 0), 5.0, "no loop, no nudge");
    }

    //==========================================================================
    void testRepitchedLoopStaysSeamless()
    {
        beginTest("After a repitch the loop lands on the same audio and still wraps cleanly");

        auto audio = periodicTone(44100);
        const juce::int64 loopStart = 8000, loopEnd = 28000;   // 50 periods: seamless
        expect(wrapRoughness(audio, loopStart, loopEnd) < 1.05f, "original loop is seamless");

        for (double requested : { 2.0, -3.0, 0.37, 7.0, -12.0, 11.11 })
        {
            // What the controller does: nudge so the loop becomes whole samples.
            const double semis = RepitchEngine::snapToLoopLength(requested, loopEnd - loopStart);
            const double nudgeCents = (semis - requested) * 100.0;
            expect(std::abs(nudgeCents) < 0.1, "nudge " + juce::String(nudgeCents, 4) + " cents");

            auto out = RepitchEngine::apply(audio, semis);

            RegionManager regions;
            Region loop("Loop 1", loopStart, loopEnd);
            loop.setSamplerLoopType(0);
            regions.addRegion(loop);

            // What TimePitchUndoAction does for a whole-file repitch.
            TimelineShift::stretchRange(&regions, nullptr, 0, audio.getNumSamples(), out.getNumSamples());
            SamplerLoops::refineLoopsInRange(regions, out, 0, out.getNumSamples());

            const auto* r = regions.getRegion(0);
            const double expectedLength = (loopEnd - loopStart) / RepitchEngine::speedRatio(semis);
            const auto length = r->getEndSample() - r->getStartSample();
            const float rough = wrapRoughness(out, r->getStartSample(), r->getEndSample());
            logMessage(juce::String(semis) + " st: loop " + juce::String(length) + " samples (exact "
                       + juce::String(expectedLength, 2) + "), wrap roughness " + juce::String(rough, 3));

            expect(std::abs(static_cast<double>(length) - expectedLength) < 1.0e-6,
                   "Loop is exactly the repitched loop: " + juce::String(length) + " vs "
                   + juce::String(expectedLength, 4));
            expect(rough < 1.02f, juce::String(requested) + " st: loop wraps cleanly ("
                                  + juce::String(rough, 3) + ")");
        }
    }
};

static SamplerLoopsTests samplerLoopsTests;

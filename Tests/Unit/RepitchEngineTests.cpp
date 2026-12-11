/*
  ==============================================================================

    RepitchEngineTests.cpp
    WaveEdit - Professional Audio Editor
    Copyright (C) 2025 ZQ SFX

    Unit tests for RepitchEngine (varispeed: pitch and length change together).

  ==============================================================================
*/

#include <juce_core/juce_core.h>
#include "DSP/RepitchEngine.h"
#include "TestAudioFiles.h"
#include <cmath>

class RepitchEngineTests : public juce::UnitTest
{
public:
    RepitchEngineTests() : juce::UnitTest("RepitchEngine", "DSP") {}

    void runTest() override
    {
        testRatioAndLength();
        testOctaveUpAndDown();
        testSemitonesAndCents();
        testLevelPreserved();
        testNoAliasingWhenPitchingUp();
        testRoundTrip();
        testIdentityAndEdgeCases();
        testStereoAndCancel();
        testSpeed();
    }

private:
    static constexpr double kRate = 44100.0;

    static juce::AudioBuffer<float> sine(double freq, double seconds, float amp = 0.5f, int channels = 1)
    {
        const int n = static_cast<int>(seconds * kRate);
        juce::AudioBuffer<float> b(channels, n);
        for (int ch = 0; ch < channels; ++ch)
            for (int i = 0; i < n; ++i)
                b.setSample(ch, i, amp * static_cast<float>(
                    std::sin(2.0 * juce::MathConstants<double>::pi * freq * i / kRate + 0.3 * ch)));
        return b;
    }

    // Frequency from the first and last rising zero crossings (interpolated)
    // inside [from, to), so edges are ignored.
    static double measureFrequency(const juce::AudioBuffer<float>& b, int ch, int from, int to)
    {
        const float* x = b.getReadPointer(ch);
        double first = -1.0, last = -1.0;
        int crossings = 0;
        for (int i = std::max(1, from); i < to; ++i)
        {
            if (x[i - 1] < 0.0f && x[i] >= 0.0f)
            {
                const double at = (i - 1) + x[i - 1] / (x[i - 1] - x[i]);
                if (first < 0.0) first = at;
                else ++crossings;
                last = at;
            }
        }
        return (crossings > 0 && last > first) ? crossings * kRate / (last - first) : 0.0;
    }

    static float rms(const juce::AudioBuffer<float>& b, int ch, int from, int to)
    {
        double sum = 0.0;
        for (int i = from; i < to; ++i)
            sum += static_cast<double>(b.getSample(ch, i)) * b.getSample(ch, i);
        return static_cast<float>(std::sqrt(sum / std::max(1, to - from)));
    }

    //==========================================================================
    void testRatioAndLength()
    {
        beginTest("Speed ratio and output length");

        expectWithinAbsoluteError(RepitchEngine::speedRatio(12.0), 2.0, 1.0e-12);
        expectWithinAbsoluteError(RepitchEngine::speedRatio(-12.0), 0.5, 1.0e-12);
        expectWithinAbsoluteError(RepitchEngine::speedRatio(0.01), std::pow(2.0, 1.0 / 1200.0), 1.0e-12,
                                  "0.01 semitone is one cent");
        expectEquals(static_cast<int>(RepitchEngine::outputLength(44100, 12.0)), 22050);
        expectEquals(static_cast<int>(RepitchEngine::outputLength(44100, -12.0)), 88200);
        expectEquals(static_cast<int>(RepitchEngine::outputLength(44100, 0.0)), 44100);
        expectEquals(static_cast<int>(RepitchEngine::outputLength(0, 5.0)), 0);
    }

    //==========================================================================
    void testOctaveUpAndDown()
    {
        beginTest("Octave up halves the length and doubles the frequency (and back)");

        auto in = sine(440.0, 1.0);
        auto up = RepitchEngine::apply(in, 12.0);
        expectEquals(up.getNumSamples(), 22050);
        const double fUp = measureFrequency(up, 0, 500, up.getNumSamples() - 500);
        expectWithinAbsoluteError(fUp, 880.0, 0.05, "Up an octave: " + juce::String(fUp, 4) + " Hz");

        auto down = RepitchEngine::apply(in, -12.0);
        expectEquals(down.getNumSamples(), 88200);
        const double fDown = measureFrequency(down, 0, 500, down.getNumSamples() - 500);
        expectWithinAbsoluteError(fDown, 220.0, 0.05, "Down an octave: " + juce::String(fDown, 4) + " Hz");
    }

    //==========================================================================
    void testSemitonesAndCents()
    {
        beginTest("Fractional repitch (semitones + cents) is pitch-accurate");

        auto in = sine(440.0, 2.0);
        for (double semis : { 1.0, -5.0, 7.0, 0.07, -0.33, 3.5, -19.25 })
        {
            auto out = RepitchEngine::apply(in, semis);
            const double expected = 440.0 * std::pow(2.0, semis / 12.0);
            const double measured = measureFrequency(out, 0, 1000, out.getNumSamples() - 1000);
            const double centsOff = 1200.0 * std::log2(measured / expected);
            expect(std::abs(centsOff) < 0.1,
                   juce::String(semis) + " st: " + juce::String(measured, 4) + " Hz, expected "
                   + juce::String(expected, 4) + " (" + juce::String(centsOff, 3) + " cents off)");
            expectEquals(out.getNumSamples(),
                         static_cast<int>(RepitchEngine::outputLength(in.getNumSamples(), semis)));
        }
    }

    //==========================================================================
    void testLevelPreserved()
    {
        beginTest("Level is preserved for in-band content");

        auto in = sine(1000.0, 1.0, 0.5f);
        const float inRms = rms(in, 0, 1000, in.getNumSamples() - 1000);
        for (double semis : { -12.0, -3.0, 2.0, 12.0, 24.0 })
        {
            auto out = RepitchEngine::apply(in, semis);
            const float outRms = rms(out, 0, 500, out.getNumSamples() - 500);
            const float db = juce::Decibels::gainToDecibels(outRms / inRms);
            expect(std::abs(db) < 0.05f, juce::String(semis) + " st: level change "
                                         + juce::String(db, 3) + " dB");
        }
    }

    //==========================================================================
    void testNoAliasingWhenPitchingUp()
    {
        beginTest("Content pushed above Nyquist is filtered, not aliased");

        // 15 kHz up an octave would be 30 kHz: above 22.05 kHz, so it must vanish
        // (a naive resampler folds it back to 14.1 kHz).
        auto in = sine(15000.0, 1.0, 0.5f);
        auto out = RepitchEngine::apply(in, 12.0);
        const float level = juce::Decibels::gainToDecibels(
            rms(out, 0, 500, out.getNumSamples() - 500) / 0.3536f, -200.0f);
        expect(level < -80.0f, "Aliased residue: " + juce::String(level, 1) + " dB");

        // 10 kHz up an octave = 20 kHz: still in band, so it must survive.
        auto keep = RepitchEngine::apply(sine(10000.0, 1.0, 0.5f), 12.0);
        const float kept = juce::Decibels::gainToDecibels(
            rms(keep, 0, 500, keep.getNumSamples() - 500) / 0.3536f);
        expect(std::abs(kept) < 0.5f, "20 kHz result level: " + juce::String(kept, 2) + " dB");
    }

    //==========================================================================
    void testRoundTrip()
    {
        beginTest("Down then up again returns the original");

        // Broadband-ish test signal kept below the round trip's band limit.
        const int n = 44100;
        juce::AudioBuffer<float> in(1, n);
        for (int i = 0; i < n; ++i)
        {
            const double t = i / kRate;
            in.setSample(0, i, static_cast<float>(0.3 * std::sin(2 * juce::MathConstants<double>::pi * 220 * t)
                                                + 0.2 * std::sin(2 * juce::MathConstants<double>::pi * 3150 * t)
                                                + 0.1 * std::sin(2 * juce::MathConstants<double>::pi * 9000 * t)));
        }

        auto down = RepitchEngine::apply(in, -7.0);
        auto back = RepitchEngine::apply(down, 7.0);
        const int len = std::min(back.getNumSamples(), n);
        double err = 0.0, ref = 0.0;
        for (int i = 2000; i < len - 2000; ++i)
        {
            const double d = back.getSample(0, i) - in.getSample(0, i);
            err += d * d;
            ref += static_cast<double>(in.getSample(0, i)) * in.getSample(0, i);
        }
        const double db = 10.0 * std::log10(err / ref);
        expect(db < -60.0, "Round-trip error " + juce::String(db, 1) + " dB");
    }

    //==========================================================================
    void testIdentityAndEdgeCases()
    {
        beginTest("Zero, empty and out-of-range input");

        auto in = sine(440.0, 0.1);
        auto same = RepitchEngine::apply(in, 0.0);
        expectEquals(same.getNumSamples(), in.getNumSamples());
        expectEquals(same.getSample(0, 1234), in.getSample(0, 1234));

        juce::AudioBuffer<float> empty;
        expectEquals(RepitchEngine::apply(empty, 5.0).getNumSamples(), 0);

        auto clamped = RepitchEngine::apply(in, 500.0);
        expectEquals(clamped.getNumSamples(),
                     static_cast<int>(RepitchEngine::outputLength(in.getNumSamples(), 48.0)),
                     "Clamped to 4 octaves");

        juce::AudioBuffer<float> one(1, 1);
        one.setSample(0, 0, 0.5f);
        auto oneOut = RepitchEngine::apply(one, -12.0);
        expectEquals(oneOut.getNumSamples(), 2);
        expectWithinAbsoluteError(oneOut.getSample(0, 0), 0.5f, 1.0e-4f, "Edges hold, not dip");

        // A constant signal stays constant all the way to both edges.
        juce::AudioBuffer<float> dc(1, 1000);
        for (int i = 0; i < 1000; ++i) dc.setSample(0, i, 0.25f);
        auto dcOut = RepitchEngine::apply(dc, 5.0);
        float maxDev = 0.0f;
        for (int i = 0; i < dcOut.getNumSamples(); ++i)
            maxDev = std::max(maxDev, std::abs(dcOut.getSample(0, i) - 0.25f));
        expect(maxDev < 1.0e-5f, "DC preserved to the edges, max deviation " + juce::String(maxDev));
    }

    //==========================================================================
    void testStereoAndCancel()
    {
        beginTest("Stereo keeps channels apart; progress and cancel work");

        auto in = sine(440.0, 1.0, 0.5f, 2);
        in.applyGain(1, 0, in.getNumSamples(), 0.0f);   // silence the right channel
        auto out = RepitchEngine::apply(in, 4.0);
        expectEquals(out.getNumChannels(), 2);
        expect(rms(out, 1, 0, out.getNumSamples()) < 1.0e-7f, "Right channel stays silent");

        float lastProgress = 0.0f;
        auto withProgress = RepitchEngine::apply(in, -3.0, [&](float p) { lastProgress = p; return true; });
        expect(withProgress.getNumSamples() > 0);
        expectEquals(lastProgress, 1.0f, "Progress reaches 1");

        auto cancelled = RepitchEngine::apply(in, -3.0, [](float p) { return p < 0.3f; });
        expectEquals(cancelled.getNumSamples(), 0, "Cancel returns an empty buffer");
    }

    //==========================================================================
    void testSpeed()
    {
        beginTest("60 s of stereo is processed quickly");

        auto in = sine(440.0, 60.0, 0.5f, 2);
        for (double semis : { -12.0, 12.0 })
        {
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            auto out = RepitchEngine::apply(in, semis);
            const auto ms = juce::Time::getMillisecondCounterHiRes() - t0;
            logMessage(juce::String(semis) + " st, 60 s stereo: " + juce::String(ms, 0) + " ms");
            expect(out.getNumSamples() > 0);
            expect(ms < 20000.0, "Took " + juce::String(ms, 0) + " ms");
        }
    }
};

static RepitchEngineTests repitchEngineTests;

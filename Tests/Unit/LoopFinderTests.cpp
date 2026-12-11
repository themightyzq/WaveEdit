/*
  ==============================================================================

    LoopFinderTests.cpp
    WaveEdit - Professional Audio Editor
    Copyright (C) 2025 ZQ SFX

    Unit tests for LoopFinder: automatic loop-point search and
    crossfade-only-when-needed rendering.

  ==============================================================================
*/

#include <juce_core/juce_core.h>
#include "DSP/LoopFinder.h"
#include "TestAudioFiles.h"
#include "AudioAssertions.h"
#include <cmath>

class LoopFinderTests : public juce::UnitTest
{
public:
    LoopFinderTests() : juce::UnitTest("LoopFinder", "DSP") {}

    void runTest() override
    {
        testFindsPeriodOfTonalSignal();
        testFindsRepeatOfNonTonalPattern();
        testFollowsSlowLoudnessChanges();
        testSeamlessLoopSkipsCrossfade();
        testNoiseGetsCrossfadeWithoutShortening();
        testCrossfadeModes();
        testCrossfadeFallsBackToEndAtFileEnd();
        testInFileLoopCrossfade();
        testMinimumLengthRespected();
        testStereo();
        testSilence();
        testDegenerateInputs();
        testLongSelectionPerformance();
    }

private:
    static constexpr double kRate = 44100.0;

    // 221.3 Hz + its 2nd harmonic: period 199.277 samples, which never adds
    // up to a whole number of samples within the buffer, so a clean seam
    // needs a sample-accurate search.
    static constexpr double kFundamental = 221.3;
    static juce::AudioBuffer<float> makeTone(double seconds, int channels = 1)
    {
        const int n = static_cast<int>(seconds * kRate);
        juce::AudioBuffer<float> b(channels, n);
        for (int ch = 0; ch < channels; ++ch)
            for (int i = 0; i < n; ++i)
            {
                const double t = i / kRate;
                b.setSample(ch, i, static_cast<float>(
                    0.4 * std::sin(2.0 * juce::MathConstants<double>::pi * kFundamental * t + ch)
                  + 0.3 * std::sin(2.0 * juce::MathConstants<double>::pi * 2.0 * kFundamental * t)));
            }
        return b;
    }

    static juce::AudioBuffer<float> makeNoise(double seconds, int seed, int channels = 1)
    {
        juce::Random rng(seed);
        const int n = static_cast<int>(seconds * kRate);
        juce::AudioBuffer<float> b(channels, n);
        for (int ch = 0; ch < channels; ++ch)
            for (int i = 0; i < n; ++i)
                b.setSample(ch, i, rng.nextFloat() * 1.0f - 0.5f);
        return b;
    }

    // Jump at the wrap point divided by the largest sample-to-sample step
    // inside the loop. About 1 or less means the seam is no rougher than
    // the audio itself.
    static float seamRoughness(const juce::AudioBuffer<float>& loop)
    {
        float worst = 0.0f;
        for (int ch = 0; ch < loop.getNumChannels(); ++ch)
        {
            const float* x = loop.getReadPointer(ch);
            const int n = loop.getNumSamples();
            float maxStep = 1.0e-9f;
            for (int i = 1; i < n; ++i)
                maxStep = std::max(maxStep, std::abs(x[i] - x[i - 1]));
            worst = std::max(worst, std::abs(x[0] - x[n - 1]) / maxStep);
        }
        return worst;
    }

    //==========================================================================
    void testFindsPeriodOfTonalSignal()
    {
        beginTest("Finds loop points a whole number of periods apart");

        auto buffer = makeTone(2.0);
        LoopRecipe recipe;
        recipe.autoFindEnabled = true;

        // Deliberately awkward selection boundaries.
        auto candidates = LoopFinder::findCandidates(buffer, kRate, 1234, 80000, recipe);
        expect(!candidates.empty(), "Should find candidates");
        if (candidates.empty()) return;

        const auto& best = candidates.front();
        const double period = kRate / kFundamental;
        const double periods = (best.endSample - best.startSample) / period;
        const double offBy = std::abs(periods - std::round(periods)) * period;

        logMessage("best: start " + juce::String(best.startSample) + " end " + juce::String(best.endSample)
                   + " periods " + juce::String(periods, 3) + " seam " + juce::String(best.seamErrorDb, 1)
                   + " dB, match " + juce::String(best.matchScore, 4));

        expect(offBy <= 0.6, "Loop length should be within a sample of whole periods (off by "
                             + juce::String(offBy, 2) + " samples)");
        expect(best.seamErrorDb < -30.0f, "Seam should be clean: " + juce::String(best.seamErrorDb));
        expect(best.startSample >= 1234 && best.endSample <= 80000, "Loop stays inside selection");

        for (size_t i = 1; i < candidates.size(); ++i)
            expect(candidates[i - 1].seamErrorDb - 1.0f <= candidates[i].seamErrorDb,
                   "Candidates should be ranked best first");
    }

    //==========================================================================
    void testFindsRepeatOfNonTonalPattern()
    {
        beginTest("Finds the repeat length of a non-tonal pattern");

        // A 0.37 s noise 'riff' repeated, with a little independent noise on top.
        const int patternLen = static_cast<int>(0.37 * kRate);   // 16317 samples
        auto pattern = makeNoise(0.37, 7);
        juce::Random rng(99);

        const int n = patternLen * 6;
        juce::AudioBuffer<float> buffer(1, n);
        for (int i = 0; i < n; ++i)
            buffer.setSample(0, i, pattern.getSample(0, i % patternLen) + 0.01f * (rng.nextFloat() - 0.5f));

        LoopRecipe recipe;
        recipe.autoFindMinLengthPercent = 30.0f;
        auto candidates = LoopFinder::findCandidates(buffer, kRate, 5000, n - 5000, recipe);
        expect(!candidates.empty(), "Should find candidates");
        if (candidates.empty()) return;

        const auto& best = candidates.front();
        const int64_t len = best.endSample - best.startSample;
        expectEquals(static_cast<int>(len % patternLen), 0,
                     "Loop length should be an exact multiple of the pattern ("
                     + juce::String(len) + " samples)");
        expect(best.seamErrorDb < -25.0f, "Seam should be clean: " + juce::String(best.seamErrorDb));
    }

    //==========================================================================
    void testFollowsSlowLoudnessChanges()
    {
        beginTest("Loop length follows a slow tremolo, not just the waveform");

        // Tone with a 0.75 Hz tremolo (1.333 s cycle). A loop that only matched
        // the waveform locally could cut the tremolo mid-cycle.
        const double tremoloHz = 0.75;
        const int n = static_cast<int>(4.0 * kRate);
        juce::AudioBuffer<float> buffer(1, n);
        for (int i = 0; i < n; ++i)
        {
            const double t = i / kRate;
            const double env = 0.6 + 0.4 * std::sin(2.0 * juce::MathConstants<double>::pi * tremoloHz * t);
            buffer.setSample(0, i, static_cast<float>(
                env * std::sin(2.0 * juce::MathConstants<double>::pi * kFundamental * t)));
        }

        LoopRecipe recipe;
        auto candidates = LoopFinder::findCandidates(buffer, kRate, 0, n, recipe);
        expect(!candidates.empty());
        if (candidates.empty()) return;

        const auto& best = candidates.front();
        const double cycles = (best.endSample - best.startSample) / kRate * tremoloHz;
        logMessage("tremolo cycles in best loop: " + juce::String(cycles, 3)
                   + ", seam " + juce::String(best.seamErrorDb, 1) + " dB");
        expect(std::abs(cycles - std::round(cycles)) < 0.03,
               "Loop should hold whole tremolo cycles (" + juce::String(cycles, 3) + ")");
        expect(best.seamErrorDb < -30.0f, "Seam should be clean: " + juce::String(best.seamErrorDb));
    }

    //==========================================================================
    void testSeamlessLoopSkipsCrossfade()
    {
        beginTest("Seamless loop is rendered without a crossfade");

        auto buffer = makeTone(2.0);
        LoopRecipe recipe;
        recipe.autoCrossfade = LoopRecipe::AutoCrossfade::WhenNeeded;
        recipe.zeroCrossingEnabled = true;

        auto candidates = LoopFinder::findCandidates(buffer, kRate, 0, buffer.getNumSamples(), recipe);
        expect(!candidates.empty());
        if (candidates.empty()) return;

        auto result = LoopFinder::renderLoop(buffer, kRate, candidates.front(), recipe);
        expect(result.success);
        expect(result.autoFound);
        expectEquals(static_cast<int>(result.crossfadeLengthSamples), 0, "No crossfade needed");
        expectEquals(result.loopBuffer.getNumSamples(),
                     static_cast<int>(result.loopEndSample - result.loopStartSample),
                     "Loop buffer is exactly end - start");
        expect(seamRoughness(result.loopBuffer) < 1.1f,
               "Wrap point is smooth: " + juce::String(seamRoughness(result.loopBuffer)));

        // Zero-crossing snap moves both points by the same amount.
        expectEquals(result.loopEndSample - result.loopStartSample,
                     candidates.front().endSample - candidates.front().startSample,
                     "Zero-crossing snap keeps the loop length");
    }

    //==========================================================================
    void testNoiseGetsCrossfadeWithoutShortening()
    {
        beginTest("Noise needs a crossfade; the loop keeps its length");

        auto buffer = makeNoise(2.0, 3);
        LoopRecipe recipe;
        recipe.crossfadeLengthMs = 50.0f;
        recipe.crossfadeCurve = LoopRecipe::CrossfadeCurve::EqualPower;  // uncorrelated material

        // Selection stops 0.5 s before the file end, so there is audio after any loop end.
        auto candidates = LoopFinder::findCandidates(buffer, kRate, 0,
                                                     buffer.getNumSamples() - 22050, recipe);
        expect(!candidates.empty());
        if (candidates.empty()) return;

        expect(candidates.front().seamErrorDb > recipe.seamlessThresholdDb,
               "White noise never repeats, so the seam should not count as seamless");

        auto result = LoopFinder::renderLoop(buffer, kRate, candidates.front(), recipe);
        expect(result.success);
        expectEquals(static_cast<int>(result.crossfadeLengthSamples),
                     static_cast<int>(std::llround(0.05 * kRate)), "50 ms crossfade applied");
        expect(!result.crossfadeAtEnd, "Audio after the loop end is available");
        expectEquals(result.loopBuffer.getNumSamples(),
                     static_cast<int>(result.loopEndSample - result.loopStartSample),
                     "Crossfade does not shorten the loop");
        expect(seamRoughness(result.loopBuffer) < 1.0f,
               "Wrap point is no rougher than the noise: " + juce::String(seamRoughness(result.loopBuffer)));

        // Start of the loop buffer continues the audio after the loop end.
        expectWithinAbsoluteError(result.loopBuffer.getSample(0, 0),
                                  buffer.getSample(0, static_cast<int>(result.loopEndSample)), 1.0e-6f);
    }

    //==========================================================================
    void testCrossfadeModes()
    {
        beginTest("Always / Never crossfade modes");

        auto buffer = makeTone(2.0);
        LoopRecipe recipe;
        recipe.zeroCrossingEnabled = false;
        auto candidates = LoopFinder::findCandidates(buffer, kRate, 0, buffer.getNumSamples(), recipe);
        if (candidates.empty()) { expect(false, "no candidates"); return; }

        recipe.autoCrossfade = LoopRecipe::AutoCrossfade::Always;
        auto always = LoopFinder::renderLoop(buffer, kRate, candidates.front(), recipe);
        expect(always.crossfadeLengthSamples > 0, "Always crossfades");

        // Matched audio is in phase, so a linear blend must not change the level.
        recipe.crossfadeCurve = LoopRecipe::CrossfadeCurve::Linear;
        auto linear = LoopFinder::renderLoop(buffer, kRate, candidates.front(), recipe);
        // The blend should then be (almost) identical to the untouched audio.
        float maxDiff = 0.0f;
        for (int i = 0; i < static_cast<int>(linear.crossfadeLengthSamples); ++i)
            maxDiff = std::max(maxDiff, std::abs(linear.loopBuffer.getSample(0, i)
                                  - buffer.getSample(0, static_cast<int>(linear.loopStartSample) + i)));
        expect(maxDiff < 0.02f, "In-phase blend matches the original audio (max diff "
                                + juce::String(maxDiff, 4) + ")");

        auto noise = makeNoise(2.0, 5);
        auto noiseCandidates = LoopFinder::findCandidates(noise, kRate, 0, noise.getNumSamples(), recipe);
        if (noiseCandidates.empty()) { expect(false, "no noise candidates"); return; }
        recipe.autoCrossfade = LoopRecipe::AutoCrossfade::Never;
        auto never = LoopFinder::renderLoop(noise, kRate, noiseCandidates.front(), recipe);
        expectEquals(static_cast<int>(never.crossfadeLengthSamples), 0, "Never crossfades");
    }

    //==========================================================================
    void testCrossfadeFallsBackToEndAtFileEnd()
    {
        beginTest("Crossfade moves to the loop end when nothing follows it");

        auto buffer = makeNoise(1.0, 11);
        LoopRecipe recipe;
        recipe.autoCrossfade = LoopRecipe::AutoCrossfade::Always;
        recipe.zeroCrossingEnabled = false;
        recipe.crossfadeLengthMs = 20.0f;

        LoopCandidate c;
        c.startSample = 10000;
        c.endSample = buffer.getNumSamples();
        auto result = LoopFinder::renderLoop(buffer, kRate, c, recipe);
        expect(result.success);
        expect(result.crossfadeAtEnd, "Crossfade placed at the end");
        const int n = result.loopBuffer.getNumSamples();
        expectWithinAbsoluteError(result.loopBuffer.getSample(0, n - 1),
                                  buffer.getSample(0, 9999), 1.0e-6f,
                                  "Loop end flows into the audio just before the start");
        expect(seamRoughness(result.loopBuffer) < 1.0f);
    }

    //==========================================================================
    void testInFileLoopCrossfade()
    {
        beginTest("In-file loop crossfade: written before the loop end, wraps seamlessly");

        auto buffer = makeNoise(2.0, 17);
        const int64_t start = 30000, end = 70000;

        auto fade = LoopFinder::crossfadeLoopEnd(buffer, start, end, 2205, LoopRecipe::CrossfadeCurve::EqualPower);
        expectEquals(fade.getNumSamples(), 2205);

        auto edited = buffer;
        for (int i = 0; i < fade.getNumSamples(); ++i)
            edited.setSample(0, static_cast<int>(end - 2205 + i), fade.getSample(0, i));

        // Untouched before the crossfade; the last loop sample now leads into the start.
        expectEquals(edited.getSample(0, 50000), buffer.getSample(0, 50000));
        expectWithinAbsoluteError(edited.getSample(0, static_cast<int>(end - 1)),
                                  buffer.getSample(0, static_cast<int>(start - 1)), 1.0e-6f);
        expect(seamRoughness(slice(edited, start, end)) < 1.0f,
               "Wrap is no rougher than the audio: " + juce::String(seamRoughness(slice(edited, start, end))));

        // Shortened to the audio available before the start; empty when none.
        expectEquals(LoopFinder::crossfadeLoopEnd(buffer, 1000, 70000, 2205,
                                                  LoopRecipe::CrossfadeCurve::Linear).getNumSamples(), 1000);
        expectEquals(LoopFinder::crossfadeLoopEnd(buffer, 0, 70000, 2205,
                                                  LoopRecipe::CrossfadeCurve::Linear).getNumSamples(), 0);
    }

    static juce::AudioBuffer<float> slice(const juce::AudioBuffer<float>& b, int64_t start, int64_t end)
    {
        juce::AudioBuffer<float> out(b.getNumChannels(), static_cast<int>(end - start));
        for (int ch = 0; ch < b.getNumChannels(); ++ch)
            out.copyFrom(ch, 0, b, ch, static_cast<int>(start), static_cast<int>(end - start));
        return out;
    }

    //==========================================================================
    void testMinimumLengthRespected()
    {
        beginTest("Minimum loop length is respected");

        auto buffer = makeTone(2.0);
        LoopRecipe recipe;
        recipe.autoFindMinLengthPercent = 80.0f;
        const int64_t selLen = buffer.getNumSamples();
        auto candidates = LoopFinder::findCandidates(buffer, kRate, 0, selLen, recipe);
        expect(!candidates.empty());
        for (const auto& c : candidates)
            expect(c.endSample - c.startSample >= static_cast<int64_t>(selLen * 0.8),
                   "Loop shorter than minimum: " + juce::String(c.endSample - c.startSample));
    }

    //==========================================================================
    void testStereo()
    {
        beginTest("Stereo: both channels match at the seam");

        auto buffer = makeTone(1.5, 2);
        LoopRecipe recipe;
        auto candidates = LoopFinder::findCandidates(buffer, kRate, 0, buffer.getNumSamples(), recipe);
        expect(!candidates.empty());
        if (candidates.empty()) return;

        auto result = LoopFinder::renderLoop(buffer, kRate, candidates.front(), recipe);
        expectEquals(result.loopBuffer.getNumChannels(), 2);
        expect(result.seamErrorDb < -30.0f, "Stereo seam clean: " + juce::String(result.seamErrorDb));
        expect(seamRoughness(result.loopBuffer) < 1.1f);
    }

    //==========================================================================
    void testSilence()
    {
        beginTest("Silence is a seamless loop");

        juce::AudioBuffer<float> buffer(1, 44100);
        buffer.clear();
        LoopRecipe recipe;
        auto candidates = LoopFinder::findCandidates(buffer, kRate, 0, 44100, recipe);
        expect(!candidates.empty());
        if (candidates.empty()) return;
        auto result = LoopFinder::renderLoop(buffer, kRate, candidates.front(), recipe);
        expect(result.success);
        expectEquals(static_cast<int>(result.crossfadeLengthSamples), 0);
    }

    //==========================================================================
    void testDegenerateInputs()
    {
        beginTest("Empty buffer, tiny selection and bad candidates");

        LoopRecipe recipe;
        juce::AudioBuffer<float> empty;
        expect(LoopFinder::findCandidates(empty, kRate, 0, 100, recipe).empty());

        auto buffer = makeTone(1.0);
        expect(LoopFinder::findCandidates(buffer, kRate, 100, 900, recipe).empty(),
               "Selection shorter than two match windows gives no candidates");
        expect(LoopFinder::findCandidates(buffer, kRate, 5000, 1000, recipe).empty(),
               "Reversed selection gives no candidates");

        LoopCandidate bad;
        bad.startSample = 1000;
        bad.endSample = buffer.getNumSamples() + 10;
        expect(!LoopFinder::renderLoop(buffer, kRate, bad, recipe).success);
    }

    //==========================================================================
    void testLongSelectionPerformance()
    {
        beginTest("30 s stereo selection is searched quickly");

        auto buffer = makeNoise(30.0, 21, 2);
        LoopRecipe recipe;
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        auto candidates = LoopFinder::findCandidates(buffer, kRate, 0, buffer.getNumSamples(), recipe);
        const auto ms = juce::Time::getMillisecondCounterHiRes() - t0;
        logMessage("30 s stereo search: " + juce::String(ms, 0) + " ms, "
                   + juce::String(static_cast<int>(candidates.size())) + " candidates");
        expect(!candidates.empty());
        expect(ms < 5000.0, "Search took " + juce::String(ms, 0) + " ms");
    }
};

static LoopFinderTests loopFinderTests;

/*
  ==============================================================================

    TransformUndoActions.h
    WaveEdit - Professional Audio Editor
    Copyright (C) 2025 ZQ SFX

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    Whole-buffer transform undo actions split out of AudioUndoActions.h
    per CLAUDE.md §7.5: reverse, polarity invert, resample, head/tail.

    Reach this header through the umbrella `AudioUndoActions.h`.

  ==============================================================================
*/

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include "../../Audio/AudioBufferManager.h"
#include "../../Audio/AudioEngine.h"
#include "../../Audio/AudioFileManager.h"
#include "../../Audio/AudioProcessor.h"
#include "../../UI/WaveformDisplay.h"
#include "UndoMemoryBudget.h"
#include "TimelineShift.h"
#include "../SamplerLoops.h"
#include "../../UI/RegionDisplay.h"
#include "../../UI/MarkerDisplay.h"

//==============================================================================
/**
 * Undo action for reversing audio.
 * Reverse is its own inverse, so perform() and undo() do the same thing.
 */
class ReverseUndoAction : public juce::UndoableAction
{
public:
    ReverseUndoAction(AudioBufferManager& bufferManager,
                      WaveformDisplay& waveform,
                      AudioEngine& audioEngine,
                      int startSample, int numSamples, bool isSelection)
        : m_bufferManager(bufferManager),
          m_waveformDisplay(waveform),
          m_audioEngine(audioEngine),
          m_startSample(startSample),
          m_numSamples(numSamples),
          m_isSelection(isSelection)
    {
        // Reverse modifies the buffer in place and stores no audio copy of
        // its own -- report the (tiny, fixed) size of this object itself,
        // which hits UndoMemory's floor.
        m_sizeInUnits = UndoMemory::unitsForBytes(sizeof(*this));
    }

    bool perform() override
    {
        auto& buffer = m_bufferManager.getMutableBuffer();
        AudioProcessor::reverseRange(buffer, m_startSample, m_numSamples);

        // Reload buffer in AudioEngine - preserve playback if active
        m_audioEngine.reloadBufferPreservingPlayback(
            buffer, m_bufferManager.getSampleRate(), buffer.getNumChannels());

        // Update waveform display - preserve view and selection
        m_waveformDisplay.reloadFromBuffer(buffer, m_audioEngine.getSampleRate(),
                                          true, true);

        juce::String region = m_isSelection ? "selection" : "entire file";
        DBG("Reversed " + region);

        return true;
    }

    bool undo() override { return perform(); }  // Reverse is self-inverse

    int getSizeInUnits() override { return m_sizeInUnits; }

private:
    AudioBufferManager& m_bufferManager;
    WaveformDisplay& m_waveformDisplay;
    AudioEngine& m_audioEngine;
    int m_startSample;
    int m_numSamples;
    bool m_isSelection;
    int m_sizeInUnits = 0;  // Fixed at construction; see ctor.

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ReverseUndoAction)
};

//==============================================================================
/**
 * Undo action for inverting polarity.
 * Invert is its own inverse, so perform() and undo() do the same thing.
 */
class InvertUndoAction : public juce::UndoableAction
{
public:
    InvertUndoAction(AudioBufferManager& bufferManager,
                     WaveformDisplay& waveform,
                     AudioEngine& audioEngine,
                     int startSample, int numSamples, bool isSelection)
        : m_bufferManager(bufferManager),
          m_waveformDisplay(waveform),
          m_audioEngine(audioEngine),
          m_startSample(startSample),
          m_numSamples(numSamples),
          m_isSelection(isSelection)
    {
        // Invert modifies the buffer in place and stores no audio copy of
        // its own -- report the (tiny, fixed) size of this object itself,
        // which hits UndoMemory's floor.
        m_sizeInUnits = UndoMemory::unitsForBytes(sizeof(*this));
    }

    bool perform() override
    {
        auto& buffer = m_bufferManager.getMutableBuffer();
        AudioProcessor::invertRange(buffer, m_startSample, m_numSamples);

        // Reload buffer in AudioEngine - preserve playback if active
        m_audioEngine.reloadBufferPreservingPlayback(
            buffer, m_bufferManager.getSampleRate(), buffer.getNumChannels());

        // Update waveform display - preserve view and selection
        m_waveformDisplay.reloadFromBuffer(buffer, m_audioEngine.getSampleRate(),
                                          true, true);

        juce::String region = m_isSelection ? "selection" : "entire file";
        DBG("Inverted polarity of " + region);

        return true;
    }

    bool undo() override { return perform(); }  // Invert is self-inverse

    int getSizeInUnits() override { return m_sizeInUnits; }

private:
    AudioBufferManager& m_bufferManager;
    WaveformDisplay& m_waveformDisplay;
    AudioEngine& m_audioEngine;
    int m_startSample;
    int m_numSamples;
    bool m_isSelection;
    int m_sizeInUnits = 0;  // Fixed at construction; see ctor.

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(InvertUndoAction)
};

//==============================================================================
/**
 * Undo action for resampling audio.
 * Stores the original buffer for undo since resampling changes buffer length.
 */
class ResampleUndoAction : public juce::UndoableAction
{
public:
    ResampleUndoAction(AudioBufferManager& bufferManager,
                       WaveformDisplay& waveform,
                       AudioEngine& audioEngine,
                       const juce::AudioBuffer<float>& beforeBuffer,
                       double oldSampleRate, double newSampleRate)
        : m_bufferManager(bufferManager),
          m_waveformDisplay(waveform),
          m_audioEngine(audioEngine),
          m_oldSampleRate(oldSampleRate),
          m_newSampleRate(newSampleRate)
    {
        m_beforeBuffer.makeCopyOf(beforeBuffer, true);

        // Fixed once here, from the only buffer this action holds for its
        // whole lifetime (the resampled "after" audio is computed fresh on
        // each perform(), never stored).
        m_sizeInUnits = UndoMemory::unitsForBuffer(m_beforeBuffer);
    }

    bool perform() override
    {
        auto resampled = AudioFileManager::resampleBuffer(
            m_beforeBuffer, m_oldSampleRate, m_newSampleRate);

        // Use setBuffer() which updates both the buffer and sample rate
        m_bufferManager.setBuffer(resampled, m_newSampleRate);

        auto& buffer = m_bufferManager.getMutableBuffer();
        m_audioEngine.reloadBufferPreservingPlayback(
            buffer, m_newSampleRate, buffer.getNumChannels());
        m_waveformDisplay.reloadFromBuffer(buffer, m_newSampleRate, false, false);

        DBG(juce::String::formatted(
            "Resampled from %.0f Hz to %.0f Hz", m_oldSampleRate, m_newSampleRate));

        return true;
    }

    bool undo() override
    {
        // Restore original buffer and sample rate
        m_bufferManager.setBuffer(m_beforeBuffer, m_oldSampleRate);

        auto& buffer = m_bufferManager.getMutableBuffer();
        m_audioEngine.reloadBufferPreservingPlayback(
            buffer, m_oldSampleRate, buffer.getNumChannels());
        m_waveformDisplay.reloadFromBuffer(buffer, m_oldSampleRate, false, false);

        DBG(juce::String::formatted(
            "Undo resample: restored to %.0f Hz", m_oldSampleRate));

        return true;
    }

    int getSizeInUnits() override { return m_sizeInUnits; }

private:
    AudioBufferManager& m_bufferManager;
    WaveformDisplay& m_waveformDisplay;
    AudioEngine& m_audioEngine;
    juce::AudioBuffer<float> m_beforeBuffer;
    double m_oldSampleRate;
    double m_newSampleRate;
    int m_sizeInUnits = 0;  // Fixed at construction; see ctor.

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ResampleUndoAction)
};

//==============================================================================
/**
 * Undo action for Head & Tail processing.
 * Stores complete before/after buffers since the operation can change buffer length.
 */
class HeadTailUndoAction : public juce::UndoableAction
{
public:
    HeadTailUndoAction(AudioBufferManager& bufferManager,
                       WaveformDisplay& waveform,
                       AudioEngine& audioEngine,
                       const juce::AudioBuffer<float>& beforeBuffer,
                       const juce::AudioBuffer<float>& afterBuffer,
                       double sampleRate)
        : m_bufferManager(bufferManager),
          m_waveformDisplay(waveform),
          m_audioEngine(audioEngine),
          m_sampleRate(sampleRate)
    {
        m_beforeBuffer.makeCopyOf(beforeBuffer, true);
        m_afterBuffer.makeCopyOf(afterBuffer, true);

        // Fixed once here: this action holds BOTH buffers for its whole
        // lifetime, so the size is their combined bytes, converted once.
        const size_t beforeBytes = static_cast<size_t>(m_beforeBuffer.getNumChannels()) *
                                   static_cast<size_t>(m_beforeBuffer.getNumSamples()) * sizeof(float);
        const size_t afterBytes = static_cast<size_t>(m_afterBuffer.getNumChannels()) *
                                  static_cast<size_t>(m_afterBuffer.getNumSamples()) * sizeof(float);
        m_sizeInUnits = UndoMemory::unitsForBytes(beforeBytes + afterBytes);
    }

    bool perform() override
    {
        auto& buffer = m_bufferManager.getMutableBuffer();
        buffer.setSize(m_afterBuffer.getNumChannels(), m_afterBuffer.getNumSamples());
        buffer.makeCopyOf(m_afterBuffer, true);
        // Head & Tail can prepend/trim silence, changing the buffer length and
        // shifting the timeline. STOP playback deterministically (reset to 0)
        // rather than preserving a position that now maps onto different
        // content -- matching Delete/Insert/Replace, CLAUDE.md Sec 6.5.
        m_audioEngine.stop();
        m_audioEngine.loadFromBuffer(buffer, m_sampleRate, buffer.getNumChannels());
        m_waveformDisplay.reloadFromBuffer(buffer, m_sampleRate, false, false);
        return true;
    }

    bool undo() override
    {
        auto& buffer = m_bufferManager.getMutableBuffer();
        buffer.setSize(m_beforeBuffer.getNumChannels(), m_beforeBuffer.getNumSamples());
        buffer.makeCopyOf(m_beforeBuffer, true);
        m_audioEngine.stop();
        m_audioEngine.loadFromBuffer(buffer, m_sampleRate, buffer.getNumChannels());
        m_waveformDisplay.reloadFromBuffer(buffer, m_sampleRate, false, false);
        return true;
    }

    int getSizeInUnits() override { return m_sizeInUnits; }

private:
    AudioBufferManager& m_bufferManager;
    WaveformDisplay& m_waveformDisplay;
    AudioEngine& m_audioEngine;
    juce::AudioBuffer<float> m_beforeBuffer;
    juce::AudioBuffer<float> m_afterBuffer;
    double m_sampleRate;
    int m_sizeInUnits = 0;  // Fixed at construction; see ctor.

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(HeadTailUndoAction)
};

//==============================================================================
/**
 * Undo action for whole-file time-stretch / pitch-shift / repitch.
 * Stores complete before/after buffers because tempo changes the
 * sample count.
 *
 * When given the region / marker managers, it scales their positions with
 * the audio (TimelineShift::stretchRange over the whole file), fine-tunes
 * sampler-loop ends, and restores the original positions on undo.
 */
class TimePitchUndoAction : public juce::UndoableAction
{
public:
    TimePitchUndoAction(AudioBufferManager& bufferManager,
                        WaveformDisplay& waveform,
                        AudioEngine& audioEngine,
                        const juce::AudioBuffer<float>& beforeBuffer,
                        const juce::AudioBuffer<float>& afterBuffer,
                        double sampleRate,
                        const juce::String& description,
                        RegionManager* regionManager = nullptr,
                        RegionDisplay* regionDisplay = nullptr,
                        MarkerManager* markerManager = nullptr,
                        MarkerDisplay* markerDisplay = nullptr)
        : m_bufferManager(bufferManager),
          m_waveformDisplay(waveform),
          m_audioEngine(audioEngine),
          m_sampleRate(sampleRate),
          m_description(description),
          m_regionManager(regionManager),
          m_regionDisplay(regionDisplay),
          m_markerManager(markerManager),
          m_markerDisplay(markerDisplay),
          m_savedTimeline(TimelineShift::capture(regionManager, markerManager))
    {
        m_beforeBuffer.makeCopyOf(beforeBuffer, true);
        m_afterBuffer.makeCopyOf(afterBuffer, true);

        // Fixed once here: this action holds BOTH buffers for its whole
        // lifetime, so the size is their combined bytes, converted once.
        const size_t beforeBytes = static_cast<size_t>(m_beforeBuffer.getNumChannels()) *
                                   static_cast<size_t>(m_beforeBuffer.getNumSamples()) * sizeof(float);
        const size_t afterBytes = static_cast<size_t>(m_afterBuffer.getNumChannels()) *
                                  static_cast<size_t>(m_afterBuffer.getNumSamples()) * sizeof(float);
        m_sizeInUnits = UndoMemory::unitsForBytes(beforeBytes + afterBytes);
    }

    bool perform() override
    {
        auto& buffer = m_bufferManager.getMutableBuffer();
        buffer.setSize(m_afterBuffer.getNumChannels(), m_afterBuffer.getNumSamples());
        buffer.makeCopyOf(m_afterBuffer, true);
        // Time-stretch / pitch-shift rescales duration -> the sample count and
        // timeline change, so STOP playback deterministically (reset to 0)
        // instead of preserving a position that now maps onto different content
        // -- matching Delete/Insert/Replace, CLAUDE.md Sec 6.5. (ResampleUndoAction
        // is the intentional exception: it preserves real-time duration 1:1.)
        m_audioEngine.stop();
        m_audioEngine.loadFromBuffer(buffer, m_sampleRate, buffer.getNumChannels());
        m_waveformDisplay.reloadFromBuffer(buffer, m_sampleRate, false, false);

        // Regions, markers and sampler loops follow the audio (from the
        // captured positions, so a redo scales exactly once).
        TimelineShift::restore(m_savedTimeline, m_regionManager, m_markerManager);
        TimelineShift::stretchRange(m_regionManager, m_markerManager, 0,
                                    m_beforeBuffer.getNumSamples(), m_afterBuffer.getNumSamples());
        if (m_regionManager != nullptr)
            SamplerLoops::refineLoopsInRange(*m_regionManager, buffer, 0, buffer.getNumSamples());
        refreshTimelineDisplays();

        DBG("TimePitchUndoAction::perform - " + m_description);
        return true;
    }

    bool undo() override
    {
        auto& buffer = m_bufferManager.getMutableBuffer();
        buffer.setSize(m_beforeBuffer.getNumChannels(), m_beforeBuffer.getNumSamples());
        buffer.makeCopyOf(m_beforeBuffer, true);
        m_audioEngine.stop();
        m_audioEngine.loadFromBuffer(buffer, m_sampleRate, buffer.getNumChannels());
        m_waveformDisplay.reloadFromBuffer(buffer, m_sampleRate, false, false);

        TimelineShift::restore(m_savedTimeline, m_regionManager, m_markerManager);
        refreshTimelineDisplays();
        return true;
    }

    int getSizeInUnits() override { return m_sizeInUnits; }

private:
    void refreshTimelineDisplays()
    {
        if (m_sampleRate <= 0.0)
            return;
        const double duration = m_bufferManager.getNumSamples() / m_sampleRate;
        const double visibleStart = m_waveformDisplay.getVisibleRangeStart();
        const double visibleEnd = m_waveformDisplay.getVisibleRangeEnd();
        if (m_regionDisplay != nullptr)
        {
            m_regionDisplay->setTotalDuration(duration);
            m_regionDisplay->setVisibleRange(visibleStart, visibleEnd);
            m_regionDisplay->repaint();
        }
        if (m_markerDisplay != nullptr)
        {
            m_markerDisplay->setTotalDuration(duration);
            m_markerDisplay->setVisibleRange(visibleStart, visibleEnd);
            m_markerDisplay->repaint();
        }
    }

    AudioBufferManager& m_bufferManager;
    WaveformDisplay& m_waveformDisplay;
    AudioEngine& m_audioEngine;
    juce::AudioBuffer<float> m_beforeBuffer;
    juce::AudioBuffer<float> m_afterBuffer;
    double m_sampleRate;
    juce::String m_description;
    RegionManager* m_regionManager = nullptr;
    RegionDisplay* m_regionDisplay = nullptr;
    MarkerManager* m_markerManager = nullptr;
    MarkerDisplay* m_markerDisplay = nullptr;
    TimelineShift::Snapshot m_savedTimeline;   // Positions before the edit, for undo/redo
    int m_sizeInUnits = 0;  // Fixed at construction; see ctor.

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TimePitchUndoAction)
};

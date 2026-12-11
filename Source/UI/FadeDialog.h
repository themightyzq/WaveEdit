/*
  ==============================================================================

    FadeDialog.h
    WaveEdit - Professional Audio Editor
    Copyright (C) 2025 ZQ SFX

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

  ==============================================================================
*/

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "PreviewStopWatcher.h"
#include "../Audio/AudioProcessor.h"
#include "FadeCurvePreview.h"

// Forward declarations
class AudioEngine;
class AudioBufferManager;

/**
 * Direction for fade effect.
 */
enum class FadeDirection
{
    FadeIn,
    FadeOut
};

/**
 * Dialog for applying fade effects to selection.
 *
 * Features:
 * - Linear/Exponential/Logarithmic/S-Curve fade
 * - Preview button for non-destructive audition
 * - Apply button for permanent edit with undo support
 * - Requires selection (won't work on entire file)
 * - Parameterized by FadeDirection
 *
 * Threading: All operations run on message thread.
 * Preview uses AudioEngine::PreviewMode::REALTIME_DSP.
 */
class FadeDialog : public juce::Component
{
public:
    /**
     * Constructor.
     *
     * @param direction FadeDirection::FadeIn or FadeDirection::FadeOut
     * @param audioEngine Pointer to the audio engine for preview playback
     * @param bufferManager Pointer to buffer manager for audio extraction
     * @param selectionStart Start sample of selection
     * @param selectionEnd End sample of selection
     */
    FadeDialog(FadeDirection direction,
               AudioEngine* audioEngine,
               AudioBufferManager* bufferManager,
               int64_t selectionStart,
               int64_t selectionEnd);
    ~FadeDialog() override;

    /**
     * Set a callback to be invoked when Apply is clicked.
     */
    void onApply(std::function<void()> callback) { m_applyCallback = callback; }

    /**
     * Set a callback to be invoked when Cancel is clicked.
     */
    void onCancel(std::function<void()> callback) { m_cancelCallback = callback; }

    /**
     * Get the currently selected fade curve type.
     * @return Selected curve type enum value (LINEAR if invalid)
     */
    FadeCurveType getSelectedCurveType() const
    {
        int selectedId = m_curveTypeBox.getSelectedId();
        if (selectedId < 1 || selectedId > 4)
        {
            // Fallback to LINEAR if invalid selection
            return FadeCurveType::LINEAR;
        }
        return static_cast<FadeCurveType>(selectedId - 1);
    }

    // Component overrides
    void paint(juce::Graphics& g) override;
    void resized() override;
    void visibilityChanged() override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    /**
     * Preview button callback.
     * Creates a faded copy of the selection and plays it using preview system.
     */
    void onPreviewClicked();

    /**
     * Apply button callback.
     * Invokes the apply callback.
     */
    void onApplyClicked();

    /**
     * Cancel button callback.
     * Stops preview playback and invokes cancel callback.
     */
    void onCancelClicked();

    /**
     * Curve type ComboBox callback.
     * Saves preference and re-triggers preview if currently playing.
     */
    void onCurveTypeChanged();

    /**
     * Bypass button callback.
     * Toggles bypass state during preview for A/B comparison.
     */
    void onBypassClicked();

    // Configuration
    FadeDirection m_direction;

    // UI Components
    juce::Label m_titleLabel;
    juce::Label m_instructionLabel;
    juce::Label m_curveTypeLabel;
    juce::ComboBox m_curveTypeBox;
    FadeCurvePreview m_curvePreview { true };  // Will be set based on direction
    juce::ToggleButton m_loopToggle;
    juce::TextButton m_previewButton;
    juce::TextButton m_bypassButton;      // Toggle bypass for A/B comparison
    juce::TextButton m_applyButton;
    juce::TextButton m_cancelButton;

    // Audio system references
    AudioEngine* m_audioEngine;
    AudioBufferManager* m_bufferManager;

    // Selection bounds
    int64_t m_selectionStart;
    int64_t m_selectionEnd;

    // State
    bool m_isPreviewPlaying {false};  // Track preview playback state for toggle
    std::function<void()> m_applyCallback;
    std::function<void()> m_cancelCallback;

    /** Stop preview playback and reset the Preview/Bypass buttons. */
    void stopPreviewPlayback();

    // Keeps the Preview button and engine in step when playback stops elsewhere.
    // Last member: destroyed (and stopped) first.
    PreviewStopWatcher m_previewStopWatcher;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(FadeDialog)
};

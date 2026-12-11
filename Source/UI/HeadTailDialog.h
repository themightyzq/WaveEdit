/*
  ==============================================================================

    HeadTailDialog.h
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
#include <juce_audio_basics/juce_audio_basics.h>
#include "../DSP/HeadTailRecipe.h"

class AudioEngine; // full include in the .cpp (preview playback)

/**
 * Head & Tail Processing Dialog.
 *
 * Provides a comprehensive UI for the HeadTailEngine pipeline:
 * 1. Intelligent detection — auto-trim silence from head/tail using peak or RMS analysis
 * 2. Time-based edits — fixed head/tail trim, prepend/append silence, fade in/out
 *
 * The dialog is pure UI: it builds a HeadTailRecipe and calls onApply.
 * All buffer manipulation and undo registration lives in DSPController::applyHeadTail.
 *
 * Layout (top to bottom):
 *   - Section header "Intelligent Trim" + enable checkbox + mode combo
 *   - Detection parameter rows (disabled when checkbox is off)
 *   - Section header "Time-Based Edits"
 *   - Trim / padding / fade parameter rows
 *   - Waveform preview (140px)
 *   - Recipe summary text editor (80px)
 *   - Button row: Preview | Apply | Cancel (centred)
 */
class HeadTailDialog : public juce::Component,
                       private juce::Timer
{
public:
    /**
     * Creates the Head & Tail Processing dialog.
     *
     * @param audioBuffer   Source audio buffer (not modified by dialog)
     * @param sampleRate    Sample rate for time calculations
     * @param audioEngine   Engine used for §6.8 audio preview (may be null,
     *                      in which case the preview footer is inert).
     */
    HeadTailDialog(const juce::AudioBuffer<float>& audioBuffer,
                   double sampleRate,
                   AudioEngine* audioEngine = nullptr,
                   juce::Component* documentLifeline = nullptr);

    ~HeadTailDialog() override;

    //==========================================================================
    // Component overrides

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;

    //==========================================================================
    // Callbacks

    /** Invoked when the user clicks Apply. Receives the built recipe. */
    std::function<void(const HeadTailRecipe&)> onApply;

    /** Invoked when the user clicks Cancel. */
    std::function<void()> onCancel;

    /** True if a processed preview buffer with this shape can be played.
        Gates the Preview/Bypass buttons when a recipe trims the result to
        nothing. Pure + static so it is unit-testable. */
    static bool previewIsPlayable(int numSamples, int numChannels) noexcept;

private:
    //==========================================================================
    // Section 1: Intelligent Trim

    juce::ToggleButton  m_detectEnableToggle;
    juce::Label         m_detectModeLabel;
    juce::ComboBox      m_detectModeCombo;     // "Peak" (1), "RMS" (2)

    juce::Label         m_thresholdLabel;
    juce::Slider        m_thresholdSlider;
    juce::Label         m_thresholdValueLabel;

    juce::Label         m_holdTimeLabel;
    juce::Slider        m_holdTimeSlider;
    juce::Label         m_holdTimeValueLabel;

    juce::Label         m_leadingPadLabel;
    juce::Slider        m_leadingPadSlider;
    juce::Label         m_leadingPadValueLabel;

    juce::Label         m_trailingPadLabel;
    juce::Slider        m_trailingPadSlider;
    juce::Label         m_trailingPadValueLabel;

    juce::Label         m_minKeptLabel;
    juce::Slider        m_minKeptSlider;
    juce::Label         m_minKeptValueLabel;

    juce::Label         m_maxTrimLabel;
    juce::Slider        m_maxTrimSlider;
    juce::Label         m_maxTrimValueLabel;   // Shows "no limit" when value is 0

    //==========================================================================
    // Section 2: Time-Based Edits

    juce::Label         m_headTrimLabel;
    juce::Slider        m_headTrimSlider;
    juce::Label         m_headTrimValueLabel;

    juce::Label         m_tailTrimLabel;
    juce::Slider        m_tailTrimSlider;
    juce::Label         m_tailTrimValueLabel;

    juce::Label         m_prependLabel;
    juce::Slider        m_prependSlider;
    juce::Label         m_prependValueLabel;

    juce::Label         m_appendLabel;
    juce::Slider        m_appendSlider;
    juce::Label         m_appendValueLabel;

    juce::Label         m_fadeInLabel;
    juce::Slider        m_fadeInSlider;
    juce::Label         m_fadeInValueLabel;
    juce::Label         m_fadeInCurveLabel;
    juce::ComboBox      m_fadeInCurveCombo;    // Linear(1), Exp(2), Log(3), S-Curve(4)

    juce::Label         m_fadeOutLabel;
    juce::Slider        m_fadeOutSlider;
    juce::Label         m_fadeOutValueLabel;
    juce::Label         m_fadeOutCurveLabel;
    juce::ComboBox      m_fadeOutCurveCombo;

    //==========================================================================
    // Waveform preview

    class WaveformPreview : public juce::Component
    {
    public:
        explicit WaveformPreview(const juce::AudioBuffer<float>& audioBuffer);

        void paint(juce::Graphics& g) override;

        /** Show grayed overlay on [0, keepStart) and (keepEnd, end] */
        void setTrimRegion(int64_t keepStart, int64_t keepEnd);

        /** Show green vertical lines at content boundaries */
        void setDetectionBoundaries(int64_t start, int64_t end);

        /** Remove all markers and overlays */
        void clearMarkers();

    private:
        void drawWaveform(juce::Graphics& g, juce::Rectangle<int> bounds);
        void drawTrimOverlay(juce::Graphics& g, juce::Rectangle<int> bounds);
        void drawBoundaryLines(juce::Graphics& g, juce::Rectangle<int> bounds);

        const juce::AudioBuffer<float>& m_audioBuffer;
        int64_t m_keepStart = -1;
        int64_t m_keepEnd   = -1;
        int64_t m_boundaryStart = -1;
        int64_t m_boundaryEnd   = -1;
        bool m_hasMarkers = false;
    };

    std::unique_ptr<WaveformPreview> m_waveformPreview;

    //==========================================================================
    // Recipe summary

    juce::TextEditor m_summaryEditor;

    //==========================================================================
    // Buttons
    // M13: Footer conforms to §6.8 order: Preview | Bypass | Loop | Cancel | Apply.
    // Bypass and Loop remain disabled until AudioEngine preview is wired
    // (cross-file dependency — see CROSS-FILE DEPENDENCIES in REVIEW-QA Pass 2).

    juce::TextButton   m_previewButton;
    juce::TextButton   m_bypassButton;    // Disabled — audio preview not yet wired
    juce::ToggleButton m_loopToggle;      // Disabled — audio preview not yet wired
    juce::TextButton   m_applyButton;
    juce::TextButton   m_cancelButton;

    //==========================================================================
    // State

    double                           m_sampleRate;

    //==========================================================================
    // Audio preview (§6.8) — offline-render the recipe, play via OFFLINE_BUFFER.

    AudioEngine*             m_audioEngine = nullptr;
    // Lifeline to a Document-owned Component (its WaveformDisplay). The dialog
    // is launched async and outlives nothing, so if the document (and its
    // AudioEngine) is closed while the dialog is open, this SafePointer goes
    // null and engineUsable() stops us from dereferencing the dangling engine.
    juce::Component::SafePointer<juce::Component> m_documentLifeline;
    juce::AudioBuffer<float> m_originalBuffer;   // owned copy for A/B, overlay, async lifetime
    juce::AudioBuffer<float> m_processedBuffer;  // last offline render
    bool m_processedPlayable = false;
    bool m_previewActive     = false;
    bool m_bypassActive      = false;

    static constexpr int kPreviewDebounceMs = 200;

    /** True only when the engine pointer is set AND its document is still alive. */
    bool engineUsable() const noexcept;
    /** Recompute and render the offline preview buffer from the current recipe. */
    void renderProcessed();
    /** Begin audio preview (render + load + loop + play). No-op if not playable. */
    void startPreview();
    /** Stop audio preview and restore the engine to normal. Idempotent + UAF-safe. */
    void stopPreview();
    /** (Re)load the active (processed or bypassed) buffer + loop points and seek to 0.
        Returns true only if a valid buffer was loaded (caller should not play() on false). */
    bool reloadActiveBuffer();
    /** Refresh the waveform overlay (detection + trim region) from the recipe. */
    void updateOverlay();
    void timerCallback() override;

    //==========================================================================
    // Shared layout constants
    //
    // paint() and resized() both rely on these to position section header bands
    // and slider rows. Keeping them in one place prevents the two methods from
    // drifting apart (they previously redeclared kMargin/kRowH/kHeaderH locally).

    static constexpr int kMargin    = 16;   // Outer inset (matches ui::kDialogPadding+1 historically)
    static constexpr int kLabelW    = 180;
    static constexpr int kSliderW   = 280;
    static constexpr int kValueW    = 80;
    static constexpr int kRowH      = 32;
    static constexpr int kHeaderH   = 36;   // Title space (only consumed when the dialog
                                             // draws its own title -- see m_usingNativeTitleBar)
    static constexpr int kGap       = 8;
    static constexpr int kBandH     = 20;   // Section header band height

    // True when hosted in a DialogWindow using the native OS title bar, in which
    // case the in-content "Head & Tail Processing" header (drawn in paint()) is
    // redundant: it is hidden and its kHeaderH space is reclaimed by shifting
    // section1HeaderY()/section2HeaderY() (and therefore the whole layout) up.
    bool m_usingNativeTitleBar = false;

    /** Header space actually reserved at the top of the dialog this frame. */
    int headerSpace() const { return m_usingNativeTitleBar ? 0 : kHeaderH; }

    /** Absolute Y of the Section 1 ("Intelligent Trim") header band. */
    int section1HeaderY() const { return kMargin + headerSpace(); }

    /** Y of the Section 2 ("Time-Based Edits") header band. */
    int section2HeaderY() const
    {
        // After Section 1 band + gap + (enable row + 6 detection slider rows)
        return section1HeaderY() + kBandH + kGap + (kRowH + 6 * kRowH) + kGap;
    }

    //==========================================================================
    // Helper methods

    /**
     * Adds a standard slider row (Label 180px | Slider 280px | ValueLabel 80px).
     * Registers an onValueChange callback that keeps valueLabel in sync.
     */
    void addSliderRow(juce::Label& label, const juce::String& text,
                      juce::Slider& slider, double min, double max,
                      double step, double defaultVal,
                      juce::Label& valueLabel, const juce::String& suffix);

    /** Build a HeadTailRecipe from the current UI state. */
    HeadTailRecipe buildRecipe() const;

    /** Rebuild the summary TextEditor from the current recipe. */
    void updateSummary();

    /** Update a value label from its slider's current value. */
    void updateValueLabel(juce::Slider& slider, juce::Label& label,
                          const juce::String& suffix);

    /** Enable or disable all detection controls based on the toggle state. */
    void updateDetectionControlsEnabled();

    // Keeps the Preview button and engine in step when playback stops elsewhere.
    // Last member: destroyed (and stopped) first.
    PreviewStopWatcher m_previewStopWatcher;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(HeadTailDialog)
};

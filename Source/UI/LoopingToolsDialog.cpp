/*
  ==============================================================================

    LoopingToolsDialog.cpp
    WaveEdit - Professional Audio Editor
    Copyright (C) 2025 ZQ SFX

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

  ==============================================================================
*/

#include "LoopingToolsDialog.h"
#include "ThemeManager.h"
#include "UIConstants.h"

namespace ui = waveedit::ui;

//==============================================================================
// WaveformPreview implementation
//==============================================================================

void LoopingToolsDialog::WaveformPreview::setBuffer(const juce::AudioBuffer<float>& buffer)
{
    m_buffer = &buffer;
    repaint();
}

void LoopingToolsDialog::WaveformPreview::setCrossfadeLength(int64_t samples)
{
    m_crossfadeLen = samples;
    repaint();
}

void LoopingToolsDialog::WaveformPreview::setCrossfadeAtEnd(bool atEnd)
{
    m_crossfadeAtEnd = atEnd;
    repaint();
}

void LoopingToolsDialog::WaveformPreview::paint(juce::Graphics& g)
{
    const auto& theme = waveedit::ThemeManager::getInstance().getCurrent();

    // Background
    g.fillAll(theme.waveformBackground);
    g.setColour(theme.waveformBorder);
    g.drawRect(getLocalBounds(), 1);

    if (m_buffer == nullptr || m_buffer->getNumSamples() == 0)
    {
        g.setColour(theme.textMuted);
        g.drawText("Click Preview to see loop waveform",
                   getLocalBounds(), juce::Justification::centred);
        return;
    }

    auto bounds = getLocalBounds().reduced(2);

    // Crossfade zone overlay at the start of the loop (where tail blends into head)
    if (m_crossfadeLen > 0 && m_buffer->getNumSamples() > 0)
    {
        float xfadeWidth = (float)bounds.getWidth()
                           * (float)m_crossfadeLen
                           / (float)m_buffer->getNumSamples();

        // L5: Use theme accent token instead of hardcoded 0xff4488ff.
        const auto& xfTheme = waveedit::ThemeManager::getInstance().getCurrent();
        g.setColour(xfTheme.accent.withAlpha(0.15f));
        const float zoneX = m_crossfadeAtEnd ? (float)bounds.getRight() - xfadeWidth
                                             : (float)bounds.getX();
        g.fillRect(zoneX, (float)bounds.getY(),
                   xfadeWidth, (float)bounds.getHeight());
    }

    drawWaveform(g, bounds);

    // Crossfade zone border line (left edge marks loop point)
    if (m_crossfadeLen > 0 && m_buffer->getNumSamples() > 0)
    {
        float xfadeWidth = (float)bounds.getWidth()
                           * (float)m_crossfadeLen
                           / (float)m_buffer->getNumSamples();

        const auto& xfTheme2 = waveedit::ThemeManager::getInstance().getCurrent();
        g.setColour(xfTheme2.accent.withAlpha(0.6f));
        float lineX = m_crossfadeAtEnd ? (float)bounds.getRight() - xfadeWidth
                                       : (float)bounds.getX() + xfadeWidth;
        g.drawLine(lineX, (float)bounds.getY(),
                   lineX, (float)bounds.getBottom(), 1.0f);
    }
}

void LoopingToolsDialog::WaveformPreview::drawWaveform(juce::Graphics& g,
                                                        juce::Rectangle<int> bounds)
{
    const int numChannels = m_buffer->getNumChannels();
    const int numSamples  = m_buffer->getNumSamples();
    const int width       = bounds.getWidth();
    const int height      = bounds.getHeight();

    if (numSamples == 0 || width == 0)
        return;

    const int samplesPerPixel = juce::jmax(1, numSamples / width);
    const int channelHeight   = height / juce::jmax(1, numChannels);

    for (int channel = 0; channel < numChannels; ++channel)
    {
        const float* data     = m_buffer->getReadPointer(channel);
        const int    chanY    = bounds.getY() + channel * channelHeight;
        const int    centerY  = chanY + channelHeight / 2;

        g.setColour(waveedit::ThemeManager::getInstance().getCurrent().waveformLine.withAlpha(0.85f));

        juce::Path path;
        bool firstPoint = true;

        for (int x = 0; x < width; ++x)
        {
            const int startSample = x * samplesPerPixel;
            const int endSample   = juce::jmin(startSample + samplesPerPixel, numSamples);

            float minVal = 0.0f;
            float maxVal = 0.0f;

            for (int i = startSample; i < endSample; ++i)
            {
                minVal = juce::jmin(minVal, data[i]);
                maxVal = juce::jmax(maxVal, data[i]);
            }

            const int pixelX = bounds.getX() + x;
            const int minY   = centerY + (int)(minVal * (float)channelHeight / 2.0f);
            const int maxY   = centerY - (int)(maxVal * (float)channelHeight / 2.0f);

            if (firstPoint)
            {
                path.startNewSubPath((float)pixelX, (float)minY);
                firstPoint = false;
            }

            path.lineTo((float)pixelX, (float)maxY);
            path.lineTo((float)pixelX, (float)minY);
        }

        g.strokePath(path, juce::PathStrokeType(1.0f));
    }
}

//==============================================================================
// LoopingToolsDialog constructor
//==============================================================================

LoopingToolsDialog::LoopingToolsDialog(const juce::AudioBuffer<float>& buffer,
                                        double sampleRate,
                                        int64_t selectionStart,
                                        int64_t selectionEnd,
                                        const juce::File& sourceFile)
    : m_audioBuffer(buffer)
    , m_sampleRate(sampleRate)
    , m_selectionStart(selectionStart)
    , m_selectionEnd(selectionEnd)
    , m_sourceFile(sourceFile)
    , m_outputDirectory(sourceFile.getParentDirectory())
{
    // Accessible name: preserved even when the native title bar hides the
    // in-content header text drawn in paint().
    setTitle("Looping Tools");

    //--------------------------------------------------------------------------
    // Section 0: Auto-Find Loop Points

    m_autoFindToggle.setButtonText("Find best loop points");
    m_autoFindToggle.setTooltip("Search the selection for the start and end points whose audio "
                                "matches best, so the loop wraps without a jump");
    m_autoFindToggle.setToggleState(false, juce::dontSendNotification);
    m_autoFindToggle.onClick = [this]()
    {
        if (m_autoFindToggle.getToggleState() && m_candidates.empty())
            refreshCandidates();
        updateAutoFindControlsEnabled();
        updateVariationControlsEnabled();
        updateFilePreview();
        updatePreview();
        schedulePreviewRebuild();
    };
    addAndMakeVisible(m_autoFindToggle);

    addSliderRow(m_minLengthLabel,      "Min Loop Length:",
                 m_minLengthSlider,     5.0, 95.0, 1.0, 50.0,
                 m_minLengthValueLabel, " %");
    m_minLengthSlider.setTooltip("Shortest loop to look for, as a percentage of the selection");
    m_minLengthSlider.onValueChange = [this]()
    {
        updateValueLabel(m_minLengthSlider, m_minLengthValueLabel, " %");
        // Searching is cheap but not free: while dragging, wait for onDragEnd.
        if (!m_minLengthSlider.isMouseButtonDown() && m_autoFindToggle.getToggleState())
            refreshCandidates();
    };
    m_minLengthSlider.onDragEnd = [this]()
    {
        if (m_autoFindToggle.getToggleState())
            refreshCandidates();
    };

    m_candidateLabel.setText("Found Loop:", juce::dontSendNotification);
    m_candidateLabel.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(m_candidateLabel);

    m_candidateCombo.setTooltip("Loops found in the selection, best first. "
                                "With Loop Count above 1, Export writes the best N.");
    m_candidateCombo.onChange = [this]()
    {
        updateAutoFindControlsEnabled();
        updatePreview();
        schedulePreviewRebuild();
    };
    addAndMakeVisible(m_candidateCombo);

    m_autoCrossfadeLabel.setText("Apply Crossfade:", juce::dontSendNotification);
    m_autoCrossfadeLabel.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(m_autoCrossfadeLabel);

    m_autoCrossfadeCombo.addItem("When needed", 1);
    m_autoCrossfadeCombo.addItem("Always",      2);
    m_autoCrossfadeCombo.addItem("Never",       3);
    m_autoCrossfadeCombo.setSelectedId(1, juce::dontSendNotification);
    m_autoCrossfadeCombo.setTooltip("When needed: crossfade only if the seam error is above the threshold");
    m_autoCrossfadeCombo.onChange = [this]()
    {
        updateAutoFindControlsEnabled();
        updatePreview();
        schedulePreviewRebuild();
    };
    addAndMakeVisible(m_autoCrossfadeCombo);

    addSliderRow(m_thresholdLabel,      "Seamless Below:",
                 m_thresholdSlider,     -60.0, -10.0, 1.0, -30.0,
                 m_thresholdValueLabel, " dB");
    m_thresholdSlider.setTooltip("Seam error at or below which a loop is left without a crossfade");
    m_thresholdSlider.onValueChange = [this]()
    {
        updateValueLabel(m_thresholdSlider, m_thresholdValueLabel, " dB");
        if (m_autoFindToggle.getToggleState())
            updatePreview();
        schedulePreviewRebuild();
    };

    m_selectInEditorButton.setButtonText("Select in Editor");
    m_selectInEditorButton.setTooltip("Select the chosen loop in the waveform");
    m_selectInEditorButton.onClick = [this]()
    {
        if (!onSelectRangeRequested)
            return;
        if (m_previewResult.success && m_previewResult.autoFound)
            onSelectRangeRequested(m_previewResult.loopStartSample, m_previewResult.loopEndSample);
        else if (!m_candidates.empty())
        {
            const auto& c = m_candidates[static_cast<size_t>(selectedCandidateIndex())];
            onSelectRangeRequested(c.startSample, c.endSample);
        }
    };
    addAndMakeVisible(m_selectInEditorButton);

    m_setSamplerLoopButton.setButtonText("Set Sampler Loop");
    m_setSamplerLoopButton.setTooltip("Keep the chosen loop in this file as a sampler loop, saved in "
                                      "the WAV for samplers. If it needs a crossfade, the crossfade is "
                                      "written into the audio just before the loop end.");
    m_setSamplerLoopButton.onClick = [this]()
    {
        if (!onSetSamplerLoopRequested)
            return;
        updatePreview();   // the loop exactly as currently set up
        if (!m_previewResult.success || !m_previewResult.autoFound)
            return;

        const int64_t start = m_previewResult.loopStartSample;
        const int64_t end = m_previewResult.loopEndSample;
        juce::AudioBuffer<float> crossfade;
        if (m_previewResult.crossfadeLengthSamples > 0)
            crossfade = LoopFinder::crossfadeLoopEnd(m_audioBuffer, start, end,
                                                     m_previewResult.crossfadeLengthSamples,
                                                     buildRecipe().crossfadeCurve);
        onSetSamplerLoopRequested(start, end, crossfade);
        // Once per chosen loop: picking another loop re-enables the button.
        m_setSamplerLoopButton.setEnabled(false);

        m_diagnosticsLabel.setText(
            "Sampler loop set (" + juce::String((end - start) / m_sampleRate, 3) + " s)"
            + (crossfade.getNumSamples() > 0
                   ? ", with a " + juce::String(crossfade.getNumSamples() * 1000.0 / m_sampleRate, 0)
                         + " ms crossfade written before the loop end."
                   : ", no crossfade needed.")
            + " Save the file to keep it in the WAV.",
            juce::dontSendNotification);
    };
    addAndMakeVisible(m_setSamplerLoopButton);

    //--------------------------------------------------------------------------
    // Section 1: Loop Settings

    // Loop Count
    addSliderRow(m_loopCountLabel,      "Loop Count:",
                 m_loopCountSlider,     1.0, 100.0, 1.0, 1.0,
                 m_loopCountValueLabel, "");
    m_loopCountSlider.onValueChange = [this]()
    {
        updateValueLabel(m_loopCountSlider, m_loopCountValueLabel, "");
        updateVariationControlsEnabled();
        updateFilePreview();
    };

    // Crossfade Length + mode combo
    addSliderRow(m_crossfadeLenLabel,      "Crossfade Length:",
                 m_crossfadeLenSlider,     1.0, 500.0, 1.0, 50.0,
                 m_crossfadeLenValueLabel, " ms");
    m_crossfadeLenSlider.onValueChange = [this]()
    {
        int modeId = m_crossfadeModeCombo.getSelectedId();
        juce::String suffix = (modeId == 2) ? " %" : " ms";
        updateValueLabel(m_crossfadeLenSlider, m_crossfadeLenValueLabel, suffix);
        schedulePreviewRebuild();
    };

    m_crossfadeModeCombo.addItem("ms", 1);
    m_crossfadeModeCombo.addItem("%",  2);
    m_crossfadeModeCombo.setSelectedId(1, juce::dontSendNotification);
    m_crossfadeModeCombo.onChange = [this]()
    {
        // When mode switches to % update range/default and suffix
        if (m_crossfadeModeCombo.getSelectedId() == 2)
        {
            m_crossfadeLenSlider.setRange(1.0, 100.0, 1.0);
            m_crossfadeLenSlider.setValue(10.0, juce::dontSendNotification);
            updateValueLabel(m_crossfadeLenSlider, m_crossfadeLenValueLabel, " %");
        }
        else
        {
            m_crossfadeLenSlider.setRange(1.0, 500.0, 1.0);
            m_crossfadeLenSlider.setValue(50.0, juce::dontSendNotification);
            updateValueLabel(m_crossfadeLenSlider, m_crossfadeLenValueLabel, " ms");
        }
        schedulePreviewRebuild();
    };
    addAndMakeVisible(m_crossfadeModeCombo);

    // Max Crossfade
    addSliderRow(m_maxCrossfadeLabel,      "Max Crossfade:",
                 m_maxCrossfadeSlider,     10.0, 2000.0, 10.0, 500.0,
                 m_maxCrossfadeValueLabel, " ms");

    // Crossfade Curve
    m_crossfadeCurveLabel.setText("Crossfade Curve:", juce::dontSendNotification);
    m_crossfadeCurveLabel.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(m_crossfadeCurveLabel);

    m_crossfadeCurveCombo.addItem("Linear",       1);
    m_crossfadeCurveCombo.addItem("Equal Power",  2);
    m_crossfadeCurveCombo.addItem("S-Curve",      3);
    m_crossfadeCurveCombo.setSelectedId(2, juce::dontSendNotification);
    m_crossfadeCurveCombo.onChange = [this]() { schedulePreviewRebuild(); };
    addAndMakeVisible(m_crossfadeCurveCombo);

    // Zero-Crossing toggle + Search Window slider
    m_zeroCrossingToggle.setButtonText("Zero-Crossing Snap");
    m_zeroCrossingToggle.setToggleState(true, juce::dontSendNotification);
    m_zeroCrossingToggle.onStateChange = [this]()
    {
        updateZeroCrossingControlsEnabled();
        schedulePreviewRebuild();
    };
    addAndMakeVisible(m_zeroCrossingToggle);

    addSliderRow(m_searchWindowLabel,      "Search Window:",
                 m_searchWindowSlider,     100.0, 5000.0, 100.0, 1000.0,
                 m_searchWindowValueLabel, " smp");

    //--------------------------------------------------------------------------
    // Section 2: Variation Settings

    addSliderRow(m_offsetStepLabel,      "Offset Step:",
                 m_offsetStepSlider,     0.0, 10000.0, 1.0, 0.0,
                 m_offsetStepValueLabel, " ms");
    m_offsetStepSlider.onValueChange = [this]()
    {
        updateValueLabel(m_offsetStepSlider, m_offsetStepValueLabel, " ms");
    };

    addSliderRow(m_shuffleSeedLabel,      "Shuffle Seed:",
                 m_shuffleSeedSlider,     0.0, 9999.0, 1.0, 0.0,
                 m_shuffleSeedValueLabel, "");
    m_shuffleSeedSlider.onValueChange = [this]()
    {
        updateValueLabel(m_shuffleSeedSlider, m_shuffleSeedValueLabel, "");
    };

    //--------------------------------------------------------------------------
    // Section 2.5: Shepard Tone

    m_shepardEnable.setButtonText("Enable Shepard Tone");
    m_shepardEnable.setToggleState(false, juce::dontSendNotification);
    m_shepardEnable.onStateChange = [this]()
    {
        updateShepardControlsEnabled();
        updateAutoFindControlsEnabled();
        updateShepardConstraint();
        updatePreview();
        updateFilePreview();
        schedulePreviewRebuild();
    };
    addAndMakeVisible(m_shepardEnable);

    addSliderRow(m_shepardSemitonesLabel, "Semitones:",
                 m_shepardSemitonesSlider, 0.1, 12.0, 0.1, 1.0,
                 m_shepardSemitonesValueLabel, " st");
    m_shepardSemitonesSlider.onValueChange = [this]()
    {
        updateValueLabel(m_shepardSemitonesSlider, m_shepardSemitonesValueLabel, " st");
        updateShepardConstraint();
        updatePreview();
        updateFilePreview();
        schedulePreviewRebuild();
    };

    m_shepardDirectionLabel.setText("Direction:", juce::dontSendNotification);
    m_shepardDirectionLabel.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(m_shepardDirectionLabel);

    m_shepardDirectionCombo.addItem("Up", 1);
    m_shepardDirectionCombo.addItem("Down", 2);
    m_shepardDirectionCombo.setSelectedId(1, juce::dontSendNotification);
    m_shepardDirectionCombo.onChange = [this]()
    {
        updatePreview();
        updateFilePreview();
        schedulePreviewRebuild();
    };
    addAndMakeVisible(m_shepardDirectionCombo);

    m_shepardRampLabel.setText("Ramp Shape:", juce::dontSendNotification);
    m_shepardRampLabel.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(m_shepardRampLabel);

    m_shepardRampCombo.addItem("Linear", 1);
    m_shepardRampCombo.addItem("Exponential", 2);
    m_shepardRampCombo.setSelectedId(1, juce::dontSendNotification);
    m_shepardRampCombo.onChange = [this]()
    {
        updatePreview();
        updateFilePreview();
        schedulePreviewRebuild();
    };
    addAndMakeVisible(m_shepardRampCombo);

    m_shepardConstraintLabel.setFont(ui::smallFont());
    m_shepardConstraintLabel.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(m_shepardConstraintLabel);

    //--------------------------------------------------------------------------
    // Section 3: Output

    m_outputDirLabel.setText("Output Directory:", juce::dontSendNotification);
    m_outputDirLabel.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(m_outputDirLabel);

    m_outputDirPathLabel.setText(m_outputDirectory.getFullPathName(),
                                  juce::dontSendNotification);
    m_outputDirPathLabel.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(m_outputDirPathLabel);

    m_browseButton.setButtonText("Browse...");
    m_browseButton.onClick = [this]()
    {
        auto chooser = std::make_shared<juce::FileChooser>(
            "Select Output Directory",
            m_outputDirectory,
            "");

        chooser->launchAsync(juce::FileBrowserComponent::openMode
                             | juce::FileBrowserComponent::canSelectDirectories,
            [this, chooser](const juce::FileChooser& fc)
            {
                auto results = fc.getResults();
                if (results.size() > 0)
                {
                    m_outputDirectory = results[0];
                    m_outputDirPathLabel.setText(m_outputDirectory.getFullPathName(),
                                                  juce::dontSendNotification);
                }
            });
    };
    addAndMakeVisible(m_browseButton);

    m_suffixLabel.setText("Suffix:", juce::dontSendNotification);
    m_suffixLabel.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(m_suffixLabel);

    m_suffixEditor.setText("_loop");
    m_suffixEditor.onTextChange = [this]() { updateFilePreview(); };
    addAndMakeVisible(m_suffixEditor);

    m_bitDepthLabel.setText("Bit Depth:", juce::dontSendNotification);
    m_bitDepthLabel.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(m_bitDepthLabel);

    m_bitDepthCombo.addItem("16 bit", 1);
    m_bitDepthCombo.addItem("24 bit", 2);
    m_bitDepthCombo.addItem("32 bit", 3);
    m_bitDepthCombo.setSelectedId(2, juce::dontSendNotification);  // Default: 24-bit
    addAndMakeVisible(m_bitDepthCombo);

    m_filePreviewHeaderLabel.setText("Output Files:", juce::dontSendNotification);
    m_filePreviewHeaderLabel.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(m_filePreviewHeaderLabel);

    m_filePreviewLabel.setJustificationType(juce::Justification::centredLeft);
    m_filePreviewLabel.setFont(ui::smallFont());
    addAndMakeVisible(m_filePreviewLabel);

    //--------------------------------------------------------------------------
    // Section 4: Preview

    m_waveformPreview = std::make_unique<WaveformPreview>();
    addAndMakeVisible(m_waveformPreview.get());

    m_diagnosticsLabel.setJustificationType(juce::Justification::topLeft);
    m_diagnosticsLabel.setFont(ui::smallFont());
    m_diagnosticsLabel.setText("(no preview yet)", juce::dontSendNotification);
    addAndMakeVisible(m_diagnosticsLabel);

    //--------------------------------------------------------------------------
    // Buttons

    m_previewPlaybackButton.setButtonText("Preview");
    m_previewPlaybackButton.onClick = [this]() { togglePreviewPlayback(); };
    addAndMakeVisible(m_previewPlaybackButton);

    // Bypass / Loop: §6.8 footer slots kept present and correctly
    // sized/ordered, but disabled -- see header comment for why real A/B
    // bypass and loop-toggle wiring is out of scope for this pass.
    m_bypassButton.setButtonText("Bypass");
    m_bypassButton.setEnabled(false);
    m_bypassButton.setTooltip("Not yet available - requires Controller-side wiring");
    addAndMakeVisible(m_bypassButton);

    m_loopToggle.setButtonText("Loop");
    m_loopToggle.setToggleState(true, juce::dontSendNotification);
    m_loopToggle.setEnabled(false);
    m_loopToggle.setTooltip("Preview always loops the selection (not yet user-toggleable)");
    addAndMakeVisible(m_loopToggle);

    m_exportButton.setButtonText("Export");
    m_exportButton.onClick = [this]() { exportLoops(); };
    addAndMakeVisible(m_exportButton);

    m_cancelButton.setButtonText("Cancel");
    m_cancelButton.onClick = [this]()
    {
        // Stop preview playback if active
        if (m_isPreviewPlaying)
            togglePreviewPlayback();

        if (onCancel)
            onCancel();

        if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
            dw->exitModalState(0);
    };
    addAndMakeVisible(m_cancelButton);

    //--------------------------------------------------------------------------
    // Initial state

    updateAutoFindControlsEnabled();
    updateVariationControlsEnabled();
    updateZeroCrossingControlsEnabled();
    updateShepardControlsEnabled();
    updateShepardConstraint();
    updateFilePreview();

    // Two settings columns (see resized()). The tallest column (right: 3
    // sections, 11 rows) is 460px; below it sit the 130px preview, 64px
    // diagnostics and the button row. The dialog always uses the native title
    // bar, so the 36px in-content header is not included. Previously a single
    // 764px column left the preview, diagnostics and buttons with no height.
    setSize(1000, 734);

    // Keyboard-first: grab focus on the primary control after construction
    setWantsKeyboardFocus(true);
    juce::Component::SafePointer<juce::Slider> safeSlider(&m_loopCountSlider);
    juce::MessageManager::callAsync([safeSlider]()
    {
        if (safeSlider != nullptr)
            safeSlider->grabKeyboardFocus();
    });
}

LoopingToolsDialog::~LoopingToolsDialog()
{
    stopTimer();
    m_previewWatcher.stopTimer();

    if (m_isPreviewPlaying && onPreviewStopped)
        onPreviewStopped();
}

bool LoopingToolsDialog::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::returnKey)
    {
        m_exportButton.triggerClick();
        return true;
    }
    if (key == juce::KeyPress::escapeKey)
    {
        m_cancelButton.triggerClick();
        return true;
    }
    return false;
}

//==============================================================================
// Component overrides
//==============================================================================

void LoopingToolsDialog::paint(juce::Graphics& g)
{
    const auto& theme = waveedit::ThemeManager::getInstance().getCurrent();
    g.fillAll(theme.panel);

    // Title: redundant when the native OS title bar already shows "Looping
    // Tools", so skip drawing it and reclaim its space below.
    if (!m_usingNativeTitleBar)
    {
        g.setColour(theme.text);
        g.setFont(ui::sectionHeaderFont());
        g.drawText("Looping Tools", getLocalBounds().removeFromTop(36),
                   juce::Justification::centred, true);
    }

    // Section header bands, at the positions resized() recorded for them.
    for (const auto& band : m_sectionBands)
    {
        g.setColour(theme.panelAlternate);
        g.fillRoundedRectangle(band.bounds.toFloat(), 3.0f);

        g.setColour(theme.textMuted);
        g.setFont(ui::smallFont().boldened());
        g.drawText(band.title, band.bounds.withTrimmedLeft(4),
                   juce::Justification::centredLeft, true);
    }
}

void LoopingToolsDialog::resized()
{
    // Two settings columns above a full-width preview and button row:
    //   left:  Auto-Find Loop Points, Loop Settings
    //   right: Variation Settings, Shepard Tone, Output
    // The preview, diagnostics and buttons are laid out from the bottom up so
    // the settings can never squeeze them to zero height. Section bands are
    // recorded here and drawn by paint(), so the two cannot drift apart.
    const int kMargin  = ui::kDialogPadding;
    const int kColGap  = 24;
    const int kLabelW  = 140;
    const int kSliderW = 190;
    const int kValueW  = 64;
    const int kRowH    = 32;
    const int kGap     = 8;
    const int kBandH   = 20;   // Section header band height

    if (auto* topLevel = findParentComponentOfClass<juce::TopLevelWindow>())
        m_usingNativeTitleBar = topLevel->isUsingNativeTitleBar();
    const int kHeaderH = m_usingNativeTitleBar ? 0 : 36;

    m_sectionBands.clear();

    auto area = getLocalBounds().reduced(kMargin);
    area.removeFromTop(kHeaderH);   // Title (reclaimed when native title bar shows "Looping Tools")

    //--------------------------------------------------------------------------
    // Bottom: button row, diagnostics, waveform preview

    auto buttonRow = area.removeFromBottom(ui::kButtonHeight);
    area.removeFromBottom(kGap);
    m_diagnosticsLabel.setBounds(area.removeFromBottom(64));
    area.removeFromBottom(4);
    m_waveformPreview->setBounds(area.removeFromBottom(130));
    area.removeFromBottom(kGap);

    // Button row — §6.8 standardized layout:
    // Left: Preview | Bypass | Loop (Bypass/Loop disabled, see header comment)
    // Right: Cancel, Export (Export rightmost, primary action)
    const int kBtnW   = ui::kButtonWidth;
    const int kBtnGap = ui::kButtonGap;

    m_previewPlaybackButton.setBounds(buttonRow.removeFromLeft(kBtnW));
    buttonRow.removeFromLeft(kBtnGap);
    m_bypassButton.setBounds(buttonRow.removeFromLeft(ui::kButtonWidthNarrow));
    buttonRow.removeFromLeft(kBtnGap);
    m_loopToggle.setBounds(buttonRow.removeFromLeft(60));

    m_exportButton.setBounds(buttonRow.removeFromRight(kBtnW));
    buttonRow.removeFromRight(kBtnGap);
    m_cancelButton.setBounds(buttonRow.removeFromRight(kBtnW));

    //--------------------------------------------------------------------------
    // Settings columns

    const int colW = (area.getWidth() - kColGap) / 2;
    auto left = area.removeFromLeft(colW);
    area.removeFromLeft(kColGap);
    auto right = area;
    juce::Rectangle<int>* column = &left;

    auto section = [&](const juce::String& title)
    {
        column->removeFromTop(kGap);
        m_sectionBands.push_back({ column->removeFromTop(kBandH), title });
        column->removeFromTop(kGap);
    };

    // label | slider | value; returns what is left of the row
    auto sliderRow = [&](juce::Label& lbl, juce::Slider& slider, juce::Label& val)
    {
        auto row = column->removeFromTop(kRowH);
        lbl.setBounds(row.removeFromLeft(kLabelW));
        slider.setBounds(row.removeFromLeft(kSliderW));
        val.setBounds(row.removeFromLeft(kValueW));
        return row;
    };

    // label | control (width 0 = rest of the row)
    auto controlRow = [&](juce::Label& lbl, juce::Component& control, int width)
    {
        auto row = column->removeFromTop(kRowH);
        lbl.setBounds(row.removeFromLeft(kLabelW));
        control.setBounds(width > 0 ? row.removeFromLeft(width) : row);
    };

    //--- Left column ----------------------------------------------------------
    section("AUTO-FIND LOOP POINTS");
    {
        auto row = column->removeFromTop(kRowH);
        m_autoFindToggle.setBounds(row.removeFromLeft(190));
        m_selectInEditorButton.setBounds(row.removeFromRight(124).reduced(0, 1));
        row.removeFromRight(6);
        m_setSamplerLoopButton.setBounds(row.removeFromRight(136).reduced(0, 1));
    }
    sliderRow(m_minLengthLabel, m_minLengthSlider, m_minLengthValueLabel);
    controlRow(m_candidateLabel, m_candidateCombo, 0);
    controlRow(m_autoCrossfadeLabel, m_autoCrossfadeCombo, 140);
    sliderRow(m_thresholdLabel, m_thresholdSlider, m_thresholdValueLabel);

    section("LOOP SETTINGS");
    sliderRow(m_loopCountLabel, m_loopCountSlider, m_loopCountValueLabel);
    {
        auto rest = sliderRow(m_crossfadeLenLabel, m_crossfadeLenSlider, m_crossfadeLenValueLabel);
        rest.removeFromLeft(kGap);
        m_crossfadeModeCombo.setBounds(rest.removeFromLeft(60));
    }
    sliderRow(m_maxCrossfadeLabel, m_maxCrossfadeSlider, m_maxCrossfadeValueLabel);
    controlRow(m_crossfadeCurveLabel, m_crossfadeCurveCombo, 140);
    m_zeroCrossingToggle.setBounds(column->removeFromTop(kRowH).removeFromLeft(200));
    sliderRow(m_searchWindowLabel, m_searchWindowSlider, m_searchWindowValueLabel);

    //--- Right column ---------------------------------------------------------
    column = &right;

    section("VARIATION SETTINGS");
    sliderRow(m_offsetStepLabel, m_offsetStepSlider, m_offsetStepValueLabel);
    sliderRow(m_shuffleSeedLabel, m_shuffleSeedSlider, m_shuffleSeedValueLabel);

    section("SHEPARD TONE");
    m_shepardEnable.setBounds(column->removeFromTop(kRowH).removeFromLeft(200));
    sliderRow(m_shepardSemitonesLabel, m_shepardSemitonesSlider, m_shepardSemitonesValueLabel);
    controlRow(m_shepardDirectionLabel, m_shepardDirectionCombo, 140);
    controlRow(m_shepardRampLabel, m_shepardRampCombo, 140);
    m_shepardConstraintLabel.setBounds(column->removeFromTop(kRowH).withTrimmedLeft(kLabelW));

    section("OUTPUT");
    {
        auto row = column->removeFromTop(kRowH);
        m_outputDirLabel.setBounds(row.removeFromLeft(kLabelW));
        m_browseButton.setBounds(row.removeFromRight(80));
        row.removeFromRight(kGap);
        m_outputDirPathLabel.setBounds(row);
    }
    controlRow(m_suffixLabel, m_suffixEditor, 160);
    controlRow(m_bitDepthLabel, m_bitDepthCombo, 100);
    controlRow(m_filePreviewHeaderLabel, m_filePreviewLabel, 0);
}

//==============================================================================
// Core logic
//==============================================================================

LoopRecipe LoopingToolsDialog::buildRecipe() const
{
    LoopRecipe recipe;

    // Loop count
    recipe.loopCount = (int)m_loopCountSlider.getValue();

    // Crossfade length and mode
    if (m_crossfadeModeCombo.getSelectedId() == 2)
    {
        recipe.crossfadeMode    = LoopRecipe::CrossfadeMode::Percentage;
        recipe.crossfadePercent = (float)m_crossfadeLenSlider.getValue();
    }
    else
    {
        recipe.crossfadeMode       = LoopRecipe::CrossfadeMode::Milliseconds;
        recipe.crossfadeLengthMs   = (float)m_crossfadeLenSlider.getValue();
    }

    recipe.maxCrossfadeMs = (float)m_maxCrossfadeSlider.getValue();

    // Crossfade curve: combo id 1=Linear, 2=EqualPower, 3=SCurve
    switch (m_crossfadeCurveCombo.getSelectedId())
    {
        case 1:  recipe.crossfadeCurve = LoopRecipe::CrossfadeCurve::Linear;      break;
        case 3:  recipe.crossfadeCurve = LoopRecipe::CrossfadeCurve::SCurve;       break;
        default: recipe.crossfadeCurve = LoopRecipe::CrossfadeCurve::EqualPower;  break;
    }

    // Zero-crossing
    recipe.zeroCrossingEnabled               = m_zeroCrossingToggle.getToggleState();
    recipe.zeroCrossingSearchWindowSamples   = (int)m_searchWindowSlider.getValue();

    // Variation settings
    recipe.offsetStepMs = (float)m_offsetStepSlider.getValue();
    recipe.shuffleSeed  = (int)m_shuffleSeedSlider.getValue();

    // Shepard Tone settings
    recipe.shepardEnabled = m_shepardEnable.getToggleState();
    recipe.shepardSemitones = static_cast<float>(m_shepardSemitonesSlider.getValue());
    recipe.shepardDirection = (m_shepardDirectionCombo.getSelectedId() == 2) ?
        LoopRecipe::ShepardDirection::Down : LoopRecipe::ShepardDirection::Up;
    recipe.shepardRampShape = (m_shepardRampCombo.getSelectedId() == 2) ?
        LoopRecipe::ShepardRampShape::Exponential : LoopRecipe::ShepardRampShape::Linear;

    // Auto-Find settings (Shepard takes precedence; the toggles exclude each other)
    recipe.autoFindEnabled = m_autoFindToggle.getToggleState() && !recipe.shepardEnabled;
    recipe.autoFindMinLengthPercent = static_cast<float>(m_minLengthSlider.getValue());
    switch (m_autoCrossfadeCombo.getSelectedId())
    {
        case 2:  recipe.autoCrossfade = LoopRecipe::AutoCrossfade::Always;     break;
        case 3:  recipe.autoCrossfade = LoopRecipe::AutoCrossfade::Never;      break;
        default: recipe.autoCrossfade = LoopRecipe::AutoCrossfade::WhenNeeded; break;
    }
    recipe.seamlessThresholdDb = static_cast<float>(m_thresholdSlider.getValue());

    return recipe;
}

void LoopingToolsDialog::updatePreview()
{
    auto recipe = buildRecipe();

    LoopResult result = buildLoop(recipe, selectedCandidateIndex());

    if (result.success)
    {
        m_previewResult = result;
        m_waveformPreview->setBuffer(m_previewResult.loopBuffer);
        m_waveformPreview->setCrossfadeLength(result.crossfadeLengthSamples);
        m_waveformPreview->setCrossfadeAtEnd(result.crossfadeAtEnd);

        // Build detailed diagnostics
        juce::String diag;

        // Loop length
        double loopSec = result.loopBuffer.getNumSamples() / m_sampleRate;
        diag += "Loop length: " + juce::String(loopSec, 3) + "s ("
              + juce::String(result.loopBuffer.getNumSamples()) + " samples)\n";

        // Crossfade details
        double xfadeMs = result.crossfadeLengthSamples * 1000.0 / m_sampleRate;
        juce::String curveNames[] = { "linear", "equal power", "S-curve" };
        int curveIdx = static_cast<int>(recipe.crossfadeCurve);
        juce::String curveName = (curveIdx >= 0 && curveIdx < 3) ? curveNames[curveIdx] : "unknown";
        if (result.autoFound && result.crossfadeLengthSamples == 0)
            diag += "Crossfade: none (seam is already clean)\n";
        else
            diag += "Crossfade: " + juce::String(xfadeMs, 0) + "ms ("
                  + juce::String(result.crossfadeLengthSamples) + " samples), " + curveName
                  + (result.crossfadeAtEnd ? ", at loop end (no audio after it)" : "") + "\n";

        // Auto-find summary replaces the zero-crossing line
        if (result.autoFound)
        {
            const double startSec = (result.loopStartSample - m_selectionStart) / m_sampleRate;
            const double endSec = (m_selectionEnd - result.loopEndSample) / m_sampleRate;
            diag += "Auto-find: loop " + juce::String(selectedCandidateIndex() + 1) + " of "
                  + juce::String((int)m_candidates.size())
                  + ", starts " + juce::String(startSec, 3) + "s in, ends "
                  + juce::String(endSec, 3) + "s before selection end; seam "
                  + juce::String(result.seamErrorDb, 1) + " dB"
                  + (result.zeroCrossingFound ? ", zero-crossing snapped" : "") + "\n";
        }
        else if (recipe.zeroCrossingEnabled)
        {
            if (result.zeroCrossingFound)
            {
                int64_t startDelta = result.loopStartSample - m_selectionStart;
                int64_t endDelta = result.loopEndSample - m_selectionEnd;
                diag += "Zero-crossing: found (start: "
                      + juce::String((startDelta >= 0 ? "+" : "")) + juce::String(startDelta)
                      + " samples, end: "
                      + juce::String((endDelta >= 0 ? "+" : "")) + juce::String(endDelta)
                      + " samples)\n";
            }
            else
            {
                diag += "Zero-crossing: not found (using original boundaries)\n";
            }
        }

        // Discontinuity with color-coded quality rating
        diag += "Discontinuity: "
              + juce::String(result.discontinuityBefore, 4)
              + " -> "
              + juce::String(result.discontinuityAfter, 4);

        if (result.discontinuityBefore > 0.0001f)
        {
            float reduction = (1.0f - result.discontinuityAfter / result.discontinuityBefore) * 100.0f;
            diag += " (" + juce::String(reduction, 1) + "% reduction)";
        }

        // Quality rating
        if (result.discontinuityAfter < 0.001f)
            diag += " - Excellent";
        else if (result.discontinuityAfter < 0.01f)
            diag += " - Good";
        else if (result.discontinuityAfter < 0.05f)
            diag += " - Acceptable";
        else
            diag += " - May have audible click";

        // Shepard info
        if (recipe.shepardEnabled)
        {
            juce::String dir = (recipe.shepardDirection == LoopRecipe::ShepardDirection::Up) ? "up" : "down";
            diag += "\nShepard: " + juce::String(recipe.shepardSemitones, 1)
                  + " semitone " + dir + ", constrained to "
                  + juce::String(loopSec, 3) + "s";
        }

        m_diagnosticsLabel.setText(diag, juce::dontSendNotification);

        // Color-code the diagnostics label based on discontinuity quality
        const auto& diagTheme = waveedit::ThemeManager::getInstance().getCurrent();
        if (result.discontinuityAfter < 0.001f)
            m_diagnosticsLabel.setColour(juce::Label::textColourId, diagTheme.success);
        else if (result.discontinuityAfter < 0.01f)
            m_diagnosticsLabel.setColour(juce::Label::textColourId, diagTheme.warning);
        else if (result.discontinuityAfter < 0.05f)
            m_diagnosticsLabel.setColour(juce::Label::textColourId, diagTheme.warning);
        else
            m_diagnosticsLabel.setColour(juce::Label::textColourId, diagTheme.error);
    }
    else
    {
        m_diagnosticsLabel.setColour(juce::Label::textColourId,
            waveedit::ThemeManager::getInstance().getCurrent().error);
        m_diagnosticsLabel.setText("Preview failed: " + result.errorMessage,
                                    juce::dontSendNotification);
    }
}

//==============================================================================
// Preview playback
//==============================================================================

void LoopingToolsDialog::togglePreviewPlayback()
{
    // Stop only if the preview is really playing; if it was stopped elsewhere
    // (Space, the transport...), reset and let this click start it again.
    if (m_isPreviewPlaying && isPreviewPlaying && ! isPreviewPlaying())
    {
        m_isPreviewPlaying = false;
        m_previewWatcher.stopTimer();
    }

    if (m_isPreviewPlaying)
    {
        // Stop playback
        stopTimer();
        m_previewWatcher.stopTimer();
        m_isPreviewPlaying = false;
        m_previewPlaybackButton.setButtonText("Preview");
        m_previewPlaybackButton.setColour(juce::TextButton::buttonColourId,
            getLookAndFeel().findColour(juce::TextButton::buttonColourId));

        if (onPreviewStopped)
            onPreviewStopped();
    }
    else
    {
        // Build loop and start playback
        updatePreview();

        if (!m_previewResult.success || m_previewResult.loopBuffer.getNumSamples() == 0)
            return;

        m_isPreviewPlaying = true;
        m_previewPlaybackButton.setButtonText("Stop Preview");
        m_previewPlaybackButton.setColour(juce::TextButton::buttonColourId,
            ui::colour(ui::kButtonPreviewActive));

        if (onPreviewRequested)
            onPreviewRequested(m_previewResult.loopBuffer, m_sampleRate);

        m_previewWatcher.onTick = [this]()
        {
            // A debounced rebuild restarts playback itself; otherwise, if
            // playback stopped elsewhere, reset the button and the engine.
            if (! m_isPreviewPlaying || isTimerRunning() || ! isPreviewPlaying || isPreviewPlaying())
                return;
            m_isPreviewPlaying = false;
            m_previewWatcher.stopTimer();
            m_previewPlaybackButton.setButtonText("Preview");
            m_previewPlaybackButton.setColour(juce::TextButton::buttonColourId,
                getLookAndFeel().findColour(juce::TextButton::buttonColourId));
            if (onPreviewStopped)
                onPreviewStopped();   // leave preview mode, clear loop state
        };
        m_previewWatcher.startTimer(100);
    }
}

void LoopingToolsDialog::rebuildPreviewPlayback()
{
    if (!m_isPreviewPlaying)
        return;

    updatePreview();

    if (m_previewResult.success && m_previewResult.loopBuffer.getNumSamples() > 0)
    {
        if (onPreviewRequested)
            onPreviewRequested(m_previewResult.loopBuffer, m_sampleRate);
    }
}

void LoopingToolsDialog::schedulePreviewRebuild()
{
    if (m_isPreviewPlaying)
        startTimer(200);  // 200ms debounce
}

void LoopingToolsDialog::timerCallback()
{
    stopTimer();
    rebuildPreviewPlayback();
}

void LoopingToolsDialog::updateFilePreview()
{
    auto recipe = buildRecipe();
    juce::String baseName = m_sourceFile.getFileNameWithoutExtension();
    juce::String suffix   = m_suffixEditor.getText();

    juce::String preview;
    const int count = exportCount(recipe);

    if (recipe.autoFindEnabled && m_candidates.empty())
    {
        preview = "(no loop found in the selection)";
    }
    else if (count <= 1)
    {
        preview = baseName + suffix + ".wav";
    }
    else
    {
        int limit = std::min(count, 3);
        for (int i = 0; i < limit; ++i)
        {
            juce::String numStr = juce::String(1 + i).paddedLeft('0', 3);
            if (i > 0) preview += ", ";
            preview += baseName + suffix + "_" + numStr + ".wav";
        }
        if (count > 3)
            preview += ", ... (" + juce::String(count) + " files)";
    }

    m_filePreviewLabel.setText(preview, juce::dontSendNotification);
}

void LoopingToolsDialog::exportLoops()
{
    auto recipe = buildRecipe();

    if (!m_outputDirectory.isDirectory())
    {
        juce::AlertWindow::showMessageBoxAsync(
            juce::AlertWindow::WarningIcon,
            "Export Error",
            "Please select a valid output directory.",
            "OK");
        return;
    }

    juce::String baseName = m_sourceFile.getFileNameWithoutExtension();
    juce::String suffix   = m_suffixEditor.getText();

    // Bit depth from combo selection index → actual value
    int bitDepth = 24;
    switch (m_bitDepthCombo.getSelectedId())
    {
        case 1: bitDepth = 16; break;
        case 2: bitDepth = 24; break;
        case 3: bitDepth = 32; break;
        default: break;
    }

    if (exportCount(recipe) <= 1)
    {
        // Single loop export
        LoopResult result = buildLoop(recipe, selectedCandidateIndex());
        if (!result.success)
        {
            juce::AlertWindow::showMessageBoxAsync(
                juce::AlertWindow::WarningIcon,
                "Export Error",
                result.errorMessage,
                "OK");
            return;
        }

        juce::File outputFile = m_outputDirectory.getChildFile(baseName + suffix + ".wav");

        if (writeWavFile(outputFile, result.loopBuffer, m_sampleRate, bitDepth))
        {
            juce::AlertWindow::showMessageBoxAsync(
                juce::AlertWindow::InfoIcon,
                "Export Complete",
                "Exported loop to:\n" + outputFile.getFullPathName(),
                "OK");
        }
        else
        {
            juce::AlertWindow::showMessageBoxAsync(
                juce::AlertWindow::WarningIcon,
                "Export Error",
                "Failed to write file:\n" + outputFile.getFullPathName(),
                "OK");
            return;
        }
    }
    else
    {
        // Multiple export: the best N auto-found loops, or offset variations
        std::vector<LoopResult> results;
        if (recipe.autoFindEnabled)
        {
            for (int i = 0; i < exportCount(recipe); ++i)
                results.push_back(buildLoop(recipe, i));
        }
        else
        {
            results = LoopEngine::createVariations(m_audioBuffer, m_sampleRate,
                                                   m_selectionStart, m_selectionEnd,
                                                   recipe);
        }
        int exported = 0;

        for (size_t i = 0; i < results.size(); ++i)
        {
            if (!results[i].success)
                continue;

            juce::String numStr = juce::String((int)i + 1).paddedLeft('0', 3);
            juce::File outputFile = m_outputDirectory.getChildFile(
                baseName + suffix + "_" + numStr + ".wav");

            if (writeWavFile(outputFile, results[i].loopBuffer, m_sampleRate, bitDepth))
                exported++;
        }

        juce::AlertWindow::showMessageBoxAsync(
            juce::AlertWindow::InfoIcon,
            "Export Complete",
            "Exported " + juce::String(exported) + " loop(s) to:\n"
                + m_outputDirectory.getFullPathName(),
            "OK");
    }

    // Close the dialog after successful export
    if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
        dw->exitModalState(1);
}

bool LoopingToolsDialog::writeWavFile(const juce::File& file,
                                       const juce::AudioBuffer<float>& buffer,
                                       double sampleRate,
                                       int bitDepth)
{
    // Delete existing file to avoid append mode issues
    if (file.exists())
        file.deleteFile();

    // JUCE 8 API requires unique_ptr<OutputStream> (not FileOutputStream)
    std::unique_ptr<juce::OutputStream> outputStream(file.createOutputStream());
    if (!outputStream)
        return false;

    juce::WavAudioFormat wavFormat;

    // Use the modern JUCE 8 AudioFormatWriterOptions API to avoid deprecation warning
    auto options = juce::AudioFormatWriterOptions()
        .withSampleRate(sampleRate)
        .withNumChannels(buffer.getNumChannels())
        .withBitsPerSample(bitDepth)
        .withQualityOptionIndex(0);

    std::unique_ptr<juce::AudioFormatWriter> writer =
        wavFormat.createWriterFor(outputStream, options);

    if (!writer)
        return false;

    return writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples());
}

//==============================================================================
// Layout helpers
//==============================================================================

void LoopingToolsDialog::addSliderRow(juce::Label& label, const juce::String& text,
                                       juce::Slider& slider,
                                       double min, double max, double step, double defaultVal,
                                       juce::Label& valueLabel, const juce::String& suffix)
{
    label.setText(text, juce::dontSendNotification);
    label.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(label);

    slider.setSliderStyle(juce::Slider::LinearHorizontal);
    slider.setRange(min, max, step);
    slider.setValue(defaultVal);
    slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    slider.onValueChange = [this, &slider, &valueLabel, suffix]()
    {
        updateValueLabel(slider, valueLabel, suffix);
    };
    addAndMakeVisible(slider);

    juce::String initText = (step < 1.0)
        ? juce::String(defaultVal, 1) + suffix
        : juce::String(defaultVal, 0) + suffix;
    valueLabel.setText(initText, juce::dontSendNotification);
    valueLabel.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(valueLabel);
}

void LoopingToolsDialog::updateValueLabel(juce::Slider& slider, juce::Label& label,
                                           const juce::String& suffix)
{
    double v = slider.getValue();
    juce::String text = (slider.getInterval() < 1.0)
        ? juce::String(v, 1) + suffix
        : juce::String(v, 0) + suffix;
    label.setText(text, juce::dontSendNotification);
}

void LoopingToolsDialog::updateVariationControlsEnabled()
{
    // With Auto-Find, Loop Count picks the best N found loops instead of
    // offset variations, so the variation controls do not apply.
    const bool multiLoop = (m_loopCountSlider.getValue() > 1)
                        && !m_autoFindToggle.getToggleState();

    m_offsetStepLabel.setEnabled(multiLoop);
    m_offsetStepSlider.setEnabled(multiLoop);
    m_offsetStepValueLabel.setEnabled(multiLoop);
    m_shuffleSeedLabel.setEnabled(multiLoop);
    m_shuffleSeedSlider.setEnabled(multiLoop);
    m_shuffleSeedValueLabel.setEnabled(multiLoop);
}

void LoopingToolsDialog::updateZeroCrossingControlsEnabled()
{
    const bool enabled = m_zeroCrossingToggle.getToggleState();

    m_searchWindowLabel.setEnabled(enabled);
    m_searchWindowSlider.setEnabled(enabled);
    m_searchWindowValueLabel.setEnabled(enabled);
}

void LoopingToolsDialog::updateShepardControlsEnabled()
{
    const bool enabled = m_shepardEnable.getToggleState();

    m_shepardSemitonesLabel.setEnabled(enabled);
    m_shepardSemitonesSlider.setEnabled(enabled);
    m_shepardSemitonesValueLabel.setEnabled(enabled);
    m_shepardDirectionLabel.setEnabled(enabled);
    m_shepardDirectionCombo.setEnabled(enabled);
    m_shepardRampLabel.setEnabled(enabled);
    m_shepardRampCombo.setEnabled(enabled);
    m_shepardConstraintLabel.setEnabled(enabled);
}

void LoopingToolsDialog::updateAutoFindControlsEnabled()
{
    const bool autoOn = m_autoFindToggle.getToggleState();
    const bool shepardOn = m_shepardEnable.getToggleState();

    // The two modes exclude each other: each toggle is locked while the other is on.
    m_autoFindToggle.setEnabled(!shepardOn);
    m_shepardEnable.setEnabled(!autoOn);

    const bool active = autoOn && !shepardOn;
    m_minLengthLabel.setEnabled(active);
    m_minLengthSlider.setEnabled(active);
    m_minLengthValueLabel.setEnabled(active);
    m_candidateLabel.setEnabled(active);
    m_candidateCombo.setEnabled(active && !m_candidates.empty());
    m_autoCrossfadeLabel.setEnabled(active);
    m_autoCrossfadeCombo.setEnabled(active);
    m_selectInEditorButton.setEnabled(active && !m_candidates.empty()
                                      && onSelectRangeRequested != nullptr);
    m_setSamplerLoopButton.setEnabled(active && !m_candidates.empty()
                                      && onSetSamplerLoopRequested != nullptr);

    const bool thresholdActive = active && m_autoCrossfadeCombo.getSelectedId() == 1;
    m_thresholdLabel.setEnabled(thresholdActive);
    m_thresholdSlider.setEnabled(thresholdActive);
    m_thresholdValueLabel.setEnabled(thresholdActive);
}

void LoopingToolsDialog::refreshCandidates()
{
    auto recipe = buildRecipe();
    m_candidates = LoopFinder::findCandidates(m_audioBuffer, m_sampleRate,
                                              m_selectionStart, m_selectionEnd, recipe);

    m_candidateCombo.clear(juce::dontSendNotification);
    for (size_t i = 0; i < m_candidates.size(); ++i)
    {
        const auto& c = m_candidates[i];
        const double lengthSec = (c.endSample - c.startSample) / m_sampleRate;
        m_candidateCombo.addItem("#" + juce::String((int)i + 1) + "   "
                                 + juce::String(lengthSec, 3) + " s   seam "
                                 + juce::String(c.seamErrorDb, 1) + " dB",
                                 (int)i + 1);
    }

    if (m_candidates.empty())
        m_candidateCombo.setTextWhenNothingSelected("No loop found - lower Min Length");
    else
        m_candidateCombo.setSelectedId(1, juce::dontSendNotification);

    updateAutoFindControlsEnabled();
    updateFilePreview();
    updatePreview();
    schedulePreviewRebuild();
}

int LoopingToolsDialog::selectedCandidateIndex() const
{
    const int index = m_candidateCombo.getSelectedId() - 1;
    return (index >= 0 && index < (int)m_candidates.size()) ? index : 0;
}

int LoopingToolsDialog::exportCount(const LoopRecipe& recipe) const
{
    if (recipe.autoFindEnabled)
        return std::min(std::max(1, recipe.loopCount), (int)m_candidates.size());
    return std::max(1, recipe.loopCount);
}

LoopResult LoopingToolsDialog::buildLoop(const LoopRecipe& recipe, int candidateIndex) const
{
    if (recipe.shepardEnabled)
        return LoopEngine::createShepardLoop(m_audioBuffer, m_sampleRate,
                                             m_selectionStart, m_selectionEnd, recipe);

    if (recipe.autoFindEnabled)
    {
        if (candidateIndex < 0 || candidateIndex >= (int)m_candidates.size())
        {
            LoopResult none;
            none.errorMessage = "No loop found in the selection. Try a lower Min Length "
                                "or a longer selection.";
            return none;
        }
        return LoopFinder::renderLoop(m_audioBuffer, m_sampleRate,
                                      m_candidates[static_cast<size_t>(candidateIndex)], recipe);
    }

    return LoopEngine::createLoop(m_audioBuffer, m_sampleRate,
                                  m_selectionStart, m_selectionEnd, recipe);
}

void LoopingToolsDialog::updateShepardConstraint()
{
    if (m_shepardEnable.getToggleState())
    {
        float semitones = static_cast<float>(m_shepardSemitonesSlider.getValue());
        float pitchRatio = std::pow(2.0f, semitones / 12.0f);
        int64_t selLen = m_selectionEnd - m_selectionStart;
        int64_t constrainedLen = static_cast<int64_t>(selLen / pitchRatio);
        double constrainedSec = constrainedLen / m_sampleRate;
        m_shepardConstraintLabel.setText(
            "Loop constrained to " + juce::String(constrainedSec, 3) + "s for seamless pitch loop",
            juce::dontSendNotification);
    }
    else
    {
        m_shepardConstraintLabel.setText("", juce::dontSendNotification);
    }
}

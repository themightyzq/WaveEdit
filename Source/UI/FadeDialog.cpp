/*
  ==============================================================================

    FadeDialog.cpp
    WaveEdit - Professional Audio Editor
    Copyright (C) 2025 ZQ SFX

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

  ==============================================================================
*/

#include "FadeDialog.h"
#include "../Audio/AudioEngine.h"
#include "../Audio/AudioBufferManager.h"
#include "../Audio/AudioProcessor.h"
#include "../Utils/Settings.h"
#include "ThemeManager.h"
#include "UIConstants.h"

// Static state persistence for dialog reopens
// These persist bypass and loop toggle states across dialog instances
static bool s_lastBypassState = false;
static bool s_lastLoopState = true;  // Default ON per CLAUDE.md Protocol

FadeDialog::FadeDialog(FadeDirection direction,
                       AudioEngine* audioEngine,
                       AudioBufferManager* bufferManager,
                       int64_t selectionStart,
                       int64_t selectionEnd)
    : m_direction(direction)
    , m_curvePreview(direction == FadeDirection::FadeIn)
    , m_audioEngine(audioEngine)
    , m_bufferManager(bufferManager)
    , m_selectionStart(selectionStart)
    , m_selectionEnd(selectionEnd)
{
    m_previewStopWatcher.isPreviewActive    = [this] { return m_isPreviewPlaying; };
    m_previewStopWatcher.isEnginePlaying    = [this] { return m_audioEngine != nullptr && m_audioEngine->isPlaying(); };
    m_previewStopWatcher.onStoppedElsewhere = [this] { stopPreviewPlayback(); };
    m_previewStopWatcher.start();

    // Determine title and instruction based on direction
    juce::String title;
    juce::String instruction;
    juce::String settingKey;

    if (m_direction == FadeDirection::FadeIn)
    {
        title = "Fade In";
        instruction = "Apply fade from 0% to 100% amplitude over the selection.";
        settingKey = "dsp.lastFadeInCurve";
    }
    else
    {
        title = "Fade Out";
        instruction = "Apply fade from 100% to 0% amplitude over the selection.";
        settingKey = "dsp.lastFadeOutCurve";
    }

    // Title
    m_titleLabel.setText(title, juce::dontSendNotification);
    m_titleLabel.setFont(waveedit::ui::dialogTitleFont());
    m_titleLabel.setJustificationType(juce::Justification::centred);
    addAndMakeVisible(m_titleLabel);

    // Instruction
    m_instructionLabel.setText(instruction, juce::dontSendNotification);
    m_instructionLabel.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(m_instructionLabel);

    // Curve type selector
    m_curveTypeLabel.setText("Curve Type:", juce::dontSendNotification);
    m_curveTypeLabel.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(m_curveTypeLabel);

    m_curveTypeBox.addItem("Linear", 1);
    m_curveTypeBox.addItem("Exponential", 2);
    m_curveTypeBox.addItem("Logarithmic", 3);
    m_curveTypeBox.addItem("S-Curve", 4);

    // Load last-used curve from settings (separate preference for in/out)
    int lastCurve = Settings::getInstance().getSetting(settingKey, 0);
    m_curveTypeBox.setSelectedId(lastCurve + 1, juce::dontSendNotification);

    m_curveTypeBox.onChange = [this]() { onCurveTypeChanged(); };
    addAndMakeVisible(m_curveTypeBox);

    // Curve preview - initialize with the selected curve type
    m_curvePreview.setCurveType(static_cast<FadeCurveType>(lastCurve));
    addAndMakeVisible(m_curvePreview);

    // Loop toggle - restore persisted state
    m_loopToggle.setButtonText("Loop");
    m_loopToggle.setToggleState(s_lastLoopState, juce::dontSendNotification);  // Restore persisted state
    m_loopToggle.onStateChange = [this]() {
        s_lastLoopState = m_loopToggle.getToggleState();  // Save state on change
    };
    addAndMakeVisible(m_loopToggle);

    // Buttons
    m_previewButton.setButtonText("Preview");
    m_previewButton.onClick = [this]() { onPreviewClicked(); };
    addAndMakeVisible(m_previewButton);

    // Bypass button (starts disabled, enabled only during preview)
    m_bypassButton.setButtonText("Bypass");
    m_bypassButton.onClick = [this]() { onBypassClicked(); };
    m_bypassButton.setEnabled(false);  // Disabled until preview starts
    addAndMakeVisible(m_bypassButton);

    m_applyButton.setButtonText("Apply");
    m_applyButton.onClick = [this]() { onApplyClicked(); };
    addAndMakeVisible(m_applyButton);

    m_cancelButton.setButtonText("Cancel");
    m_cancelButton.onClick = [this]() { onCancelClicked(); };
    addAndMakeVisible(m_cancelButton);

    setSize(520, 240);  // Increased width to accommodate curve preview;
                         // height reduced by 30px reclaimed from the native-title-bar
                         // dialog header (useNativeTitleBar is true at both launch sites)
}

FadeDialog::~FadeDialog()
{
    // Stop any preview playback and reset bypass
    if (m_audioEngine && m_audioEngine->getPreviewMode() != PreviewMode::DISABLED)
        m_audioEngine->stopSelectionPreview();
}

void FadeDialog::paint(juce::Graphics& g)
{
    const auto& theme = waveedit::ThemeManager::getInstance().getCurrent();
    g.fillAll(theme.panel);
    g.setColour(theme.border);
    g.drawRect(getLocalBounds(), 1);
}

void FadeDialog::resized()
{
    auto bounds = getLocalBounds().reduced(waveedit::ui::kDialogPadding);

    // Title: the native OS title bar already shows "Fade In"/"Fade Out", so when
    // it's present, skip the in-content duplicate label and reclaim its space.
    bool nativeTitleBar = false;
    if (auto* topLevel = findParentComponentOfClass<juce::TopLevelWindow>())
        nativeTitleBar = topLevel->isUsingNativeTitleBar();
    m_titleLabel.setVisible(!nativeTitleBar);
    if (!nativeTitleBar)
        m_titleLabel.setBounds(bounds.removeFromTop(30));
    bounds.removeFromTop(waveedit::ui::kSectionGap); // Spacing

    // Instruction
    m_instructionLabel.setBounds(bounds.removeFromTop(50));
    bounds.removeFromTop(15); // Spacing

    // Curve type selector with preview
    auto curveRow = bounds.removeFromTop(60);  // Increased height for preview

    // Left side: label and combo box
    auto controlsArea = curveRow.removeFromLeft(280);
    auto labelRow = controlsArea.removeFromTop(30);
    m_curveTypeLabel.setBounds(labelRow.removeFromLeft(90));
    labelRow.removeFromLeft(10); // Spacing
    m_curveTypeBox.setBounds(labelRow.removeFromLeft(180));

    // Right side: curve preview
    curveRow.removeFromLeft(20);  // Spacing between controls and preview
    m_curvePreview.setBounds(curveRow.removeFromLeft(100).removeFromTop(60));

    bounds.removeFromTop(15); // Spacing

    // Buttons (bottom) - standardized layout per CLAUDE.md Section 6.8
    // Left: Preview + Bypass + Loop | Right: Cancel + Apply
    bounds.removeFromTop(bounds.getHeight() - 40); // Push to bottom
    auto buttonRow = bounds.removeFromTop(40);
    const int buttonWidth = waveedit::ui::kButtonWidth;
    const int buttonSpacing = waveedit::ui::kButtonGap;

    // Left side: Preview, Bypass, and Loop toggle (standardized order)
    m_previewButton.setBounds(buttonRow.removeFromLeft(buttonWidth));
    buttonRow.removeFromLeft(buttonSpacing);
    m_bypassButton.setBounds(buttonRow.removeFromLeft(waveedit::ui::kButtonWidthNarrow));  // Slightly narrower for bypass
    buttonRow.removeFromLeft(buttonSpacing);
    m_loopToggle.setBounds(buttonRow.removeFromLeft(60));  // Loop toggle

    // Right side: Cancel and Apply buttons
    m_applyButton.setBounds(buttonRow.removeFromRight(buttonWidth));
    buttonRow.removeFromRight(buttonSpacing);
    m_cancelButton.setBounds(buttonRow.removeFromRight(buttonWidth));
}

bool FadeDialog::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::returnKey)
    {
        onApplyClicked();
        return true;
    }
    else if (key == juce::KeyPress::escapeKey)
    {
        onCancelClicked();
        return true;
    }

    return false;
}

void FadeDialog::visibilityChanged()
{
    if (isVisible())
    {
        // Grab keyboard focus on the primary input (curve type selector)
        m_curveTypeBox.grabKeyboardFocus();
    }
    else
    {
        // Stop preview when dialog is hidden
        if (m_audioEngine && m_audioEngine->getPreviewMode() != PreviewMode::DISABLED)
            m_audioEngine->stopSelectionPreview();
    }
}

void FadeDialog::onPreviewClicked()
{
    if (!m_audioEngine || !m_bufferManager)
        return;

    // Toggle behavior: if preview is playing, stop it
    if (m_isPreviewPlaying && m_audioEngine->isPlaying())
    {
        stopPreviewPlayback();
        return;
    }

    // The fade spans the whole selection; derive its duration and curve.
    const int64_t numSamples = m_selectionEnd - m_selectionStart;
    const double  sampleRate = m_bufferManager->getSampleRate();
    const float   durationMs = static_cast<float>((numSamples / sampleRate) * 1000.0);
    const int     curveIndex = m_curveTypeBox.getSelectedId() - 1;  // 0-based
    const bool    isFadeIn   = (m_direction == FadeDirection::FadeIn);

    // Configure the effect, then hand selection/loop/transport to the shared helper.
    m_audioEngine->setPreviewMode(PreviewMode::REALTIME_DSP);
    m_audioEngine->setFadePreview(isFadeIn, curveIndex, durationMs, true);
    m_audioEngine->startSelectionPreview(m_selectionStart, m_selectionEnd,
                                         m_loopToggle.getToggleState());

    // 9. Update button state for toggle
    m_isPreviewPlaying = true;
    m_previewButton.setButtonText("Stop Preview");
    m_previewButton.setColour(juce::TextButton::buttonColourId, waveedit::ui::colour(waveedit::ui::kButtonPreviewActive));

    // 10. Enable bypass button during preview
    m_bypassButton.setEnabled(true);
}

void FadeDialog::onApplyClicked()
{
    // M15: A zero-length selection produces a 0 ms fade which is a silent
    // no-op that still consumes an undo slot.  Refuse to apply.
    const int64_t numSamples = m_selectionEnd - m_selectionStart;
    if (numSamples <= 0)
    {
        juce::AlertWindow::showMessageBoxAsync(
            juce::AlertWindow::WarningIcon,
            "No Selection",
            "Please select an audio region before applying a fade.",
            "OK");
        return;
    }

    // Stop any preview playback
    if (m_audioEngine && m_audioEngine->getPreviewMode() != PreviewMode::DISABLED)
        m_audioEngine->stopSelectionPreview();

    if (m_applyCallback)
    {
        m_applyCallback();
    }
}

void FadeDialog::onCancelClicked()
{
    // Stop any preview playback
    if (m_audioEngine && m_audioEngine->getPreviewMode() != PreviewMode::DISABLED)
        m_audioEngine->stopSelectionPreview();

    if (m_cancelCallback)
    {
        m_cancelCallback();
    }
}

void FadeDialog::onCurveTypeChanged()
{
    // Determine the settings key based on direction
    juce::String settingKey = (m_direction == FadeDirection::FadeIn)
        ? "dsp.lastFadeInCurve"
        : "dsp.lastFadeOutCurve";

    // Save preference
    int curveIndex = m_curveTypeBox.getSelectedId() - 1;
    Settings::getInstance().setSetting(settingKey, curveIndex);

    // Update the curve preview
    m_curvePreview.setCurveType(static_cast<FadeCurveType>(curveIndex));

    // If preview is active, update parameters in real-time
    if (m_isPreviewPlaying && m_audioEngine)
    {
        // Calculate fade duration
        int64_t numSamples = m_selectionEnd - m_selectionStart;
        const double sampleRate = m_bufferManager->getSampleRate();
        float durationMs = static_cast<float>((numSamples / sampleRate) * 1000.0);

        // Update fade parameters atomically - instant response!
        bool isFadeIn = (m_direction == FadeDirection::FadeIn);
        m_audioEngine->setFadePreview(isFadeIn, curveIndex, durationMs, true);
    }
}

void FadeDialog::onBypassClicked()
{
    if (!m_audioEngine)
        return;

    bool bypassed = m_audioEngine->isPreviewBypassed();
    bool newBypassState = !bypassed;
    m_audioEngine->setPreviewBypassed(newBypassState);

    // Save bypass state for persistence across dialog reopens
    s_lastBypassState = newBypassState;

    // Update button appearance
    // H5 FIX: bypass-active colour follows the active theme's warning token
    // (was a fixed 0xffff8c00 orange). Read at click-time, matching
    // PluginChainPanel.cpp's updateBypassButtonAppearance() pattern.
    if (!bypassed)
    {
        const auto& theme = waveedit::ThemeManager::getInstance().getCurrent();
        const auto bypassTextColour = theme.warning.getPerceivedBrightness() > 0.5f
                                           ? juce::Colours::black
                                           : juce::Colours::white;
        m_bypassButton.setButtonText("Bypassed");
        m_bypassButton.setColour(juce::TextButton::buttonColourId, theme.warning);
        m_bypassButton.setColour(juce::TextButton::textColourOffId, bypassTextColour);
    }
    else
    {
        m_bypassButton.setButtonText("Bypass");
        m_bypassButton.setColour(juce::TextButton::buttonColourId,
                                 getLookAndFeel().findColour(juce::TextButton::buttonColourId));
        m_bypassButton.setColour(juce::TextButton::textColourOffId,
                                 getLookAndFeel().findColour(juce::TextButton::textColourOffId));
    }
}

void FadeDialog::stopPreviewPlayback()
{
    // Shared by the Preview button and the PreviewStopWatcher.
    m_audioEngine->stopSelectionPreview();
    m_isPreviewPlaying = false;
    m_previewButton.setButtonText("Preview");
    m_previewButton.setColour(juce::TextButton::buttonColourId, getLookAndFeel().findColour(juce::TextButton::buttonColourId));
    // Disable and reset bypass button
    m_bypassButton.setEnabled(false);
    m_bypassButton.setButtonText("Bypass");
    m_bypassButton.setColour(juce::TextButton::buttonColourId, getLookAndFeel().findColour(juce::TextButton::buttonColourId));
}

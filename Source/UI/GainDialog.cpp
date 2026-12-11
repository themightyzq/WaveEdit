#include "GainDialog.h"
#include "../Audio/AudioEngine.h"
#include "../Audio/AudioBufferManager.h"
#include "ThemeManager.h"
#include "UIConstants.h"
#include <cmath>

// Static state persistence for dialog reopens (Phase 6 finalization)
// These persist bypass and loop toggle states across dialog instances
static bool s_lastBypassState = false;
static bool s_lastLoopState = true;  // Default ON per CLAUDE.md Protocol

GainDialog::GainDialog(AudioEngine* audioEngine, AudioBufferManager* bufferManager, int64_t selectionStart, int64_t selectionEnd)
    : m_titleLabel("titleLabel", "Apply Gain"),
      m_gainLabel("gainLabel", "Gain (dB):"),
      m_gainValueLabel("gainValueLabel", "0.0 dB"),
      m_previewButton("Preview"),
      m_applyButton("Apply"),
      m_cancelButton("Cancel"),
      m_audioEngine(audioEngine),
      m_bufferManager(bufferManager),
      m_isPreviewActive(false),
      m_isPreviewPlaying(false),
      m_selectionStart(selectionStart),
      m_selectionEnd(selectionEnd)
{
    m_previewStopWatcher.isPreviewActive    = [this] { return m_isPreviewPlaying; };
    m_previewStopWatcher.isEnginePlaying    = [this] { return m_audioEngine != nullptr && m_audioEngine->isPlaying(); };
    m_previewStopWatcher.onStoppedElsewhere = [this] { stopPreviewPlayback(); };
    m_previewStopWatcher.start();

    // Title label
    m_titleLabel.setFont(waveedit::ui::dialogTitleFont());
    m_titleLabel.setJustificationType(juce::Justification::centred);
    addAndMakeVisible(m_titleLabel);

    // Gain label
    m_gainLabel.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(m_gainLabel);

    // Gain input (text field)
    m_gainInput.setInputRestrictions(0, "-0123456789.");
    m_gainInput.setJustification(juce::Justification::centredLeft);
    m_gainInput.setText("0.0");
    m_gainInput.setSelectAllWhenFocused(true);
    m_gainInput.onReturnKey = [this]() { onApplyClicked(); };
    m_gainInput.onEscapeKey = [this]() { onCancelClicked(); };
    m_gainInput.onTextChange = [this]()
    {
        // Sync slider with text input
        auto gain = getValidatedGain();
        if (gain.has_value())
        {
            m_gainSlider.setValue(gain.value(), juce::dontSendNotification);
            m_gainValueLabel.setText(juce::String(gain.value(), 1) + " dB", juce::dontSendNotification);

            // Update preview in real-time if active
            if (m_isPreviewActive && m_audioEngine)
            {
                PreviewMode currentMode = m_audioEngine->getPreviewMode();

                if (currentMode == PreviewMode::REALTIME_DSP)
                {
                    // Real-time DSP mode - just update the gain parameter
                    m_audioEngine->setGainPreview(gain.value(), true);
                }
                else if (currentMode == PreviewMode::OFFLINE_BUFFER && m_bufferManager &&
                         m_selectionEnd > m_selectionStart)
                {
                    // OFFLINE_BUFFER mode with selection - need to re-render the preview buffer
                    bool wasPlaying = m_audioEngine->isPlaying();
                    double currentPos = m_audioEngine->getCurrentPosition();

                    // Extract and process the selection with new gain value
                    int64_t numSamples = m_selectionEnd - m_selectionStart;
                    juce::AudioBuffer<float> selectionBuffer = m_bufferManager->getAudioRange(m_selectionStart, numSamples);

                    float gainLinear = juce::Decibels::decibelsToGain(gain.value());
                    selectionBuffer.applyGain(gainLinear);

                    // Reload the preview buffer
                    m_audioEngine->loadPreviewBuffer(selectionBuffer,
                                                    m_bufferManager->getSampleRate(),
                                                    m_bufferManager->getNumChannels());

                    // Restore loop points in preview buffer coordinates if looping is enabled
                    if (m_loopCheckbox.getToggleState())
                    {
                        double selectionLengthSec = numSamples / m_bufferManager->getSampleRate();
                        m_audioEngine->setLoopPoints(0.0, selectionLengthSec);
                    }

                    // Restore playback state
                    if (wasPlaying)
                    {
                        m_audioEngine->setPosition(currentPos);
                        m_audioEngine->play();
                    }
                }
            }
        }
    };
    addAndMakeVisible(m_gainInput);

    // Gain slider for real-time adjustment
    m_gainSlider.setRange(-60.0, 40.0, 0.1);  // -60dB to +40dB in 0.1dB steps
    m_gainSlider.setValue(0.0);
    m_gainSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    m_gainSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    m_gainSlider.onValueChange = [this]() { onSliderValueChanged(); };
    addAndMakeVisible(m_gainSlider);

    // Gain value label (shows current slider value)
    m_gainValueLabel.setJustificationType(juce::Justification::centred);
    m_gainValueLabel.setFont(waveedit::ui::boldValueFont());
    addAndMakeVisible(m_gainValueLabel);

    // Loop checkbox for preview - restore last state
    m_loopCheckbox.setButtonText("Loop");
    m_loopCheckbox.setToggleState(s_lastLoopState, juce::dontSendNotification);  // Restore persisted state
    m_loopCheckbox.onStateChange = [this]() {
        s_lastLoopState = m_loopCheckbox.getToggleState();  // Save state on change
    };
    addAndMakeVisible(m_loopCheckbox);

    // Preview button (non-toggle - starts looped playback with preview)
    m_previewButton.onClick = [this]() { onPreviewClicked(); };
    m_previewButton.setEnabled(m_audioEngine != nullptr);
    addAndMakeVisible(m_previewButton);

    // Bypass button for A/B comparison (only enabled when preview is active)
    m_bypassButton.setButtonText("Bypass");
    m_bypassButton.onClick = [this]() { onBypassClicked(); };
    m_bypassButton.setEnabled(false);  // Disabled until preview starts
    addAndMakeVisible(m_bypassButton);

    // Apply button
    m_applyButton.onClick = [this]() { onApplyClicked(); };
    addAndMakeVisible(m_applyButton);

    // Cancel button
    m_cancelButton.onClick = [this]() { onCancelClicked(); };
    addAndMakeVisible(m_cancelButton);

    // Set initial focus to text input
    m_gainInput.setWantsKeyboardFocus(true);

    setSize(450, 230);  // 450px width matches the standard Process-dialog footer layout;
                         // height reduced by 30px reclaimed from the native-title-bar dialog
                         // header (useNativeTitleBar is always true for this dialog, see showDialog())

    // Grab keyboard focus on the primary input once the dialog is shown
    juce::Component::SafePointer<GainDialog> safeThis(this);
    juce::MessageManager::callAsync([safeThis]()
    {
        if (safeThis != nullptr)
            safeThis->m_gainInput.grabKeyboardFocus();
    });
}

bool GainDialog::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::returnKey)
    {
        if (getValidatedGain().has_value())
        {
            onApplyClicked();
            return true;
        }
    }
    else if (key == juce::KeyPress::escapeKey)
    {
        onCancelClicked();
        return true;
    }

    return false;
}

std::optional<float> GainDialog::showDialog(AudioEngine* audioEngine, AudioBufferManager* bufferManager, int64_t selectionStart, int64_t selectionEnd)
{
    GainDialog dialog(audioEngine, bufferManager, selectionStart, selectionEnd);  // Stack allocation - no memory leak

    juce::DialogWindow::LaunchOptions options;
    options.content.setNonOwned(&dialog);  // Use setNonOwned for stack object
    options.dialogTitle = "Apply Gain";
    options.dialogBackgroundColour = waveedit::ThemeManager::getInstance().getCurrent().panel;
    options.escapeKeyTriggersCloseButton = false;
    options.useNativeTitleBar = true;
    options.resizable = false;
    options.componentToCentreAround = nullptr;

    #if JUCE_MODAL_LOOPS_PERMITTED
        // Show modal dialog and wait for result
        int result = options.runModal();

        // Ensure preview is disabled when dialog closes
        dialog.disablePreview();

        // Return the gain value only if Apply was clicked (result == 1)
        return (result == 1) ? dialog.m_result : std::nullopt;
    #else
        jassertfalse; // Modal loops required for this dialog
        return std::nullopt;
    #endif
}

void GainDialog::paint(juce::Graphics& g)
{
    const auto& theme = waveedit::ThemeManager::getInstance().getCurrent();
    g.fillAll(theme.panel);

    g.setColour(theme.border);
    g.drawRect(getLocalBounds(), 1);
}

void GainDialog::resized()
{
    auto area = getLocalBounds().reduced(waveedit::ui::kDialogPadding);

    // Title: the native OS title bar already shows "Apply Gain", so when it's
    // present, skip the in-content duplicate label and reclaim its space.
    bool nativeTitleBar = false;
    if (auto* topLevel = findParentComponentOfClass<juce::TopLevelWindow>())
        nativeTitleBar = topLevel->isUsingNativeTitleBar();
    m_titleLabel.setVisible(!nativeTitleBar);
    if (!nativeTitleBar)
        m_titleLabel.setBounds(area.removeFromTop(30));
    area.removeFromTop(waveedit::ui::kSectionGap); // Spacing

    // Gain input row (text field)
    auto inputRow = area.removeFromTop(30);
    m_gainLabel.setBounds(inputRow.removeFromLeft(80));
    inputRow.removeFromLeft(waveedit::ui::kSectionGap); // Spacing
    m_gainInput.setBounds(inputRow);

    area.removeFromTop(waveedit::ui::kSectionGap); // Spacing

    // Gain slider row
    auto sliderRow = area.removeFromTop(40);
    m_gainSlider.setBounds(sliderRow.removeFromTop(25));
    m_gainValueLabel.setBounds(sliderRow);

    // Buttons (bottom) - standardized §6.8 layout (40px, bottom-anchored)
    area.removeFromTop(area.getHeight() - 40); // Push to bottom
    auto buttonRow = area.removeFromTop(40);
    const int buttonWidth = waveedit::ui::kButtonWidth;
    const int buttonSpacing = waveedit::ui::kButtonGap;

    // Left side: Preview, Bypass, and Loop toggle
    m_previewButton.setBounds(buttonRow.removeFromLeft(buttonWidth));
    buttonRow.removeFromLeft(buttonSpacing);
    m_bypassButton.setBounds(buttonRow.removeFromLeft(waveedit::ui::kButtonWidthNarrow));  // Slightly narrower for bypass
    buttonRow.removeFromLeft(buttonSpacing);
    m_loopCheckbox.setBounds(buttonRow.removeFromLeft(60));  // Reduced width for just "Loop"
    buttonRow.removeFromLeft(buttonSpacing);

    // Right side: Cancel and Apply buttons
    m_applyButton.setBounds(buttonRow.removeFromRight(buttonWidth));
    buttonRow.removeFromRight(buttonSpacing);
    m_cancelButton.setBounds(buttonRow.removeFromRight(buttonWidth));
}

std::optional<float> GainDialog::getValidatedGain() const
{
    auto text = m_gainInput.getText().trim();

    if (text.isEmpty())
    {
        return std::nullopt;
    }

    try
    {
        size_t pos = 0;
        float value = std::stof(text.toStdString(), &pos);

        // Check if entire string was parsed
        if (pos != text.toStdString().length())
        {
            return std::nullopt;  // Partial parse - invalid input
        }

        // H18: std::stof("NaN") returns NaN and NaN comparisons are always false,
        // so the range check below would pass silently. Guard first.
        if (!std::isfinite(value))
        {
            return std::nullopt;  // NaN / Inf is not a valid gain
        }

        // Validate reasonable gain range (-100dB to +100dB)
        // Prevents equipment damage and hearing damage from extreme values
        if (value < -100.0f || value > 100.0f)
        {
            return std::nullopt;  // Out of reasonable range
        }

        return value;
    }
    catch (const std::invalid_argument&)
    {
        return std::nullopt;  // Invalid number format
    }
    catch (const std::out_of_range&)
    {
        return std::nullopt;  // Number too large for float
    }
}

void GainDialog::onApplyClicked()
{
    auto gain = getValidatedGain();

    if (!gain.has_value())
    {
        // Show validation error
        juce::AlertWindow::showMessageBoxAsync(
            juce::AlertWindow::WarningIcon,
            "Invalid Input",
            "Please enter a valid numeric gain value in dB.\n\n"
            "Valid range: -100.0 to +100.0 dB\n"
            "Example: -6.0 or 3.5",
            "OK"
        );
        return;
    }

    // Disable preview before applying (cleanup)
    disablePreview();

    m_result = gain;

    // Close the dialog
    if (auto* parent = findParentComponentOfClass<juce::DialogWindow>())
    {
        parent->exitModalState(1);
    }
}

void GainDialog::onCancelClicked()
{
    // Disable preview before closing
    disablePreview();

    m_result = std::nullopt;

    // Close the dialog
    if (auto* parent = findParentComponentOfClass<juce::DialogWindow>())
    {
        parent->exitModalState(0);
    }
}

void GainDialog::onPreviewClicked()
{
    if (!m_audioEngine)
    {
        return;  // No audio engine available
    }

    // Toggle behavior: if preview is playing, stop it
    if (m_isPreviewPlaying && m_audioEngine->isPlaying())
    {
        stopPreviewPlayback();
        return;
    }

    // Get current gain value
    auto gain = getValidatedGain();
    if (!gain.has_value())
    {
        juce::AlertWindow::showMessageBoxAsync(
            juce::AlertWindow::WarningIcon,
            "Invalid Gain Value",
            "Please enter a valid gain value before previewing.",
            "OK"
        );
        return;
    }

    m_isPreviewActive = true;

    // Configure the effect, then hand the selection/loop/transport setup to the
    // shared engine helper (it falls back to the whole buffer if there is no
    // selection, and always wires loop points + setLooping together).
    m_audioEngine->setPreviewMode(PreviewMode::REALTIME_DSP);
    m_audioEngine->setGainPreview(gain.value(), true);
    m_audioEngine->startSelectionPreview(m_selectionStart, m_selectionEnd,
                                         m_loopCheckbox.getToggleState());

    // Update button state for toggle
    m_isPreviewPlaying = true;
    m_previewButton.setButtonText("Stop Preview");
    m_previewButton.setColour(juce::TextButton::buttonColourId, waveedit::ui::colour(waveedit::ui::kButtonPreviewActive));

    // Enable bypass button now that preview is active
    m_bypassButton.setEnabled(true);
}

void GainDialog::onSliderValueChanged()
{
    // Update text input to match slider
    float value = static_cast<float>(m_gainSlider.getValue());
    m_gainInput.setText(juce::String(value, 1), juce::dontSendNotification);

    // Update value label
    m_gainValueLabel.setText(juce::String(value, 1) + " dB", juce::dontSendNotification);

    // Update preview in real-time if preview is active
    if (m_isPreviewActive && m_audioEngine)
    {
        PreviewMode currentMode = m_audioEngine->getPreviewMode();

        if (currentMode == PreviewMode::REALTIME_DSP)
        {
            // Real-time DSP mode - just update the gain parameter
            m_audioEngine->setGainPreview(value, true);
        }
        else if (currentMode == PreviewMode::OFFLINE_BUFFER && m_bufferManager &&
                 m_selectionEnd > m_selectionStart)
        {
            // OFFLINE_BUFFER mode with selection - need to re-render the preview buffer
            bool wasPlaying = m_audioEngine->isPlaying();
            double currentPos = m_audioEngine->getCurrentPosition();

            // Extract and process the selection with new gain value
            int64_t numSamples = m_selectionEnd - m_selectionStart;
            juce::AudioBuffer<float> selectionBuffer = m_bufferManager->getAudioRange(m_selectionStart, numSamples);

            float gainLinear = juce::Decibels::decibelsToGain(value);
            selectionBuffer.applyGain(gainLinear);

            // Update preview selection offset
            m_audioEngine->setPreviewSelectionOffset(m_selectionStart);

            // Reload the preview buffer
            m_audioEngine->loadPreviewBuffer(selectionBuffer,
                                            m_bufferManager->getSampleRate(),
                                            m_bufferManager->getNumChannels());

            // Restore loop points in preview buffer coordinates if looping is enabled
            if (m_loopCheckbox.getToggleState())
            {
                double selectionLengthSec = numSamples / m_bufferManager->getSampleRate();
                m_audioEngine->setLoopPoints(0.0, selectionLengthSec);
            }

            // Restore playback state
            if (wasPlaying)
            {
                m_audioEngine->setPosition(currentPos);
                m_audioEngine->play();
            }
        }
    }
}

void GainDialog::disablePreview()
{
    if (m_audioEngine && m_isPreviewActive)
    {
        // Shared teardown: stops playback, clears loop state, disables every
        // preview effect, and clears bypass. The next preview re-establishes all
        // of it via startSelectionPreview(), so nothing needs to be preserved.
        m_audioEngine->stopSelectionPreview();
        m_isPreviewActive = false;
    }

    // Reset bypass button state
    m_bypassButton.setEnabled(false);
    m_bypassButton.setButtonText("Bypass");
    m_bypassButton.setColour(juce::TextButton::buttonColourId, getLookAndFeel().findColour(juce::TextButton::buttonColourId));
}

void GainDialog::onBypassClicked()
{
    if (!m_audioEngine || !m_isPreviewActive)
    {
        return;  // Bypass only works when preview is active
    }

    // Toggle bypass state
    bool newBypassState = !m_audioEngine->isPreviewBypassed();
    m_audioEngine->setPreviewBypassed(newBypassState);

    // Save bypass state for persistence across dialog reopens (Phase 6 finalization)
    s_lastBypassState = newBypassState;

    // Update button visual state
    // H5 FIX: bypass-active colour follows the active theme's warning token
    // (was a fixed 0xffff8c00 orange). Read at click-time, matching
    // PluginChainPanel.cpp's updateBypassButtonAppearance() pattern.
    if (newBypassState)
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
        m_bypassButton.setColour(juce::TextButton::buttonColourId, getLookAndFeel().findColour(juce::TextButton::buttonColourId));
        m_bypassButton.setColour(juce::TextButton::textColourOffId, getLookAndFeel().findColour(juce::TextButton::textColourOffId));
    }
}

void GainDialog::stopPreviewPlayback()
{
    // Shared by the Preview button and the PreviewStopWatcher.
    m_audioEngine->stopSelectionPreview();
    m_isPreviewPlaying = false;
    m_isPreviewActive = false;
    m_previewButton.setButtonText("Preview");
    m_previewButton.setColour(juce::TextButton::buttonColourId, getLookAndFeel().findColour(juce::TextButton::buttonColourId));

    // Disable bypass button when preview stops
    m_bypassButton.setEnabled(false);
    m_bypassButton.setButtonText("Bypass");
    m_bypassButton.setColour(juce::TextButton::buttonColourId, getLookAndFeel().findColour(juce::TextButton::buttonColourId));
}

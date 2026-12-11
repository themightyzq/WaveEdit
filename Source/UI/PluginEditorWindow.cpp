/*
  ==============================================================================

    PluginEditorWindow.cpp
    WaveEdit - Professional Audio Editor
    Copyright (C) 2025 ZQ SFX

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

  ==============================================================================
*/

#include "PluginEditorWindow.h"

#include "../Plugins/PluginChain.h"
#include "../Plugins/PluginChainNode.h"
#include "ThemeManager.h"

// Static member initialization
juce::Array<PluginEditorWindow*> PluginEditorWindow::s_openWindows;

namespace
{
    PluginEditorWindow::OpenLanesHandler   g_openLanesHandler;
    PluginEditorWindow::ArmParameterHandler g_armHandler;
    PluginEditorWindow::IsArmedQuery       g_isArmedQuery;
}

void PluginEditorWindow::setAutomationHandlers(OpenLanesHandler openLanes,
                                               ArmParameterHandler toggleArm,
                                               IsArmedQuery isArmed)
{
    g_openLanesHandler = std::move(openLanes);
    g_armHandler       = std::move(toggleArm);
    g_isArmedQuery     = std::move(isArmed);
}

//==============================================================================
// ContentComponent
//==============================================================================

PluginEditorWindow::ContentComponent::ContentComponent(
    PluginEditorWindow& owner,
    std::unique_ptr<juce::AudioProcessorEditor> editor)
    : m_owner(owner), m_editor(std::move(editor))
{
    // Bypass toggle button
    m_bypassButton.setButtonText("Bypass");
    m_bypassButton.setTooltip("Bypass this plugin (audio passes through unchanged)");
    m_bypassButton.onClick = [this]()
    {
        if (m_owner.m_node != nullptr)
        {
            m_owner.m_node->setBypassed(m_bypassButton.getToggleState());
        }
    };
    addAndMakeVisible(m_bypassButton);

    // Automation menu button (Phase 4 UI surface + Phase 5)
    m_automationButton.setButtonText("Automation");
    m_automationButton.setTooltip("Arm parameters for automation recording, "
                                  "or open the Automation Lanes panel");
    m_automationButton.onClick = [this]() { showAutomationMenu(); };
    addAndMakeVisible(m_automationButton);

    // Latency label
    m_latencyLabel.setColour(juce::Label::textColourId,
        waveedit::ThemeManager::getInstance().getCurrent().textMuted);
    m_latencyLabel.setFont(juce::FontOptions(11.0f));
    addAndMakeVisible(m_latencyLabel);

    // Add the editor
    if (m_editor != nullptr)
    {
        addAndMakeVisible(m_editor.get());
    }

    // Update initial state
    updateBypassState();

    // Size from the editor's own size; fitToEditor() keeps following it.
    if (m_editor != nullptr)
        fitToEditor();
    else
        setSize(400, 300);
}

bool PluginEditorWindow::ContentComponent::isEditorResizable() const
{
    return m_editor != nullptr && m_editor->isResizable();
}

void PluginEditorWindow::ContentComponent::fitToEditor()
{
    if (m_editor == nullptr)
        return;

    const juce::ScopedValueSetter<bool> guard(m_fittingToEditor, true);
    setSize(juce::jmax(kMinWidth, m_editor->getWidth()),
            kToolbarHeight + m_editor->getHeight());
    // The DocumentWindow was given this component with resizeToFitContent,
    // so the window follows this size.
}

juce::Rectangle<int> PluginEditorWindow::ContentComponent::editorArea() const
{
    auto area = getLocalBounds().withTrimmedTop(kToolbarHeight);
    if (m_editor == nullptr || isEditorResizable())
        return area;

    // A fixed-size editor keeps its own size: centre it horizontally when the
    // window is wider (the toolbar needs kMinWidth), top-aligned.
    const int w = m_editor->getWidth();
    return { area.getX() + juce::jmax(0, (area.getWidth() - w) / 2), area.getY(),
             w, m_editor->getHeight() };
}

void PluginEditorWindow::ContentComponent::childBoundsChanged(juce::Component* child)
{
    // Plugins often resize their own view after it opens -- e.g. a first size
    // reported in Retina pixels, corrected once the view is attached, or a
    // GUI-size setting. Follow it, so the window never stays at a stale size
    // with an unpainted area beside the plugin.
    if (child == m_editor.get() && ! m_fittingToEditor)
        fitToEditor();
}

PluginEditorWindow::ContentComponent::~ContentComponent()
{
    m_editor = nullptr;
}

void PluginEditorWindow::ContentComponent::paint(juce::Graphics& g)
{
    const auto& theme = waveedit::ThemeManager::getInstance().getCurrent();

    // Area around a fixed-size editor (window wider than the plugin, for the
    // toolbar): paint it rather than leaving it undefined.
    g.fillAll(theme.panel);

    // Toolbar background
    g.setColour(theme.panelAlternate);
    g.fillRect(0, 0, getWidth(), kToolbarHeight);

    // Separator line
    g.setColour(theme.border);
    g.drawHorizontalLine(kToolbarHeight - 1, 0.0f, static_cast<float>(getWidth()));
}

void PluginEditorWindow::ContentComponent::resized()
{
    auto bounds = getLocalBounds();

    // Toolbar area
    auto toolbar = bounds.removeFromTop(kToolbarHeight).reduced(4, 2);
    m_bypassButton.setBounds(toolbar.removeFromLeft(80));
    toolbar.removeFromLeft(6);
    m_automationButton.setBounds(toolbar.removeFromLeft(100));
    m_latencyLabel.setBounds(toolbar.removeFromRight(150));

    // A resizable editor fills the rest; a fixed-size one keeps its own size.
    // Forcing a fixed-size plugin view to another size leaves part of it
    // unpainted (or drawn at the wrong scale) -- that is how Analog Obsession
    // plugins showed a magenta area beside a half-size GUI.
    if (m_editor != nullptr)
    {
        const juce::ScopedValueSetter<bool> guard(m_fittingToEditor, true);
        if (isEditorResizable())
            m_editor->setBounds(bounds);
        else
            m_editor->setTopLeftPosition(editorArea().getPosition());
    }
}

void PluginEditorWindow::ContentComponent::showAutomationMenu()
{
    auto* node = m_owner.m_node;
    if (node == nullptr)
        return;

    juce::PopupMenu menu;

    const bool haveOpen = static_cast<bool>(g_openLanesHandler);
    menu.addItem(1, "Open Automation Lanes Panel", haveOpen);

    auto* plugin = node->getPlugin();
    if (plugin == nullptr)
    {
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&m_automationButton),
                           [](int) {});
        return;
    }

    const auto& parameters = plugin->getParameters();
    const bool haveArm    = static_cast<bool>(g_armHandler);
    const bool haveQuery  = static_cast<bool>(g_isArmedQuery);

    if (parameters.size() > 0)
    {
        menu.addSeparator();
        menu.addSectionHeader("Record this parameter");

        for (int i = 0; i < parameters.size(); ++i)
        {
            auto* param = parameters[i];
            if (param == nullptr) continue;

            juce::String label = param->getName(64);
            if (label.isEmpty())
                label = "Param " + juce::String(i);

            const bool armed = haveQuery ? g_isArmedQuery(node, i) : false;
            menu.addItem(1000 + i, label, haveArm, armed);
        }
    }
    else
    {
        menu.addSeparator();
        menu.addItem(0, "(plugin reports no automatable parameters)", false);
    }

    juce::Component::SafePointer<ContentComponent> safeThis(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&m_automationButton),
        [safeThis](int result)
        {
            if (safeThis == nullptr || result == 0)
                return;
            auto* liveNode = safeThis->m_owner.m_node;
            if (liveNode == nullptr)
                return;
            if (result == 1)
            {
                if (g_openLanesHandler)
                    g_openLanesHandler(liveNode, -1);
                return;
            }
            const int paramIndex = result - 1000;
            if (paramIndex >= 0 && g_armHandler)
                g_armHandler(liveNode, paramIndex);
        });
}

void PluginEditorWindow::ContentComponent::updateBypassState()
{
    if (m_owner.m_node != nullptr)
    {
        m_bypassButton.setToggleState(m_owner.m_node->isBypassed(), juce::dontSendNotification);

        int latency = m_owner.m_node->getLatencySamples();
        if (latency > 0)
        {
            m_latencyLabel.setText("Latency: " + juce::String(latency) + " samples",
                                    juce::dontSendNotification);
        }
        else
        {
            m_latencyLabel.setText("", juce::dontSendNotification);
        }
    }
}

//==============================================================================
// PluginEditorWindow
//==============================================================================

PluginEditorWindow::PluginEditorWindow(PluginChainNode* node,
                                       juce::ApplicationCommandManager* commandManager)
    : juce::DocumentWindow(
          node != nullptr ? node->getName() : "Plugin Editor",
          waveedit::ThemeManager::getInstance().getCurrent().background,
          juce::DocumentWindow::allButtons),
      m_node(node),
      m_commandManager(commandManager),
      m_mainCommandTarget(nullptr)
{
    jassert(m_node != nullptr);

    // Set up keyboard shortcut routing to main application
    if (m_commandManager != nullptr)
    {
        addKeyListener(m_commandManager->getKeyMappings());
        m_mainCommandTarget = m_commandManager->getFirstCommandTarget(0);
    }

    // Create the editor
    std::unique_ptr<juce::AudioProcessorEditor> editor;
    if (m_node->hasEditor())
    {
        editor = m_node->createEditor();
    }

    // If no custom editor, create a generic one
    if (editor == nullptr)
    {
        auto* plugin = m_node->getPlugin();
        if (plugin != nullptr)
        {
            editor = std::make_unique<juce::GenericAudioProcessorEditor>(*plugin);
        }
    }

    // Create content component
    m_content = new ContentComponent(*this, std::move(editor));
    setContentOwned(m_content, true);

    // Only plugins that can be resized get a resizable window; dragging a
    // fixed-size plugin's window bigger would just add empty space.
    setResizable(m_content->isEditorResizable(), m_content->isEditorResizable());
    setUsingNativeTitleBar(true);
    centreWithSize(getWidth(), getHeight());

    // Register this window
    s_openWindows.add(this);
}

PluginEditorWindow::~PluginEditorWindow()
{
    // Clean up the key listener
    if (m_commandManager != nullptr)
        removeKeyListener(m_commandManager->getKeyMappings());

    s_openWindows.removeFirstMatchingValue(this);
}

void PluginEditorWindow::updateBypassState()
{
    if (m_content != nullptr)
    {
        m_content->updateBypassState();
    }
}

void PluginEditorWindow::closeButtonPressed()
{
    delete this;
}

//==============================================================================
// ApplicationCommandTarget overrides

juce::ApplicationCommandTarget* PluginEditorWindow::getNextCommandTarget()
{
    // Chain to MainComponent so it can handle all commands
    return m_mainCommandTarget;
}

void PluginEditorWindow::getAllCommands(juce::Array<juce::CommandID>& commands)
{
    // We don't define our own commands - they're all in MainComponent
    juce::ignoreUnused(commands);
}

void PluginEditorWindow::getCommandInfo(juce::CommandID /*commandID*/, juce::ApplicationCommandInfo& /*result*/)
{
    // We don't define command info - MainComponent does
}

bool PluginEditorWindow::perform(const InvocationInfo& /*info*/)
{
    // We don't handle any commands ourselves
    // Return false so JUCE calls getNextCommandTarget() and tries MainComponent
    return false;
}

//==============================================================================
// Static methods

PluginEditorWindow* PluginEditorWindow::showForNode(PluginChainNode* node,
                                                     juce::ApplicationCommandManager* commandManager)
{
    // Install the chain's node-removal hook once, lazily, on first use. A node
    // can only acquire an editor window via this method, so installing here
    // guarantees the hook is live before any node a window depends on could be
    // removed -- closing the window before its raw node pointer can dangle
    // (delayed-deletion UAF). Message thread only; keeps PluginChain UI-agnostic.
    static const bool hookInstalled = []
    {
        PluginChain::setNodeRemovalHook([](PluginChainNode* removedNode)
        {
            PluginEditorWindow::closeForNode(removedNode);
        });
        return true;
    }();
    juce::ignoreUnused(hookInstalled);

    if (node == nullptr)
    {
        return nullptr;
    }

    // Check if already open
    for (auto* window : s_openWindows)
    {
        if (window->isForNode(node))
        {
            window->toFront(true);
            return window;
        }
    }

    // Create new window
    auto* window = new PluginEditorWindow(node, commandManager);
    window->setVisible(true);
    return window;
}

void PluginEditorWindow::closeAll()
{
    // Copy array since deletion modifies it
    auto windows = s_openWindows;
    for (auto* window : windows)
    {
        delete window;
    }
}

void PluginEditorWindow::closeForNode(PluginChainNode* node)
{
    for (int i = s_openWindows.size() - 1; i >= 0; --i)
    {
        if (s_openWindows[i]->isForNode(node))
        {
            delete s_openWindows[i];
            return;
        }
    }
}

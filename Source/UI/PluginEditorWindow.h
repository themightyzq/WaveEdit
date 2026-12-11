/*
  ==============================================================================

    PluginEditorWindow.h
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
#include <juce_audio_processors/juce_audio_processors.h>
#include "../Plugins/PluginChainNode.h"

/**
 * Window for hosting a native VST3/AU plugin editor.
 *
 * Features:
 * - Hosts the plugin's native UI (or generic fallback)
 * - Bypass toggle button in title bar
 * - Window position persistence (optional)
 * - Closes cleanly when chain is modified
 * - Routes keyboard shortcuts to main application
 *
 * Threading: All operations on message thread.
 */
class PluginEditorWindow : public juce::DocumentWindow,
                           public juce::ApplicationCommandTarget
{
public:
    /**
     * Create a plugin editor window.
     * @param node The plugin chain node to edit
     * @param commandManager The application command manager for shortcut routing
     */
    explicit PluginEditorWindow(PluginChainNode* node,
                                juce::ApplicationCommandManager* commandManager = nullptr);

    /**
     * Destructor.
     */
    ~PluginEditorWindow() override;

    /**
     * Get the plugin node being edited.
     */
    PluginChainNode* getNode() const { return m_node; }

    /**
     * Check if this window is for a specific node.
     */
    bool isForNode(PluginChainNode* node) const { return m_node == node; }

    /**
     * Update bypass button state to match node.
     */
    void updateBypassState();

    //==============================================================================
    // DocumentWindow overrides
    void closeButtonPressed() override;

    //==============================================================================
    // ApplicationCommandTarget overrides - route shortcuts to main window
    juce::ApplicationCommandTarget* getNextCommandTarget() override;
    void getAllCommands(juce::Array<juce::CommandID>& commands) override;
    void getCommandInfo(juce::CommandID commandID, juce::ApplicationCommandInfo& result) override;
    bool perform(const InvocationInfo& info) override;

    /**
     * Static method to show a plugin editor window.
     * If a window for this node already exists, brings it to front.
     * @param node The plugin chain node to edit
     * @param commandManager The application command manager for shortcut routing
     * @return The editor window (may be existing or new)
     */
    static PluginEditorWindow* showForNode(PluginChainNode* node,
                                           juce::ApplicationCommandManager* commandManager = nullptr);

    /**
     * Close all open plugin editor windows.
     */
    static void closeAll();

    /**
     * Close the editor window for a specific node.
     * @param node The node whose editor to close
     */
    static void closeForNode(PluginChainNode* node);

    //==============================================================================
    // Plugin Parameter Automation hooks (Phase 4 UI surface + Phase 5)
    //
    // The application installs these once at startup; the editor toolbar's
    // "Automation" button calls into them. Empty defaults make the button
    // inert when no host has wired the hooks (e.g. unit tests).

    /** Opens the document's Automation Lanes panel. */
    using OpenLanesHandler   = std::function<void(PluginChainNode* node, int parameterIndex)>;

    /** Toggles record-arm for a single (node, parameter). Idempotent. */
    using ArmParameterHandler = std::function<void(PluginChainNode* node, int parameterIndex)>;

    /** Returns true iff the (node, parameter) is currently armed. */
    using IsArmedQuery        = std::function<bool(PluginChainNode* node, int parameterIndex)>;

    static void setAutomationHandlers(OpenLanesHandler openLanes,
                                      ArmParameterHandler toggleArm,
                                      IsArmedQuery isArmed);

private:
    //==============================================================================
    /**
     * Content component that hosts the editor and bypass button.
     */
    class ContentComponent : public juce::Component
    {
    public:
        ContentComponent(PluginEditorWindow& owner, std::unique_ptr<juce::AudioProcessorEditor> editor);
        ~ContentComponent() override;

        void paint(juce::Graphics& g) override;
        void resized() override;

        /** Follow the plugin's own resizes (see .cpp). */
        void childBoundsChanged(juce::Component* child) override;

        void updateBypassState();

        /** True if the hosted editor can be resized by the host. */
        bool isEditorResizable() const;

    private:
        void showAutomationMenu();

        /** Size this component to the toolbar plus the editor's own size. */
        void fitToEditor();

        /** Where the editor goes: below the toolbar, centred if narrower. */
        juce::Rectangle<int> editorArea() const;

        bool m_fittingToEditor = false;
        static const int kMinWidth = 300;   // room for the toolbar

        PluginEditorWindow& m_owner;
        std::unique_ptr<juce::AudioProcessorEditor> m_editor;
        juce::ToggleButton m_bypassButton;
        juce::TextButton m_automationButton;
        juce::Label m_latencyLabel;

        static const int kToolbarHeight = 28;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ContentComponent)
    };

    //==============================================================================
    PluginChainNode* m_node;
    ContentComponent* m_content = nullptr;

    // Command routing
    juce::ApplicationCommandManager* m_commandManager = nullptr;
    juce::ApplicationCommandTarget* m_mainCommandTarget = nullptr;

    // Static registry of open windows
    static juce::Array<PluginEditorWindow*> s_openWindows;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginEditorWindow)
};

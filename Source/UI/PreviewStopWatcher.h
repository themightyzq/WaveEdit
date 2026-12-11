/*
  ==============================================================================

    PreviewStopWatcher.h
    WaveEdit - Professional Audio Editor
    Copyright (C) 2025 ZQ SFX

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

  ==============================================================================
*/

#pragma once

#include <juce_events/juce_events.h>
#include <functional>

/**
 * Keeps a processing dialog's Preview state in step with the audio engine.
 *
 * A preview can stop without the dialog's Preview button: a non-looping
 * preview reaches its end, or the user presses Space / uses the transport.
 * Dialogs did not notice, so their button stayed on "Stop Preview" and the
 * engine stayed in preview mode (Space then played the selection looped with
 * the preview effect still on). While the dialog is open this checks a few
 * times a second; when the dialog thinks it is previewing but the engine is
 * no longer playing, it calls the dialog's own stop routine, which resets the
 * button and takes the engine out of preview mode.
 *
 * Declare it as the dialog's LAST member, so it is destroyed (and stopped)
 * before anything its callbacks use.
 */
class PreviewStopWatcher : private juce::Timer
{
public:
    /** True while the dialog believes its preview is running. */
    std::function<bool()> isPreviewActive;
    /** True while the engine is actually playing. */
    std::function<bool()> isEnginePlaying;
    /** The dialog's own stop routine (button, bypass, engine teardown). */
    std::function<void()> onStoppedElsewhere;

    /** Start watching (call once the callbacks are set, e.g. in the constructor). */
    void start(int intervalMs = 100) { startTimer(intervalMs); }

    ~PreviewStopWatcher() override { stopTimer(); }

private:
    void timerCallback() override
    {
        if (isPreviewActive && isEnginePlaying && onStoppedElsewhere
            && isPreviewActive() && ! isEnginePlaying())
            onStoppedElsewhere();
    }
};

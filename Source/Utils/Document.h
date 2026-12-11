/*
  ==============================================================================

    WaveEdit - Professional Audio Editor
    Copyright (C) 2025 ZQ SFX

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <https://www.gnu.org/licenses/>.

  ==============================================================================
*/

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "../Audio/AudioEngine.h"
#include "../Audio/AudioBufferManager.h"
#include "../UI/WaveformDisplay.h"
#include "../UI/TransportControls.h"
#include "RegionManager.h"
#include "../UI/RegionDisplay.h"
#include "MarkerManager.h"
#include "../UI/MarkerDisplay.h"
#include "BWFMetadata.h"
#include "iXMLMetadata.h"
#include "SamplerLoops.h"
#include "../Automation/AutomationManager.h"
#include "../Audio/AudioFileManager.h"

/**
 * Document class represents a single audio file with all associated state.
 *
 * This class encapsulates everything needed for editing one audio file:
 * - Audio engine for playback and recording
 * - Buffer manager for audio data
 * - Waveform display for visualization
 * - Transport controls for playback UI
 * - Undo manager for edit history
 * - Modified flag for save prompts
 * - Playback position and selection state
 *
 * Each Document instance is independent, allowing multiple files to be
 * open simultaneously with separate undo histories, selections, and playback states.
 *
 * Thread Safety: All methods must be called from the message thread only.
 */
class Document : private juce::ChangeListener
{
public:
    /**
     * Creates a new document.
     *
     * @param file The audio file to load (may be invalid for new/empty documents)
     * @param sharedDevice The application's audio device manager. When given,
     *        the document plays through it (attached only while it is the
     *        active tab, see DocumentManager) instead of opening a device of
     *        its own. Null (tests, standalone use) opens its own device.
     */
    explicit Document(const juce::File& file = juce::File(),
                      juce::AudioDeviceManager* sharedDevice = nullptr);

    /**
     * Destructor. Ensures audio engine is properly closed.
     */
    ~Document() override;

    //==============================================================================
    // File Information

    /**
     * Gets the filename without path or extension.
     *
     * @return Filename string (e.g., "myfile" from "/path/to/myfile.wav")
     */
    juce::String getFilename() const;

    /**
     * Gets the full file path.
     *
     * @return File object representing the document's file
     */
    juce::File getFile() const { return m_file; }

    /**
     * Sets the file path (used when saving to a new location).
     *
     * @param file The new file path
     */
    void setFile(const juce::File& file);

    /**
     * Checks if this document has unsaved changes.
     *
     * @return true if modified since last save, false otherwise
     */
    bool isModified() const { return m_isModified; }

    /**
     * Sets the modified flag.
     * Typically set to true after edits, false after saves.
     *
     * @param modified The new modified state
     */
    void setModified(bool modified);

    /**
     * Checks if a file is loaded in this document.
     *
     * @return true if a valid audio file is loaded, false for empty documents
     */
    bool hasFile() const { return m_file.existsAsFile(); }

    //==============================================================================
    // Audio Engine Access

    /**
     * Gets the audio engine for this document.
     * The engine handles playback, recording, and audio I/O.
     *
     * @return Reference to the document's AudioEngine
     */
    AudioEngine& getAudioEngine() { return m_audioEngine; }
    const AudioEngine& getAudioEngine() const { return m_audioEngine; }

    /**
     * Gets the buffer manager for this document.
     * The buffer manager holds the audio data and handles conversions.
     *
     * @return Reference to the document's AudioBufferManager
     */
    AudioBufferManager& getBufferManager() { return m_bufferManager; }
    const AudioBufferManager& getBufferManager() const { return m_bufferManager; }

    /**
     * Gets the waveform display component for this document.
     * The waveform displays the audio visually and handles selection.
     *
     * @return Reference to the document's WaveformDisplay
     */
    WaveformDisplay& getWaveformDisplay() { return m_waveformDisplay; }
    const WaveformDisplay& getWaveformDisplay() const { return m_waveformDisplay; }

    /**
     * Gets the transport controls component for this document.
     * The transport provides play/pause/stop/loop buttons.
     *
     * @return Reference to the document's TransportControls
     */
    TransportControls& getTransportControls() { return m_transportControls; }
    const TransportControls& getTransportControls() const { return m_transportControls; }

    /**
     * Gets the undo manager for this document.
     * Each document has independent undo history (up to 100 levels,
     * bounded by a memory budget -- see UndoActions/UndoMemoryBudget.h).
     *
     * @return Reference to the document's UndoManager
     */
    juce::UndoManager& getUndoManager() { return m_undoManager; }
    const juce::UndoManager& getUndoManager() const { return m_undoManager; }

    /**
     * Gets the region manager for this document.
     * The region manager tracks named regions/markers in the audio.
     *
     * @return Reference to the document's RegionManager
     */
    RegionManager& getRegionManager() { return m_regionManager; }
    const RegionManager& getRegionManager() const { return m_regionManager; }

    /**
     * Gets the region display component for this document.
     * The region display shows colored bars above the waveform.
     *
     * @return Reference to the document's RegionDisplay
     */
    RegionDisplay& getRegionDisplay() { return m_regionDisplay; }
    const RegionDisplay& getRegionDisplay() const { return m_regionDisplay; }

    /**
     * Gets the marker manager for this document.
     * The marker manager tracks single-point markers in the audio.
     *
     * @return Reference to the document's MarkerManager
     */
    MarkerManager& getMarkerManager() { return m_markerManager; }
    const MarkerManager& getMarkerManager() const { return m_markerManager; }

    /**
     * Gets the marker display component for this document.
     * The marker display shows vertical lines with labels on the waveform.
     *
     * @return Reference to the document's MarkerDisplay
     */
    MarkerDisplay& getMarkerDisplay() { return m_markerDisplay; }
    const MarkerDisplay& getMarkerDisplay() const { return m_markerDisplay; }

    /** Gets the automation manager for this document. */
    AutomationManager& getAutomationManager() { return m_automationManager; }
    const AutomationManager& getAutomationManager() const { return m_automationManager; }

    /**
     * Gets the BWF metadata for this document.
     * BWF (Broadcast Wave Format) metadata includes description, originator,
     * timestamps, and coding history for professional broadcast use.
     *
     * @return Reference to the document's BWFMetadata
     */
    BWFMetadata& getBWFMetadata() { return m_bwfMetadata; }
    const BWFMetadata& getBWFMetadata() const { return m_bwfMetadata; }

    /**
     * Gets the iXML metadata for this document.
     * iXML metadata includes UCS (Universal Category System) fields:
     * Category, Subcategory, Track Title, Project, Tape/Library.
     * Used by SoundMiner, Steinberg, and other professional sound apps.
     *
     * @return Reference to the document's iXMLMetadata
     */
    iXMLMetadata& getiXMLMetadata() { return m_ixmlMetadata; }
    const iXMLMetadata& getiXMLMetadata() const { return m_ixmlMetadata; }

    //==============================================================================
    // State Management

    /**
     * Saves the current playback position for restoration later.
     * Used when switching between documents.
     *
     * @param position The playback position in seconds
     */
    void setPlaybackPosition(double position) { m_savedPlaybackPosition = position; }

    /**
     * Gets the saved playback position.
     *
     * @return The last saved playback position in seconds
     */
    double getPlaybackPosition() const { return m_savedPlaybackPosition; }

    /**
     * Loads an audio file into this document.
     *
     * @param file The audio file to load
     * @return true if load successful, false on error
     */
    bool loadFile(const juce::File& file);

    /**
     * Saves the current audio buffer to a file with BWF metadata.
     *
     * @param file The file to save to
     * @param bitDepth Bit depth (16, 24, or 32) - ignored for compressed formats
     * @param quality Quality setting (0-10) for compressed formats (FLAC/OGG/MP3), ignored for WAV
     * @param targetSampleRate Target sample rate (0 = preserve source, >0 = resample)
     * @return true if save successful, false on error
     */
    bool saveFile(const juce::File& file, int bitDepth, int quality, double targetSampleRate);

    /**
     * Format of the file on disk, for an in-place save (Cmd+S, close, quit).
     * Seeded on load, updated by every successful save. The target rate is
     * non-zero only when the last save converted the rate and the buffer is
     * still at the rate it was converted from.
     */
    int getSaveBitDepth() const { return m_saveBitDepth; }
    int getSaveQuality() const { return m_saveQuality; }
    double getSaveTargetSampleRate() const;

    /**
     * Closes the current file and clears all state.
     */
    void closeFile();

    //==============================================================================
    // Embedded-cue / sidecar reconciliation

    /**
     * True when this document was opened with a markers/regions sidecar that is
     * stale relative to the audio file (the WAV changed outside WaveEdit since
     * the sidecar was written) AND the WAV carries its own embedded cues. The
     * UI should prompt the user which to trust. The sidecar was kept by default
     * (Cancel behavior); call adoptEmbeddedMarkersAndRegions() to switch.
     */
    bool hasSidecarConflict() const { return m_sidecarConflict; }

    /** Clears the sidecar-conflict flag (e.g. after the user keeps the sidecar). */
    void clearSidecarConflict() { m_sidecarConflict = false; }

    /**
     * Replaces the currently loaded markers/regions with the ones embedded in
     * the audio file's cue/adtl chunks, resolving a sidecar conflict in favor of
     * the file. Marks the document modified so the next save updates the sidecar.
     */
    void adoptEmbeddedMarkersAndRegions();

    /**
     * One-shot detector for the "document just became sidecar-required" edit.
     * Returns true exactly once each time the document transitions from
     * fully-embeddable to sidecar-required (a custom color or non-ASCII name was
     * introduced); subsequent calls return false until it becomes embeddable
     * again. The UI uses this to raise the "Companion File Created" warning.
     */
    bool takeSidecarRequirementTransition();

private:
    // File information
    juce::File m_file;
    bool m_isModified;
    int m_saveBitDepth = 24;
    int m_saveQuality = 10;
    double m_saveRateOverride = 0.0;      // rate the last save converted to
    double m_saveRateOverrideBase = 0.0;  // buffer rate it was converted from

    // Audio components (owned by document)
    AudioEngine m_audioEngine;
    AudioBufferManager m_bufferManager;
    WaveformDisplay m_waveformDisplay;
    TransportControls m_transportControls;

    // Edit history
    juce::UndoManager m_undoManager;

    // Region system (Phase 3 Tier 2)
    RegionManager m_regionManager;
    RegionDisplay m_regionDisplay;

    // Marker system (Phase 3.4)
    MarkerManager m_markerManager;
    MarkerDisplay m_markerDisplay;

    // Plugin parameter automation
    AutomationManager m_automationManager;

    // BWF metadata (Phase 4 Tier 1)
    BWFMetadata m_bwfMetadata;

    // iXML metadata (Phase 4 Tier 1 - UCS/SoundMiner compatibility)
    iXMLMetadata m_ixmlMetadata;

    // Saved state (for tab switching)
    double m_savedPlaybackPosition;

    // Markers/regions embedded in the audio file's cue/adtl chunks, captured at
    // load time so a sidecar conflict can be resolved in favor of the file.
    WavCueData m_embeddedCues;
    bool m_sidecarConflict = false;

    // WAV "smpl"/"inst" chunk: everything but the loops (root note, tuning,
    // key range...), written back unchanged on save; and the loops as read,
    // which become sampler-loop regions (SamplerLoops).
    juce::StringPairArray m_samplerHeader;
    juce::Array<SamplerLoops::Loop> m_embeddedSamplerLoops;
    bool m_sidecarRequirementAnnounced = false;

    /** Refresh AutomationRecorder dispatchers when the plugin chain changes. */
    void changeListenerCallback(juce::ChangeBroadcaster* source) override;

    /** Load regions+markers with sidecar/embedded-cue precedence (see .cpp). */
    void loadRegionsAndMarkers(const juce::File& file);

    /** Replace in-memory markers/regions from parsed WAV cue data. */
    void importEmbeddedCues(const WavCueData& cues);

    /**
     * Collect current markers/regions (ASCII-labelled) for cue embedding.
     *
     * @param sampleRateScale Ratio (targetSampleRate / sourceSampleRate) to
     *        apply to every position/length before embedding. Pass 1.0 for a
     *        same-rate save. A Save-As that resamples the buffer must pass
     *        the actual ratio -- the in-memory markers/regions are still
     *        expressed in source-rate samples, but the cues are written
     *        against the just-resampled file, so they need to be rescaled
     *        or every marker/region drifts on reopen.
     */
    void buildCueDataForSave(WavCueData& out, double sampleRateScale = 1.0) const;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Document)
};

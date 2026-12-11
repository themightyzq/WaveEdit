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

#include "Document.h"
#include "../Audio/AudioFileManager.h"
#include "../Automation/AutomationRecorder.h"
#include "../Plugins/PluginChain.h"
#include "SidecarPolicy.h"
#include "UndoActions/UndoMemoryBudget.h"
#include <cmath>

Document::Document(const juce::File& file, juce::AudioDeviceManager* sharedDevice)
    : m_file(file),
      m_isModified(false),
      m_waveformDisplay(m_audioEngine.getFormatManager()),
      m_transportControls(m_audioEngine, m_waveformDisplay),
      m_regionDisplay(m_regionManager),  // Phase 3 Tier 2 - Region system
      m_markerDisplay(m_markerManager),  // Phase 3.4 - Marker system
      m_savedPlaybackPosition(0.0)
{
    // Configure undo manager with transaction limits: up to 100 undo
    // levels, bounded by a memory budget (UndoMemory::maxUnits(), a
    // fraction of physical RAM) so large buffer snapshots can't retain
    // ~100 full copies of a huge file. See UndoMemoryBudget.h.
    m_undoManager.setMaxNumberOfStoredUnits(UndoMemory::maxUnits(), UndoMemory::kMinTransactionsKept);

    // Wire automation manager to audio engine for real-time parameter automation
    m_audioEngine.setAutomationManager(&m_automationManager);

    // Construct AutomationRecorder (Phase 4) — needs the AudioEngine for
    // playback-position queries. Listen on the PluginChain so the
    // recorder's per-plugin dispatchers stay in sync with adds /
    // removes / reorders.
    m_automationManager.setAudioEngine(&m_audioEngine);
    m_audioEngine.getPluginChain().addChangeListener(this);
    if (auto* recorder = m_automationManager.getRecorder())
        recorder->refreshAttachments(m_audioEngine.getPluginChain());

    // Connect WaveformDisplay to RegionManager for region overlay rendering
    m_waveformDisplay.setRegionManager(&m_regionManager);

    // Connect WaveformDisplay to RegionDisplay for zoom/scroll synchronization
    // When the waveform view changes (zoom, scroll), update RegionDisplay's visible range
    m_waveformDisplay.onVisibleRangeChanged = [this](double startTime, double endTime)
    {
        m_regionDisplay.setVisibleRange(startTime, endTime);
        m_regionDisplay.repaint();

        // Also update MarkerDisplay (Phase 3.4)
        m_markerDisplay.setVisibleRange(startTime, endTime);
        m_markerDisplay.repaint();
    };

    // Initialize audio engine. With a shared device the DocumentManager
    // attaches the engine while this is the active tab; otherwise open a
    // device of our own (tests, standalone use).
    if (sharedDevice != nullptr)
    {
        m_audioEngine.useSharedDevice(*sharedDevice);
    }
    else if (!m_audioEngine.initializeAudioDevice())
    {
        juce::Logger::writeToLog("Warning: Failed to initialize audio device for document");
    }
}

Document::~Document()
{
    // First: stop the device callback. The engine is destroyed after its sibling
    // members (m_automationManager is declared after it), and the callback reads
    // the plugin chain and automation lanes even while stopped.
    m_audioEngine.shutdownAudio();

    // Detach plugin-chain listener before tearing down so the
    // AutomationRecorder doesn't see a final change-broadcast during
    // destruction with half-destroyed members.
    m_audioEngine.getPluginChain().removeChangeListener(this);

    // Clear undo history before members tear down. Undo actions may hold
    // references to sibling members (buffer manager, region/marker managers);
    // closeFile() does this, but a Document destroyed without an explicit
    // closeFile() would otherwise let those actions outlive (and potentially
    // dereference) siblings during destruction (L13).
    m_undoManager.clearUndoHistory();

    // Ensure audio engine is properly closed
    m_audioEngine.closeAudioFile();
}

void Document::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    if (source == &m_audioEngine.getPluginChain())
    {
        if (auto* recorder = m_automationManager.getRecorder())
            recorder->refreshAttachments(m_audioEngine.getPluginChain());
    }
}

juce::String Document::getFilename() const
{
    if (m_file == juce::File())
    {
        return "Untitled";
    }

    return m_file.getFileNameWithoutExtension();
}

void Document::setFile(const juce::File& file)
{
    m_file = file;
}

void Document::setModified(bool modified)
{
    if (m_isModified != modified)
    {
        m_isModified = modified;

        DBG(juce::String::formatted(
            "Document '%s' modified state: %s",
            getFilename().toRawUTF8(),
            modified ? "true" : "false"));
    }
}

bool Document::loadFile(const juce::File& file)
{
    if (!file.existsAsFile())
    {
        juce::Logger::writeToLog("Error: File does not exist: " + file.getFullPathName());
        return false;
    }

    // Load audio file using AudioEngine (for playback)
    if (!m_audioEngine.loadAudioFile(file))
    {
        juce::Logger::writeToLog("Error: Failed to load audio file: " + file.getFullPathName());
        return false;
    }

    // CRITICAL FIX: Load audio buffer into BufferManager (for editing)
    if (!m_bufferManager.loadFromFile(file, m_audioEngine.getFormatManager()))
    {
        juce::Logger::writeToLog("Error: Failed to load audio buffer for editing: " + file.getFullPathName());
        m_audioEngine.closeAudioFile();
        return false;
    }

    // Play from the decoded buffer, not the file. loadAudioFile() above wires
    // the transport to an AudioFormatReaderSource with no read-ahead, so
    // until the first edit every playback block was read and decoded from
    // disk on the audio thread. The buffer manager has just decoded the same
    // reader output into memory, so playback output is unchanged. (Costs one
    // buffer copy, the same footprint every document has after its first
    // edit.) If the buffer is refused (loadFromBuffer's NaN/rate probe), keep
    // file playback rather than fail the open.
    if (!m_audioEngine.loadFromBuffer(m_bufferManager.getBuffer(),
                                      m_bufferManager.getSampleRate(),
                                      m_bufferManager.getNumChannels()))
    {
        juce::Logger::writeToLog("Document::loadFile - playing from file (buffer refused): "
                                 + file.getFullPathName());
    }

    // Update file path
    m_file = file;
    m_isModified = false;

    // An in-place save keeps the file's own format (see getSaveBitDepth).
    const int loadedBitDepth = m_bufferManager.getBitDepth();
    m_saveBitDepth = (loadedBitDepth == 8 || loadedBitDepth == 16 || loadedBitDepth == 24
                      || loadedBitDepth == 32) ? loadedBitDepth : 24;
    m_saveQuality = 10;
    m_saveRateOverride = 0.0;
    m_saveRateOverrideBase = 0.0;

    // Load waveform display
    if (!m_waveformDisplay.loadFile(file, m_audioEngine.getSampleRate(), m_audioEngine.getNumChannels()))
    {
        juce::Logger::writeToLog("Warning: Failed to load waveform display for: " + file.getFullPathName());
    }

    // Sharp per-pixel rendering on load for reasonably-sized files (SFX/VO --
    // the common case). Without this, a freshly-loaded file shows the coarse
    // 512-sample AudioThumbnail until the first edit ("chunky" waveform). Huge
    // files stay on the memory-light async thumbnail (the cached-buffer copy
    // direct rendering needs would double their footprint).
    {
        const auto& loadedBuffer = m_bufferManager.getBuffer();
        constexpr int64_t kDirectRenderMaxSamples = 20000000; // ~7 min mono @48k
        if (loadedBuffer.getNumSamples() > 0
            && static_cast<int64_t>(loadedBuffer.getNumSamples()) <= kDirectRenderMaxSamples)
        {
            m_waveformDisplay.reloadFromBuffer(loadedBuffer, m_audioEngine.getSampleRate(),
                                               false, false);
        }
    }

    m_waveformDisplay.clearSelection();

    // Initialize region display (Phase 3 Tier 2)
    m_regionDisplay.setSampleRate(m_audioEngine.getSampleRate());
    m_regionDisplay.setTotalDuration(m_bufferManager.getLengthInSeconds());
    m_regionDisplay.setVisibleRange(0.0, m_bufferManager.getLengthInSeconds());
    m_regionDisplay.setAudioBuffer(&m_bufferManager.getBuffer());  // Phase 3.3 - For zero-crossing snap

    // Regions + markers are loaded together below (loadRegionsAndMarkers) so the
    // sidecar/embedded-cue precedence is applied consistently to both.

    // Connect WaveformDisplay to RegionManager for region overlay rendering
    m_waveformDisplay.setRegionManager(&m_regionManager);

    // Initialize marker display (Phase 3.4)
    m_markerDisplay.setSampleRate(m_audioEngine.getSampleRate());
    m_markerDisplay.setTotalDuration(m_bufferManager.getLengthInSeconds());
    m_markerDisplay.setVisibleRange(0.0, m_bufferManager.getLengthInSeconds());

    // Load regions + markers, applying sidecar/embedded-cue precedence:
    //   - sidecar present and fresh  -> sidecar wins
    //   - no sidecar                 -> import the WAV's embedded cues
    //   - sidecar present but stale  -> keep sidecar, flag a conflict for the UI
    loadRegionsAndMarkers(file);

    // Load automation lanes from sidecar JSON file (Phase 6, if exists).
    // Lanes reference plugins by index/parameterID; if the user opens
    // the document without first restoring their plugin chain, lanes
    // are still loaded but applyAutomation() ignores ones whose
    // plugin index doesn't match a current chain slot.
    m_automationManager.loadFromFile(file);

    // Load BWF metadata (Phase 4 Tier 1)
    if (m_bwfMetadata.loadFromFile(file))
    {
        DBG("Loaded BWF metadata for: " + file.getFullPathName());
    }
    else
    {
        DBG("No BWF metadata found in: " + file.getFullPathName());
        // Not an error - create default metadata for WaveEdit files
        m_bwfMetadata = BWFMetadata::createDefault(file.getFileNameWithoutExtension());
    }

    // Load iXML metadata (Phase 4 Tier 1 - UCS/SoundMiner compatibility)
    if (m_ixmlMetadata.loadFromFile(file))
    {
        DBG("Loaded iXML metadata for: " + file.getFullPathName());
    }
    else
    {
        // Try parsing from UCS filename if no embedded iXML
        m_ixmlMetadata = iXMLMetadata::fromUCSFilename(file.getFileName());
        if (m_ixmlMetadata.hasMetadata())
        {
            DBG("Loaded iXML metadata for: " + file.getFileName());
        }
        else
        {
            DBG("No iXML or UCS metadata found in: " + file.getFullPathName());
        }
    }

    // Reset playback position
    m_savedPlaybackPosition = 0.0;

    // Clear undo history for new file
    m_undoManager.clearUndoHistory();

    juce::Logger::writeToLog("Document::loadFile - Loaded: " + file.getFullPathName());
    return true;
}

void Document::closeFile()
{
    m_audioEngine.closeAudioFile();
    m_bufferManager.clear();
    m_waveformDisplay.clear();
    m_waveformDisplay.clearSelection();
    m_undoManager.clearUndoHistory();

    m_file = juce::File();
    m_isModified = false;
    m_savedPlaybackPosition = 0.0;

    DBG("Document closed");
}

double Document::getSaveTargetSampleRate() const
{
    // A later Process > Resample changes the buffer rate; the old conversion
    // target no longer describes the intent, so fall back to the buffer's rate.
    if (m_saveRateOverride > 0.0
        && std::abs(m_saveRateOverrideBase - m_bufferManager.getSampleRate()) < 0.01)
        return m_saveRateOverride;
    return 0.0;
}

bool Document::saveFile(const juce::File& file, int bitDepth, int quality, double targetSampleRate)
{
    // Validate parameters
    if (!file.getParentDirectory().exists())
    {
        juce::Logger::writeToLog("Error: Directory does not exist: " + file.getParentDirectory().getFullPathName());
        return false;
    }

    if (bitDepth != 8 && bitDepth != 16 && bitDepth != 24 && bitDepth != 32)
    {
        juce::Logger::writeToLog("Error: Invalid bit depth: " + juce::String(bitDepth) + " (must be 8, 16, 24, or 32)");
        return false;
    }

    if (quality < 0 || quality > 10)
    {
        juce::Logger::writeToLog("Error: Invalid quality: " + juce::String(quality) + " (must be 0-10)");
        return false;
    }

    // Get audio buffer and sample rate from buffer manager. The engine's rate is
    // not authoritative: preview and recording paths reload it with other rates.
    const juce::AudioBuffer<float>& buffer = m_bufferManager.getBuffer();
    double sourceSampleRate = m_bufferManager.getSampleRate();

    if (buffer.getNumSamples() == 0)
    {
        juce::Logger::writeToLog("Error: No audio data to save");
        return false;
    }

    // Determine final sample rate
    double finalSampleRate = (targetSampleRate > 0.0) ? targetSampleRate : sourceSampleRate;

    // Resample if necessary
    juce::AudioBuffer<float> bufferToSave;
    const bool isRateConverting = targetSampleRate > 0.0
                                && std::abs(targetSampleRate - sourceSampleRate) > 0.01;
    if (isRateConverting)
    {
        DBG("Resampling from " + juce::String(sourceSampleRate, 0) +
                                 " Hz to " + juce::String(targetSampleRate, 0) + " Hz");
        bufferToSave = AudioFileManager::resampleBuffer(buffer, sourceSampleRate, targetSampleRate);
    }
    else
    {
        // No resampling needed - create copy of buffer
        bufferToSave.setSize(buffer.getNumChannels(), buffer.getNumSamples());
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            bufferToSave.copyFrom(ch, 0, buffer, ch, 0, buffer.getNumSamples());
    }

    // Cue/sidecar positions are still expressed in source-rate samples (the
    // in-memory regions/markers are never touched by a save). When the save
    // changes the sample rate, every position/length written below must be
    // rescaled by the same ratio the audio itself was resampled by, or every
    // marker/region silently drifts out of sync with the audio on reopen.
    const double cueSampleRateScale = isRateConverting
                                     ? (finalSampleRate / sourceSampleRate)
                                     : 1.0;

    // Update BWF metadata with current timestamp if not set
    if (!m_bwfMetadata.hasMetadata())
    {
        m_bwfMetadata = BWFMetadata::createDefault(file.getFileNameWithoutExtension());
    }

    // Update origination date/time to now
    m_bwfMetadata.setOriginationDateTime(juce::Time::getCurrentTime());

    // Convert BWF metadata to JUCE format. (The iXML chunk is appended
    // separately by appendiXMLChunk below: JUCE's WAV writer ignores an
    // "iXML" metadata key, so setting it here was dead code that also
    // misled readers into thinking iXML round-trips through JUCE. The
    // appendiXMLChunk path now preserves the bext chunk JUCE writes, so
    // BOTH BWF and iXML survive the save (C11).)
    juce::StringPairArray metadata = m_bwfMetadata.toJUCEMetadata();

    // Sampler loops and root note (WAV smpl/inst chunks). JUCE's WAV writer
    // emits a smpl chunk on every save that carries metadata, so without this
    // the file's root note would reset to 60 and its loops would be dropped.
    // Loop positions follow a save-time sample-rate change like the cues do.
    if (file.hasFileExtension(".wav"))
    {
        auto loops = SamplerLoops::loopsFromRegions(m_regionManager);
        if (cueSampleRateScale != 1.0)
        {
            for (auto& loop : loops)
            {
                loop.start = static_cast<juce::int64>(std::llround(loop.start * cueSampleRateScale));
                loop.end = static_cast<juce::int64>(std::llround(loop.end * cueSampleRateScale));
            }
        }
        SamplerLoops::addToMetadata(metadata, m_samplerHeader, loops, finalSampleRate,
                                    bufferToSave.getNumSamples());
    }

    // Save using AudioFileManager
    AudioFileManager fileManager;

    // Use the universal saveAudioFile method which auto-detects format
    // For WAV files, this will use saveAsWav/overwriteFile internally
    bool success = fileManager.saveAudioFile(file, bufferToSave, finalSampleRate, bitDepth, quality, metadata);

    if (success)
    {
        // Remember what is now on disk so Cmd+S / close / quit rewrite it in the
        // same format instead of a default (tab-close used to force 16-bit).
        m_saveBitDepth = bitDepth;
        m_saveQuality = quality;
        m_saveRateOverride = isRateConverting ? finalSampleRate : 0.0;
        m_saveRateOverrideBase = sourceSampleRate;

        // Append iXML chunk if we have iXML metadata (WAV files only)
        // Note: FLAC/OGG don't support iXML chunks
        if (m_ixmlMetadata.hasMetadata() && file.hasFileExtension(".wav"))
        {
            juce::String ixmlString = m_ixmlMetadata.toXMLString();
            bool ixmlSuccess = fileManager.appendiXMLChunk(file, ixmlString);

            if (!ixmlSuccess)
            {
                juce::Logger::writeToLog("Warning: Failed to write iXML chunk: " + fileManager.getLastError());
                // Continue anyway - BWF metadata was written successfully
            }
        }
        else if (m_ixmlMetadata.hasMetadata() && !file.hasFileExtension(".wav"))
        {
            DBG("Note: iXML metadata not saved (not supported for " +
                                    file.getFileExtension() + " format)");
        }

        // Embed markers + regions as WAV cue/adtl chunks (WAV only). Always
        // embed so the file is self-describing. This must happen BEFORE the
        // sidecar writes below so their staleness fingerprint captures the
        // final on-disk file (cue embedding rewrites the file).
        const bool isWav = file.hasFileExtension(".wav");
        bool cueOk = false;
        bool allEmbedded = false;
        if (isWav)
        {
            WavCueData cues;
            buildCueDataForSave(cues, cueSampleRateScale);
            cueOk = fileManager.writeCueChunks(file, cues, &allEmbedded);
            if (!cueOk)
            {
                juce::Logger::writeToLog("Document::saveFile - failed to embed cue chunks: "
                                         + fileManager.getLastError());
            }
        }

        // Update document state
        m_file = file;
        m_isModified = false;

        // A sidecar is the only lossless store unless this save embedded
        // every marker/region into a WAV's cue/adtl chunks (see
        // SidecarPolicy::mustForceSidecar): non-WAV formats never embed, and
        // a WAV cue write that failed or dropped an oversized entry must not
        // silently lose that data.
        const bool forceSidecar = SidecarPolicy::mustForceSidecar(isWav, cueOk, allEmbedded);

        // Save region data as sidecar JSON (opt-in unless forceSidecar --
        // see RegionManager::saveToFile). Rescale for a rate-converting save,
        // same reasoning as the cue embed above.
        m_regionManager.saveToFile(file, cueSampleRateScale, forceSidecar);

        // Save marker data as sidecar JSON
        m_markerManager.saveToFile(file, cueSampleRateScale, forceSidecar);

        // Save automation lanes as sidecar JSON (Phase 6)
        m_automationManager.saveToFile(file);

        juce::Logger::writeToLog("Document::saveFile - Saved: " + file.getFullPathName());
        return true;
    }
    else
    {
        juce::String errorMsg = fileManager.getLastError();
        juce::Logger::writeToLog("Error saving file: " + errorMsg);
        return false;
    }
}

//==============================================================================
// Embedded-cue / sidecar reconciliation

void Document::loadRegionsAndMarkers(const juce::File& file)
{
    m_embeddedCues = WavCueData();
    m_sidecarConflict = false;
    m_samplerHeader.clear();
    m_embeddedSamplerLoops.clear();

    // Read any embedded WAV cue/adtl chunks up front (cheap; message thread),
    // and the sampler loops + root note from the smpl/inst chunks.
    if (file.hasFileExtension(".wav"))
    {
        AudioFileManager fileManager;
        fileManager.readCueChunks(file, m_embeddedCues);

        AudioFileInfo info;
        if (fileManager.getFileInfo(file, info))
        {
            m_samplerHeader = SamplerLoops::headerFrom(info.metadata);
            m_embeddedSamplerLoops = SamplerLoops::loopsFrom(
                info.metadata, m_bufferManager.getBuffer().getNumSamples());
        }
    }

    const juce::File regionSidecar = RegionManager::getRegionFilePath(file);
    const juce::File markerSidecar = MarkerManager::getMarkerFilePath(file);
    const bool haveSidecar = regionSidecar.existsAsFile() || markerSidecar.existsAsFile();

    if (!haveSidecar)
    {
        // No sidecar at all: import whatever the WAV carries. Files with no
        // embedded cues simply produce empty region/marker sets.
        importEmbeddedCues(m_embeddedCues);
        SamplerLoops::applyToRegions(m_regionManager, m_embeddedSamplerLoops);
        return;
    }

    // A sidecar is present -- it is the richer store, so it wins by default.
    const int64_t totalSamples = m_bufferManager.getBuffer().getNumSamples();
    m_regionManager.loadFromFile(file, totalSamples);
    m_markerManager.loadFromFile(file, totalSamples);

    // A sidecar from this version already marks the loops (matched, so no
    // duplicates); one from before sampler-loop support gains them here.
    SamplerLoops::applyToRegions(m_regionManager, m_embeddedSamplerLoops);

    // If the audio changed outside WaveEdit since the sidecar was written AND
    // the file actually carries its own cues, flag a conflict. The sidecar is
    // kept for now; the UI asks the user which to trust.
    const bool stale =
        (regionSidecar.existsAsFile()
         && SidecarPolicy::sidecarStaleAgainst(regionSidecar, file))
        || (markerSidecar.existsAsFile()
            && SidecarPolicy::sidecarStaleAgainst(markerSidecar, file));

    if (stale && !m_embeddedCues.isEmpty())
        m_sidecarConflict = true;
}

void Document::importEmbeddedCues(const WavCueData& cues)
{
    const int64_t totalSamples = m_bufferManager.getBuffer().getNumSamples();

    m_regionManager.removeAllRegions();
    m_markerManager.removeAllMarkers();

    for (const auto& m : cues.markers)
    {
        const int64_t pos = juce::jlimit<int64_t>(0, totalSamples, m.position);
        m_markerManager.addMarker(Marker(m.name, pos));  // default (yellow)
    }

    int index = 0;
    for (const auto& r : cues.regions)
    {
        const int64_t start = juce::jlimit<int64_t>(0, totalSamples, r.start);
        const int64_t end = juce::jlimit<int64_t>(0, totalSamples, r.start + r.length);
        if (end <= start)
            continue;

        Region region(r.name, start, end);
        region.setColor(SidecarPolicy::autoRegionColor(index));  // deterministic
        m_regionManager.addRegion(region);
        ++index;
    }
}

void Document::adoptEmbeddedMarkersAndRegions()
{
    importEmbeddedCues(m_embeddedCues);
    SamplerLoops::applyToRegions(m_regionManager, m_embeddedSamplerLoops);
    m_sidecarConflict = false;
    setModified(true);
}

bool Document::takeSidecarRequirementTransition()
{
    const bool needs = SidecarPolicy::regionsNeedSidecar(m_regionManager)
                    || SidecarPolicy::markersNeedSidecar(m_markerManager);

    if (!needs)
    {
        // Back to fully embeddable: re-arm so a later transition warns again.
        m_sidecarRequirementAnnounced = false;
        return false;
    }

    if (m_sidecarRequirementAnnounced)
        return false;

    m_sidecarRequirementAnnounced = true;
    return true;
}

void Document::buildCueDataForSave(WavCueData& out, double sampleRateScale) const
{
    // Rescale a source-rate sample position/length to the rate the file is
    // actually being written at. A no-op at 1.0 (the common, same-rate case).
    const auto rescale = [sampleRateScale](juce::int64 sourceRateValue) -> juce::int64
    {
        if (sampleRateScale == 1.0)
            return sourceRateValue;
        return static_cast<juce::int64>(
            std::llround(static_cast<double>(sourceRateValue) * sampleRateScale));
    };

    const auto markers = m_markerManager.getAllMarkers();
    for (const auto& m : markers)
    {
        WavCueMarker cm;
        cm.name = SidecarPolicy::toAsciiLabel(m.getName());
        cm.position = rescale(static_cast<juce::int64>(m.getPosition()));
        out.markers.add(cm);
    }

    const auto& regions = m_regionManager.getAllRegions();
    for (int i = 0; i < regions.size(); ++i)
    {
        const auto& r = regions.getReference(i);
        WavCueRegion cr;
        cr.name = SidecarPolicy::toAsciiLabel(r.getName());
        // M1: rescale start and END independently, then derive length, so the
        // embedded (start,length) end matches the rescaled true end exactly
        // (rescaling start and length separately can drift by 1 sample) and
        // stays consistent with the sidecar path, which stores (start,end).
        const juce::int64 scaledStart = rescale(static_cast<juce::int64>(r.getStartSample()));
        const juce::int64 scaledEnd   = rescale(static_cast<juce::int64>(r.getEndSample()));
        cr.start = scaledStart;
        cr.length = scaledEnd - scaledStart;
        out.regions.add(cr);
    }
}

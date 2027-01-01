/*
  ------------------------------------------------------------------------------
    SamplePool.h

    The eight sounds of a plugin state: their audio, their markers, and the
    snapshot the engine plays from.

    Saved in one child of apvts.state, so that sessions and presets carry it
    without a hook of their own:

        <MangoPool>
          <EmbeddedAudio> <Audio slot="0" name data version/> ... </EmbeddedAudio>
          <Sound slot="0" sensitivity="50" markers="id:sample:found ..."/>
        </MangoPool>

    A state without that child is an empty pool.

    Threads. Imports and decoding run on background threads. An import ends on
    the message thread, which alone writes the state tree. Decoding a loaded
    state only reads it and publishes from its own thread, so an offline
    render can wait for it (waitUntilDecoded) wherever it runs. poolLock
    guards the slots; it is taken before the engine lock, never after, and
    never by the audio thread in real time.

    Change messages: something the pane shows has changed.

    Author: Olivier Doaré, github.com/odoare
    (c) 2026 Olivier Doaré
    SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-FXME-Commercial
  ------------------------------------------------------------------------------
*/

#pragma once

#include <JuceHeader.h>
#include "Dsp/PoolSnapshot.h"
#include <atomic>
#include <functional>
#include <memory>
#include <vector>

namespace mng
{

class MangoEngine;

class SamplePool : public juce::ChangeBroadcaster,
                   private juce::AsyncUpdater
{
public:
    SamplePool (juce::AudioProcessorValueTreeState&, MangoEngine&);
    ~SamplePool() override;

    /** After an edit of the pool by the user (not after a reload): the slot
        whose markers alone changed, or -1 when sounds came or went. Message
        thread. */
    std::function<void (int markersOf)> onEdited;

    /** The state was replaced (session, preset): follow it. Sounds whose
        audio is the same are kept, the others are decoded in the background. */
    void reload();

    /** A loaded state is still being decoded. Any thread, lock-free. */
    bool isDecoding() const noexcept { return numDecoding.load() > 0; }

    /** False if it took longer than `timeoutMs`. Not for the audio thread in
        real time. */
    bool waitUntilDecoded (int timeoutMs) const;

    /** What the engine plays from, to draw it. Keep it while drawing. */
    std::shared_ptr<const PoolSnapshot> snapshot() const;

    /** The markers as saved, and the way back: FxmeNet's server receives the
        edits of markers alone like this, without the sounds (no onEdited). */
    juce::String markersText (int slot) const;
    void applyMarkers (int slot, double sensitivity, const juce::String& text);

    // ---- for the pane (message thread) ----------------------------------------

    struct Info
    {
        juce::String name;                 // empty: a free slot
        juce::String message;              // what went wrong, or was cut
        bool busy = false;                 // being imported or decoded
        double sensitivity = defaultSensitivity;
        std::shared_ptr<const PoolRecording> recording;
        fxme::SliceMarkers markers;
    };
    Info info (int slot) const;

    /** What the audio adds to a saved state, in bytes. */
    juce::int64 storedBytes() const;

    /** A slot with nothing in it nor on its way, from `from` on, going
        round; -1 if there is none. */
    int freeSlot (int from) const;

    /** Imports the first file into `slot`, replacing what it holds, and the
        others into free slots. Returns how many found no room. */
    int importFiles (const juce::StringArray& paths, int slot);

    void remove (int slot);

    void setMarkers (int slot, const fxme::SliceMarkers&);

    /** Detects again, 0 to 100. `finished` false: more values are coming (a
        slider held), onEdited waits for the last one. */
    void setSensitivity (int slot, double percent, bool finished);

    static constexpr double defaultSensitivity = 50.0;

private:
    struct Slot
    {
        juce::String name, message;
        juce::String data;                 // the stored audio behind `recording`
        juce::int64 bytes = 0;             // its size
        std::shared_ptr<const PoolRecording> recording;
        fxme::SliceMarkers markers;
        juce::String savedMarkers;         // until the audio gives the length
        double sensitivity = defaultSensitivity;
        bool busy = false;
        juce::uint32 serial = 0;           // of the last job; an older one is dropped
    };

    struct Import
    {
        int slot = 0;
        juce::uint32 serial = 0;
        juce::ValueTree holder;            // a pool tree of its own
        std::shared_ptr<const PoolRecording> recording;
        fxme::SliceMarkers markers;
        juce::String message;
    };

    void handleAsyncUpdate() override;

    juce::ValueTree poolTree() const;
    juce::ValueTree soundTree (int slot) const;
    void writeSound (int slot);
    void startImport (int slot, const juce::File&);
    void startDecoding (int slot, const juce::ValueTree& audioEntry);
    void addJob (std::function<void()>);
    void publish();                        // poolLock held
    void edited (int markersOf);

    juce::AudioProcessorValueTreeState& apvts;
    MangoEngine& engine;

    juce::CriticalSection poolLock;
    std::array<Slot, (size_t) numPoolSlots> slots;
    std::vector<Import> finishedImports;
    std::shared_ptr<const PoolSnapshot> published;

    std::atomic<int> numDecoding { 0 };
    juce::WaitableEvent decoded;

    std::unique_ptr<juce::ThreadPool> threads;   // made for the first job

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SamplePool)
};

} // namespace mng

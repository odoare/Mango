/*
  ------------------------------------------------------------------------------
    SamplePool.cpp
    Author: Olivier Doaré, github.com/odoare
    SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-FXME-Commercial
  ------------------------------------------------------------------------------
*/

#include "SamplePool.h"
#include "Dsp/MangoEngine.h"

namespace mng
{

namespace
{
    const juce::Identifier poolType    ("MangoPool");
    const juce::Identifier soundType   ("Sound");
    const juce::Identifier slotProp    ("slot");
    const juce::Identifier sensProp    ("sensitivity");
    const juce::Identifier markersProp ("markers");

    juce::String slotId (int slot) { return juce::String (slot); }

    juce::ValueTree audioEntry (const juce::ValueTree& pool, int slot)
    {
        return pool.getChildWithName (fxme::EmbeddedAudio::containerType)
                   .getChildWithProperty (fxme::EmbeddedAudio::slotProperty, slotId (slot));
    }

    std::shared_ptr<const PoolRecording> decode (const juce::ValueTree& pool, int slot)
    {
        const auto reader = fxme::EmbeddedAudio::createReader (pool, slotId (slot));
        if (reader == nullptr || reader->lengthInSamples <= 0
            || reader->numChannels < 1 || reader->sampleRate <= 0.0)
            return nullptr;

        // Imports are cut at the limit; a state from elsewhere may not be.
        const auto length = (int) juce::jlimit ((juce::int64) 1, reader->lengthInSamples,
            (juce::int64) std::llround (maxPoolSeconds * reader->sampleRate));
        juce::AudioBuffer<float> audio (juce::jmin (2, (int) reader->numChannels), length);
        audio.clear();
        reader->read (&audio, 0, length, 0, true, true);

        auto recording = std::make_shared<PoolRecording>();
        recording->sampleRate = reader->sampleRate;
        recording->audio.build (audio.getArrayOfReadPointers(), audio.getNumChannels(), length);
        recording->onsets.analyse (audio.getArrayOfReadPointers(), audio.getNumChannels(),
                                   length, reader->sampleRate);

        const float highest = juce::jmax (1.0e-6f, audio.getMagnitude (0, length));
        for (int start = 0; start < length; start += PoolRecording::peakLength)
            recording->peaks.push_back (audio.getMagnitude (start, juce::jmin (PoolRecording::peakLength, length - start)) / highest);
        return recording;
    }

    void detect (fxme::SliceMarkers& markers, const PoolRecording& recording, double percent)
    {
        markers.setDetected (recording.onsets.pick ((float) (percent * 0.01)));
    }

    juce::String toText (const fxme::SliceMarkers& markers)
    {
        juce::StringArray items;
        for (const auto& m : markers.all())
            items.add (juce::String (m.id) + ":" + juce::String (m.sample) + (m.automatic ? ":1" : ":0"));
        return items.joinIntoString (" ");
    }

    fxme::SliceMarkers fromText (const juce::String& text, int length)
    {
        fxme::SliceMarkers markers (length);
        for (const auto& item : juce::StringArray::fromTokens (text, " ", ""))
        {
            const auto fields = juce::StringArray::fromTokens (item, ":", "");
            if (fields.size() == 3)
                markers.restore ({ fields[0].getIntValue(), fields[1].getIntValue(),
                                   fields[2].getIntValue() != 0 });
        }
        return markers;
    }
}

//==============================================================================
SamplePool::SamplePool (juce::AudioProcessorValueTreeState& state, MangoEngine& e)
    : apvts (state), engine (e)
{
}

SamplePool::~SamplePool()
{
    // The jobs use everything else: they end first.
    if (threads != nullptr)
        threads->removeAllJobs (true, 60000);
    threads.reset();
    cancelPendingUpdate();
}

juce::ValueTree SamplePool::poolTree() const
{
    return apvts.state.getChildWithName (poolType);
}

juce::ValueTree SamplePool::soundTree (int slot) const
{
    return poolTree().getChildWithProperty (slotProp, slot);
}

void SamplePool::addJob (std::function<void()> job)
{
    const juce::ScopedLock sl (poolLock);
    if (threads == nullptr)
        threads = std::make_unique<juce::ThreadPool> (2);
    threads->addJob (std::move (job));
}

void SamplePool::publish()
{
    auto next = std::make_shared<PoolSnapshot>();
    for (size_t i = 0; i < slots.size(); ++i)
        if (slots[i].recording != nullptr)
            next->sounds[i] = { slots[i].recording, slots[i].markers };
    published = next;
    engine.setSamplePool (std::move (next));
}

void SamplePool::edited (int markersOf)
{
    sendChangeMessage();
    if (onEdited != nullptr)
        onEdited (markersOf);
}

std::shared_ptr<const PoolSnapshot> SamplePool::snapshot() const
{
    const juce::ScopedLock sl (poolLock);
    return published;
}

juce::String SamplePool::markersText (int slot) const
{
    const juce::ScopedLock sl (poolLock);
    return toText (slots[(size_t) slot].markers);
}

void SamplePool::applyMarkers (int slot, double percent, const juce::String& text)
{
    {
        const juce::ScopedLock sl (poolLock);
        auto& s = slots[(size_t) slot];
        auto sound = soundTree (slot);
        if (! sound.isValid())
            return;
        s.sensitivity = juce::jlimit (0.0, 100.0, percent);
        s.savedMarkers = text;             // read when the audio is, if it is not yet
        sound.setProperty (sensProp, s.sensitivity, nullptr);
        sound.setProperty (markersProp, text, nullptr);
        if (s.recording != nullptr)
        {
            s.markers = fromText (text, s.recording->audio.getNumSamples());
            publish();
        }
    }
    sendChangeMessage();
}

//==============================================================================
void SamplePool::reload()
{
    {
        const juce::ScopedLock sl (poolLock);
        const auto pool = poolTree();

        for (int i = 0; i < numPoolSlots; ++i)
        {
            auto& s = slots[(size_t) i];
            const auto entry = audioEntry (pool, i);
            const auto sound = soundTree (i);
            const auto data  = entry[fxme::EmbeddedAudio::dataProperty].toString();

            // The same audio (FxmeNet sends the whole state at every edit):
            // nothing to decode, the markers may have moved.
            const bool same = data.isNotEmpty() && s.recording != nullptr && data == s.data;

            ++s.serial;                    // whatever was on its way is not for this state
            s.busy = false;
            s.message.clear();
            s.name = entry[fxme::EmbeddedAudio::nameProperty].toString();
            if (s.name.isEmpty() && data.isNotEmpty())
                s.name = "Sound " + juce::String (i + 1);
            s.data = data;
            s.bytes = (juce::int64) data.getNumBytesAsUTF8();
            s.sensitivity = juce::jlimit (0.0, 100.0, (double) sound.getProperty (sensProp, defaultSensitivity));
            s.savedMarkers = sound[markersProp].toString();

            if (same)
            {
                s.markers = fromText (s.savedMarkers, s.recording->audio.getNumSamples());
                continue;
            }

            s.recording = nullptr;
            s.markers = {};
            if (data.isNotEmpty())
                startDecoding (i, entry);
        }
        publish();
    }
    sendChangeMessage();
}

void SamplePool::startDecoding (int slot, const juce::ValueTree& entry)
{
    auto& s = slots[(size_t) slot];
    s.busy = true;
    const auto serial = ++s.serial;

    // A tree of the job's own (the text itself is shared, not copied).
    juce::ValueTree holder (poolType);
    juce::ValueTree container (fxme::EmbeddedAudio::containerType);
    container.appendChild (entry.createCopy(), nullptr);
    holder.appendChild (container, nullptr);

    ++numDecoding;
    addJob ([this, slot, serial, holder]
    {
        const auto recording = decode (holder, slot);
        {
            const juce::ScopedLock sl (poolLock);
            auto& target = slots[(size_t) slot];
            if (target.serial == serial)
            {
                target.busy = false;
                target.recording = recording;
                if (recording != nullptr)
                    target.markers = fromText (target.savedMarkers, recording->audio.getNumSamples());
                else
                    target.message = "This sound cannot be read (saved by a newer version, or damaged)";
                publish();
            }
        }
        --numDecoding;
        decoded.signal();
        sendChangeMessage();
    });
}

bool SamplePool::waitUntilDecoded (int timeoutMs) const
{
    const auto start = juce::Time::getMillisecondCounter();
    while (isDecoding())
    {
        if ((int) (juce::Time::getMillisecondCounter() - start) > timeoutMs)
            return false;
        decoded.wait (10.0);
    }
    return true;
}

//==============================================================================
SamplePool::Info SamplePool::info (int slot) const
{
    const juce::ScopedLock sl (poolLock);
    const auto& s = slots[(size_t) slot];
    return { s.name, s.message, s.busy, s.sensitivity, s.recording, s.markers };
}

juce::int64 SamplePool::storedBytes() const
{
    const juce::ScopedLock sl (poolLock);
    juce::int64 total = 0;
    for (const auto& s : slots)
        total += s.bytes;
    return total;
}

int SamplePool::freeSlot (int from) const
{
    const juce::ScopedLock sl (poolLock);
    for (int k = 0; k < numPoolSlots; ++k)
    {
        const int i = (from + k) % numPoolSlots;
        if (! slots[(size_t) i].busy && slots[(size_t) i].data.isEmpty())
            return i;
    }
    return -1;
}

int SamplePool::importFiles (const juce::StringArray& paths, int slot)
{
    int left = 0;
    for (int i = 0; i < paths.size(); ++i)
    {
        const int target = i == 0 ? slot : freeSlot (slot);
        if (target >= 0)
            startImport (target, juce::File (paths[i]));
        else
            ++left;
    }
    sendChangeMessage();
    return left;
}

void SamplePool::startImport (int slot, const juce::File& file)
{
    juce::uint32 serial = 0;
    {
        // What the slot holds stays, and plays, until the new sound is ready.
        const juce::ScopedLock sl (poolLock);
        auto& s = slots[(size_t) slot];
        s.busy = true;
        s.message.clear();
        serial = ++s.serial;
    }

    addJob ([this, slot, serial, file]
    {
        Import result;
        result.slot = slot;
        result.serial = serial;
        result.holder = juce::ValueTree (poolType);

        fxme::EmbeddedAudio::EmbedOptions options;
        options.compact = true;
        options.maxSeconds = maxPoolSeconds;
        if (fxme::EmbeddedAudio::embedFile (result.holder, slotId (slot), file, options))
            result.recording = decode (result.holder, slot);

        if (result.recording != nullptr)
        {
            result.markers = fxme::SliceMarkers (result.recording->audio.getNumSamples());
            detect (result.markers, *result.recording, defaultSensitivity);

            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            const std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
            if (reader != nullptr && (double) reader->lengthInSamples > maxPoolSeconds * reader->sampleRate)
                result.message = "Cut to its first " + juce::String ((int) maxPoolSeconds) + " s";
        }
        else
        {
            result.message = "Could not read " + file.getFileName();
        }

        const juce::ScopedLock sl (poolLock);
        finishedImports.push_back (std::move (result));
        triggerAsyncUpdate();
    });
}

void SamplePool::handleAsyncUpdate()
{
    std::vector<Import> done;
    {
        const juce::ScopedLock sl (poolLock);
        done.swap (finishedImports);
    }

    bool changed = false;
    for (auto& import : done)
    {
        const juce::ScopedLock sl (poolLock);
        auto& s = slots[(size_t) import.slot];
        if (s.serial != import.serial)
            continue;                      // removed, replaced, or another state since

        s.busy = false;
        s.message = import.message;
        if (import.recording == nullptr)
            continue;                      // the slot keeps what it had

        auto entry = audioEntry (import.holder, import.slot);
        entry.getParent().removeChild (entry, nullptr);

        auto pool = apvts.state.getOrCreateChildWithName (poolType, nullptr);
        fxme::EmbeddedAudio::removeEmbedded (pool, slotId (import.slot));
        pool.getOrCreateChildWithName (fxme::EmbeddedAudio::containerType, nullptr)
            .appendChild (entry, nullptr);

        s.name = entry[fxme::EmbeddedAudio::nameProperty].toString();
        s.data = entry[fxme::EmbeddedAudio::dataProperty].toString();
        s.bytes = (juce::int64) s.data.getNumBytesAsUTF8();
        s.recording = import.recording;
        s.markers = import.markers;
        s.sensitivity = defaultSensitivity;
        writeSound (import.slot);
        publish();
        changed = true;
    }

    if (changed)
        edited (-1);
    else
        sendChangeMessage();
}

//==============================================================================
void SamplePool::writeSound (int slot)
{
    auto pool = apvts.state.getOrCreateChildWithName (poolType, nullptr);
    auto sound = soundTree (slot);
    if (! sound.isValid())
    {
        sound = juce::ValueTree (soundType);
        sound.setProperty (slotProp, slot, nullptr);
        pool.appendChild (sound, nullptr);
    }
    const auto& s = slots[(size_t) slot];
    sound.setProperty (sensProp, s.sensitivity, nullptr);
    sound.setProperty (markersProp, toText (s.markers), nullptr);
}

void SamplePool::remove (int slot)
{
    {
        const juce::ScopedLock sl (poolLock);
        auto& s = slots[(size_t) slot];
        const auto serial = s.serial + 1;
        s = {};
        s.serial = serial;

        auto pool = poolTree();
        fxme::EmbeddedAudio::removeEmbedded (pool, slotId (slot));
        if (pool.isValid())
            pool.removeChild (soundTree (slot), nullptr);
        publish();
    }
    edited (-1);
}

void SamplePool::setMarkers (int slot, const fxme::SliceMarkers& markers)
{
    {
        const juce::ScopedLock sl (poolLock);
        auto& s = slots[(size_t) slot];
        if (s.recording == nullptr || markers.getLength() != s.recording->audio.getNumSamples())
            return;                        // made for a sound since replaced
        s.markers = markers;
        writeSound (slot);
        publish();
    }
    edited (slot);
}

void SamplePool::setSensitivity (int slot, double percent, bool finished)
{
    {
        const juce::ScopedLock sl (poolLock);
        auto& s = slots[(size_t) slot];
        if (s.recording == nullptr)
            return;
        s.sensitivity = juce::jlimit (0.0, 100.0, percent);
        detect (s.markers, *s.recording, s.sensitivity);
        writeSound (slot);
        publish();
    }
    if (finished)
        edited (slot);
    else
        sendChangeMessage();
}

} // namespace mng

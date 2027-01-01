/*
  ------------------------------------------------------------------------------
    PluginProcessor.cpp
    Author: Olivier Doaré, github.com/odoare
    SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-FXME-Commercial
  ------------------------------------------------------------------------------
*/

#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "ParamIDs.h"
#include "AppSettings.h"
#include <cstring>
#include <functional>
#include <limits>
#include <string>

using namespace mng;

namespace
{
    // FxmeNet events: a type byte, then the fields. Append only.
    constexpr std::uint8_t auditionEvent = 1;   // u8 slot, u32 marker id
    constexpr std::uint8_t sequencerEvent = 2;  // u32 generation, a gzipped tree: MangoSeq, MangoView
    constexpr std::uint8_t markersEvent = 3;    // u32 generation, u8 slot, f32 sensitivity, UTF-8 markers

    constexpr std::uint8_t stopWithHostEvent = 4;   // u8: 0 or 1

    // Said by the server: whether its Player stops with the host (1: no,
    // 2: yes; 0, a server from before: it cannot).
    constexpr const char* stopsWithHost = "stopsWithHost";

    // Said by the server: it understands events 2 and 3.
    constexpr const char* acceptsEdits = "acceptsEdits";

    // Above this (stored, in bytes) the sounds are not sent along with every
    // edit of a block.
    constexpr juce::int64 heavyPool = 1 << 20;

    constexpr int noSlot = 255;                 // as the slot: stop
}

//==============================================================================
MangoAudioProcessor::MangoAudioProcessor()
    // The two aux outputs are declared disabled: a host (or the standalone
    // app) that only wires up a stereo pair keeps working untouched, and
    // enabling them is a deliberate act. Lanes running the AuxSend effect
    // feed them.
    : AudioProcessor (BusesProperties()
                      .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                      .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                      .withOutput ("Aux 1",  juce::AudioChannelSet::stereo(), false)
                      .withOutput ("Aux 2",  juce::AudioChannelSet::stereo(), false)),
      stopSetting (playerStopsWithHost())
{
    engine.bindParameters (apvts);

    // Listen to every parameter so changes take effect on the sounding
    // blocks immediately (see parameterChanged).
    for (auto* p : getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p))
            apvts.addParameterListener (rp->paramID, this);

    applyGridFromParameters();

    // Presets are the plain APVTS state, so the sequencer blocks (side
    // state) are merged in before a save and rebuilt after a load — the
    // same dance as get/setStateInformation.
    presetManager.onBeforeSave = [this]
    {
        apvts.state.removeChild (apvts.state.getChildWithName ("MangoSeq"), nullptr);
        apvts.state.appendChild (sequencersToTree(), nullptr);
    };
    presetManager.onAfterLoad = [this]
    {
        applyGridFromParameters();   // grid before blocks, so ranges are right
        sequencersFromTree (apvts.state.getChildWithName ("MangoSeq"));
        samplePool.reload();         // the preset's sounds, or none

        // replaceState moved the config selector, which queued a recall:
        // cancel it, or the preset's live setup would be overwritten by
        // its own stored config.
        pendingRecall.store (-1);
        armedSlot = -1;
        noteConfigApplied (activeConfig());

        sendChangeMessage();         // editor: reload everything

        // FxmeNet: a preset loaded in the mirror's editor goes to the server.
        reportState();
        lastEditSignature = editSignature();
    };

    // Parameters added since a preset was saved get their defaults.
    presetManager.setResetsMissingParameters (true);

    samplePool.onEdited = [this] (int markersOf)
    {
        if (! net.isMirror())
            return;
        if (markersOf < 0)
        {
            reportState();               // sounds came or went
            return;
        }
        std::vector<std::uint8_t> event;
        fxme::net::ByteWriter w (event);
        const auto text = samplePool.markersText (markersOf);
        w.u8 (markersEvent);
        w.u32 (netGeneration.load());
        w.u8 ((std::uint8_t) markersOf);
        w.f32 ((float) samplePool.info (markersOf).sensitivity);
        w.bytes (text.toRawUTF8(), text.getNumBytesAsUTF8());
        reportEdit (event, true);
    };

    // FxmeNet: what the editor triggers that is neither parameter nor state.
    net.onEvent = [this] (const std::uint8_t* data, std::size_t size)
    {
        fxme::net::ByteReader r (data, size);
        const auto type = r.u8();
        if (type == auditionEvent)
        {
            const int slot     = r.u8();
            const int markerId = (int) (r.u32() & 0x7fffffff);
            if (r.ok())
                auditionSound (slot, markerId);
        }
        else if (type == sequencerEvent || type == markersEvent)
        {
            // Posted before the state this one was last given: already in it.
            if (r.u32() == netGeneration.load() && r.ok())
                applyEdit (type, r);
        }
        else if (type == stopWithHostEvent)
        {
            const int stop = r.u8();
            if (r.ok())
                stopToldByMirror.store (stop != 0 ? 1 : 0);
        }                            // else from a newer version
    };
    net.telemetry().addScalar (acceptsEdits, [] { return 1.0f; });
    net.telemetry().addScalar (stopsWithHost, [this] { return playersStopWithHost() ? 2.0f : 1.0f; });

    // FxmeNet: everything the editor reads from the processor that is not a
    // parameter. Names are stable: a mirror skips the ones it does not know.
    static constexpr const char* tapNames[kNumMeterTaps] = { "in", "out", "aux1", "aux2" };
    for (int t = 0; t < kNumMeterTaps; ++t)
    {
        net.telemetry().addMeter (std::string (tapNames[t]) + "L", meters[(size_t) t][0]);
        net.telemetry().addMeter (std::string (tapNames[t]) + "R", meters[(size_t) t][1]);
    }

    using Names = mng::MangoEngine::NetNames;
    const auto& names = mng::MangoEngine::netNames();
    for (int i = 0; i < numLanes; ++i)
    {
        net.telemetry().addScalar (names.step[(size_t) i],  [this, i] { return (float) engine.guiPlayheadStep (i); });
        net.telemetry().addScalar (names.block[(size_t) i], [this, i] { return (float) engine.guiActiveBlock (i); });
    }
    net.telemetry().addScalar (Names::midiLast,  [this] { return engine.guiMidiNotes().last; });
    net.telemetry().addScalar (Names::midiCount, [this] { return (float) engine.guiMidiNotes().heldCount; });
    for (int i = 0; i < MidiNoteState::kMaxVoices; ++i)
        net.telemetry().addScalar (names.held[(size_t) i], [this, i]
        {
            const auto m = engine.guiMidiNotes();
            return i < m.heldCount ? m.held[i] : 0.0f;
        });
    net.telemetry().addScalar (Names::bpm,      [this] { return (float) engine.guiBpm(); });
    // Exact as floats up to 2^24 boundaries; a quantised recall in the
    // mirror waits for the server's (timerCallback).
    net.telemetry().addScalar (Names::bars,     [this] { return (float) engine.barWrapCount(); });
    net.telemetry().addScalar (Names::auditionSlot,     [this] { return (float) (engine.guiAudition().slot + 1); });
    net.telemetry().addScalar (Names::auditionPosition, [this] { return (float) engine.guiAudition().position; });
    net.telemetry().addScalar (Names::patterns, [this] { return (float) engine.patternWrapCount(); });
}

MangoAudioProcessor::~MangoAudioProcessor()
{
    for (auto* p : getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p))
            apvts.removeParameterListener (rp->paramID, this);
}

//==============================================================================
const juce::String MangoAudioProcessor::getName() const   { return JucePlugin_Name; }
bool MangoAudioProcessor::acceptsMidi() const              { return true; }
bool MangoAudioProcessor::producesMidi() const             { return false; }
bool MangoAudioProcessor::isMidiEffect() const             { return false; }
double MangoAudioProcessor::getTailLengthSeconds() const
{
    // Hosts stop calling an effect whose input is silent once its tail is
    // over; a Player lane plays on silence.
    return engine.hasPlayer() ? std::numeric_limits<double>::infinity() : 0.1;
}

int MangoAudioProcessor::getNumPrograms()                  { return 1; }
int MangoAudioProcessor::getCurrentProgram()               { return 0; }
void MangoAudioProcessor::setCurrentProgram (int)          {}
const juce::String MangoAudioProcessor::getProgramName (int) { return {}; }
void MangoAudioProcessor::changeProgramName (int, const juce::String&) {}

//==============================================================================
void MangoAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    // The engine works on the main bus; the aux buses are pure destinations
    // (getTotalNumOutputChannels would count them and oversize everything).
    engine.prepare (sampleRate, samplesPerBlock, getMainBusNumOutputChannels());

    for (auto& tap : meters)
        for (auto& m : tap)
            m.prepare (sampleRate);

    silence.setSize (1, juce::jmax (1, samplesPerBlock));
    silence.clear();

    // FxmeNet: the role is set before prepareToPlay, and prepared again when
    // it changes (FxmeNet's local fallback turns a mirror into a local copy).
    if (net.isMirror())
    {
        engine.setMirrorTelemetry (&net.telemetry());
        lastEditSignature = editSignature();
        netPoll.startTimerHz (10);
    }
    else
    {
        engine.setMirrorTelemetry (nullptr);
        netPoll.stopTimer();
    }
}

void MangoAudioProcessor::releaseResources()
{
}

bool MangoAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in  = layouts.getMainInputChannelSet();
    const auto out = layouts.getMainOutputChannelSet();

    if (! ((in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo())
        && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo())
        && in.size() <= out.size()))
        return false;

    // Each aux output is either off or stereo — the send writes a pair.
    for (int bus = 1; bus <= 2; ++bus)
    {
        const auto aux = layouts.getChannelSet (false, bus);
        if (! (aux.isDisabled() || aux == juce::AudioChannelSet::stereo()))
            return false;
    }
    return true;
}

void MangoAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;

    // A bounce started right after the session was loaded: its sounds may
    // still be being decoded. Offline there is time to wait for them.
    if (isNonRealtime() && samplePool.isDecoding())
        samplePool.waitUntilDecoded (30000);

    const int numSamples = buffer.getNumSamples();

    auto main = getBusBuffer (buffer, false, 0);
    for (int ch = getMainBusNumInputChannels(); ch < main.getNumChannels(); ++ch)
        main.clear (ch, 0, numSamples);

    // The aux buses are additive destinations: whatever the host left in
    // them is not ours, so they start silent every block.
    // (setDataToReferTo, not assignment: these are non-owning views onto the
    // host's buffer — copy-assigning an AudioBuffer would allocate here.)
    juce::AudioBuffer<float> aux[2];
    juce::AudioBuffer<float>* auxPtr[2] { nullptr, nullptr };
    float* auxChannels[2][2] {};
    for (int bus = 0; bus < 2; ++bus)
        if (auto* b = getBus (false, bus + 1); b != nullptr && b->isEnabled())
        {
            const int base = getChannelIndexInProcessBlockBuffer (false, bus + 1, 0);
            const int n    = juce::jmin (2, b->getNumberOfChannels());
            for (int ch = 0; ch < n; ++ch)
                auxChannels[bus][ch] = buffer.getWritePointer (base + ch);
            aux[bus].setDataToReferTo (auxChannels[bus], n, numSamples);
            aux[bus].clear();
            auxPtr[bus] = &aux[bus];
        }

    // mididur follows the last note-on; the voice digits (mididur1..4) follow
    // the notes still held, so note-offs matter too. MIDI passes through.
    for (const auto metadata : midi)
    {
        const auto msg = metadata.getMessage();
        if (msg.isNoteOn())
            engine.midiNoteOn (msg.getNoteNumber());
        else if (msg.isNoteOff())
            engine.midiNoteOff (msg.getNoteNumber());
        else if (msg.isAllNotesOff() || msg.isResetAllControllers())
            engine.midiAllNotesOff();   // a panic must not leave voices stuck
    }

    // Input is metered before the engine runs — it processes `main` in place.
    feedMeter (MeterInput, main, numSamples, getMainBusNumInputChannels());

    // The standalone application has no transport, yet says it is stopped. A
    // bounce is never silenced, whatever the host says of its transport.
    const bool stopWithHost = playersStopWithHost() && ! isNonRealtime()
                           && wrapperType != wrapperType_Standalone;

    engine.process (main, getPlayHead() != nullptr ? getPlayHead()->getPosition()
                                                   : juce::Optional<juce::AudioPlayHead::PositionInfo>(),
                    apvts.getRawParameterValue (pid::drywet)->load(),
                    auxPtr[0], auxPtr[1], stopWithHost);

    feedMeter (MeterOutput, main, numSamples);
    for (int bus = 0; bus < 2; ++bus)
        feedMeter (MeterAux1 + bus,
                   auxPtr[bus] != nullptr ? *auxPtr[bus] : silence, numSamples);
}

void MangoAudioProcessor::feedMeter (int tap, const juce::AudioBuffer<float>& source,
                                     int numSamples, int numChannels)
{
    const int sourceChannels = juce::jlimit (
        0, source.getNumChannels(),
        numChannels < 0 ? source.getNumChannels() : numChannels);
    if (sourceChannels < 1 || numSamples < 1)
        return;

    const int n = juce::jmin (numSamples, source.getNumSamples());
    for (int ch = 0; ch < 2; ++ch)
        meters[(size_t) tap][(size_t) ch].process (
            source.getReadPointer (juce::jmin (ch, sourceChannels - 1)), n);
}

//==============================================================================
void MangoAudioProcessor::auditionSound (int slot, int markerId)
{
    std::vector<std::uint8_t> event;
    fxme::net::ByteWriter w (event);
    w.u8 (auditionEvent);
    w.u8 ((std::uint8_t) slot);
    w.u32 ((std::uint32_t) markerId);
    if (net.isMirror())
        net.postEvent (event.data(), event.size());
    else if (slot == noSlot)
        engine.stopAudition();
    else
        engine.audition (slot, markerId);
}

void MangoAudioProcessor::stopAudition()
{
    auditionSound (noSlot, MangoEngine::wholeSound);
}

//==============================================================================
juce::AudioProcessorValueTreeState::ParameterLayout MangoAudioProcessor::createParameters()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        pid::drywet, "Dry/Wet",
        juce::NormalisableRange<float> (0.0f, 1.0f, 0.001f), 1.0f));

    params.push_back (std::make_unique<juce::AudioParameterInt> (
        pid::seed, "Seed", 0, 99999, 0));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        pid::stepsize, "Step size",
        juce::StringArray { "1/16", "1/8", "1/4", "1/2", "1/1" }, 0));

    params.push_back (std::make_unique<juce::AudioParameterInt> (
        pid::numsteps, "Steps", 1, 64, 16));

    params.push_back (std::make_unique<juce::AudioParameterInt> (
        pid::numlanes, "Lanes", 1, numLanes, defaultNumLanes));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        pid::busmode, "Bus Routing",
        juce::StringArray { "Parallel", "3 after 1+2", "4 after 1-3",
                            "Diamond 1>2,3>4", "Fan-out 1>2,3,4" }, 0));

    // The config bank's only parameter: which slot is active. The configs
    // themselves live in the state tree (see the bank helpers below).
    params.push_back (std::make_unique<juce::AudioParameterInt> (
        pid::config, "Config", 1, numConfigs, 1));
    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        pid::configsync, "Config Recall",
        juce::StringArray { "Immediate", "Next bar", "Next pattern" }, 0));
    for (int b = 0; b < numBuses; ++b)
    {
        const auto nameP = "Bus " + juce::String (b + 1) + " ";
        params.push_back (std::make_unique<juce::AudioParameterFloat> (
            pid::busVol (b), nameP + "Volume",
            juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 1.0f));
        params.push_back (std::make_unique<juce::AudioParameterFloat> (
            pid::busPan (b), nameP + "Pan",
            juce::NormalisableRange<float> (-1.0f, 1.0f, 0.01f), 0.0f));
    }

    MangoEngine::addLaneParameters (params);

    return { params.begin(), params.end() };
}

//==============================================================================
void MangoAudioProcessor::parameterChanged (const juce::String& id, float newValue)
{
    // May fire on any thread — only atomics / async triggers here.
    if (id == pid::stepsize || id == pid::numsteps)
    {
        triggerAsyncUpdate();   // grid applies on the message thread
        return;
    }

    if (id == pid::config)
    {
        // Queue the recall; the async handler applies it (message thread),
        // honouring the timing mode. A state/preset load cancels this.
        pendingRecall.store ((int) newValue - 1);
        triggerAsyncUpdate();
        return;
    }

    if (id == pid::seed)
    {
        engine.noteGlobalParamsChanged();
        return;
    }

    // Per-lane parameters ("l<i>_..."): refresh that lane's sounding block.
    if (id.length() > 2 && id[0] == 'l' && id[2] == '_')
        engine.noteLaneParamsChanged (id.substring (1, 2).getIntValue());
}

void MangoAudioProcessor::handleAsyncUpdate()
{
    absorbEdits ([this] { applyGridFromParameters(); });   // the server applies it too
    sendChangeMessage();    // let the editor repaint the grids

    const int slot = pendingRecall.exchange (-1);
    if (slot < 0)
        return;

    const int sync = (int) apvts.getRawParameterValue (pid::configsync)->load();
    if (sync == 0)
        applyConfig (slot);
    else
        armRecall (slot);
}

void MangoAudioProcessor::timerCallback()
{
    // Quantised recall: wait for the engine to cross the next boundary.
    if (armedSlot < 0)
    {
        stopTimer();
        return;
    }

    const int sync = (int) apvts.getRawParameterValue (pid::configsync)->load();
    const uint32_t now = sync == 2 ? engine.patternWrapCount() : engine.barWrapCount();

    // Boundaries only arrive while the plugin is processing; give up after
    // ~5 s (suspended / not rendering) rather than staying armed forever.
    if (now == armedAtWrap && ++armedTicks < 300)
        return;

    const int slot = armedSlot;
    armedSlot = -1;
    stopTimer();
    applyConfig (slot);
}

void MangoAudioProcessor::applyGridFromParameters()
{
    const auto stepSize = (fxme::SeqStepSize) (int) apvts.getRawParameterValue (pid::stepsize)->load();
    const int  numSteps = (int) apvts.getRawParameterValue (pid::numsteps)->load();
    engine.setGrid (stepSize, numSteps);
}

//==============================================================================
bool MangoAudioProcessor::setBlockContent (int laneIndex, int blockId, const juce::String& text)
{
    {
        const juce::ScopedLock sl (engine.lock());
        engine.sequencerFor (laneIndex).setContent (blockId, text.toStdString());
    }
    engine.rebuildOverrides();
    return ! engine.blockHasParseError (laneIndex, blockId);
}

juce::String MangoAudioProcessor::blockContent (int laneIndex, int blockId) const
{
    const juce::ScopedLock sl (engine.lock());
    if (const auto* b = engine.sequencerFor (laneIndex).blockById (blockId))
        return juce::String (b->content);
    return {};
}

bool MangoAudioProcessor::blockExists (int laneIndex, int blockId) const
{
    if (laneIndex < 0 || laneIndex >= numLanes || blockId < 0)
        return false;
    const juce::ScopedLock sl (engine.lock());
    const auto& seq = engine.sequencerFor (laneIndex);
    const auto* b   = seq.blockById (blockId);
    // A block the grid shrank past the window still exists in the model (it
    // comes back if the grid grows again), but it is invisible, so it must
    // not stay selected with the panel and text field pointing at it.
    return b != nullptr && seq.isInRange (*b);
}

//==============================================================================
void MangoAudioProcessor::generateLane (int laneIndex, const LaneGeneratorSettings& settings, fxme::Random rng)
{
    if (laneIndex < 0 || laneIndex >= numLanes || ! (settings.blocks || settings.overrides || settings.knobs))
        return;

    const auto type = (EffectType) (int) apvts.getRawParameterValue (pid::laneType (laneIndex))->load();
    const auto prefix = pid::lanePrefix (laneIndex) + effectParamPrefix (type);
    LaneSnapshot before;

    // Knobs first: the overrides depend on the filter's mode.
    if (settings.knobs)
        for (auto* p : getParameters())
            if (auto* param = dynamic_cast<juce::RangedAudioParameter*> (p);
                param != nullptr && param->paramID.startsWith (prefix))
            {
                const auto suffix = param->paramID.substring (prefix.length());
                if (! generatorMoves (suffix))
                    continue;
                before.knobs.emplace_back (param, param->getValue());
                param->beginChangeGesture();
                param->setValueNotifyingHost (randomPosition (*param, suffix, settings.knobAmount, rng));
                param->endChangeGesture();
            }

    if (settings.blocks || settings.overrides)
    {
        LaneGeneratorContext context;
        context.formantFilter = apvts.getRawParameterValue (pid::lanePrefix (laneIndex) + "flt_mode")->load() > 1.5f;
        if (type == EffectType::Player)
            for (int s = 0; s < numPoolSlots; ++s)
                if (const auto info = samplePool.info (s); info.recording != nullptr)
                    context.markers[(size_t) s] = info.markers.size();

        auto text = [&]
        {
            return settings.overrides && rng.nextFloat() < settings.overrideShare
                 ? randomOverrides (type, context, rng).toStdString() : std::string();
        };

        const juce::ScopedLock sl (engine.lock());
        auto& seq = engine.sequencerFor (laneIndex);
        before.hasBlocks = true;
        before.blocks = seq.blocks();

        if (settings.blocks)
        {
            for (const auto& b : before.blocks)
                if (seq.isInRange (b))
                    seq.removeBlock (b.id);

            std::vector<std::string> texts;   // the repeats of a block have its text
            for (const auto& b : fxme::generateRhythm (settings.rhythm, seq.getNumSteps(),
                                                       1.0 / seq.getStepSizeBeats(), rng))
            {
                while ((int) texts.size() <= b.index)
                    texts.push_back (text());
                if (const int id = seq.addBlock (b.start, b.length); id >= 0)
                    seq.setContent (id, texts[(size_t) b.index]);
            }
        }
        else
        {
            for (const auto& b : before.blocks)
                if (seq.isInRange (b))
                    seq.setContent (b.id, text());
        }
    }
    engine.rebuildOverrides();

    auto& undo = generateUndo[(size_t) laneIndex];
    if (undo.size() >= maxGenerateUndo)
        undo.erase (undo.begin());
    undo.push_back (std::move (before));
    sendChangeMessage();   // the editor: the selected block may be gone
}

bool MangoAudioProcessor::undoGenerate (int laneIndex)
{
    if (laneIndex < 0 || laneIndex >= numLanes || ! canUndoGenerate (laneIndex))
        return false;

    const auto before = std::move (generateUndo[(size_t) laneIndex].back());
    generateUndo[(size_t) laneIndex].pop_back();

    for (const auto& [param, value] : before.knobs)
    {
        param->beginChangeGesture();
        param->setValueNotifyingHost (value);
        param->endChangeGesture();
    }
    if (before.hasBlocks)
    {
        const juce::ScopedLock sl (engine.lock());
        auto& seq = engine.sequencerFor (laneIndex);
        seq.clear();
        for (const auto& b : before.blocks)   // with their ids, so they play the same draws
            if (seq.addBlockWithId (b.id, b.startStep, b.endStep - b.startStep))
                seq.setContent (b.id, b.content);
    }
    engine.rebuildOverrides();
    sendChangeMessage();
    return true;
}

//==============================================================================
juce::ValueTree MangoAudioProcessor::viewToTree() const
{
    juce::ValueTree tree ("MangoView");
    tree.setProperty ("selectedLane",  viewState.selectedLane,  nullptr);
    tree.setProperty ("selectedBlock", viewState.selectedBlock, nullptr);
    tree.setProperty ("configsShown",  viewState.configsShown,  nullptr);
    tree.setProperty ("presetsShown",  viewState.presetsShown,  nullptr);
    tree.setProperty ("samplesShown",  viewState.samplesShown,  nullptr);
    tree.setProperty ("samplesSlot",   viewState.samplesSlot,   nullptr);
    return tree;
}

void MangoAudioProcessor::viewFromTree (const juce::ValueTree& tree)
{
    if (! tree.hasType ("MangoView"))
    {
        viewState = ViewState{};   // a session from before this existed
        return;
    }

    viewState.selectedLane  = (int)  tree.getProperty ("selectedLane",  -1);
    viewState.selectedBlock = (int)  tree.getProperty ("selectedBlock", -1);
    viewState.configsShown  = (bool) tree.getProperty ("configsShown",  false);
    viewState.presetsShown  = (bool) tree.getProperty ("presetsShown",  false);
    viewState.samplesShown  = (bool) tree.getProperty ("samplesShown",  false);
    viewState.samplesSlot   = juce::jlimit (0, numPoolSlots - 1, (int) tree.getProperty ("samplesSlot", 0));

    // The two panels share the right column, so they can never both be up.
    if (viewState.presetsShown)
        viewState.configsShown = false;
}

//==============================================================================
juce::ValueTree MangoAudioProcessor::sequencersToTree() const
{
    const juce::ScopedLock sl (engine.lock());

    juce::ValueTree tree ("MangoSeq");

    juce::StringArray orderStrings;
    for (int lane : engine.laneOrder())
        orderStrings.add (juce::String (lane));
    tree.setProperty ("laneOrder", orderStrings.joinIntoString (" "), nullptr);

    for (int i = 0; i < numLanes; ++i)
    {
        juce::ValueTree laneTree ("Lane");
        laneTree.setProperty ("index", i, nullptr);
        for (const auto& b : engine.sequencerFor (i).blocks())
        {
            juce::ValueTree blockTree ("Block");
            blockTree.setProperty ("id",    b.id, nullptr);
            blockTree.setProperty ("start", b.startStep, nullptr);
            blockTree.setProperty ("len",   b.endStep - b.startStep, nullptr);
            blockTree.setProperty ("text",  juce::String (b.content), nullptr);
            laneTree.appendChild (blockTree, nullptr);
        }
        tree.appendChild (laneTree, nullptr);
    }
    return tree;
}

void MangoAudioProcessor::sequencersFromTree (const juce::ValueTree& tree)
{
    if (! tree.hasType ("MangoSeq"))
        return;

    for (auto& undo : generateUndo)   // other blocks: nothing to go back to
        undo.clear();

    {
        const juce::ScopedLock sl (engine.lock());

        // Identity default; a saved order with fewer entries (a session from
        // a lower-lane-count build) fills the leading rows and leaves the
        // rest in place, which stays a valid permutation.
        std::array<int, numLanes> order {};
        for (int i = 0; i < numLanes; ++i)
            order[(size_t) i] = i;
        const auto orderStrings = juce::StringArray::fromTokens (
            tree.getProperty ("laneOrder").toString(), " ", "");
        for (int i = 0; i < juce::jmin ((int) orderStrings.size(), (int) numLanes); ++i)
            order[(size_t) i] = orderStrings[i].getIntValue();
        engine.setLaneOrder (order);

        for (const auto& laneTree : tree)
        {
            if (! laneTree.hasType ("Lane"))
                continue;
            const int laneIndex = (int) laneTree.getProperty ("index", -1);
            if (laneIndex < 0 || laneIndex >= numLanes)
                continue;

            auto& seq = engine.sequencerFor (laneIndex);
            seq.clear();
            for (const auto& blockTree : laneTree)
            {
                if (! blockTree.hasType ("Block"))
                    continue;
                const int id    = (int) blockTree.getProperty ("id", -1);
                const int start = (int) blockTree.getProperty ("start", 0);
                const int len   = (int) blockTree.getProperty ("len", 1);
                if (seq.addBlockWithId (id, start, len))
                    seq.setContent (id, blockTree.getProperty ("text").toString().toStdString());
            }
        }
    }

    engine.rebuildOverrides();
}

//==============================================================================
// Sequencer config bank. Configs live in the state tree (child "MangoBank"),
// so they cost no parameters, travel inside sessions and presets, and can
// hold the blocks — which are side state and could never be parameters.

juce::ValueTree MangoAudioProcessor::bankTree()
{
    return apvts.state.getOrCreateChildWithName ("MangoBank", nullptr);
}

juce::ValueTree MangoAudioProcessor::configTree (int slot) const
{
    const auto bank = apvts.state.getChildWithName ("MangoBank");
    if (bank.isValid())
        for (const auto& cfg : bank)
            if (cfg.hasType ("Config") && (int) cfg.getProperty ("index", -1) == slot)
                return cfg;
    return {};
}

bool MangoAudioProcessor::configIsStored (int slot) const
{
    return configTree (slot).isValid();
}

bool MangoAudioProcessor::configHasParams (int slot) const
{
    const auto cfg = configTree (slot);
    return cfg.isValid() && (bool) cfg.getProperty ("hasParams", false);
}

void MangoAudioProcessor::storeConfig (int slot, bool includeParams)
{
    if (slot < 0 || slot >= numConfigs)
        return;

    juce::ValueTree cfg ("Config");
    cfg.setProperty ("index", slot, nullptr);
    cfg.setProperty ("hasParams", includeParams, nullptr);

    juce::ValueTree params ("Params");
    for (auto* p : getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p))
        {
            const auto kind = configParamKind (rp->paramID);
            if (kind == ConfigParamKind::Always
                || (includeParams && kind == ConfigParamKind::Optional))
                params.setProperty (juce::Identifier (rp->paramID),
                                    apvts.getRawParameterValue (rp->paramID)->load(), nullptr);
        }
    cfg.appendChild (params, nullptr);
    cfg.appendChild (sequencersToTree(), nullptr);

    auto bank = bankTree();
    const auto previous = configTree (slot);
    undoSlot = slot;                                       // one level of undo:
    undoTree = previous.isValid() ? previous.createCopy()  // keep what we replace
                                  : juce::ValueTree();     // (invalid = was empty)
    if (previous.isValid())
        bank.removeChild (previous, nullptr);
    bank.appendChild (cfg, nullptr);

    // Storing makes the slot current, so the active marker follows the
    // click. The live setup already *is* that config, so cancel the recall
    // the selector move just queued.
    requestConfigRecallSelectorOnly (slot);
    pendingRecall.store (-1);
    armedSlot = -1;

    noteConfigApplied (slot);
    sendChangeMessage();
    reportState();   // FxmeNet: the bank is state
}

bool MangoAudioProcessor::configIncludeParams() const
{
    // Off by default: a config is a pattern, not a sound. Structure (grid,
    // routing, bus levels, seed) travels regardless.
    const auto bank = apvts.state.getChildWithName ("MangoBank");
    return bank.isValid() ? (bool) bank.getProperty ("includeParams", false) : false;
}

void MangoAudioProcessor::setConfigIncludeParams (bool shouldInclude)
{
    bankTree().setProperty ("includeParams", shouldInclude, nullptr);
    sendChangeMessage();
    reportState();   // FxmeNet: the bank is state
}

void MangoAudioProcessor::clearConfig (int slot)
{
    const auto cfg = configTree (slot);
    if (! cfg.isValid())
        return;

    undoSlot = slot;
    undoTree = cfg.createCopy();
    bankTree().removeChild (cfg, nullptr);
    sendChangeMessage();
    reportState();   // FxmeNet: the bank is state
}

void MangoAudioProcessor::undoStore()
{
    if (undoSlot < 0)
        return;

    auto bank = bankTree();
    const auto current = configTree (undoSlot);
    if (current.isValid())
        bank.removeChild (current, nullptr);
    if (undoTree.isValid())
        bank.appendChild (undoTree.createCopy(), nullptr);

    undoSlot = -1;
    undoTree = juce::ValueTree();
    sendChangeMessage();
    reportState();   // FxmeNet: the bank is state
}

int MangoAudioProcessor::activeConfig() const
{
    return (int) apvts.getRawParameterValue (pid::config)->load() - 1;
}

void MangoAudioProcessor::requestConfigRecall (int slot)
{
    if (slot < 0 || slot >= numConfigs)
        return;

    const bool alreadyActive = activeConfig() == slot;
    requestConfigRecallSelectorOnly (slot);

    // The parameter didn't move, so no recall was queued: force one, which
    // makes re-clicking the active slot a "revert to stored".
    if (alreadyActive)
    {
        // FxmeNet: no parameter moved, so the server knows nothing of this
        // recall; the mirror reports the reverted state (applyConfig).
        reportNextRecall = true;
        pendingRecall.store (slot);
        triggerAsyncUpdate();
    }
}

void MangoAudioProcessor::requestConfigRecallSelectorOnly (int slot)
{
    if (auto* param = apvts.getParameter (pid::config))
    {
        param->beginChangeGesture();
        param->setValueNotifyingHost (param->convertTo0to1 ((float) (slot + 1)));
        param->endChangeGesture();
    }
}

void MangoAudioProcessor::armRecall (int slot)
{
    const int sync = (int) apvts.getRawParameterValue (pid::configsync)->load();
    armedSlot   = slot;
    armedTicks  = 0;
    armedAtWrap = sync == 2 ? engine.patternWrapCount() : engine.barWrapCount();
    startTimerHz (60);   // lands within ~16 ms of the boundary
    sendChangeMessage(); // the panel shows the armed slot
}

void MangoAudioProcessor::applyConfig (int slot)
{
    const auto cfg = configTree (slot);
    if (! cfg.isValid())
        return;   // empty slot: never clobber the live setup

    // FxmeNet: the server recalls the same slot from the same bank (the
    // `config` parameter travels), on the same boundary (timerCallback reads
    // its wrap counters): nothing to send. Except a "revert to stored"
    // (re-clicking the active slot), which moves no parameter: that one is
    // left for pollEditsForNet to report.
    if (std::exchange (reportNextRecall, false))
        applyConfigNow (cfg, slot);
    else
        absorbEdits ([&] { applyConfigNow (cfg, slot); });
}

void MangoAudioProcessor::applyConfigNow (const juce::ValueTree& cfg, int slot)
{
    const auto params = cfg.getChildWithName ("Params");
    for (int i = 0; i < params.getNumProperties(); ++i)
    {
        const auto id = params.getPropertyName (i);
        if (auto* param = apvts.getParameter (id.toString()))
            param->setValueNotifyingHost (
                param->convertTo0to1 ((float) (double) params.getProperty (id)));
    }

    applyGridFromParameters();   // grid before blocks, so ranges are right
    sequencersFromTree (cfg.getChildWithName ("MangoSeq"));

    noteConfigApplied (slot);
    sendChangeMessage();         // editor: reload everything
}

void MangoAudioProcessor::noteConfigApplied (int slot)
{
    signatureIncludesParams = configHasParams (slot);
    signatureAtApply = configSignature (signatureIncludesParams);
}

bool MangoAudioProcessor::configIsModified() const
{
    if (! configIsStored (activeConfig()))
        return false;
    return configSignature (signatureIncludesParams) != signatureAtApply;
}

juce::uint64 MangoAudioProcessor::configSignature (bool includeParams) const
{
    juce::uint64 h = 1469598103934665603ULL;          // FNV-1a
    auto mix = [&h] (juce::uint64 v) { h ^= v; h *= 1099511628211ULL; };

    for (auto* p : getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p))
        {
            const auto kind = configParamKind (rp->paramID);
            if (kind == ConfigParamKind::Always
                || (includeParams && kind == ConfigParamKind::Optional))
            {
                const float v = apvts.getRawParameterValue (rp->paramID)->load();
                juce::uint32 bits;
                std::memcpy (&bits, &v, sizeof (bits));
                mix (bits);
            }
        }

    {
        const juce::ScopedLock sl (engine.lock());
        for (int lane : engine.laneOrder())
            mix ((juce::uint64) lane);
        for (int i = 0; i < numLanes; ++i)
            for (const auto& b : engine.sequencerFor (i).blocks())
            {
                mix ((juce::uint64) ((b.id << 20) ^ (b.startStep << 10) ^ b.endStep));
                mix ((juce::uint64) std::hash<std::string> {} (b.content));
            }
    }
    return h;
}

//==============================================================================
void MangoAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.setProperty ("version", 1, nullptr);
    state.setProperty ("netGeneration", (int) netGeneration.load(), nullptr);

    state.removeChild (state.getChildWithName ("MangoSeq"), nullptr);
    state.appendChild (sequencersToTree(), nullptr);
    state.appendChild (viewToTree(), nullptr);

    juce::MemoryOutputStream mos (destData, true);
    state.writeToStream (mos);
}

void MangoAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    auto tree = juce::ValueTree::readFromData (data, (size_t) sizeInBytes);
    if (! tree.isValid())
        return;
    // "version" property: nothing to migrate against yet (this is version 1),
    // but a future format change needs it to already be there.

    const auto seqTree  = tree.getChildWithName ("MangoSeq");
    const auto viewTree = tree.getChildWithName ("MangoView");
    tree.removeChild (seqTree, nullptr);
    tree.removeChild (viewTree, nullptr);
    netGeneration.store ((std::uint32_t) (int) tree.getProperty ("netGeneration", 0));
    tree.removeProperty ("netGeneration", nullptr);

    // Parameters this session was saved without get their defaults, instead
    // of staying where they are.
    fxme::PresetManager::addMissingParameters (tree, apvts);
    apvts.replaceState (tree);

    applyGridFromParameters();   // grid before blocks, so ranges are right
    sequencersFromTree (seqTree);
    viewFromTree (viewTree);     // before the editor is told to reload
    samplePool.reload();

    // As in the preset hook: the restored session's live setup wins over
    // the config the selector happens to point at.
    pendingRecall.store (-1);
    armedSlot = -1;
    noteConfigApplied (activeConfig());

    // FxmeNet: a state handed over (in a mirror, the server's) is no edit.
    lastEditSignature = editSignature();
    lastSequencerSignature = sequencerSignature();
    reportNextRecall = false;

    sendChangeMessage();         // editor: reload everything
}

//==============================================================================
juce::uint64 MangoAudioProcessor::sequencerSignature() const
{
    juce::uint64 h = 1469598103934665603ULL;          // FNV-1a, as configSignature
    auto mix = [&h] (juce::uint64 v) { h ^= v; h *= 1099511628211ULL; };

    {
        const juce::ScopedLock sl (engine.lock());
        for (int lane : engine.laneOrder())
            mix ((juce::uint64) lane);
        for (int i = 0; i < numLanes; ++i)
            for (const auto& b : engine.sequencerFor (i).blocks())
            {
                mix ((juce::uint64) ((b.id << 20) ^ (b.startStep << 10) ^ b.endStep));
                mix ((juce::uint64) std::hash<std::string> {} (b.content));
            }
    }

    return h;
}

juce::uint64 MangoAudioProcessor::editSignature() const
{
    auto h = sequencerSignature();
    auto mix = [&h] (juce::uint64 v) { h ^= v; h *= 1099511628211ULL; };

    mix ((juce::uint64) (juce::int64) viewState.selectedLane);
    mix ((juce::uint64) (juce::int64) viewState.selectedBlock);
    mix ((viewState.configsShown ? 1u : 0u) | (viewState.presetsShown ? 2u : 0u)
         | (viewState.samplesShown ? 4u : 0u) | ((juce::uint64) viewState.samplesSlot << 3));
    return h;
}

void MangoAudioProcessor::pollEditsForNet()
{
    if (const int applied = (int) std::lround (net.telemetry().scalar (stopsWithHost));
        applied != 0 && applied != (stopSetting.load() ? 2 : 1))
    {
        const std::uint8_t event[] { stopWithHostEvent, (std::uint8_t) (stopSetting.load() ? 1 : 0) };
        net.postEvent (event, sizeof (event));
    }

    // What events carried, in full once the edits have paused (reportEdit).
    if (ticksToFullState > 0 && --ticksToFullState == 0)
        reportState();

    const auto signature = editSignature();
    if (signature == lastEditSignature)
        return;
    lastEditSignature = signature;

    const auto sequencers = sequencerSignature();
    const bool onlyTheView = sequencers == lastSequencerSignature;
    lastSequencerSignature = sequencers;

    juce::ValueTree edit ("MangoEdit");
    edit.appendChild (sequencersToTree(), nullptr);
    edit.appendChild (viewToTree(), nullptr);
    juce::MemoryOutputStream packed;
    {
        juce::GZIPCompressorOutputStream gzip (packed);
        edit.writeToStream (gzip);
    }

    std::vector<std::uint8_t> event;
    fxme::net::ByteWriter w (event);
    w.u8 (sequencerEvent);
    w.u32 (netGeneration.load());
    w.bytes (packed.getData(), packed.getDataSize());
    reportEdit (event, ! onlyTheView);
}

void MangoAudioProcessor::reportState()
{
    if (net.isMirror())
        ++netGeneration;             // events posted until now are in this state
    ticksToFullState = 0;
    net.notifyStateChanged();
}

void MangoAudioProcessor::reportEdit (const std::vector<std::uint8_t>& event, bool fullStateLater)
{
    if (samplePool.storedBytes() > heavyPool
        && net.telemetry().scalar (acceptsEdits) > 0.5f
        && net.postEvent (event.data(), event.size()))
    {
        if (fullStateLater)
            ticksToFullState = ticksBeforeFullState;
        return;
    }
    reportState();
}

void MangoAudioProcessor::applyEdit (std::uint8_t type, fxme::net::ByteReader& r)
{
    if (type == markersEvent)
    {
        const int slot = r.u8();
        const float sensitivity = r.f32();
        const auto length = r.remaining();
        const auto* text = r.take (length);
        if (r.ok() && slot < numPoolSlots)
            samplePool.applyMarkers (slot, sensitivity,
                                     length > 0 ? juce::String::fromUTF8 ((const char*) text, (int) length) : juce::String());
        return;
    }

    const auto length = r.remaining();
    const auto* packed = r.take (length);
    if (packed == nullptr)
        return;
    const auto edit = juce::ValueTree::readFromGZIPData (packed, length);
    if (! edit.hasType ("MangoEdit"))
        return;
    sequencersFromTree (edit.getChildWithName ("MangoSeq"));
    viewFromTree (edit.getChildWithName ("MangoView"));
    sendChangeMessage();
}

//==============================================================================
bool MangoAudioProcessor::hasEditor() const { return true; }

juce::AudioProcessorEditor* MangoAudioProcessor::createEditor()
{
    return new MangoAudioProcessorEditor (*this);
}

//==============================================================================
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new MangoAudioProcessor();
}

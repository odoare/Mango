/*
  ------------------------------------------------------------------------------
    SamplesPane.h

    The sample pool on screen, over the lanes: eight slots, and the waveform
    of the selected one with its markers (fxme::WaveformMarkerEditor).

    Files are loaded with a dialog or dropped: on a slot, which they replace,
    or anywhere else, into the free slots. All the pool logic is in SamplePool;
    this pane only shows and drives it.

    Author: Olivier Doaré, github.com/odoare
    (c) 2026 Olivier Doaré
    SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-FXME-Commercial
  ------------------------------------------------------------------------------
*/

#pragma once

#include <JuceHeader.h>
#include "../PluginProcessor.h"
#include "../Theme.h"
#include "../AppSettings.h"

namespace mng
{

class SamplesPane : public juce::Component,
                    public juce::FileDragAndDropTarget,
                    private juce::ChangeListener,
                    private juce::Timer
{
public:
    explicit SamplesPane (MangoAudioProcessor& p) : processor (p), pool (p.samplePool)
    {
        for (int i = 0; i < numPoolSlots; ++i)
        {
            auto& b = slotButtons[(size_t) i];
            b.accent = theme::mangoAt ((float) i / (float) (numPoolSlots - 1));
            b.setButtonText (juce::String (i + 1));
            b.setMouseClickGrabsKeyboardFocus (false);
            b.onClick = [this, i]
            {
                if (juce::ModifierKeys::getCurrentModifiers().isAltDown())
                    pool.remove (i);
                else
                    select (i);
            };
            addAndMakeVisible (b);
        }

        setupButton (loadButton, "Load...", "Load a sound into this slot; choose several to fill the free ones too");
        loadButton.onClick = [this] { chooseFiles(); };
        setupButton (removeButton, "Remove", "Take this sound out of the plugin (alt-click on a slot does the same)");
        removeButton.onClick = [this] { pool.remove (slot()); };
        setupButton (playButton, "Play", "Play the whole sound; again to stop");
        playButton.onClick = [this]
        {
            if (processor.engine.guiAudition().slot >= 0)
                processor.stopAudition();
            else
                processor.auditionSound (slot(), MangoEngine::wholeSound);
        };
        setupButton (detectButton, "Detect", "Find the onsets again; markers placed or moved by hand stay");
        detectButton.onClick = [this] { pool.setSensitivity (slot(), sensitivity.getValue(), true); };
        setupButton (clearButton, "Clear", "Remove every marker of this sound");
        clearButton.onClick = [this]
        {
            pool.setMarkers (slot(), fxme::SliceMarkers (editor.getSlices().getLength()));
        };
        setupButton (viewButton, "Full view", "Show the whole sound");
        viewButton.onClick = [this] { editor.resetView(); };

        sensitivity.setSliderStyle (juce::Slider::LinearHorizontal);
        sensitivity.setRange (0.0, 100.0, 1.0);
        // The bar shows the value only: the name goes with it.
        sensitivity.textFromValueFunction = [] (double v)
        {
            return "Sensitivity " + juce::String (juce::roundToInt (v)) + " %";
        };
        sensitivity.valueFromTextFunction = [] (const juce::String& text)
        {
            return text.retainCharacters ("0123456789.").getDoubleValue();
        };
        sensitivity.setDoubleClickReturnValue (true, SamplePool::defaultSensitivity);
        sensitivity.setColour (juce::Slider::backgroundColourId,     juce::Colour (0xff2b2b2b));
        sensitivity.setColour (juce::Slider::trackColourId,          theme::mangoGreen.darker (0.9f));
        sensitivity.setColour (juce::Slider::textBoxTextColourId,    theme::text);
        sensitivity.setColour (juce::Slider::textBoxOutlineColourId, theme::mangoGreen.darker (1.2f));
        sensitivity.setTooltip ("How weak an onset may be to get a marker");
        // While it is dragged the markers follow; the edit counts once, at the end.
        sensitivity.onDragStart = [this] { draggingSensitivity = true; };
        sensitivity.onDragEnd = [this]
        {
            draggingSensitivity = false;
            pool.setSensitivity (slot(), sensitivity.getValue(), true);
        };
        sensitivity.onValueChange = [this]
        {
            pool.setSensitivity (slot(), sensitivity.getValue(), ! draggingSensitivity);
        };
        addAndMakeVisible (sensitivity);

        auto colours = editor.getColours();
        colours.plotBackground = juce::Colour (0xff14120f);
        colours.text      = theme::text;
        colours.dimText   = theme::dimText;
        colours.panelLine = theme::panelLine;
        editor.setColours (colours);
        editor.setChannelColours ({ theme::mangoGreen, theme::mangoGreen.brighter (0.5f) });
        editor.setMarkerColours ({ theme::mangoYellow, theme::mangoRed.brighter (0.2f), juce::Colours::white });
        editor.onSlicesChanged = [this] (const fxme::SliceMarkers& m) { pool.setMarkers (slot(), m); };
        editor.onMarkerClicked = [this] (int id) { processor.auditionSound (slot(), id); };
        addAndMakeVisible (editor);

        theme::styleInfo (info, theme::mangoGreen);
        info.setInfo ("Samples",
            "Up to eight sounds of at most 30 seconds, saved inside the session "
            "and inside presets: the original files are not needed afterwards. "
            "All lanes and all configs share them.\n\n"
            "LOADING\n\n"
            "Load puts files into the selected slot and then into the free "
            "ones. You can also drop files here: on a slot to replace what it "
            "holds, anywhere else to fill free slots. Alt-click on a slot, or "
            "Remove, takes its sound out. Loading a preset replaces all the "
            "sounds with the preset's.\n\n"
            "MARKERS\n\n"
            "Markers are the places a sound can be started from. They are "
            "found at the onsets when a sound is loaded; Sensitivity decides "
            "how weak an onset may be.\n\n"
            "Double-click to add a marker, drag one to move it, alt-click to "
            "remove it, click it to hear its slice. A marker you placed or "
            "moved is drawn in red and is never touched by the detection; the "
            "yellow ones are replaced each time it runs, so one you removed "
            "can come back.\n\n"
            "VIEW\n\n"
            "Wheel to zoom in time, shift and wheel (or a drag) to scroll, alt "
            "and wheel to zoom in level. Full view shows everything again.\n\n"
            "SIZE\n\n"
            "The sounds are stored without loss. The size shown is what they "
            "add to the session and to each preset saved. Above 60 MB, FxmeNet "
            "can no longer send the plugin's state to its server.");
        addAndMakeVisible (info);

        pool.addChangeListener (this);
        startTimerHz (25);
    }

    ~SamplesPane() override
    {
        pool.removeChangeListener (this);
    }

    /** Shows the slot of the processor's view state (after a session load). */
    void refresh()
    {
        const int current = slot();
        const auto shown = pool.info (current);

        for (int i = 0; i < numPoolSlots; ++i)
        {
            const auto state = i == current ? shown : pool.info (i);
            auto& b = slotButtons[(size_t) i];
            b.name     = state.name;
            b.busy     = state.busy;
            b.failed   = state.message.isNotEmpty() && state.recording == nullptr;
            b.selected = i == current;
            b.setTooltip (state.name);
            b.repaint();
        }

        if (! isVisible())
            return;                 // the waveform is copied when it is looked at

        if (shown.recording != recording || (recording == nullptr && editor.hasData()))
        {
            recording = shown.recording;
            showRecording();
        }
        editor.setSlices (shown.markers);

        const bool ready = recording != nullptr && ! shown.busy;
        loadButton.setEnabled (! shown.busy);
        removeButton.setEnabled (shown.name.isNotEmpty());
        for (juce::Component* c : { (juce::Component*) &playButton, (juce::Component*) &detectButton,
                                    (juce::Component*) &clearButton, (juce::Component*) &viewButton,
                                    (juce::Component*) &sensitivity, (juce::Component*) &editor })
            c->setEnabled (ready);
        if (! draggingSensitivity)
            sensitivity.setValue (shown.sensitivity, juce::dontSendNotification);

        message = notice.isNotEmpty() ? notice : shown.message;
        if (shown.busy)
            description = "Reading...";
        else if (recording != nullptr)
            description = shown.name + "   " + juce::String (recording->audio.getNumSamples() / recording->sampleRate, 2)
                        + " s   " + juce::String (recording->sampleRate / 1000.0, 1) + " kHz   "
                        + (recording->audio.getNumChannels() > 1 ? "stereo   " : "mono   ")
                        + juce::String (shown.markers.size()) + (shown.markers.size() == 1 ? " marker" : " markers");
        else
            description = shown.name;

        const double megabytes = (double) pool.storedBytes() / (1024.0 * 1024.0);
        tooBigForNet = megabytes > 60.0;
        size = megabytes > 0.0 ? "Adds " + juce::String (megabytes, 1) + " MB to the session" : juce::String();
        repaint();
    }

    //==========================================================================
    void paint (juce::Graphics& g) override
    {
        const auto b = getLocalBounds().toFloat();
        g.setColour (theme::panel);
        g.fillRoundedRectangle (b, 6.0f);
        g.setColour (theme::mangoGreen.withAlpha (0.6f));
        g.drawRoundedRectangle (b.reduced (0.5f), 6.0f, 1.0f);

        g.setColour (theme::text);
        g.setFont (titleFont());
        g.drawText ("Samples", titleArea, juce::Justification::centredLeft);

        g.setFont (juce::Font (juce::FontOptions (11.5f)));
        g.setColour (tooBigForNet ? theme::mangoRed.brighter (0.3f) : theme::dimText);
        g.drawText (size + (tooBigForNet ? " (too much for FxmeNet)" : ""), titleArea,
                    juce::Justification::centredRight);

        g.setColour (theme::dimText);
        g.drawText (description, statusArea, juce::Justification::centredLeft);
        g.setColour (theme::mangoYellow);
        g.drawText (message, statusArea, juce::Justification::centredRight);
    }

    void paintOverChildren (juce::Graphics& g) override
    {
        if (recording == nullptr)
        {
            g.setColour (theme::dimText);
            g.setFont (juce::Font (juce::FontOptions (14.0f)));
            g.drawText (description == "Reading..." ? "Reading..." : "Drop sound files here, or use Load",
                        editor.getBounds(), juce::Justification::centred);
        }

        if (dropArea.isEmpty())
            return;
        g.setColour (theme::mangoGreen.withAlpha (0.15f));
        g.fillRoundedRectangle (dropArea.toFloat(), 4.0f);
        g.setColour (theme::mangoGreen);
        g.drawRoundedRectangle (dropArea.toFloat().reduced (1.0f), 4.0f, 2.0f);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (8, 0);
        titleArea = r.removeFromTop (24);
        const int titleWidth = juce::GlyphArrangement::getStringWidthInt (titleFont(), "Samples");
        info.setBounds (titleArea.withTrimmedLeft (titleWidth + theme::infoGap)
                                 .removeFromLeft (theme::infoSize)
                                 .withSizeKeepingCentre (theme::infoSize, theme::infoSize));

        auto slotRow = r.removeFromTop (34);
        for (int i = 0; i < numPoolSlots; ++i)
            slotButtons[(size_t) i].setBounds (slotRow.removeFromLeft (slotRow.getWidth() / (numPoolSlots - i))
                                                      .reduced (2, 0));
        r.removeFromTop (8);

        auto tools = r.removeFromTop (24);
        auto place = [&tools] (juce::Component& c, int width)
        {
            c.setBounds (tools.removeFromLeft (width));
            tools.removeFromLeft (4);
        };
        place (loadButton, 66);
        place (removeButton, 66);
        place (playButton, 56);
        tools.removeFromLeft (10);
        viewButton.setBounds (tools.removeFromRight (74));
        tools.removeFromRight (10);
        place (detectButton, 62);
        place (clearButton, 54);
        sensitivity.setBounds (tools);
        r.removeFromTop (6);

        r.removeFromBottom (4);
        statusArea = r.removeFromBottom (18);
        r.removeFromBottom (2);
        editor.setBounds (r);
    }

    void visibilityChanged() override
    {
        if (isVisible())
            refresh();
    }

    //==========================================================================
    bool isInterestedInFileDrag (const juce::StringArray& files) override
    {
        for (const auto& f : files)
            if (juce::File (f).hasFileExtension (extensions()))
                return true;
        return false;
    }

    void fileDragMove (const juce::StringArray&, int x, int y) override
    {
        const int i = slotAt ({ x, y });
        setDropArea (i >= 0 ? slotButtons[(size_t) i].getBounds() : editor.getBounds());
    }
    void fileDragEnter (const juce::StringArray& files, int x, int y) override { fileDragMove (files, x, y); }
    void fileDragExit (const juce::StringArray&) override                      { setDropArea ({}); }

    void filesDropped (const juce::StringArray& files, int x, int y) override
    {
        setDropArea ({});

        juce::StringArray sounds;
        for (const auto& f : files)
            if (juce::File (f).hasFileExtension (extensions()))
                sounds.add (f);

        // On a slot: there. Elsewhere, never over a sound.
        const int dropped = slotAt ({ x, y });
        const int target = dropped >= 0 ? dropped : pool.freeSlot (slot());
        if (target >= 0)
            import (sounds, target);
        else
            say ("No free slot: drop on a slot to replace its sound");
    }

private:
    struct SlotButton : juce::TextButton
    {
        juce::String name;
        bool selected = false, busy = false, failed = false;
        juce::Colour accent { theme::mangoGreen };

        void paintButton (juce::Graphics& g, bool highlighted, bool) override
        {
            const auto b = getLocalBounds().toFloat().reduced (1.0f);
            const bool filled = name.isNotEmpty();
            g.setColour (selected ? accent : juce::Colour (0xff2b2b2b));
            if (highlighted)
                g.setColour (selected ? accent.brighter (0.2f) : juce::Colour (0xff383838));
            g.fillRoundedRectangle (b, 3.0f);
            if (filled && ! selected)
            {
                g.setColour (accent.withAlpha (0.7f));
                g.drawRoundedRectangle (b.reduced (0.5f), 3.0f, 1.0f);
            }

            const auto ink = selected ? juce::Colours::black : filled ? theme::text : theme::dimText.withAlpha (0.55f);
            auto text = getLocalBounds().reduced (5, 2);
            g.setColour (ink);
            g.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));
            g.drawText (getButtonText(), text.removeFromTop (14), juce::Justification::centredLeft);
            g.setFont (juce::Font (juce::FontOptions (10.5f)));
            g.drawText (busy ? "reading..." : failed && ! filled ? "failed" : filled ? name : "empty",
                        text, juce::Justification::centredLeft, true);
        }
    };

    static juce::Font titleFont() { return juce::Font (juce::FontOptions (14.0f, juce::Font::bold)); }
    static const char* extensions() { return "wav;aif;aiff;flac;ogg;mp3"; }

    int slot() const { return processor.view().samplesSlot; }

    void setupButton (juce::TextButton& b, const juce::String& text, const juce::String& tip)
    {
        b.setButtonText (text);
        b.setTooltip (tip);
        b.setMouseClickGrabsKeyboardFocus (false);
        b.setColour (juce::TextButton::buttonColourId,  juce::Colour (0xff2b2b2b));
        b.setColour (juce::TextButton::textColourOffId, theme::text);
        addAndMakeVisible (b);
    }

    void select (int i)
    {
        notice.clear();
        processor.view().samplesSlot = i;
        refresh();
    }

    void import (const juce::StringArray& paths, int target)
    {
        if (paths.isEmpty())
            return;
        notice.clear();
        processor.view().samplesSlot = target;
        const int left = pool.importFiles (paths, target);
        refresh();
        if (left > 0)
            say (juce::String (left) + (left == 1 ? " file" : " files") + " left out: no free slot");
    }

    void say (const juce::String& text)
    {
        notice = text;             // until the next choice of a slot or a file
        refresh();
    }

    void chooseFiles()
    {
        auto* settings = appProperties().getUserSettings();
        const juce::File folder (settings != nullptr ? settings->getValue ("samplesFolder") : juce::String());
        chooser = std::make_unique<juce::FileChooser> ("Load sounds",
            folder.isDirectory() ? folder : juce::File::getSpecialLocation (juce::File::userMusicDirectory),
            "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
        const int target = slot();
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::canSelectMultipleItems,
            [this, target] (const juce::FileChooser& c)
            {
                juce::StringArray paths;
                for (const auto& f : c.getResults())
                    paths.add (f.getFullPathName());
                if (paths.isEmpty())
                    return;
                if (auto* s = appProperties().getUserSettings())
                    s->setValue ("samplesFolder", juce::File (paths[0]).getParentDirectory().getFullPathName());
                import (paths, target);
            });
    }

    /** Copies the recording into the waveform display. */
    void showRecording()
    {
        if (recording == nullptr)
        {
            editor.clear();
            return;
        }
        const auto& source = recording->audio;
        juce::AudioBuffer<float> audio (source.getNumChannels(), source.getNumSamples());
        for (int ch = 0; ch < audio.getNumChannels(); ++ch)
        {
            // At whole positions the interpolation gives the samples themselves.
            auto* out = audio.getWritePointer (ch);
            for (int i = 0; i < audio.getNumSamples(); ++i)
                out[i] = source.read (ch, 0, (double) i, fxme::MipmappedBuffer::Interpolation::linear);
        }
        editor.setBuffer (audio, recording->sampleRate);
    }

    int slotAt (juce::Point<int> p) const
    {
        for (int i = 0; i < numPoolSlots; ++i)
            if (slotButtons[(size_t) i].getBounds().contains (p))
                return i;
        return -1;
    }

    void setDropArea (juce::Rectangle<int> area)
    {
        if (area == dropArea)
            return;
        dropArea = area;
        repaint();
    }

    void changeListenerCallback (juce::ChangeBroadcaster*) override { refresh(); }

    void timerCallback() override
    {
        if (! isVisible())
            return;
        const auto audition = processor.engine.guiAudition();
        editor.setPlayheads (audition.slot == slot() ? std::vector<double> { audition.position }
                                                     : std::vector<double> {});
        playButton.setButtonText (audition.slot >= 0 ? "Stop" : "Play");
    }

    MangoAudioProcessor& processor;
    SamplePool& pool;

    fxme::InfoButton info;
    std::array<SlotButton, (size_t) numPoolSlots> slotButtons;
    juce::TextButton loadButton, removeButton, playButton, detectButton, clearButton, viewButton;
    fxme::FxmeSlider sensitivity;
    fxme::WaveformMarkerEditor editor;
    std::unique_ptr<juce::FileChooser> chooser;

    std::shared_ptr<const PoolRecording> recording;   // the one the display shows
    juce::String description, message, notice, size;
    bool tooBigForNet = false, draggingSensitivity = false;
    juce::Rectangle<int> titleArea, statusArea, dropArea;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SamplesPane)
};

} // namespace mng

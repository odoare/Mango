/*
  ------------------------------------------------------------------------------
    GeneratorPanel.h

    The dice of a lane's header, and the popup it opens: what to draw (blocks,
    overrides, knobs, each with its switch), Generate and Undo. The popup stays
    open, to draw again until it pleases. Its settings are shared by the lanes
    and remembered machine-wide (AppSettings.h).

    Author: Olivier Doaré, github.com/odoare
    (c) 2027 Olivier Doaré
    SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-FXME-Commercial
  ------------------------------------------------------------------------------
*/

#pragma once

#include <JuceHeader.h>
#include "../AppSettings.h"
#include "../PluginProcessor.h"
#include "../Theme.h"

namespace mng
{

class DiceButton : public juce::Button
{
public:
    DiceButton() : juce::Button ("dice") { setMouseClickGrabsKeyboardFocus (false); }

    void setAccent (juce::Colour c) { accent = c; repaint(); }

    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        const auto b = getLocalBounds().toFloat();
        const float d = juce::jmin (b.getWidth(), b.getHeight()) - 2.0f;
        const auto face = juce::Rectangle<float> (d, d).withCentre (b.getCentre());
        g.setColour (down ? accent.darker (0.3f) : over ? accent.brighter (0.3f) : accent);
        g.fillRoundedRectangle (face, d * 0.2f);

        g.setColour (juce::Colour (0xff181e28));
        const float pip = d * 0.18f;
        for (const auto& p : { juce::Point<float> (-1, -1), { 1, -1 }, { 0, 0 }, { -1, 1 }, { 1, 1 } })
            g.fillEllipse (juce::Rectangle<float> (pip, pip).withCentre (face.getCentre() + p * (d * 0.26f)));
    }

private:
    juce::Colour accent { theme::mangoYellow };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DiceButton)
};

//==============================================================================
class GeneratorPanel : public juce::Component
{
public:
    GeneratorPanel (MangoAudioProcessor& p, int laneIdx, juce::Colour accentColour)
        : processor (p), laneIndex (laneIdx), accent (accentColour)
    {
        lnf.setAccentColour (accent);
        setLookAndFeel (&lnf);

        const auto s = load();

        setUpSwitch (blocksSwitch, "Blocks", s.blocks, "Replace the lane's blocks with new ones");
        setUpSwitch (overridesSwitch, "Overrides", s.overrides,
                     "Write override text in the blocks, in place of the text they have");
        setUpSwitch (knobsSwitch, "Knobs", s.knobs,
                     "Move the effect's knobs around where they are (not its levels, nor the Std knobs)");

        setUpKnob (densityKnob, "Density", 5.0, 100.0, 100.0 * s.rhythm.density, "How much of the lane is covered, in percent");
        setUpKnob (minKnob, "Min", 1.0, 16.0, s.rhythm.minLength, "The shortest block, in steps");
        setUpKnob (maxKnob, "Max", 1.0, 16.0, s.rhythm.maxLength, "The longest block, in steps");
        setUpKnob (onBeatKnob, "On beat", 0.0, 100.0, 100.0 * s.rhythm.onBeat,
                   "0: blocks start anywhere. 100: nearly always on the strong steps");
        minKnob.onValueChange = [this] { if (maxKnob.getValue() < minKnob.getValue()) maxKnob.setValue (minKnob.getValue()); store(); };
        maxKnob.onValueChange = [this] { if (minKnob.getValue() > maxKnob.getValue()) minKnob.setValue (maxKnob.getValue()); store(); };

        int item = 0;
        for (const int beats : kRepeats)
            repeatBox.addItem (beats == 0 ? "No repeat" : "Repeat every " + juce::String (beats) + (beats == 1 ? " beat" : " beats"), ++item);
        repeatBox.setSelectedId (1 + juce::jmax (0, juce::Array<int> (kRepeats, juce::numElementsInArray (kRepeats)).indexOf (s.rhythm.repeatBeats)),
                                 juce::dontSendNotification);
        repeatBox.setTooltip ("Draw a short pattern and repeat it along the lane");
        repeatBox.onChange = [this] { store(); };
        theme::styleCombo (repeatBox, accent);
        addAndMakeVisible (repeatBox);

        setUpBar (shareBar, 5.0, 100.0, 100.0 * s.overrideShare, {}, " % of blocks", "How many blocks get a text");
        setUpBar (amountBar, 1.0, 100.0, 100.0 * s.knobAmount, juce::String::fromUTF8 ("\xc2\xb1 "), " %",
                  "How far a knob may go from where it is, in percent of its travel");

        for (auto* b : { &generateButton, &undoButton })
        {
            b->setMouseClickGrabsKeyboardFocus (false);
            b->setColour (juce::TextButton::textColourOffId, theme::text);
            addAndMakeVisible (*b);
        }
        generateButton.setColour (juce::TextButton::buttonColourId, accent.darker (1.2f));
        generateButton.onClick = [this] { processor.generateLane (laneIndex, settings()); refresh(); };
        undoButton.setTooltip ("Back to the lane as it was before the last Generate; again for the one before");
        undoButton.onClick = [this] { processor.undoGenerate (laneIndex); refresh(); };

        refresh();
        setSize (270, 2 * kMargin + kTitle + 5 * kRow + kKnobs + 6 * kGap);
    }

    ~GeneratorPanel() override
    {
        if (auto* file = appProperties().getUserSettings())
            file->saveIfNeeded();
        setLookAndFeel (nullptr);
    }

    /** In a callout pointing at `anchor`, a child of the editor: drawn at its scale. */
    static void launch (juce::Component& anchor, MangoAudioProcessor& processor, int laneIndex, juce::Colour accent)
    {
        if (auto* editor = anchor.findParentComponentOfClass<juce::AudioProcessorEditor>())
            juce::CallOutBox::launchAsynchronously (std::make_unique<GeneratorPanel> (processor, laneIndex, accent),
                                                    editor->getLocalArea (&anchor, anchor.getLocalBounds()), editor);
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (accent);
        g.setFont (juce::Font (juce::FontOptions (13.0f, juce::Font::bold)));
        g.drawText ("Random lane", getLocalBounds().reduced (kMargin).removeFromTop (kTitle), juce::Justification::centredLeft);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (kMargin);
        area.removeFromTop (kTitle + kGap);

        auto row = area.removeFromTop (kRow);
        blocksSwitch.setBounds (row.removeFromLeft (kSwitch));
        row.removeFromLeft (kGap);
        repeatBox.setBounds (row.reduced (0, 1));
        area.removeFromTop (kGap);
        row = area.removeFromTop (kKnobs);
        const int w = row.getWidth() / 4;
        for (auto* k : { &densityKnob, &minKnob, &maxKnob, &onBeatKnob })
            k->setBounds (row.removeFromLeft (w).reduced (2, 0));
        area.removeFromTop (kGap);

        for (auto [button, bar] : { std::pair { &overridesSwitch, &shareBar }, std::pair { &knobsSwitch, &amountBar } })
        {
            row = area.removeFromTop (kRow);
            button->setBounds (row.removeFromLeft (kSwitch));
            row.removeFromLeft (kGap);
            bar->setBounds (row.reduced (0, 1));
            area.removeFromTop (kGap);
        }

        area.removeFromTop (kGap);
        row = area.removeFromTop (kRow);
        undoButton.setBounds (row.removeFromRight (kSwitch));
        row.removeFromRight (kGap);
        generateButton.setBounds (row);
    }

private:
    static constexpr int kMargin = 10, kTitle = 18, kGap = 7, kRow = 24, kKnobs = 66, kSwitch = 80;
    static constexpr int kRepeats[] = { 0, 1, 2, 4, 8 };

    void setUpSwitch (fxme::AccentToggle& b, const juce::String& text, bool on, const juce::String& tip)
    {
        b.setButtonText (text);
        b.setAccent (accent, theme::text);
        b.setToggleState (on, juce::dontSendNotification);
        b.setTooltip (tip);
        b.onClick = [this] { store(); refresh(); };
        addAndMakeVisible (b);
    }

    void setUpKnob (fxme::FxmeSlider& s, const juce::String& name, double lo, double hi, double value, const juce::String& tip)
    {
        theme::styleKnob (s, name, accent);
        setUpSlider (s, lo, hi, value, tip);
    }

    void setUpBar (fxme::FxmeSlider& s, double lo, double hi, double value,
                   const juce::String& before, const juce::String& after, const juce::String& tip)
    {
        theme::styleKnob (s, {}, accent);
        s.setSliderStyle (juce::Slider::LinearHorizontal);
        s.textFromValueFunction = [before, after] (double v) { return before + juce::String (juce::roundToInt (v)) + after; };
        s.valueFromTextFunction = [] (const juce::String& t) { return t.retainCharacters ("0123456789.").getDoubleValue(); };
        setUpSlider (s, lo, hi, value, tip);
    }

    void setUpSlider (fxme::FxmeSlider& s, double lo, double hi, double value, const juce::String& tip)
    {
        s.setRange (lo, hi, 1.0);
        s.setNumDecimalPlacesToDisplay (0);
        s.setValue (value, juce::dontSendNotification);
        s.setTooltip (tip);
        s.onValueChange = [this] { store(); };
        addAndMakeVisible (s);
    }

    LaneGeneratorSettings settings() const
    {
        LaneGeneratorSettings s;
        s.blocks             = blocksSwitch.getToggleState();
        s.rhythm.density     = (float) densityKnob.getValue() / 100.0f;
        s.rhythm.minLength   = juce::roundToInt (minKnob.getValue());
        s.rhythm.maxLength   = juce::roundToInt (maxKnob.getValue());
        s.rhythm.onBeat      = (float) onBeatKnob.getValue() / 100.0f;
        s.rhythm.repeatBeats = kRepeats[juce::jmax (0, repeatBox.getSelectedId() - 1)];
        s.overrides          = overridesSwitch.getToggleState();
        s.overrideShare      = (float) shareBar.getValue() / 100.0f;
        s.knobs              = knobsSwitch.getToggleState();
        s.knobAmount         = (float) amountBar.getValue() / 100.0f;
        return s;
    }

    static LaneGeneratorSettings load()
    {
        LaneGeneratorSettings s;
        if (auto* f = appProperties().getUserSettings())
        {
            s.blocks             = f->getBoolValue ("generateBlocks", s.blocks);
            s.rhythm.density     = (float) f->getDoubleValue ("generateDensity", s.rhythm.density);
            s.rhythm.minLength   = f->getIntValue ("generateMin", s.rhythm.minLength);
            s.rhythm.maxLength   = f->getIntValue ("generateMax", s.rhythm.maxLength);
            s.rhythm.onBeat      = (float) f->getDoubleValue ("generateOnBeat", s.rhythm.onBeat);
            s.rhythm.repeatBeats = f->getIntValue ("generateRepeat", s.rhythm.repeatBeats);
            s.overrides          = f->getBoolValue ("generateOverrides", s.overrides);
            s.overrideShare      = (float) f->getDoubleValue ("generateOverrideShare", s.overrideShare);
            s.knobs              = f->getBoolValue ("generateKnobs", s.knobs);
            s.knobAmount         = (float) f->getDoubleValue ("generateKnobAmount", s.knobAmount);
        }
        return s;
    }

    /** Written to the disk when the popup closes. */
    void store() const
    {
        const auto s = settings();
        if (auto* f = appProperties().getUserSettings())
        {
            f->setValue ("generateBlocks", s.blocks);
            f->setValue ("generateDensity", (double) s.rhythm.density);
            f->setValue ("generateMin", s.rhythm.minLength);
            f->setValue ("generateMax", s.rhythm.maxLength);
            f->setValue ("generateOnBeat", (double) s.rhythm.onBeat);
            f->setValue ("generateRepeat", s.rhythm.repeatBeats);
            f->setValue ("generateOverrides", s.overrides);
            f->setValue ("generateOverrideShare", (double) s.overrideShare);
            f->setValue ("generateKnobs", s.knobs);
            f->setValue ("generateKnobAmount", (double) s.knobAmount);
        }
    }

    void refresh()
    {
        const auto s = settings();
        for (juce::Component* c : std::initializer_list<juce::Component*> { &densityKnob, &minKnob, &maxKnob, &onBeatKnob, &repeatBox })
            c->setEnabled (s.blocks);
        shareBar.setEnabled (s.overrides);
        amountBar.setEnabled (s.knobs);
        generateButton.setEnabled (s.blocks || s.overrides || s.knobs);
        undoButton.setEnabled (processor.canUndoGenerate (laneIndex));
    }

    fxme::FxmeLookAndFeel lnf;   // declared first: destroyed after what it draws
    MangoAudioProcessor& processor;
    const int laneIndex;
    const juce::Colour accent;

    fxme::AccentToggle blocksSwitch, overridesSwitch, knobsSwitch;
    fxme::FxmeSlider densityKnob, minKnob, maxKnob, onBeatKnob, shareBar, amountBar;
    juce::ComboBox repeatBox;
    juce::TextButton generateButton { "Generate" }, undoButton { "Undo" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GeneratorPanel)
};

} // namespace mng

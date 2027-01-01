/*
  ------------------------------------------------------------------------------
    SettingsPanel.h

    What the top bar's gear opens: the machine-wide settings (AppSettings.h).
    The GUI size, and whether the Player stops with the DAW. The latter is
    left out of the standalone application, which has no transport.

    Author: Olivier Doaré, github.com/odoare
    (c) 2027 Olivier Doaré
    SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-FXME-Commercial
  ------------------------------------------------------------------------------
*/

#pragma once

#include <JuceHeader.h>
#include "../AppSettings.h"
#include "../Theme.h"

namespace mng
{

class SettingsPanel : public juce::Component
{
public:
    explicit SettingsPanel (bool hasTransport)
    {
        lnf.setAccentColour (theme::mangoYellow);
        setLookAndFeel (&lnf);

        sizeBox.setTooltip ("The size of the window and everything in it, from 50 to 200 % "
                            "(for every instance).");
        theme::styleCombo (sizeBox, theme::mangoYellow);
        addAndMakeVisible (sizeBox);

        stopToggle.setButtonText ("Player stops with the DAW");
        stopToggle.setTooltip ("On: Player lanes are silent while the DAW is stopped. Off: they go on "
                               "playing. The other effects always process the input (for every instance).");
        stopToggle.setAccent (theme::mangoYellow);
        stopToggle.setToggleState (playerStopsWithHost().load(), juce::dontSendNotification);
        stopToggle.onClick = [this] { savePlayerStopsWithHost (stopToggle.getToggleState()); };
        if (hasTransport)
            addAndMakeVisible (stopToggle);

        setSize (230, 2 * kMargin + kTitle + kGap + kRow + (hasTransport ? kGap + kRow : 0));
    }

    ~SettingsPanel() override { setLookAndFeel (nullptr); }

    /** In a callout pointing at `anchor` (the gear), a child of the editor:
        it is drawn at the editor's scale and follows a change of it. */
    static void launch (juce::Component& anchor, juce::Component& editor, bool hasTransport)
    {
        juce::CallOutBox::launchAsynchronously (std::make_unique<SettingsPanel> (hasTransport),
                                                editor.getLocalArea (&anchor, anchor.getLocalBounds()), &editor);
    }

    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds().reduced (kMargin);
        g.setColour (theme::mangoYellow);
        g.setFont (juce::Font (juce::FontOptions (13.0f, juce::Font::bold)));
        g.drawText ("Settings", area.removeFromTop (kTitle), juce::Justification::centredLeft);

        area.removeFromTop (kGap);
        g.setColour (theme::dimText);
        g.setFont (juce::Font (juce::FontOptions (12.0f)));
        g.drawText ("GUI size", area.removeFromTop (kRow).removeFromLeft (kLabel), juce::Justification::centredLeft);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (kMargin);
        area.removeFromTop (kTitle + kGap);
        sizeBox.setBounds (area.removeFromTop (kRow).withTrimmedLeft (kLabel).reduced (0, 1));
        area.removeFromTop (kGap);
        stopToggle.setBounds (area.removeFromTop (kRow));
    }

private:
    static constexpr int kMargin = 10, kTitle = 18, kGap = 6, kRow = 24, kLabel = 70;

    fxme::FxmeLookAndFeel lnf;   // declared first: destroyed after what it draws
    fxme::GuiScaleCombo sizeBox { appProperties() };
    fxme::AccentToggle stopToggle;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SettingsPanel)
};

} // namespace mng

/*
  ------------------------------------------------------------------------------
    PluginEditor.h

    Mango editor: FX-Mechanics top bar; the sequencer lanes (header + rubber
    strip) in the centre, in the engine's display order; right column with
    the global controls, the selected lane's effect panel (one pre-built
    panel per lane x type, visibility-switched) and the selected block's
    override string.

    Author: Olivier Doaré, github.com/odoare
    (c) 2026 Olivier Doaré
    SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-FXME-Commercial
  ------------------------------------------------------------------------------
*/

#pragma once

#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "Theme.h"
#include "AppSettings.h"
#include "Components/LaneRackComponent.h"
#include "Components/BusBar.h"
#include "Components/EffectPanel.h"
#include "Components/BlockTextPanel.h"
#include "Components/PresetOverlay.h"
#include "Components/ConfigPanel.h"
#include "Components/SamplesPane.h"
#include "Components/SettingsPanel.h"
#include "Components/MeterStrip.h"
#include "MangoVersion.h"   // generated: MANGO_VERSION_DISPLAY

//==============================================================================
class MangoAudioProcessorEditor : public fxme::ScalableEditor,   // the GUI size, behind the gear
                                  private juce::Timer,
                                  private juce::ChangeListener
{
public:
    explicit MangoAudioProcessorEditor (MangoAudioProcessor&);
    ~MangoAudioProcessorEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    void selectBlock (int laneIndex, int blockId);
    void refreshVisiblePanel();

    void refreshBlockText();
    void showConfigs (bool shouldShow);
    void showPresets (bool shouldShow);
    void showSamples (bool shouldShow);

    /** Applies the processor's stored view (panel visibility + selected
        block), dropping a selection that no longer exists. */
    void restoreView();

    MangoAudioProcessor& processor;

    fxme::FxmeLookAndFeel lnf;

    fxme::TopBar topBar { "Mango", "modular sound mangler",
                          MANGO_VERSION_DISPLAY,
                          juce::ImageCache::getFromMemory (BinaryData::logo686_png,
                                                           BinaryData::logo686_pngSize) };

    mng::LaneRackComponent rack;
    mng::BusBar busBar;

    // Top bar, left to right: the level meters, then the compact preset
    // strip and its toggle (the full browser covers the right column), then
    // the gear (the machine-wide settings).
    mng::MeterStrip meters { processor };
    fxme::PresetBarComponent presetBar { processor.getPresetManager() };
    juce::TextButton presetToggle;
    fxme::GearButton gearButton;
    mng::PresetOverlay presetOverlay { processor.getPresetManager() };
    juce::Rectangle<int> rightColumnBounds;

    // Right column: globals.
    fxme::FxmeSlider drywetKnob, seedKnob, stepsKnob;
    juce::ComboBox stepSizeBox;
    juce::Label stepSizeLabel;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> drywetAtt, seedAtt, stepsAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> stepSizeAtt;

    // Right column: one panel per (lane, effect type), or the config bank
    // in their place when the Configs button is on.
    std::array<std::array<std::unique_ptr<mng::EffectPanel>, mng::kNumEffectTypes>,
               mng::numLanes> panels;
    juce::Rectangle<int> panelArea;

    fxme::AccentToggle configToggle;
    mng::ConfigPanel configPanel;
    bool configsShown = false;

    // The sample pool, over the lanes (the right column stays usable).
    fxme::AccentToggle samplesToggle;
    mng::SamplesPane samplesPane;

    mng::BlockTextPanel blockText;

    // Covers the whole window; shown once per plugin instance at startup
    // and whenever the top bar's artwork is clicked.
    fxme::SplashOverlay splash;

    // Parented to nullptr so it lives on the desktop above every child
    // window; setLookAndFeel'd in the ctor so it still picks up lnf.
    juce::TooltipWindow tooltipWindow { nullptr, 700 };

    int selectedLane  = -1;   // lane identity
    int selectedBlock = -1;
    int visibleLane = -1, visibleType = -1;

    // Declared last: fixes keyboard focus for all TextEditors under the editor
    // (including FxmeSlider's right-click value entry).
    fxme::TextEntryFocusFixer textEntryFixer { *this };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MangoAudioProcessorEditor)
};

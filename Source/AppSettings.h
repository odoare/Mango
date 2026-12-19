/*
  ------------------------------------------------------------------------------
    AppSettings.h

    Mango's machine-wide settings (one file on disk, shared by every instance
    and every session; see FxmeTools presets/PluginSettings.h for where it
    lives). Holds the GUI size (fxme::ScalableEditor), behind the top bar's
    gear.

    Author: Olivier Doaré, github.com/odoare
  ------------------------------------------------------------------------------
*/

#pragma once

#include <JuceHeader.h>

namespace mng
{

inline juce::ApplicationProperties& appProperties()
{
    return fxme::pluginSettings ("Mango");
}

} // namespace mng

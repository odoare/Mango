/*
  ------------------------------------------------------------------------------
    AppSettings.h

    Mango's machine-wide settings (one file on disk, shared by every instance
    and every session; see FxmeTools presets/PluginSettings.h for where it
    lives), behind the top bar's gear (Components/SettingsPanel.h): the GUI
    size (fxme::ScalableEditor), and whether the Player stops with the host.

    Author: Olivier Doaré, github.com/odoare
  ------------------------------------------------------------------------------
*/

#pragma once

#include <JuceHeader.h>
#include <atomic>

namespace mng
{

inline juce::ApplicationProperties& appProperties()
{
    return fxme::pluginSettings ("Mango");
}

/** Player lanes are silent while the host is stopped. Off by default. Shared
    by the instances of this process, and read on their audio threads; the
    first call reads the file, so make it from the message thread. */
inline std::atomic<bool>& playerStopsWithHost()
{
    static std::atomic<bool> value { []
    {
        auto* s = appProperties().getUserSettings();
        return s != nullptr && s->getBoolValue ("playerStopsWithHost", false);
    }() };
    return value;
}

/** Changes it for every instance, and saves it. Message thread. */
inline void savePlayerStopsWithHost (bool shouldStop)
{
    playerStopsWithHost().store (shouldStop);
    if (auto* s = appProperties().getUserSettings())
    {
        s->setValue ("playerStopsWithHost", shouldStop);
        s->saveIfNeeded();
    }
}

} // namespace mng

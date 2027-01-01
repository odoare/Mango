/*
  ------------------------------------------------------------------------------
    PoolSnapshot.h

    What the engine sees of the sample pool: up to eight sounds with their
    markers, never modified once handed over. SamplePool (Source/) makes a new
    snapshot at every edit; MangoEngine::setSamplePool() swaps it in under the
    engine lock. The audio thread reads it under that lock and never copies a
    shared_ptr, so nothing is ever freed there.

    Author: Olivier Doaré, github.com/odoare
    (c) 2026 Olivier Doaré
    SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-FXME-Commercial
  ------------------------------------------------------------------------------
*/

#pragma once

#include <FxmeTools/dsp/OnsetDetector.h>
#include <FxmeTools/synth/MipmappedBuffer.h>
#include <FxmeTools/synth/SliceMarkers.h>
#include <algorithm>
#include <array>
#include <memory>
#include <vector>

namespace mng
{

inline constexpr int    numPoolSlots   = 8;
inline constexpr double maxPoolSeconds = 30.0;

/** One decoded sound: shared by every snapshot that shows it. */
struct PoolRecording
{
    fxme::MipmappedBuffer audio;
    double sampleRate = 44100.0;
    fxme::OnsetDetector onsets;   // analysed once; the pane picks from it

    // For the pictures in the blocks: the highest level of every
    // `peakLength` samples, as a fraction of the highest of all.
    static constexpr int peakLength = 64;
    std::vector<float> peaks;

    /** The highest level between two positions, in samples; 0 outside. */
    float peakBetween (double from, double to) const noexcept
    {
        float highest = 0.0f;
        const auto count = (double) peaks.size();
        if (to < 0.0 || from >= count * peakLength)
            return highest;
        const auto last = (size_t) std::min (count - 1.0, to / peakLength);
        for (auto i = (size_t) (std::max (0.0, from) / peakLength); i <= last; ++i)
            highest = std::max (highest, peaks[i]);
        return highest;
    }
};

struct PoolSound
{
    std::shared_ptr<const PoolRecording> recording;   // nullptr: nothing to play
    fxme::SliceMarkers markers;
};

struct PoolSnapshot
{
    std::array<PoolSound, (size_t) numPoolSlots> sounds;
};

} // namespace mng

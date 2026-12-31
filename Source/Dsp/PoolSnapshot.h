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
#include <array>
#include <memory>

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

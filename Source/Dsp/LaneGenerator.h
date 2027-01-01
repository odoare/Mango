/*
  ------------------------------------------------------------------------------
    LaneGenerator.h

    What the dice of a lane draws, apart from the blocks themselves
    (fxme::generateRhythm): override strings that suit an effect, and new
    positions for its knobs. MangoAudioProcessor::generateLane puts it all in
    the lane.

    The ranges are chosen to sound: note values, fractions of the envelope,
    frequencies and intervals one would type. Levels (mix, output gain,
    sends, passthrough) are left alone, by both.

    Message thread only.

    Author: Olivier Doaré, github.com/odoare
    (c) 2027 Olivier Doaré
    SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-FXME-Commercial
  ------------------------------------------------------------------------------
*/

#pragma once

#include <JuceHeader.h>
#include "EffectTypes.h"
#include "PoolSnapshot.h"
#include <FxmeTools/midi/RhythmGenerator.h>
#include <array>
#include <cmath>
#include <initializer_list>

namespace mng
{

/** The popup's settings: three parts, each with its switch. */
struct LaneGeneratorSettings
{
    bool  blocks = true;              // replace the lane's blocks
    fxme::RhythmSettings rhythm;

    bool  overrides = false;          // write override strings
    float overrideShare = 0.5f;       // in this share of the blocks

    bool  knobs = false;              // move the effect's knobs
    float knobAmount = 0.25f;         // by at most this share of their travel, either way
};

/** What a draw needs to know of the lane. */
struct LaneGeneratorContext
{
    bool formantFilter = false;       // the Filter's mode: vowels or frequencies
    std::array<int, (size_t) numPoolSlots> markers {};   // of each sound; -1: no sound

    LaneGeneratorContext() { markers.fill (-1); }
};

/** One or two overrides the effect reads. */
inline juce::String randomOverrides (EffectType type, const LaneGeneratorContext& context, fxme::Random& rng)
{
    auto pick = [&rng] (std::initializer_list<const char*> values)
    {
        return juce::String (*(values.begin() + rng.nextInt ((int) values.size())));
    };
    auto number = [&rng] (float lo, float hi, int decimals)
    {
        return juce::String (lo + (hi - lo) * rng.nextFloat(), decimals);
    };
    auto frequency = [&rng] (float lo, float hi)     // as likely in each octave
    {
        return juce::String (juce::roundToInt (lo * std::pow (hi / lo, rng.nextFloat())));
    };

    juce::StringArray options;
    switch (type)
    {
        case EffectType::Gater:
            options = { "dur=" + pick ({ "s8", "s16", "s32", "t8", "t16", "d16" }),
                        "att=" + number (0.1f, 0.7f, 2), "rel=" + number (0.1f, 0.8f, 2) };
            break;
        case EffectType::Grain:
            options = { "dur=" + pick ({ "s8", "s16", "s32", "t16", "t32", "d16" }),
                        "att=" + number (0.1f, 0.5f, 2), "rel=" + number (0.1f, 0.7f, 2) };
            break;
        case EffectType::Delay:
            options = { "dur=" + pick ({ "s8", "s16", "s32", "t8", "t16", "d8", "d16" }),
                        "fb=" + number (0.2f, 0.8f, 2), "damp=" + number (0.1f, 0.7f, 2) };
            break;
        case EffectType::Distortion:
            options = { "model=" + juce::String (rng.nextInt (4)), "drive=" + number (6.0f, 30.0f, 0),
                        "bias=" + number (0.05f, 0.4f, 2), "sag=" + number (0.1f, 0.9f, 2) };
            break;
        case EffectType::FilterEnv:
            options = { "dur=" + pick ({ "s4", "s8", "s16", "t8", "d8", "d16" }),
                        context.formantFilter ? "v0=" + pick ({ "a", "e", "i", "o", "u" }) + " v1=" + pick ({ "a", "e", "i", "o", "u" })
                                              : "f0=" + frequency (80.0f, 6000.0f) + " f1=" + frequency (80.0f, 6000.0f) };
            if (! context.formantFilter)
                options.add ("q=" + number (0.7f, 6.0f, 1));
            break;
        case EffectType::Quantizer:
            options = { "bits=" + number (3.0f, 10.0f, 0), "down=" + number (2.0f, 20.0f, 0) };
            break;
        case EffectType::RingMod:
            options = { "dur=" + pick ({ "s4", "s8", "s16", "t8", "d8" }),
                        "f0=" + frequency (30.0f, 2000.0f) + " f1=" + frequency (30.0f, 2000.0f) };
            break;
        case EffectType::Reverser:
            options = { "dur=" + pick ({ "s4", "s8", "s16", "t8", "d8", "d16" }), "fade=" + number (0.02f, 0.3f, 2) };
            break;
        case EffectType::Freeze:
            options = { "width=" + number (0.0f, 1.0f, 2), pick ({ "w4=0 w8=1", "w4=0 w16=1", "w4=1 wstr=0 wdot=1" }) };
            break;
        case EffectType::AuxSend:
            options = { "dur=" + pick ({ "s8", "s16", "s32", "t8", "t16", "d16" }),
                        "att=" + number (0.1f, 0.7f, 2), "rel=" + number (0.1f, 0.8f, 2) };
            break;
        case EffectType::Panner:
            options = { "dur=" + pick ({ "s8", "s16", "s32", "t8", "t16", "d16" }),
                        "mode=" + juce::String (rng.nextInt (4)), "glide=" + number (0.0f, 0.6f, 2) };
            break;
        case EffectType::Player:
        {
            options = { "dur=" + pick ({ "s4", "s8", "s16", "s32", "t8", "t16", "d8" }),
                        "pitch=" + pick ({ "-12", "-7", "-5", "-3", "3", "5", "7", "12" }),
                        "speed=" + pick ({ "0.5", "0.75", "1.25", "1.5", "2" }) };
            juce::Array<int> loaded;
            for (int s = 0; s < numPoolSlots; ++s)
                if (context.markers[(size_t) s] >= 0)
                    loaded.add (s);
            if (! loaded.isEmpty())
            {
                const int s = loaded[rng.nextInt (loaded.size())];
                const int markers = context.markers[(size_t) s];
                options.add ("snd=" + juce::String (s + 1)
                             + (markers > 0 ? " mark=" + juce::String (rng.nextInt (1, markers + 1)) : juce::String()));
            }
            break;
        }
    }

    if (options.isEmpty())
        return {};
    const int first = rng.nextInt (options.size());
    if (options.size() < 2 || rng.nextBool())
        return options[first];
    const int second = (first + rng.nextInt (1, options.size())) % options.size();
    return options[juce::jmin (first, second)] + " " + options[juce::jmax (first, second)];
}

/** What the ids of an effect's parameters start with, after the lane's prefix. */
inline const char* effectParamPrefix (EffectType type)
{
    switch (type)
    {
        case EffectType::Gater:      return "gate_";
        case EffectType::Grain:      return "grain_";
        case EffectType::Delay:      return "dly_";
        case EffectType::Distortion: return "dist_";
        case EffectType::FilterEnv:  return "flt_";
        case EffectType::Quantizer:  return "qnt_";
        case EffectType::RingMod:    return "ring_";
        case EffectType::Reverser:   return "rev_";
        case EffectType::Freeze:     return "frz_";
        case EffectType::AuxSend:    return "aux_";
        case EffectType::Panner:     return "pan_";
        case EffectType::Player:     return "play_";
    }
    return "";
}

/** Whether the dice moves this parameter of an effect (id without the lane
    and effect prefixes): not the levels, and not the Std knobs, which add a
    randomness of their own to every block. */
inline bool generatorMoves (const juce::String& suffix)
{
    return ! suffix.endsWith ("std") && suffix != "mix" && suffix != "gain" && suffix != "pass"
        && suffix != "amp" && suffix != "send1" && suffix != "send2";
}

/** A new position for a parameter, from 0 to 1. A choice is drawn again, the
    more often the larger the amount. */
inline float randomPosition (const juce::RangedAudioParameter& param, const juce::String& suffix,
                             float amount, fxme::Random& rng)
{
    const float now = param.getValue();
    if (const auto* choice = dynamic_cast<const juce::AudioParameterChoice*> (&param))
        return rng.nextFloat() < amount ? param.convertTo0to1 ((float) rng.nextInt (choice->choices.size())) : now;

    float next = juce::jlimit (0.0f, 1.0f, now + amount * rng.nextBipolar());
    if (suffix == "fb")          // a feedback near 1 rings on: only where it was already
        next = juce::jmin (next, juce::jmax (now, param.convertTo0to1 (0.9f)));
    return next;
}

} // namespace mng

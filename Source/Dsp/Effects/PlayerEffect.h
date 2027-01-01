/*
  ------------------------------------------------------------------------------
    PlayerEffect.h

    Plays the sample pool. At block entry the lane draws one sound (by the
    eight sound weights), one of its markers (each as likely), a retrigger
    duration (the usual note-value weights), and the pitch, the speed and the
    envelope around their knobs, spread by the Std ones. The block then
    retriggers that same slice, unchanged, until it ends.

    A hit lasts until the first of: the next hit, the end of the slice, the
    end of the block. Attack and release are fractions of that length, so the
    release is always heard. Under them, short fixed fades keep the edges from
    clicking. A hit that would start at the end of the block does not.

    The result is added to the lane's input; Pass scales the latter for as
    long as the block lasts (1: added, 0: replaced).

    While sound is not allowed (setSoundAllowed: the host is stopped), the
    hits go on unheard and the input passes untouched, after a short fade.

    Pitch and speed are independent in Stretch mode. In Tape mode they
    multiply into one reading speed, as on a tape.

    Two draws do not use a cumulated table: each candidate gets a number of
    its own and the best one wins. Loading, removing or silencing a sound then
    only changes the blocks that played it, or that will play it; the same
    goes for the markers (fxme::SliceMarkers::draw).

    Overrides: snd (1 to 8), mark (1 to the number of markers, as numbered in
    the Samples pane), pitch (semitones), speed; these pin the value, without
    the Std. dur, att, rel, attcurve, relcurve, mode, gain, pass as elsewhere.

    Author: Olivier Doaré, github.com/odoare
    (c) 2027 Olivier Doaré
    SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-FXME-Commercial
  ------------------------------------------------------------------------------
*/

#pragma once

#include "../EffectBase.h"
#include "../DurationWeights.h"
#include "../PoolSnapshot.h"
#include <FxmeTools/synth/SlicePlayer.h>
#include <limits>

namespace mng
{

class PlayerEffect : public EffectBase
{
public:
    static constexpr float kMaxPitch = 24.0f;                    // semitones, either way
    static constexpr float kMinSpeed = 0.25f, kMaxSpeed = 4.0f;

    /** The draw indices of a block, shared with its picture. */
    enum Draw : uint64_t { drawDur = 0, drawSound = 1, drawAtt = 2, drawRel = 4, drawAttCurve = 6,
                           drawRelCurve = 8, drawPitch = 10, drawSpeed = 12, drawMarker = 14 };

    static void addParameters (std::vector<std::unique_ptr<juce::RangedAudioParameter>>& params,
                               const juce::String& lanePrefix, const juce::String& nameP)
    {
        const auto id   = lanePrefix + "play_";
        const auto name = nameP + "Play";
        auto add = [&] (const char* suffix, const char* label, float lo, float hi, float step, float def, float centre = 0.0f)
        {
            juce::NormalisableRange<float> range (lo, hi, step);
            if (centre > 0.0f)
                range.setSkewForCentre (centre);
            params.push_back (std::make_unique<juce::AudioParameterFloat> (
                id + suffix, name + " " + label, range, def));
        };

        DurationWeights::addParameters (params, id, name);
        for (int s = 0; s < numPoolSlots; ++s)
            params.push_back (std::make_unique<juce::AudioParameterFloat> (
                id + "s" + juce::String (s + 1), name + " P(Sound " + juce::String (s + 1) + ")",
                juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 1.0f));

        add ("att",         "Attack",            0.0f, 1.0f, 0.001f, 0.0f);
        add ("attstd",      "Attack Std",        0.0f, 0.5f, 0.001f, 0.0f);
        add ("rel",         "Release",           0.0f, 1.0f, 0.001f, 0.02f);
        add ("relstd",      "Release Std",       0.0f, 0.5f, 0.001f, 0.0f);
        add ("attcurve",    "Attack Curve",      0.0f, 1.0f, 0.01f,  0.5f);
        add ("attcurvestd", "Attack Curve Std",  0.0f, 0.5f, 0.001f, 0.0f);
        add ("relcurve",    "Release Curve",     0.0f, 1.0f, 0.01f,  0.5f);
        add ("relcurvestd", "Release Curve Std", 0.0f, 0.5f, 0.001f, 0.0f);
        add ("pitch",       "Pitch",             -kMaxPitch, kMaxPitch, 0.1f, 0.0f);
        add ("pitchstd",    "Pitch Std",         0.0f, 12.0f, 0.1f, 0.0f);          // semitones
        add ("speed",       "Speed",             kMinSpeed, kMaxSpeed, 0.01f, 1.0f, 1.0f);
        add ("speedstd",    "Speed Std",         0.0f, 1.0f, 0.01f, 0.0f);          // octaves
        params.push_back (std::make_unique<juce::AudioParameterChoice> (
            id + "mode", name + " Mode", juce::StringArray { "Stretch", "Tape" }, 0));
        params.push_back (std::make_unique<juce::AudioParameterChoice> (
            id + "end", name + " Slice End", juce::StringArray { "Next marker", "End of sound" }, 0));
        add ("gain",        "Gain",              -24.0f, 24.0f, 0.1f, 0.0f);        // dB
        add ("pass",        "Passthrough",       0.0f, 1.0f, 0.01f, 1.0f);
    }

    void bindParameters (juce::AudioProcessorValueTreeState& apvts, const juce::String& lanePrefix)
    {
        const auto id = lanePrefix + "play_";
        weights.bind (apvts, id);
        for (int s = 0; s < numPoolSlots; ++s)
            soundParams[(size_t) s] = apvts.getRawParameterValue (id + "s" + juce::String (s + 1));
        auto get = [&] (const char* suffix) { return apvts.getRawParameterValue (id + suffix); };
        attParam      = get ("att");       attStdParam      = get ("attstd");
        relParam      = get ("rel");       relStdParam      = get ("relstd");
        attCurveParam = get ("attcurve");  attCurveStdParam = get ("attcurvestd");
        relCurveParam = get ("relcurve");  relCurveStdParam = get ("relcurvestd");
        pitchParam    = get ("pitch");     pitchStdParam    = get ("pitchstd");
        speedParam    = get ("speed");     speedStdParam    = get ("speedstd");
        modeParam     = get ("mode");      endParam         = get ("end");
        gainParam     = get ("gain");      passParam        = get ("pass");
    }

    //==========================================================================
    /** The sound a block plays, -1 if there is none to play. */
    static int chooseSound (const PoolSnapshot& pool, const std::array<float, (size_t) numPoolSlots>& soundWeights,
                            uint64_t seed, int laneIndex, int blockId)
    {
        int best = -1;
        float lowest = 0.0f;
        for (int s = 0; s < numPoolSlots; ++s)
        {
            const float w = soundWeights[(size_t) s];
            if (w <= 0.0f || pool.sounds[(size_t) s].recording == nullptr)
                continue;
            // The first of independent exponential waits, of rates w: sound s
            // wins with probability w over the sum.
            const float u = fxme::detrand::u01 (seed, (uint64_t) laneIndex, (uint64_t) blockId,
                                                drawSound, (uint64_t) (s + 1));
            const float wait = -std::log (juce::jmax (1.0e-7f, u)) / w;
            if (best < 0 || wait < lowest)
            {
                best = s;
                lowest = wait;
            }
        }
        return best;
    }

    /** The rank of the marker a block plays from; -1: the sound has none, it
        is played from its start. */
    static int chooseMarker (const PoolSound& sound, uint64_t seed, int laneIndex, int blockId)
    {
        return sound.markers.draw (fxme::detrand::mix (seed, (uint64_t) laneIndex,
                                                       (uint64_t) blockId, drawMarker));
    }

    /** What a block plays. */
    struct Choice
    {
        int slot = -1, marker = -1;               // marker -1: from the start
        const PoolRecording* recording = nullptr; // nullptr: nothing
        double start = 0.0, end = 0.0;            // in samples of the recording
    };

    /** `snd` and `mark`: the overrides, from 1; 0 without. `toEnd`: the slice
        goes on past the next marker. */
    static Choice choose (const PoolSnapshot* pool, const std::array<float, (size_t) numPoolSlots>& soundWeights,
                          float snd, float mark, bool toEnd, uint64_t seed, int laneIndex, int blockId)
    {
        Choice c;
        if (pool == nullptr)
            return c;
        c.slot = snd > 0.0f ? juce::roundToInt (juce::jlimit (1.0f, (float) numPoolSlots, snd)) - 1
                            : chooseSound (*pool, soundWeights, seed, laneIndex, blockId);
        if (c.slot < 0)
            return c;
        const auto& sound = pool->sounds[(size_t) c.slot];
        if (sound.recording == nullptr)
            return c;

        c.recording = sound.recording.get();
        c.marker = mark > 0.0f && ! sound.markers.isEmpty()
                 ? juce::roundToInt (juce::jlimit (1.0f, (float) sound.markers.size(), mark)) - 1
                 : chooseMarker (sound, seed, laneIndex, blockId);
        c.start = c.marker >= 0 ? sound.markers[c.marker].sample : 0;
        c.end = c.marker >= 0 && ! toEnd ? sound.markers.endOf (c.marker)
                                         : c.recording->audio.getNumSamples();
        return c;
    }

    static float pitchOf (uint64_t seed, int laneIndex, int blockId, float mean, float std)
    {
        return gaussianDraw (seed, (uint64_t) laneIndex, (uint64_t) blockId, drawPitch, mean, std,
                             -kMaxPitch, kMaxPitch);
    }

    /** `std` in octaves: twice as fast is as likely as half as fast. */
    static float speedOf (uint64_t seed, int laneIndex, int blockId, float mean, float std)
    {
        return std::exp2 (gaussianDraw (seed, (uint64_t) laneIndex, (uint64_t) blockId, drawSpeed,
                                        std::log2 (mean), std, std::log2 (kMinSpeed), std::log2 (kMaxSpeed)));
    }

    //==========================================================================
    void prepare (double sr, int, int) override
    {
        sampleRate = sr;
        player.setFades (1.0f, 5.0f);
        player.prepare (sr);
    }

    void reset() override
    {
        player.stop();
        recording = sounding = nullptr;
        pos = 0;
        nextHit = lastHit = 0.0;
        hitStart = hitLength = 0;
        started = false;
        allowedGain = 0.0f;
    }

    void setSoundAllowed (bool allowed) override { soundAllowed = allowed; }

    /** What was playing may be about to be freed. The engine refreshes the
        sounding block afterwards, which finds the slice again. */
    void setSamplePool (const PoolSnapshot* newPool) override
    {
        pool = newPool;
        auto isGone = [this] (const PoolRecording* r)
        {
            if (r != nullptr && pool != nullptr)
                for (const auto& s : pool->sounds)
                    if (s.recording.get() == r)
                        return false;
            return true;
        };
        if (isGone (sounding))
        {
            player.stop();
            sounding = nullptr;
        }
        if (isGone (recording))
            recording = nullptr;
    }

    void onBlockEnter (const BlockContext& ctx) override
    {
        const auto lane = (uint64_t) ctx.laneIndex, block = (uint64_t) ctx.blockId;

        std::array<float, (size_t) numPoolSlots> soundWeights {};
        for (size_t s = 0; s < soundWeights.size(); ++s)
            soundWeights[s] = soundParams[s]->load();
        const auto choice = choose (pool, soundWeights, overrideOr (ctx, OvKey::Snd, 0.0f),
                                    overrideOr (ctx, OvKey::Mark, 0.0f), endParam->load() >= 0.5f,
                                    ctx.seed, ctx.laneIndex, ctx.blockId);
        recording = choice.recording;
        slice.start = choice.start;
        slice.end = choice.end;

        const float pitch = juce::jlimit (-kMaxPitch, kMaxPitch, overrideOr (ctx, OvKey::Pitch,
            pitchOf (ctx.seed, ctx.laneIndex, ctx.blockId, pitchParam->load(), pitchStdParam->load())));
        const float speed = juce::jlimit (kMinSpeed, kMaxSpeed, overrideOr (ctx, OvKey::Speed,
            speedOf (ctx.seed, ctx.laneIndex, ctx.blockId, speedParam->load(), speedStdParam->load())));
        slice.pitchRatio = std::exp2 ((double) pitch / 12.0);
        slice.speed = speed;
        slice.mode = overrideOr (ctx, OvKey::Mode, modeParam->load()) >= 0.5f
                   ? fxme::SlicePlayer::Mode::tape : fxme::SlicePlayer::Mode::stretch;

        attFrac = gaussianFraction (ctx.seed, lane, block, drawAtt,
                                    overrideOr (ctx, OvKey::Att, attParam->load()), attStdParam->load());
        relFrac = gaussianFraction (ctx.seed, lane, block, drawRel,
                                    overrideOr (ctx, OvKey::Rel, relParam->load()), relStdParam->load());
        normaliseAttackRelease (attFrac, relFrac);
        attGamma = attackGammaFor (gaussianFraction (ctx.seed, lane, block, drawAttCurve,
            overrideOr (ctx, OvKey::AttCurve, attCurveParam->load()), attCurveStdParam->load()));
        relGamma = releaseGammaFor (gaussianFraction (ctx.seed, lane, block, drawRelCurve,
            overrideOr (ctx, OvKey::RelCurve, relCurveParam->load()), relCurveStdParam->load()));

        gainOverride = ctx.overrides != nullptr && ctx.overrides->find (OvKey::Gain) != nullptr;
        gainValue    = overrideOr (ctx, OvKey::Gain, 0.0f);
        passOverride = ctx.overrides != nullptr && ctx.overrides->find (OvKey::Pass) != nullptr;
        passValue    = overrideOr (ctx, OvKey::Pass, 1.0f);

        // ---- when ---------------------------------------------------------
        const double beats = resolveTable (ctx, weights).drawBeats (
            fxme::detrand::u01 (ctx.seed, lane, block, drawDur));
        const float seconds = juce::jmax (0.001f, overrideDurSeconds (ctx, OvKey::Dur, (float) (beats * 60.0 / ctx.bpm)));
        interval = juce::jmax (1.0, (double) seconds * ctx.sampleRate);   // not rounded: a triplet does not drift

        // Blocks end on the engine's 32-sample grid: be silent by then.
        blockEnd = ctx.blockLengthSamples > 0 ? juce::jmax (1, ctx.blockLengthSamples - 32)
                                              : std::numeric_limits<int64_t>::max();

        if (! ctx.isReEnter)
        {
            player.stop();
            sounding = nullptr;
            pos = 0;
            nextHit = lastHit = 0.0;
            hitStart = hitLength = 0;
            started = false;
            allowedGain = soundAllowed ? 1.0f : 0.0f;   // nothing sounds yet: no fade
        }
        else if (started)
        {
            // A knob moved: the hit going on follows, another slice waits
            // for the next one.
            nextHit = juce::jmax ((double) pos, lastHit + interval);
            if (player.isPlaying())
            {
                player.setRates (slice.speed, slice.pitchRatio);
                setHitLength();
            }
        }
    }

    void onBlockExit() override
    {
        player.stop();
        sounding = nullptr;
    }

    void process (juce::AudioBuffer<float>& buffer, int startSample, int numSamples) override
    {
        const float gain = juce::Decibels::decibelsToGain (
            juce::jlimit (-60.0f, 24.0f, gainOverride ? gainValue : gainParam->load()));
        const float pass = juce::jlimit (0.0f, 1.0f, passOverride ? passValue : passParam->load());

        const int  numCh  = buffer.getNumChannels();
        const bool stereo = numCh > 1;
        const auto edge   = (float) (sampleRate * kEdgeSeconds);

        for (int i = 0; i < numSamples; ++i, ++pos)
        {
            if ((double) pos >= nextHit && nextHit < (double) blockEnd)
                startHit();

            allowedGain = soundAllowed ? juce::jmin (1.0f, allowedGain + 1.0f / edge)
                                       : juce::jmax (0.0f, allowedGain - 1.0f / edge);

            float l = 0.0f, r = 0.0f;
            const auto t = pos - hitStart;
            if (player.isPlaying() && t < hitLength)
            {
                player.next (l, r);
                const float g = gain * allowedGain * envelope ((float) t, (float) hitLength);
                l *= g;
                r *= g;
            }

            // The input leaves and comes back over the block's edges.
            float through = 1.0f;
            if (pass < 1.0f)
            {
                const float depth = juce::jlimit (0.0f, 1.0f, juce::jmin ((float) (pos + 1), (float) (blockEnd - pos)) / edge);
                through = 1.0f - (1.0f - pass) * depth * allowedGain;
            }

            for (int ch = 0; ch < numCh; ++ch)
            {
                auto& x = buffer.getWritePointer (ch)[startSample + i];
                x = x * through + (stereo ? (ch == 0 ? l : ch == 1 ? r : 0.0f) : 0.5f * (l + r));
            }
        }
    }

private:
    static constexpr double kEdgeSeconds = 0.003;

    void startHit()
    {
        started  = true;
        lastHit  = nextHit;
        nextHit += interval;
        hitStart = pos;
        hitLength = 0;
        player.stop();
        sounding = nullptr;
        if (recording == nullptr)
            return;
        player.start (recording->audio, recording->sampleRate, slice);
        sounding = recording;
        setHitLength();
    }

    void setHitLength()
    {
        if (sounding == nullptr)
            return;
        double step = slice.speed * sounding->sampleRate / sampleRate;
        if (slice.mode == fxme::SlicePlayer::Mode::tape)
            step *= slice.pitchRatio;
        const auto untilNext = (int64_t) std::ceil (nextHit) - hitStart;
        const auto sliceLength = (int64_t) std::ceil ((slice.end - slice.start) / step);
        hitLength = juce::jmax ((int64_t) 0, juce::jmin (untilNext, sliceLength, blockEnd - hitStart));
    }

    float envelope (float t, float length) const
    {
        const float remaining = length - t;
        float g = 1.0f;
        const float attack = attFrac * length, release = relFrac * length;
        if (t + 1.0f < attack)
            g = std::pow ((t + 1.0f) / attack, attGamma);
        if (remaining < release)
            g = juce::jmin (g, std::pow (remaining / release, relGamma));

        const float edge = juce::jmin ((float) (sampleRate * kEdgeSeconds), 0.25f * length);
        return remaining < edge ? g * remaining / edge : g;
    }

    DurationWeights weights;
    std::array<std::atomic<float>*, (size_t) numPoolSlots> soundParams {};
    std::atomic<float>* attParam      = nullptr;
    std::atomic<float>* attStdParam   = nullptr;
    std::atomic<float>* relParam      = nullptr;
    std::atomic<float>* relStdParam   = nullptr;
    std::atomic<float>* attCurveParam = nullptr;
    std::atomic<float>* attCurveStdParam = nullptr;
    std::atomic<float>* relCurveParam = nullptr;
    std::atomic<float>* relCurveStdParam = nullptr;
    std::atomic<float>* pitchParam    = nullptr;
    std::atomic<float>* pitchStdParam = nullptr;
    std::atomic<float>* speedParam    = nullptr;
    std::atomic<float>* speedStdParam = nullptr;
    std::atomic<float>* modeParam     = nullptr;
    std::atomic<float>* endParam      = nullptr;
    std::atomic<float>* gainParam     = nullptr;
    std::atomic<float>* passParam     = nullptr;

    double sampleRate = 44100.0;
    const PoolSnapshot* pool = nullptr;         // the engine's, valid until the next setSamplePool

    fxme::SlicePlayer player;
    const PoolRecording* recording = nullptr;   // what the next hit plays
    const PoolRecording* sounding  = nullptr;   // what `player` reads
    fxme::SlicePlayer::Slice slice;

    float attFrac = 0.0f, relFrac = 0.0f, attGamma = 1.0f, relGamma = 1.0f;
    bool  gainOverride = false, passOverride = false;
    float gainValue = 0.0f, passValue = 1.0f;

    // In samples since the block began.
    int64_t pos = 0, hitStart = 0, hitLength = 0, blockEnd = 0;
    double  interval = 1.0, nextHit = 0.0, lastHit = 0.0;
    bool    started = false;

    bool  soundAllowed = true;
    float allowedGain  = 0.0f;   // follows it over kEdgeSeconds
};

} // namespace mng

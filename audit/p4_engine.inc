// VERBATIM PluginProcessor.cpp lines 342-479
struct PluginProcessor::Engine
{
    Channel left, right;
    BiquadState chorusFilter;
    float scale = 1, bassEnv = 0, roomEnv = 0, keyEnv = 0, phase = 0;
    float rev = 0, bass = 0, room = 0.5f, chorus = 0;
    float rise = 0, fall = 0, effectSpeed = 0, fadeStep = 0, meterSpeed = 0;
    float wet = 1, extMix = 0, level = 0, signalHold = 0, peakHold = 0;
    uint32_t fpdL = 0x783ad71bu, fpdR = 0xb67026d3u;
    Values previous {};
    struct Filters { Coefficients bass, high, low, side; } filters {};

    float timed(float original, float percent = 100) const noexcept
    {
        if (scale == 1 && percent == 100) return original;
        return -std::expm1(std::log1p(-original) * (100.0f / percent) / scale);
    }
    Filters coefficients(const Values& v) const noexcept
    {
        return { shelf.shifted(v[bassFreq], scale), hp.shifted(v[roomHP], scale),
                 lp.shifted(v[roomLP], scale), hp.shifted(v[chorusHP], scale) };
    }
    Values mapped(Values v) const noexcept
    {
        v[bassAttack] = timed(0.0004f, v[bassAttack]);
        v[bassRelease] = timed(0.00016f, v[bassRelease]);
        v[attack] = timed(0.011274f, v[attack]);
        v[release] = timed(0.000113f, v[release]);
        v[input] = juce::Decibels::decibelsToGain(v[input]);
        v[output] = juce::Decibels::decibelsToGain(v[output]);
        // Trim the added shelf component only; unity leaves its original mix intact.
        v[shelfGain] = v[shelfGain] == 0.0f ? 1.0f
            : (std::pow(10.0f, (10.0f + v[shelfGain]) / 20.0f) - 1.0f) / 2.16227766f;
        for (auto i : { ratio, sizeTrim, decay, damping, diffusionTrim, early, lowReturn, chorusDepth, chorusReturn })
            v[i] /= 100.0f;
        // Match the three packed game sliders and the separate action target.
        for (auto i : { boost, space, chorusAmount }) v[i] = std::round(v[i] * 10.0f) / 1000.0f;
        v[synergy] = std::floor(v[synergy] / 100.0f * 1000000.0f) / 1000000.0f;
        return v;
    }

    void process(float& dry_l, float& dry_r, float key, const Values& v, const Filters& c) noexcept
    {
        const float target = v[synergy];
        follow(rev, target, rise, fall);
        if (std::abs(target - rev) < 0.0001f) rev = target;
        const auto smooth = [this](float& x, float to)
        {
            x += (to - x) * effectSpeed;
            if (std::abs(to - x) < 0.0001f) x = to;
        };
        smooth(bass, v[boost]); smooth(room, v[space]); smooth(chorus, v[chorusAmount]);
        const float bass_amount = bass * rev;
        const float shelf_mix = (powf(10, bass_amount) - 1) / 2.16227766f * v[shelfGain];
        const float added_l = (left.bass.run(dry_l, c.bass) - dry_l) * shelf_mix;
        const float added_r = (right.bass.run(dry_r, c.bass) - dry_r) * shelf_mix;
        const float bass_peak = fmaxf(fabsf(added_l), fabsf(added_r));
        follow(bassEnv, bass_peak, v[bassAttack], v[bassRelease]);
        const float bass_gain = bassEnv > v[bassThreshold]
            ? powf(bassEnv / v[bassThreshold], (1 / (1 + 2*bass_amount*v[ratio])) - 1) : 1;
        if (bass_amount > 0.00001f)
        {
            dry_l += added_l * bass_gain;
            dry_r += added_r * bass_gain;
        }

        // INT shapes the room. EXT hands the controls to a separate full-output
        // detector and retains the game's internal room ducking at its tuning.
        const float dry_abs = 0.5f * (fabsf(dry_l) + fabsf(dry_r));
        const auto internal = [&](float setting, float original) { return setting + extMix * (original - setting); };
        follow(roomEnv, dry_abs, internal(v[attack], roomRise), internal(v[release], roomFall));
        const float sc_dim = detectorGain(roomEnv, internal(v[threshold], 0.08f), internal(v[duck], 2.2f));
        follow(keyEnv, key, v[attack], v[release]);
        if ((v[external] > 0 ? keyEnv : roomEnv) > v[threshold]) signalHold = 0.10f;

        const float size = (0.65f + 1.85f*room) * v[sizeTrim] * scale;
        const float diffusion = juce::jlimit(0.0f, 0.7f, 0.25f + 0.10f*room + v[diffusionTrim]);
        const float pre_delay = v[predelay] * 44.1f * scale;
        const float early_l = left.pre.tap(pre_delay), early_r = right.pre.tap(pre_delay);
        left.pre.push(dry_l); right.pre.push(dry_r);
        const float tail_releasing = target + 0.02f < rev ? 1.0f : 0.0f;
        const float feed_l = early_l*0.020f + early_r*0.005f;
        const float feed_r = early_r*0.020f + early_l*0.005f;
        const float feedback = juce::jlimit(0.0f, 0.98f, (0.55f + 0.38f*room) - 0.08f*tail_releasing + v[decay]);
        const float damp = juce::jlimit(0.0f, 0.85f, 0.40f - 0.20f*room + v[damping]);
        const float wet_l = left.roomReturn(0, feed_l, size, feedback, damp, diffusion) + early_l * v[early];
        const float wet_r = right.roomReturn(1, feed_r, size, feedback, damp, diffusion) + early_r * v[early];
        const float wet_mono = 0.5f * (wet_l + wet_r);
        const float wet_stereo = 0.5f * (wet_l - wet_r);
        float bass_late = juce::jlimit(0.0f, 0.3f, room * 2.5f);
        bass_late *= bass_late * (3 - 2*bass_late);
        const float mid_hp = left.high.run(wet_mono, c.high);
        float room_mid = mid_hp + (wet_mono - mid_hp) * bass_late * v[lowReturn];
        float room_side = right.high.run(wet_stereo, c.high);
        const float mid_lp = left.low.run(room_mid, c.low);
        const float side_lp = right.low.run(room_side, c.low);
        room_mid = mid_lp + (room_mid - mid_lp) * room;
        room_side = side_lp + (room_side - side_lp) * room;
        const float wet_gain = room * rev * 2.20f * sc_dim * (1 - 0.10f * tail_releasing);
        const float dry_gain = 1 - 0.15f * room * rev;
        float out_l = dry_l, out_r = dry_r;
        if (room * rev > 0.00001f)
        {
            out_l = dry_l*dry_gain + (room_mid + room_side)*wet_gain;
            out_r = dry_r*dry_gain + (room_mid - room_side)*wet_gain;
        }

        left.history.data[left.history.index] = out_l;
        right.history.data[right.history.index] = out_r;
        const float amount = chorus * rev;
        if (amount > 0.00001f)
        {
            const float depth = 264*chorus * v[chorusDepth];
            const float d1 = (662 + v[delayA]*44.1f + depth*sinf(phase)) * scale;
            const float d2 = (1014 + v[delayB]*44.1f + depth*cosf(phase)) * scale;
            const float va = 0.5f*(left.history.tap(d1) + right.history.tap(d1));
            const float vb = 0.5f*(left.history.tap(d2) + right.history.tap(d2));
            const float voice_side = 2.0f * chorusFilter.run(0.5f*(va - vb), c.side) * v[chorusReturn];
            out_l += amount*voice_side;
            out_r -= amount*voice_side;
        }
        left.history.advance(); right.history.advance();
        phase += 6.28318530718f * v[chorusRate] / (44100 * scale);
        if (phase >= 6.28318530718f) phase -= 6.28318530718f;

        const float maximum = fmaxf(fabsf(out_l), fabsf(out_r));
        if (rev > 0.00001f && chorus + bass + room > 0.00001f && maximum > 0.88f)
        {
            const float gain = soft_knee_limit(maximum, 0.95f, 1.06f) / maximum;
            out_l *= gain; out_r *= gain;
        }
        const float attenuation = detectorGain(keyEnv, v[threshold], v[duck]);
        const float trim = v[output] * (1 + extMix * (attenuation - 1));
        dry_l = out_l * trim;
        dry_r = out_r * trim;
    }
    float roomRise = 0, roomFall = 0;
};

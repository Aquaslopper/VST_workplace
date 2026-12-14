// VERBATIM PluginProcessor.cpp lines 551-590
    for (int n = 0; n < frames; ++n)
    {
        const float t = static_cast<float>(n + 1) * inv;
        Values v = next;
        // The four game macros already have their own sample-wise smoothing.
        for (size_t i = 0; i < count; ++i)
            if (i != boost && i != space && i != chorusAmount && i != synergy && i != external && i != active)
                v[i] = e.previous[i] + t * (next[i] - e.previous[i]);
        const Engine::Filters filters { e.filters.bass.towards(end.bass, t), e.filters.high.towards(end.high, t),
                                        e.filters.low.towards(end.low, t), e.filters.side.towards(end.side, t) };
        e.extMix = advance(e.extMix, next[external]);
        e.wet = advance(e.wet, next[active]);
        e.signalHold = juce::jmax(0.0f, e.signalHold - dt);
        e.peakHold = juce::jmax(0.0f, e.peakHold - dt);
        const T dryL = finiteValue(l[n]) ? l[n] : T{};
        const T dryR = r && finiteValue(r[n]) ? r[n] : dryL;
        float a = static_cast<float>(dryL) * v[input];
        float b = static_cast<float>(dryR) * v[input];
        float key = keyL ? static_cast<float>(juce::jmax(std::abs(keyL[n]), std::abs(keyR[n]))) : 0.0f;
        if (!finiteValue(key)) key = 0.0f;
        if (!finiteValue(a)) a = 0;
        if (!finiteValue(b)) b = 0;
        e.process(a, b, key, v, filters);
        if (!r) a = b = 0.5f * (a + b);
        const bool transparent = e.rev == 0 && v[input] == 1 && v[output] == 1
                               && (e.extMix == 0 || e.keyEnv <= v[threshold] || v[duck] == 0);
        const auto compare = [&](T original, float result, uint32_t& seed)
        {
            if (e.wet == 0.0f || transparent) return original;
            const auto processed = dither<T>(result, seed);
            if (e.wet == 1.0f) return processed;
            return static_cast<T>((1.0f - e.wet) * original + e.wet * processed);
        };
        l[n] = compare(dryL, a, e.fpdL);
        if (r) r[n] = compare(dryR, b, e.fpdR);
        const float absL = std::abs(static_cast<float>(l[n]));
        const float absR = r ? std::abs(static_cast<float>(r[n])) : absL;
        if (juce::jmax(absL, absR) >= 1.0f) e.peakHold = 0.7f;
        e.level += (0.5f * (absL + absR) - e.level) * e.meterSpeed;
    }

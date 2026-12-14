// VERBATIM PluginProcessor.h lines 36-40
    enum Param { boost, bassFreq, shelfGain, bassThreshold, ratio, bassAttack, bassRelease,
                 space, sizeTrim, decay, damping, predelay, diffusionTrim, early, roomHP, roomLP, lowReturn,
                 chorusAmount, chorusRate, chorusDepth, delayA, delayB, chorusHP, chorusReturn,
                 threshold, duck, attack, release, external, input, synergy, output, active, count };
    using Values = std::array<float, count>;

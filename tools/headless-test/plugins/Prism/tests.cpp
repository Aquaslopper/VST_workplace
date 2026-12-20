#include "PrismDSP.h"
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>

namespace
{
int failures = 0;
void check(bool condition, const char* message)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}
}

int main()
{
    check(std::abs(Prism::midiToHz(69.0) - 440.0) < 1.0e-9, "A4 pitch conversion");
    check(std::abs(Prism::midiToHz(60.0) - 261.6255653005986) < 1.0e-9, "C4 pitch conversion");
    check(Prism::wrapPhase(-0.25) >= 0.0 && Prism::wrapPhase(-0.25) < 1.0, "negative phase wrapping");

    for (int wave = 0; wave < 4; ++wave)
    {
        for (double frequency : { 20.0, 110.0, 440.0, 4000.0, 18000.0 })
        {
            for (int i = 0; i < 2048; ++i)
            {
                const double phase = static_cast<double>(i) / 2048.0;
                const double sample = Prism::oscillator(wave, phase, frequency, 48000.0, 0.23);
                check(std::isfinite(sample), "oscillator remains finite");
                check(std::abs(sample) < 2.0, "oscillator stays within bounded range");
            }
        }
    }

    Prism::Envelope env;
    env.noteOn();
    double peak = 0.0;
    for (int i = 0; i < 48000; ++i)
        peak = std::max(peak, env.process(48000.0, 0.01, 0.12, 0.4, 0.1));
    check(peak > 0.98, "envelope reaches attack peak");
    check(std::abs(env.level - 0.4) < 0.01, "envelope settles to sustain");
    env.noteOff();
    for (int i = 0; i < 48000; ++i)
        env.process(48000.0, 0.01, 0.12, 0.4, 0.1);
    check(env.stage == Prism::EnvelopeStage::idle && env.level == 0.0, "release reaches idle");

    Prism::Voice voice;
    Prism::OscillatorParams params;
    voice.start(60, 0.8, Prism::midiToHz(60.0), false);
    double energy = 0.0;
    for (int i = 0; i < 24000; ++i)
    {
        const auto frame = Prism::renderVoice(voice, params, 48000.0, 0.0, 0.0, 0.0, 0.0);
        check(std::isfinite(frame.sample) && std::isfinite(frame.filterEnvelope), "voice render remains finite");
        energy += frame.sample * frame.sample;
    }
    check(energy > 0.1, "active voice produces signal");
    check(voice.phaseA >= 0.0 && voice.phaseA < 1.0, "phase remains wrapped");
    voice.release();
    for (int i = 0; i < 48000 && voice.active; ++i)
        (void) Prism::renderVoice(voice, params, 48000.0, 0.0, 0.0, 0.0, 0.0);
    check(!voice.active, "released voice becomes reusable");

    // Exercise hostile numeric inputs and repeated note starts under sanitizers.
    for (int i = 0; i < 10000; ++i)
    {
        const double hz = (i % 2 == 0) ? 1.0 : 191999.0;
        const auto wave = i % 4;
        const double output = Prism::oscillator(wave, i * 0.61803398875, hz,
                                                 192000.0, (i % 100) / 100.0);
        check(std::isfinite(output), "hostile oscillator sweep remains finite");
    }

    if (failures == 0)
        std::cout << "Prism DSP checks passed\n";
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

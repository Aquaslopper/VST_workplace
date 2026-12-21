// Headless timing of the current engine, not a DAW or cross-machine CPU score.
#include "R6SynthEngine.h"
#include <chrono>
#include <iostream>
#include <memory>
#include <vector>

int main()
{
    constexpr int sampleRate = 48000, blockSize = 256, blocks = 375; // two seconds
    r6::Settings settings;
    settings.envelope = { 0.001f, 0.01f, 1.0f, 0.2f };
    settings.masterDb = -60.0f;
    auto engine = std::make_unique<r6::Engine<float>>();
    std::vector<float> left(blockSize), right(blockSize);
    juce::ScopedNoDenormals noDenormals;
    for (const int oscillators : { 1, 6 })
    {
        for (int i = 0; i < r6::oscillatorCount; ++i)
            settings.oscillators[static_cast<size_t>(i)].level = i < oscillators ? 1.0f : 0.0f;
        for (const int layers : { 1, 8 })
        for (const int notes : { 8, 16 })
        {
            settings.unison = layers;
            settings.detune = layers > 1 ? 20.0f : 0.0f;
            settings.spread = layers > 1 ? 1.0f : 0.0f;
            settings.polyphony = notes;
            engine->prepare(sampleRate, settings);
            for (int i = 0; i < notes; ++i) engine->noteOn(1, 48 + i, 1.0f, settings);
            engine->render(left.data(), right.data(), 0, blockSize); // warm up
            const auto start = std::chrono::steady_clock::now();
            for (int i = 0; i < blocks; ++i)
            {
                engine->update(settings);
                engine->render(left.data(), right.data(), 0, blockSize);
            }
            const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            std::cout << notes << " notes, " << oscillators << " oscillator(s), " << layers << " layer(s): " << seconds
                      << " s to render 2 s of audio; output sample " << left.back() << '\n';
        }
    }
}

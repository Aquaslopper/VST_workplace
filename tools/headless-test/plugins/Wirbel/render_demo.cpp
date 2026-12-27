// Offline demo render for Wirbel: an organ chord progression through the rotary
// cabinet, with the speed switches and brake automated so the rotor inertia is
// audible. Writes a 24-bit stereo WAV.
//
//   TESTS=tools/headless-test/plugins/Wirbel/render_demo.cpp ./tools/headless-test/build.sh plugins/Wirbel
//   tools/headless-test/build/harness docs/wirbel-demo.wav

#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace
{
constexpr double kPi = 3.141592653589793;
constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 256;
constexpr double kDuration = 16.0;

struct Note
{
    int midi = 60;
    double start = 0.0;
    double end = 0.0;
};

struct Voice
{
    bool active = false;
    double start = 0.0;
    double releaseAt = 0.0;
    double phase[2][6] {};
    double ratio[6] {};
    double baseHz = 220.0;
    double amplitude = 0.0;
    float pan = 0.0f;
};

const double kPartials[] = { 1.0, 2.0, 3.0, 4.0, 6.0, 8.0 };
const double kPartialLevels[] = { 1.0, 0.55, 0.32, 0.20, 0.12, 0.07 };

double midiToHz(int midi)
{
    return 440.0 * std::pow(2.0, (midi - 69) / 12.0);
}

void appendWav24(const std::string& path, const std::vector<float>& left, const std::vector<float>& right)
{
    const auto frames = static_cast<uint32_t>(std::min(left.size(), right.size()));
    const uint32_t dataBytes = frames * 2u * 3u;
    const uint16_t channels = 2;
    const uint16_t bits = 24;
    const uint32_t byteRate = static_cast<uint32_t>(kSampleRate) * channels * bits / 8u;

    std::ofstream out(path, std::ios::binary);
    if (!out) { std::printf("cannot open %s\n", path.c_str()); return; }

    auto u32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };

    out.write("RIFF", 4);
    u32(36u + dataBytes);
    out.write("WAVE", 4);
    out.write("fmt ", 4);
    u32(16);
    u16(1);
    u16(channels);
    u32(static_cast<uint32_t>(kSampleRate));
    u32(byteRate);
    u16(static_cast<uint16_t>(channels * bits / 8));
    u16(bits);
    out.write("data", 4);
    u32(dataBytes);

    for (uint32_t i = 0; i < frames; ++i)
    {
        for (int channel = 0; channel < 2; ++channel)
        {
            const auto x = std::clamp(channel == 0 ? left[i] : right[i], -1.0f, 1.0f);
            const auto value = static_cast<int32_t>(std::lround(static_cast<double>(x) * 8388607.0));
            const auto bytes = static_cast<uint32_t>(value);
            out.put(static_cast<char>(bytes & 0xffu));
            out.put(static_cast<char>((bytes >> 8) & 0xffu));
            out.put(static_cast<char>((bytes >> 16) & 0xffu));
        }
    }

    std::printf("wrote %s (%.1f s, 24-bit stereo)\n", path.c_str(), frames / kSampleRate);
}
} // namespace

int main(int argc, char** argv)
{
    const std::string path = argc > 1 ? argv[1] : "docs/wirbel-demo.wav";

    PluginProcessor processor;
    auto layout = processor.getBusesLayout();
    layout.getChannelSet(true, 0) = juce::AudioChannelSet::stereo();
    layout.getChannelSet(false, 0) = juce::AudioChannelSet::stereo();
    processor.setBusesLayout(layout);
    processor.setRateAndBufferSizeDetails(kSampleRate, kBlockSize);
    processor.prepareToPlay(kSampleRate, kBlockSize);

    // Defaults, then the demo automation.
    for (auto* parameter : processor.getParameters())
        parameter->setValueNotifyingHost(parameter->getDefaultValue());

    struct Event { double time; const char* id; float value; };
    const Event events[] = {
        { 0.0, "balance", 50.0f }, { 0.0, "depth", 80.0f }, { 0.0, "width", 110.0f },
        { 0.0, "drive", 15.0f }, { 0.0, "mix", 100.0f }, { 0.0, "level", 0.0f },
        { 4.0, "horn_fast", 1.0f },   // horn spins up: chorale -> tremolo
        { 4.5, "depth", 100.0f },
        { 6.5, "drum_fast", 1.0f },   // drum follows
        { 9.5, "brake", 1.0f },       // both coast down
        { 12.0, "brake", 0.0f },
        { 12.0, "horn_fast", 0.0f },
        { 12.0, "drum_fast", 0.0f },
        { 13.0, "drive", 70.0f },     // amp grit through the rotors
        { 14.5, "width", 60.0f },
    };

    const auto applyEvent = [&processor](const Event& event)
    {
        for (auto* parameter : processor.getParameters())
        {
            auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter);
            auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(parameter);
            if (withId == nullptr || ranged == nullptr || withId->paramID != event.id)
                continue;
            ranged->setValueNotifyingHost(ranged->convertTo0to1(event.value));
            return;
        }
        std::printf("unknown demo parameter %s\n", event.id);
    };

    // Organ progression: C, Am, F, G, C, F, G, C (2 s each).
    const int chords[][5] = {
        { 48, 55, 60, 64, 67 },
        { 45, 52, 57, 60, 64 },
        { 41, 48, 53, 57, 60 },
        { 43, 50, 55, 59, 62 },
        { 48, 55, 60, 64, 67 },
        { 53, 60, 64, 67, 72 },
        { 43, 50, 55, 59, 62 },
        { 48, 55, 60, 64, 67 },
    };

    std::vector<Note> notes;
    for (int chord = 0; chord < 8; ++chord)
    {
        const double start = chord * 2.0;
        const double end = start + 2.0;
        for (int note = 0; note < 5; ++note)
            notes.push_back({ chords[chord][note], start, end });
    }

    const auto totalSamples = static_cast<int>(kDuration * kSampleRate);
    std::vector<float> left(static_cast<size_t>(totalSamples), 0.0f);
    std::vector<float> right(static_cast<size_t>(totalSamples), 0.0f);

    Voice voices[16];
    size_t nextNote = 0;
    size_t nextEvent = 0;
    uint32_t noiseState = 0x1234567u;
    juce::MidiBuffer midi;

    juce::AudioBuffer<float> buffer(2, kBlockSize);
    int renderSample = 0;
    double clickEnvelope = 0.0;

    while (renderSample < totalSamples)
    {
        const auto blockLength = std::min(kBlockSize, totalSamples - renderSample);
        const double blockStart = renderSample / kSampleRate;

        while (nextEvent < std::size(events) && events[nextEvent].time <= blockStart + 1.0e-9)
            applyEvent(events[nextEvent++]);

        buffer.clear();

        for (int i = 0; i < blockLength; ++i)
        {
            const double time = (renderSample + i) / kSampleRate;

            while (nextNote < notes.size() && notes[nextNote].start <= time)
            {
                for (auto& voice : voices)
                {
                    if (voice.active) continue;
                    const auto& note = notes[nextNote];
                    voice.active = true;
                    voice.start = note.start;
                    voice.releaseAt = note.end;
                    voice.amplitude = 0.05;
                    voice.pan = (nextNote % 2 == 0) ? -0.12f : 0.12f;
                    voice.baseHz = midiToHz(note.midi);
                    for (int partial = 0; partial < 6; ++partial)
                    {
                        voice.ratio[partial] = kPartials[partial];
                        voice.phase[0][partial] = 0.0;
                        voice.phase[1][partial] = 0.25;  // slight chamber detune
                    }
                    break;
                }
                ++nextNote;
            }

            const double vibrato = 1.0 + 0.0017 * std::sin(2.0 * kPi * 5.2 * time);
            double leftSample = 0.0;
            double rightSample = 0.0;

            for (auto& voice : voices)
            {
                if (!voice.active) continue;

                double envelope = 1.0;
                if (time < voice.start + 0.015)
                    envelope = (time - voice.start) / 0.015;
                else if (time > voice.releaseAt)
                {
                    envelope = 1.0 - (time - voice.releaseAt) / 0.30;
                    if (envelope <= 0.0)
                    {
                        voice.active = false;
                        continue;
                    }
                }

                double mono = 0.0;
                for (int partial = 0; partial < 6; ++partial)
                {
                    const auto increment = 2.0 * kPi * voice.baseHz * voice.ratio[partial] * vibrato / kSampleRate;
                    voice.phase[0][partial] += increment;
                    voice.phase[1][partial] += increment * 1.0006;
                    if (voice.phase[0][partial] > 2.0 * kPi) voice.phase[0][partial] -= 2.0 * kPi;
                    if (voice.phase[1][partial] > 2.0 * kPi) voice.phase[1][partial] -= 2.0 * kPi;
                    mono += kPartialLevels[partial]
                            * (std::sin(voice.phase[0][partial]) + std::sin(voice.phase[1][partial]));
                }

                mono *= voice.amplitude * envelope * 0.5;
                leftSample += mono * (1.0 - voice.pan);
                rightSample += mono * (1.0 + voice.pan);
            }

            // Key click at every chord change excites the rotors.
            if (std::fmod(time, 2.0) < 1.0 / kSampleRate)
                clickEnvelope = 0.20;
            if (clickEnvelope > 1.0e-5)
            {
                noiseState = noiseState * 1664525u + 1013904223u;
                const auto noise = static_cast<double>((noiseState >> 8) & 0xffff) / 32768.0 - 1.0;
                leftSample += noise * clickEnvelope;
                rightSample += noise * clickEnvelope;
                clickEnvelope *= 0.995;
            }

            // Slow swell so the start and end are clean.
            const auto swell = std::min({ 1.0, time / 0.4, (kDuration - time) / 0.8 });
            buffer.setSample(0, i, static_cast<float>(leftSample * swell));
            buffer.setSample(1, i, static_cast<float>(rightSample * swell));
        }

        processor.processBlock(buffer, midi);

        for (int i = 0; i < blockLength; ++i)
        {
            left[static_cast<size_t>(renderSample + i)] = buffer.getSample(0, i);
            right[static_cast<size_t>(renderSample + i)] = buffer.getSample(1, i);
        }

        renderSample += blockLength;
    }

    float peak = 0.0f;
    double power = 0.0;
    for (int i = 0; i < totalSamples; ++i)
    {
        peak = std::max(peak, std::abs(left[static_cast<size_t>(i)]));
        peak = std::max(peak, std::abs(right[static_cast<size_t>(i)]));
        power += static_cast<double>(left[static_cast<size_t>(i)] * left[static_cast<size_t>(i)])
                 + static_cast<double>(right[static_cast<size_t>(i)] * right[static_cast<size_t>(i)]);
    }
    const auto rms = std::sqrt(power / (2.0 * totalSamples));
    std::printf("rendered: peak %.3f, rms %.3f\n", peak, rms);

    if (peak > 0.99f)
    {
        const auto scale = 0.99f / peak;
        for (auto& sample : left) sample *= scale;
        for (auto& sample : right) sample *= scale;
        std::printf("normalised by %.3f to keep the demo below full scale\n", scale);
    }

    appendWav24(path, left, right);
    return 0;
}

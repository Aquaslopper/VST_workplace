// Headless test suite for SpaceEcho201 (RE-201 style tape echo + spring reverb).
//
// Runs under ASan/UBSan without a GUI. Covers:
//   - silence stays silent and finite (no NaN/Inf, no denormals)
//   - an impulse produces a decaying, discrete-repeat echo tail
//   - Intensity above 100% stays inside the safety clamp for every Mode
//   - Repeat Rate changes mid-stream glide (no clicks or jumps)
//   - double-precision path and NaN input are handled

#include "PluginProcessor.h"

#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

namespace
{
int failures = 0;

void check(bool condition, const std::string& message)
{
    if (condition)
        std::printf("  [ok]   %s\n", message.c_str());
    else
    {
        ++failures;
        std::printf("  [FAIL] %s\n", message.c_str());
    }
}

juce::RangedAudioParameter* findParam(PluginProcessor& p, const char* id)
{
    for (auto* param : p.getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            if (withId->paramID == id)
                return dynamic_cast<juce::RangedAudioParameter*>(param);
    return nullptr;
}

void setFloat(PluginProcessor& p, const char* id, float value)
{
    auto* param = dynamic_cast<juce::AudioParameterFloat*>(findParam(p, id));
    if (param == nullptr)
    {
        ++failures;
        std::printf("  [FAIL] missing float parameter %s\n", id);
        return;
    }
    param->setValueNotifyingHost(param->convertTo0to1(value));
}

void setMode(PluginProcessor& p, int mode)
{
    if (auto* param = findParam(p, "mode"))
        param->setValueNotifyingHost(static_cast<float>(mode - 1) / 11.0f);
}

void prepare(PluginProcessor& p, double sr, int block)
{
    p.setRateAndBufferSizeDetails(sr, block);
    p.prepareToPlay(sr, block);
}

// Runs `total` samples through the float path in blocks of `block`; gen(i) supplies the
// input for both channels. Returns the left output channel.
template <typename Gen>
std::vector<float> render(PluginProcessor& p, int total, int block, Gen gen)
{
    std::vector<float> out;
    out.reserve(static_cast<size_t>(total));
    juce::MidiBuffer midi;
    for (int start = 0; start < total; start += block)
    {
        const int n = juce::jmin(block, total - start);
        juce::AudioBuffer<float> buf(2, n);
        for (int i = 0; i < n; ++i)
        {
            const float x = gen(start + i);
            buf.setSample(0, i, x);
            buf.setSample(1, i, x);
        }
        p.processBlock(buf, midi);
        for (int i = 0; i < n; ++i)
            out.push_back(buf.getSample(0, i));
    }
    return out;
}

bool allFinite(const std::vector<float>& v)
{
    for (float s : v)
        if (!std::isfinite(s))
            return false;
    return true;
}

float peakAbs(const std::vector<float>& v)
{
    float m = 0.0f;
    for (float s : v)
        m = juce::jmax(m, std::abs(s));
    return m;
}

float peakAround(const std::vector<float>& v, int centre, int radius)
{
    float m = 0.0f;
    for (int k = centre - radius; k <= centre + radius; ++k)
        if (k >= 0 && k < static_cast<int>(v.size()))
            m = juce::jmax(m, std::abs(v[static_cast<size_t>(k)]));
    return m;
}

// Deterministic pseudo-noise in [-1, 1] (no rand(): keeps runs reproducible).
float lcgNoise(unsigned& state)
{
    state = state * 1664525u + 1013904223u;
    return static_cast<float>(state >> 8) / 8388608.0f - 1.0f;
}

void testSilence()
{
    std::printf("[silence] default settings, 5 s of digital silence\n");
    PluginProcessor p;
    prepare(p, 48000.0, 512);

    const auto out = render(p, 48000 * 5, 512, [](int) { return 0.0f; });

    bool denormal = false;
    float peak = 0.0f;
    for (float s : out)
    {
        if (s != 0.0f && std::abs(s) < 1.0e-30f)
            denormal = true;
        peak = juce::jmax(peak, std::abs(s));
    }

    check(allFinite(out), "silence in -> finite output");
    check(!denormal, "no denormal values in the output");
    check(peak < 1.0e-9f, "silence in -> silence out");
}

void testImpulseTail()
{
    std::printf("[impulse] Mode 1 (head 1 only), Repeat 100 ms, Intensity 50%%\n");
    PluginProcessor p;
    setMode(p, 1);
    setFloat(p, "repeat_rate", 100.0f);
    setFloat(p, "intensity", 0.5f);
    setFloat(p, "echo_volume", 1.0f);
    setFloat(p, "reverb_volume", 0.0f);
    setFloat(p, "bass", 0.0f);
    setFloat(p, "treble", 0.0f);
    prepare(p, 44100.0, 512);

    const auto out = render(p, 44100 * 2, 512, [](int i) { return i == 0 ? 0.5f : 0.0f; });

    const float p100 = peakAround(out, 4410, 60);   // 1st repeat
    const float p200 = peakAround(out, 8820, 60);   // 2nd repeat
    const float p300 = peakAround(out, 13230, 60);  // 3rd repeat
    const float gap = peakAround(out, 6615, 60);    // halfway between repeats: must be empty
    const float tail = peakAround(out, 80000, 4000); // ~1.8 s: decayed away

    check(allFinite(out), "impulse response is finite");
    check(p100 > 0.05f, "echo appears at the Repeat delay (100 ms)");
    check(p200 > 0.01f && p200 < p100, "second repeat is present and quieter");
    check(p300 < p200, "third repeat keeps decaying");
    check(gap < 0.02f, "no energy between repeats (discrete tape taps)");
    check(tail < 0.01f, "tail decays to near silence within 2 s");
}

void testHeadMapping()
{
    std::printf("[heads] Mode 2 -> head 2 only (200 ms), Mode 3 -> head 3 only (300 ms), Mode 12 -> reverb only\n");
    auto render_mode = [](int mode, float reverbVol)
    {
        auto* p = new PluginProcessor();   // heap: the harness object is large
        setMode(*p, mode);
        setFloat(*p, "repeat_rate", 100.0f);
        setFloat(*p, "intensity", 0.5f);
        setFloat(*p, "echo_volume", 1.0f);
        setFloat(*p, "reverb_volume", reverbVol);
        prepare(*p, 44100.0, 512);
        auto out = render(*p, 44100, 512, [](int i) { return i == 0 ? 0.5f : 0.0f; });
        delete p;
        return out;
    };

    const auto m2 = render_mode(2, 0.0f);
    check(peakAround(m2, 4410, 60) < 0.02f && peakAround(m2, 8820, 60) > 0.05f,
          "Mode 2: nothing at 100 ms, echo at 200 ms");

    const auto m3 = render_mode(3, 0.0f);
    check(peakAround(m3, 4410, 60) < 0.02f && peakAround(m3, 8820, 60) < 0.02f
          && peakAround(m3, 13230, 60) > 0.05f,
          "Mode 3: nothing at 100/200 ms, echo at 300 ms");

    const auto m12 = render_mode(12, 1.0f);
    check(peakAround(m12, 4410, 60) < 0.02f && peakAround(m12, 8820, 60) < 0.02f,
          "Mode 12: no discrete echo repeats");
    // RMS over 0.2-0.5 s (after the dry impulse): reverb tail must be present.
    double sum = 0.0;
    for (int k = 8820; k < 22050; ++k)
        sum += static_cast<double>(m12[static_cast<size_t>(k)]) * m12[static_cast<size_t>(k)];
    const double tailRms = std::sqrt(sum / (22050 - 8820));
    check(tailRms > 1.0e-4, "Mode 12: spring reverb tail is audible (RMS " + std::to_string(tailRms) + ")");
}

void testIntensityClamp()
{
    std::printf("[intensity] Intensity 110%%, all heads + reverb, full-scale input\n");
    PluginProcessor p;
    setMode(p, 11);
    setFloat(p, "repeat_rate", 50.0f);
    setFloat(p, "intensity", 1.1f);
    setFloat(p, "echo_volume", 1.0f);
    setFloat(p, "reverb_volume", 1.0f);
    prepare(p, 44100.0, 512);

    const auto out = render(p, 44100 * 8, 512, [](int i)
    {
        if (i >= 22050)
            return 0.0f;
        return static_cast<float>(std::sin(6.283185307179586 * 220.0 * i / 44100.0));
    });

    const float peak = peakAbs(out);
    check(allFinite(out), "110% feedback stays finite for 8 s");
    check(peak <= 2.0f + 1.0e-6f, "output never exceeds the +6 dBFS safety clamp (peak "
                                  + std::to_string(peak) + ")");

    const float lateLevel = peakAround(out, 44100 * 7, 22050);
    std::printf("  [note] level 6-7.5 s after input stopped: %.4f (self-oscillation is a feature)\n", lateLevel);
}

void testRepeatRateBallistics()
{
    std::printf("[ballistics] Repeat Rate 300 ms -> 600 ms while a sine plays\n");
    PluginProcessor p;
    setMode(p, 1);
    setFloat(p, "repeat_rate", 300.0f);
    setFloat(p, "intensity", 0.5f);
    setFloat(p, "echo_volume", 1.0f);
    setFloat(p, "reverb_volume", 0.0f);
    prepare(p, 44100.0, 512);

    const auto sine = [](int i)
    {
        return static_cast<float>(0.3 * std::sin(6.283185307179586 * 440.0 * i / 44100.0));
    };

    render(p, 44100 * 2, 512, sine);

    setFloat(p, "repeat_rate", 600.0f);
    const auto out = render(p, 44100 * 3, 512, [&](int i) { return sine(i + 44100 * 2); });

    float maxJump = 0.0f;
    for (size_t i = 1; i < out.size(); ++i)
        maxJump = juce::jmax(maxJump, std::abs(out[i] - out[i - 1]));

    check(allFinite(out), "delay glide stays finite");
    // Sine peak step is ~0.019 per sample; a delay that jumped would step by ~0.3-0.6.
    check(maxJump < 0.1f, "no click or jump while the delay glides (max step "
                          + std::to_string(maxJump) + ")");
}

void testAllModesBounded()
{
    std::printf("[modes] all 12 Mode positions, Intensity 110%%, noise input\n");
    bool ok = true;
    for (int mode = 1; mode <= 12; ++mode)
    {
        PluginProcessor p;
        setMode(p, mode);
        setFloat(p, "intensity", 1.1f);
        setFloat(p, "echo_volume", 1.0f);
        setFloat(p, "reverb_volume", 1.0f);
        prepare(p, 44100.0, 256);

        unsigned state = 0x1234u + static_cast<unsigned>(mode);
        const auto out = render(p, 44100, 256, [&](int) { return 0.8f * lcgNoise(state); });
        if (!allFinite(out) || peakAbs(out) > 2.0f)
        {
            ok = false;
            std::printf("  [FAIL] mode %d: finite=%d peak=%f\n", mode, allFinite(out) ? 1 : 0, peakAbs(out));
        }
    }
    check(ok, "every Mode position is finite and clamped to +/-2.0");
}

void testDoubleAndNaN()
{
    std::printf("[double / NaN] double-precision path and hostile input\n");
    PluginProcessor p;
    prepare(p, 44100.0, 512);

    juce::MidiBuffer midi;
    juce::AudioBuffer<double> dbuf(2, 512);
    double dpeak = 0.0;
    bool dfinite = true;
    for (int block = 0; block < 86; ++block)
    {
        for (int i = 0; i < 512; ++i)
        {
            const double x = 0.4 * std::sin(6.283185307179586 * 330.0 * (block * 512 + i) / 44100.0);
            dbuf.setSample(0, i, x);
            dbuf.setSample(1, i, x);
        }
        p.processBlock(dbuf, midi);
        for (int i = 0; i < 512; ++i)
        {
            const double v = dbuf.getSample(0, i);
            dfinite = dfinite && std::isfinite(v);
            dpeak = juce::jmax(dpeak, std::abs(v));
        }
    }
    check(dfinite, "double-precision output is finite");
    check(dpeak > 0.1, "double-precision path produces audio");

    // One block of NaN/Inf input, then normal audio: output must stay finite and recover.
    juce::AudioBuffer<float> bad(2, 512);
    for (int i = 0; i < 512; ++i)
    {
        bad.setSample(0, i, (i % 2) ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity());
        bad.setSample(1, i, -std::numeric_limits<float>::infinity());
    }
    p.processBlock(bad, midi);
    bool badFinite = true;
    for (int i = 0; i < 512; ++i)
        badFinite = badFinite && std::isfinite(bad.getSample(0, i)) && std::isfinite(bad.getSample(1, i));
    check(badFinite, "NaN/Inf input block produces finite output");

    const auto after = render(p, 44100, 512, [](int i)
    {
        return static_cast<float>(0.4 * std::sin(6.283185307179586 * 330.0 * i / 44100.0));
    });
    check(allFinite(after) && peakAbs(after) > 0.1f, "engine recovers after hostile input");
}
} // namespace

int main()
{
    std::printf("SpaceEcho201 headless harness\n");
    testSilence();
    testImpulseTail();
    testHeadMapping();
    testIntensityClamp();
    testRepeatRateBallistics();
    testAllModesBounded();
    testDoubleAndNaN();

    if (failures == 0)
        std::printf("SpaceEcho201 headless tests passed.\n");
    else
        std::printf("SpaceEcho201 headless tests: %d failure(s).\n", failures);
    return failures == 0 ? 0 : 1;
}

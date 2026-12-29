// Headless test harness for the Welle synth (DSP inside PluginProcessor.cpp,
// plain addParameter() tree, no APVTS). Checks:
//   - finite, bounded output (+/-2.0 guard) on float and double paths
//   - resonance does not lower the level of a passband note (reso gain bug)
//   - note start/stop has no hard step (click check) and no pre-roll latency
//   - saw+tri clash renders are finite and bounded
//   - per-block CPU cost (ns per sample per voice) is reported
// ASan/UBSan catch memory UB. Not a GUI or VST3 test (pluginval owns those).

#include "PluginProcessor.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace
{
int failures = 0;

void fail(const std::string& msg)
{
    ++failures;
    std::printf("  [FAIL] %s\n", msg.c_str());
}

struct Host
{
    PluginProcessor proc;
    double sr = 44100.0;
    int block = 256;

    void setParam(const char* id, float plain)
    {
        for (auto* p : proc.getParameters())
        {
            if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
            {
                if (withId->paramID == id)
                {
                    auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(p);
                    if (ranged == nullptr) { fail(std::string("not ranged: ") + id); return; }
                    ranged->setValueNotifyingHost(ranged->convertTo0to1(plain));
                    return;
                }
            }
        }
        fail(std::string("unknown param id ") + id);
    }

    void prepare(double rate, int blockSize)
    {
        sr = rate;
        block = blockSize;
        proc.prepareToPlay(sr, block);
    }

    // Renders `total` samples; note events are placed at the given sample
    // offsets (noteOn/noteOff pairs). Returns the output of channel 0 and
    // whether it stayed finite and within the +/-2 guard.
    template <typename T>
    std::vector<double> render(int total, const std::vector<std::pair<int, juce::MidiMessage>>& events,
                               bool& finiteAndBounded)
    {
        std::vector<double> out;
        out.reserve(static_cast<size_t>(total));
        finiteAndBounded = true;
        int done = 0;
        while (done < total)
        {
            const int n = std::min(block, total - done);
            juce::AudioBuffer<T> buf(2, n);
            buf.clear();
            juce::MidiBuffer midi;
            for (const auto& [pos, msg] : events)
                if (pos >= done && pos < done + n)
                    midi.addEvent(msg, pos - done);
            proc.processBlock(buf, midi);
            for (int i = 0; i < n; ++i)
            {
                for (int ch = 0; ch < 2; ++ch)
                {
                    const double v = static_cast<double>(buf.getSample(ch, i));
                    if (!std::isfinite(v) || std::abs(v) > 2.0)
                        finiteAndBounded = false;
                }
                out.push_back(static_cast<double>(buf.getSample(0, i)));
            }
            done += n;
        }
        return out;
    }
};

double rms(const std::vector<double>& x, size_t from, size_t to)
{
    double s = 0.0;
    for (size_t i = from; i < to; ++i)
        s += x[i] * x[i];
    return std::sqrt(s / static_cast<double>(std::max<size_t>(1, to - from)));
}

double maxStep(const std::vector<double>& x, size_t from, size_t to)
{
    double m = 0.0;
    for (size_t i = std::max<size_t>(1, from); i < to && i < x.size(); ++i)
        m = std::max(m, std::abs(x[i] - x[i - 1]));
    return m;
}

juce::MidiMessage on(int note, float vel = 0.8f) { return juce::MidiMessage::noteOn(1, note, vel); }
juce::MidiMessage off(int note) { return juce::MidiMessage::noteOff(1, note); }

void configureDefaults(Host& h)
{
    h.setParam("reverb", 0.0f);
    h.setParam("chorus", 0.0f);
    h.setParam("volume", 0.0f);
}

void testBoundedFloatAndDouble()
{
    std::printf("testBoundedFloatAndDouble\n");
    for (int pass = 0; pass < 2; ++pass)
    {
        Host h;
        configureDefaults(h);
        h.prepare(44100.0, 512);
        bool ok = true;
        std::vector<std::pair<int, juce::MidiMessage>> ev;
        for (int i = 0; i < 6; ++i)
            ev.emplace_back(4410 * i / 2, on(48 + 4 * i));
        for (int i = 0; i < 6; ++i)
            ev.emplace_back(44100 + 4410 * i / 2, off(48 + 4 * i));
        bool bounded = true;
        if (pass == 0)
            h.render<float>(88200, ev, bounded);
        else
            h.render<double>(88200, ev, bounded);
        ok = bounded;
        if (!ok) fail(pass == 0 ? "float chord output not finite/bounded" : "double chord output not finite/bounded");
    }
}

void testResonanceKeepsLevel()
{
    std::printf("testResonanceKeepsLevel\n");
    auto levelAt = [](float reso)
    {
        Host h;
        configureDefaults(h);
        h.setParam("osc1_wave", 2.0f);  // saw
        h.setParam("osc2_level", 0.0f);
        h.setParam("sub_level", 0.0f);
        h.setParam("drive", 0.0f);
        h.setParam("cutoff", 8000.0f);  // well above a C2 fundamental
        h.setParam("resonance", reso);
        h.setParam("amp_attack", 0.001f);
        h.setParam("amp_sustain", 1.0f);
        h.prepare(44100.0, 512);
        bool bounded = true;
        auto out = h.render<float>(44100, { { 0, on(36) }, { 30000, off(36) } }, bounded);
        if (!bounded) fail("reso level run not finite/bounded");
        return rms(out, 10000, 29000);
    };
    const double low = levelAt(0.71f);
    const double high = levelAt(4.0f);
    std::printf("  rms reso0.71=%.5f reso4=%.5f ratio=%.3f\n", low, high, high / low);
    if (!(low > 0.0)) fail("no output at low resonance");
    if (high / low < 0.9) fail("resonance lowers passband level (reso 4 < 0.9x reso 0.71)");
}

void testShortNoteEdges()
{
    std::printf("testShortNoteEdges\n");
    Host h;
    configureDefaults(h);
    h.setParam("osc2_level", 0.0f);
    h.setParam("sub_level", 0.0f);
    h.prepare(44100.0, 128);
    bool bounded = true;
    const int noteLen = 441;  // 10 ms
    auto out = h.render<float>(4410, { { 100, on(60) }, { 100 + noteLen, off(60) } }, bounded);
    if (!bounded) fail("short note not finite/bounded");
    // Latency: first audible sample must be at or right after note-on.
    size_t firstAudible = out.size();
    for (size_t i = 0; i < out.size(); ++i)
        if (std::abs(out[i]) > 1.0e-6) { firstAudible = i; break; }
    std::printf("  first audible sample at %zu (note-on at 100)\n", firstAudible);
    if (firstAudible + 1 < 100 || firstAudible > 100 + 64)
        fail("short note starts with unexpected latency");
    const double stepOn = maxStep(out, 100, 100 + 200);
    const double stepOff = maxStep(out, 100 + noteLen - 50, 100 + noteLen + 400);
    std::printf("  max step at on=%.4f off=%.4f\n", stepOn, stepOff);
    // A band-limited saw at 261 Hz steps at most ~2*f/sr per sample times
    // amplitude; anything near full scale in one sample is a click.
    if (stepOn > 0.2) fail("hard click at short note start");
    if (stepOff > 0.2) fail("hard click at short note stop");
}

void testSawTriClash()
{
    std::printf("testSawTriClash\n");
    Host h;
    configureDefaults(h);
    h.setParam("osc1_wave", 2.0f);  // saw
    h.setParam("osc2_wave", 1.0f);  // tri
    h.setParam("osc2_level", 0.6f);
    h.setParam("osc1_level", 0.85f);
    h.setParam("sub_level", 0.0f);
    h.prepare(44100.0, 512);
    bool bounded = true;
    std::vector<std::pair<int, juce::MidiMessage>> ev { { 0, on(45) }, { 44100, off(45) } };
    auto out = h.render<float>(60000, ev, bounded);
    if (!bounded) fail("saw+tri clash not finite/bounded");
    const double r = rms(out, 8000, 40000);
    std::printf("  saw+tri rms=%.4f\n", r);
    if (!(r > 0.001)) fail("saw+tri clash produced no sustained output");
}

void testCpuCost()
{
    std::printf("testCpuCost\n");
    Host h;
    configureDefaults(h);
    h.prepare(48000.0, 512);
    std::vector<std::pair<int, juce::MidiMessage>> ev;
    for (int i = 0; i < 8; ++i)
        ev.emplace_back(0, on(48 + 3 * i));
    bool bounded = true;
    const int total = 48000 * 2;
    const auto t0 = std::chrono::steady_clock::now();
    h.render<float>(total, ev, bounded);
    const auto t1 = std::chrono::steady_clock::now();
    const double ns = std::chrono::duration<double, std::nano>(t1 - t0).count();
    std::printf("  8 voices, 48 kHz: %.1f ns/sample (stereo, -O1 + sanitizers)\n", ns / total);
    if (!bounded) fail("8-voice render not finite/bounded");
}
} // namespace

int main()
{
    // Pin FTZ/DAZ so baselines do not flip between CPUs.
    juce::FloatVectorOperations::disableDenormalisedNumberSupport(true);
    std::printf("Welle headless harness\n");
    testBoundedFloatAndDouble();
    testResonanceKeepsLevel();
    testShortNoteEdges();
    testSawTriClash();
    testCpuCost();
    std::printf("Welle headless done, failures=%d\n", failures);
    return failures != 0 ? 1 : 0;
}

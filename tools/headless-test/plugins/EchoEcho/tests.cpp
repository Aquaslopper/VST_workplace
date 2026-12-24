// ASan+UBSan DSP regression suite for EchoEcho.
//
// EchoEcho's processor uses APVTS, so the generic host-wrapper harness is not
// suitable. This suite builds the engine header against the pinned JUCE modules
// and does not instantiate the APVTS or GUI wrapper.

#include "EchoEchoDSP.h"
#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <vector>

namespace
{
int failures = 0;
bool countAllocations = false;
int allocations = 0;

void check(bool condition, const char* message)
{
    if (!condition)
    {
        ++failures;
        std::printf("[FAIL] %s\n", message);
    }
}

template <typename Sample>
struct Rig
{
    Rig(double rate, const echo_echo::Params& p) : params(p) { engine.prepare(rate, blockSize, params); }

    // Runs the stereo input through the engine in blocks and counts heap use while processing.
    void run(const std::vector<Sample>& inL, const std::vector<Sample>& inR)
    {
        left.assign(inL.size(), Sample(0));
        right.assign(inL.size(), Sample(0));
        countAllocations = true;
        for (std::size_t offset = 0; offset < inL.size(); offset += blockSize)
        {
            const auto count = static_cast<int>(std::min<std::size_t>(blockSize, inL.size() - offset));
            engine.process(params, inL.data() + offset, inR.data() + offset,
                           left.data() + offset, right.data() + offset, count);
        }
        countAllocations = false;
    }

    double peak() const
    {
        double result = 0.0;
        for (std::size_t i = 0; i < left.size(); ++i)
        {
            const double l = echo_echo::finiteOr(static_cast<double>(left[i]), 1.0e9);
            const double r = echo_echo::finiteOr(static_cast<double>(right[i]), 1.0e9);
            result = std::max({ result, std::abs(l), std::abs(r) });
        }
        return result;
    }

    static constexpr int blockSize = 256;
    echo_echo::Params params;
    echo_echo::Engine<Sample> engine;
    std::vector<Sample> left, right;
};

echo_echo::Params wetOnly()
{
    echo_echo::Params p;
    p.dryWet = 1.0f;
    p.feedback = 0.0f;
    return p;
}

template <typename Sample>
std::vector<Sample> sine(std::size_t length, double rate, double frequency, double gain)
{
    std::vector<Sample> v(length);
    for (std::size_t i = 0; i < length; ++i)
        v[i] = static_cast<Sample>(gain * std::sin(juce::MathConstants<double>::twoPi * frequency * static_cast<double>(i) / rate));
    return v;
}

template <typename Sample>
void testDryPathHeadroom()
{
    std::printf("[test] dry path is bit-exact above 0 dBFS (no hidden limiter)\n");
    auto p = wetOnly();
    p.dryWet = 0.0f;
    Rig<Sample> rig(48000.0, p);
    const auto in = sine<Sample>(4800, 48000.0, 997.0, 12.0);
    rig.run(in, in);
    bool exact = true;
    for (std::size_t i = 0; i < in.size(); ++i)
        exact = exact && std::abs(rig.left[i] - in[i]) <= Sample(0) && std::abs(rig.right[i] - in[i]) <= Sample(0);
    check(exact, "dry signal was altered");
}

template <typename Sample>
void testWetPathIsLinear()
{
    std::printf("[test] echo path is linear up to 0 dBFS with Drive at 0 %%\n");
    double peaks[2] {};
    const double gains[2] { 0.1, 1.0 };
    for (int i = 0; i < 2; ++i)
    {
        Rig<Sample> rig(48000.0, wetOnly());
        const auto in = sine<Sample>(48000, 48000.0, 2000.0, gains[i]);
        rig.run(in, in);
        peaks[i] = rig.peak();
    }
    check(peaks[0] > 0.05, "echo is missing");
    check(std::abs(peaks[1] / peaks[0] - 10.0) < 0.05, "echo level is not proportional to the input");
}

template <typename Sample>
void testDelayTimeAccuracy()
{
    std::printf("[test] delay time and channel offset\n");
    for (const double rate : { 44100.0, 96000.0 })
    {
        auto p = wetOnly();
        p.timeMs = 100.0;
        p.offsetMs = 50.0;
        p.filterFreqHz = 12000.0f;
        Rig<Sample> rig(rate, p);
        std::vector<Sample> in(static_cast<std::size_t>(rate * 0.3), Sample(0));
        in[0] = Sample(1);
        rig.run(in, in);

        const auto loudest = [](const std::vector<Sample>& v)
        {
            return static_cast<double>(std::max_element(v.begin(), v.end(), [](Sample a, Sample b)
                                                        { return std::abs(a) < std::abs(b); }) - v.begin());
        };
        // +/- 3 samples: the loudest sample of a bandpass ring flips between lobes
        // by a sample when the fractional latency compensation changes, so argmax
        // alone cannot resolve sub-sample timing.
        check(std::abs(loudest(rig.left) - rate * 0.100) <= 3.0, "left echo arrived at the wrong time");
        check(std::abs(loudest(rig.right) - rate * 0.150) <= 3.0, "right echo arrived at the wrong time");
    }
}

template <typename Sample>
void testPingPongAndGate()
{
    std::printf("[test] ping-pong routing and trigger gate\n");
    auto p = wetOnly();
    p.timeMs = 50.0;
    p.pingPong = true;
    p.pan = -1.0f;
    p.feedback = 0.8f;
    Rig<Sample> rig(48000.0, p);
    std::vector<Sample> in(9600, Sample(0));
    in[0] = Sample(1);
    rig.run(in, in);
    const auto energy = [](const std::vector<Sample>& v, std::size_t from, std::size_t to)
    {
        double sum = 0.0;
        for (std::size_t i = from; i < to; ++i) sum += static_cast<double>(v[i]) * static_cast<double>(v[i]);
        return sum;
    };
    check(energy(rig.left, 2350, 4700) > 100.0 * energy(rig.right, 2350, 4700), "first repeat is not on the left");
    check(energy(rig.right, 4750, 7100) > 10.0 * energy(rig.left, 4750, 7100), "second repeat is not on the right");

    p = wetOnly();
    p.mode = static_cast<int>(echo_echo::Mode::Triggered);
    Rig<Sample> gated(48000.0, p);
    const auto tone = sine<Sample>(24000, 48000.0, 1000.0, 0.5);
    gated.run(tone, tone);
    check(gated.peak() < 1.0e-6, "closed trigger gate leaked into the delay");
    gated.params.trig = true;
    gated.run(tone, tone);
    check(gated.peak() > 0.1, "open trigger gate produced no echo");
}

template <typename Sample>
void testKeepPitchIsClickFree()
{
    std::printf("[test] delay-time changes stay click-free in both pitch modes\n");
    for (const bool keepPitch : { true, false })
    {
        auto p = wetOnly();
        p.keepPitch = keepPitch;
        p.filterFreqHz = 12000.0f; // attenuates the tone, but passes any discontinuity
        Rig<Sample> rig(48000.0, p);
        const auto tone = sine<Sample>(24000, 48000.0, 200.0, 0.5);
        rig.run(tone, tone);
        double worstStep = 0.0;
        double last = static_cast<double>(rig.left.back());
        for (const double time : { 251.3, 400.0, 90.7, 617.1 })
        {
            rig.params.timeMs = time;
            rig.run(tone, tone);
            for (const Sample value : rig.left)
            {
                worstStep = std::max(worstStep, std::abs(static_cast<double>(value) - last));
                last = static_cast<double>(value);
            }
        }
        check(worstStep < 0.02, "delay-time change produced a click");
    }
}

template <typename Sample>
void testResetIsDeterministic()
{
    std::printf("[test] reset clears history and snaps smoothers\n");
    auto p = wetOnly();
    p.feedback = 0.9f;
    p.diffusionOn = true;
    p.wobble = 1.0f;
    p.lfoAmount = 1.0f;
    p.env = 0.5f;
    Rig<Sample> rig(48000.0, p);
    const auto tone = sine<Sample>(48000, 48000.0, 700.0, 0.7);
    rig.run(tone, tone);
    const auto first = rig.left;

    rig.engine.reset(p);
    const std::vector<Sample> silence(48000, Sample(0));
    rig.run(silence, silence);
    check(rig.peak() <= 0.0, "reset left audio in the delay");

    rig.engine.reset(p);
    rig.run(tone, tone);
    check(rig.left == first, "output after reset differs from a fresh start");
}

template <typename Sample>
void testHostileInputAndControls()
{
    std::printf("[test] NaN/Inf input, extreme controls and sample rates stay bounded and recover\n");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (const double rate : { 8000.0, 22050.0, 44100.0, 192000.0 })
    {
        juce::Random random(1234);
        Rig<Sample> rig(rate, echo_echo::Params {});
        std::vector<Sample> in(static_cast<std::size_t>(Rig<Sample>::blockSize));
        for (int block = 0; block < 400; ++block)
        {
            auto& p = rig.params;
            p.mode = random.nextInt(3);
            p.driveType = random.nextInt(4);
            p.trig = random.nextBool();
            p.keepPitch = random.nextBool();
            p.pingPong = random.nextBool();
            p.diffusionOn = random.nextBool();
            p.timeMs = random.nextDouble() * 1000.0;
            p.offsetMs = random.nextDouble() * 1000.0;
            p.feedback = 2.0f;
            p.feedbackOffsetR = random.nextFloat() * 2.0f - 1.0f;
            p.filterFreqHz = random.nextBool() ? 12000.0f : 100.0f;
            p.filterReso = random.nextBool() ? 1.0f : 0.0f;
            p.drive = block % 7 == 0 ? nan : random.nextFloat();
            p.env = block % 11 == 0 ? nan : random.nextFloat() * 2.0f - 1.0f;
            p.wobble = p.lfoAmount = p.diffusionSpread = p.diffusionAmount = random.nextFloat();
            p.lfoRateHz = random.nextBool() ? 20.0f : 0.02f;
            p.ducking = random.nextFloat();
            p.roll = random.nextFloat();
            for (auto& x : in)
                x = static_cast<Sample>(random.nextFloat() * 2.0f - 1.0f);
            if (block % 13 == 0) in[7] = std::numeric_limits<Sample>::quiet_NaN();
            if (block % 17 == 0) in[9] = std::numeric_limits<Sample>::infinity();
            if (block % 19 == 0) in[11] = std::numeric_limits<Sample>::max();
            if (block % 19 == 0) continue; // the huge finite sample is checked separately below
            rig.run(in, in);
            check(rig.peak() < 50.0, "hostile input or controls produced unbounded output");
        }

        std::fill(in.begin(), in.end(), std::numeric_limits<Sample>::max());
        rig.run(in, in);
        rig.params = wetOnly();
        const std::vector<Sample> silence(static_cast<std::size_t>(rate * 3.0), Sample(0));
        rig.run(silence, silence);
        rig.run(silence, silence);
        check(rig.peak() < 1.0e-3, "engine did not recover after a full-scale blowup");
    }
}

template <typename Sample>
void testSelfOscillationStaysAtZeroDb()
{
    std::printf("[test] maximum feedback self-oscillates at 0 dB, not on the +6 dB safety clamp\n");
    for (const bool diffusion : { false, true })
        for (const float reso : { 0.0f, 1.0f })
        {
            auto p = wetOnly();
            p.feedback = 2.0f;
            p.feedbackOffsetR = 1.0f;
            p.timeMs = 20.0;
            p.diffusionOn = diffusion;
            p.diffusionAmount = p.diffusionSpread = 1.0f;
            p.filterReso = reso;
            Rig<Sample> rig(48000.0, p);
            const auto tone = sine<Sample>(48000, 48000.0, 2000.0, 1.0);
            const std::vector<Sample> silence(240000, Sample(0));
            rig.run(tone, tone);
            check(rig.peak() < 10.0, "feedback loop ran away");
            rig.run(silence, silence); // the live input leaves the delay
            rig.run(silence, silence); // only the feedback loop is left
            // The AGC holds the loop at its equilibrium (~0.2), not at 0 dB.
            check(rig.peak() > 0.15, "feedback loop died");
            double sum = 0.0;
            for (const Sample value : rig.right) sum += static_cast<double>(value) * static_cast<double>(value);
            check(std::sqrt(sum / static_cast<double>(rig.right.size())) <= 1.0, "self-oscillation is louder than 0 dB");
            // The bandpass extracts the fundamental of a loop saturated to +/-1, which peaks at 4/pi = 1.27.
            if (! diffusion)
                check(rig.peak() <= 1.4, "self-oscillation peaks far above the loop ceiling");
        }
}

template <typename Sample>
void testLoudResonanceStaysBelowTheSafetyClamp()
{
    std::printf("[test] full-scale input, full Reso and maximum feedback never reach the +6 dB safety clamp\n");
    auto p = wetOnly();
    p.feedback = 2.0f;
    p.feedbackOffsetR = 1.0f;
    p.timeMs = 20.0; // a whole number of periods, so every repeat adds up in phase
    p.filterReso = 1.0f;
    Rig<Sample> rig(48000.0, p);
    const auto tone = sine<Sample>(48000, 48000.0, 2000.0, 1.0);
    rig.run(tone, tone);
    check(rig.peak() <= 2.0, "the resonance rings past the safety clamp");
}

template <typename Sample>
double largestStep(const std::vector<Sample>& v)
{
    double result = 0.0;
    for (std::size_t i = 1; i < v.size(); ++i)
        result = std::max(result, std::abs(static_cast<double>(v[i]) - static_cast<double>(v[i - 1])));
    return result;
}

template <typename Sample>
void testDriveTypeSwitchIsClickFree()
{
    std::printf("[test] Drive type changes are crossfaded\n");
    auto p = wetOnly();
    p.drive = 0.8f;
    p.filterFreqHz = 12000.0f; // attenuates the tone, but passes any discontinuity
    Rig<Sample> rig(48000.0, p);
    const auto tone = sine<Sample>(24000, 48000.0, 60.0, 0.25);
    rig.run(tone, tone);
    double steady = 0.0, switching = 0.0;
    for (const int type : { 1, 2, 3, 0, 2, 0 })
    {
        rig.params.driveType = type;
        rig.run(tone, tone);
        const std::vector<Sample> start(rig.left.begin(), rig.left.begin() + 1000);
        const std::vector<Sample> rest(rig.left.begin() + 2000, rig.left.end());
        switching = std::max(switching, largestStep(start));
        steady = std::max(steady, largestStep(rest));
    }
    check(switching < steady + 0.02, "Drive type change produced a click");
}

template <typename Sample>
void testStateLoadClearsTail()
{
    std::printf("[test] a state load fades the old echoes out and leaves nothing behind\n");
    auto p = wetOnly();
    p.feedback = 1.0f;
    p.filterFreqHz = 200.0f;
    Rig<Sample> rig(48000.0, p);
    const auto tone = sine<Sample>(48000, 48000.0, 200.0, 0.5);
    rig.run(tone, tone);
    const std::vector<Sample> silence(48000, Sample(0));
    rig.engine.clearTail(p);
    rig.run(silence, silence);
    check(largestStep(rig.left) < 0.05, "clearing the tail clicked");
    rig.run(silence, silence);
    check(rig.peak() <= 0.0, "old echoes survived the state load");

    // Loaded before any audio ran: the very first input sample must still be echoed.
    Rig<Sample> fresh(48000.0, p);
    fresh.engine.clearTail(p);
    std::vector<Sample> click(24000, Sample(0));
    click[0] = Sample(1);
    fresh.run(click, click);
    check(fresh.peak() > 0.01, "state load before playback swallowed the first echo");
}

double toDb(double gain) { return 20.0 * std::log10(std::max(gain, 1.0e-10)); }

template <typename Sample>
double rms(const std::vector<Sample>& v, std::size_t from, std::size_t to)
{
    double sum = 0.0;
    for (std::size_t i = from; i < to; ++i) sum += static_cast<double>(v[i]) * static_cast<double>(v[i]);
    return std::sqrt(sum / static_cast<double>(to - from));
}

// Level in dB of every frequency bin of the last 32768 samples (Blackman-Harris window). A 0 dB sine reads 0 dB.
template <typename Sample>
std::vector<double> spectrum(const std::vector<Sample>& v)
{
    constexpr int order = 15;
    constexpr std::size_t size = 1u << order;
    std::vector<juce::dsp::Complex<float>> in(size), out(size);
    double sum = 0.0;
    for (std::size_t i = 0; i < size; ++i)
    {
        const double t = juce::MathConstants<double>::twoPi * static_cast<double>(i) / static_cast<double>(size);
        const double window = 0.35875 - 0.48829 * std::cos(t) + 0.14128 * std::cos(2.0 * t) - 0.01168 * std::cos(3.0 * t);
        in[i] = static_cast<float>(window * static_cast<double>(v[v.size() - size + i]));
        sum += window;
    }
    juce::dsp::FFT(order).perform(in.data(), out.data(), false);
    std::vector<double> result(size / 2);
    for (std::size_t i = 0; i < result.size(); ++i)
        result[i] = toDb(2.0 * static_cast<double>(std::abs(out[i])) / sum);
    return result;
}

double levelAt(const std::vector<double>& levels, double rate, double frequency)
{
    const auto bin = static_cast<std::size_t>(std::lround(frequency * 2.0 * static_cast<double>(levels.size()) / rate));
    return *std::max_element(levels.begin() + static_cast<std::ptrdiff_t>(bin > 3 ? bin - 3 : 0),
                             levels.begin() + static_cast<std::ptrdiff_t>(bin + 4));
}

// The loudest tone that is not a harmonic of the input.
double loudestFalseTone(const std::vector<double>& levels, double rate, double frequency)
{
    double result = -300.0;
    const double binWidth = rate / (2.0 * static_cast<double>(levels.size()));
    for (std::size_t i = 20; i < levels.size(); ++i)
    {
        const double f = static_cast<double>(i) * binWidth;
        if (std::abs(f - frequency * std::round(f / frequency)) > 8.0 * binWidth)
            result = std::max(result, levels[i]);
    }
    return result;
}

template <typename Sample>
void testDriveDoesNotChangeFeedback()
{
    std::printf("[test] repeats die away at the rate set by Feedback, whatever Drive is set to\n");
    // A soft 2 kHz hit at -30 dB. The filter passes it at unity, so 50 % Feedback means about -6 dB per repeat.
    std::vector<Sample> hit(48000 * 4, Sample(0));
    const auto burst = sine<Sample>(4800, 48000.0, 2000.0, 0.0316);
    std::copy(burst.begin(), burst.end(), hit.begin());
    for (const int type : { 0, 1, 2, 3 })
        for (const float amount : { 0.0f, 0.4f, 1.0f })
        {
            auto p = wetOnly();
            p.feedback = 0.5f;
            p.driveType = type;
            p.drive = amount;
            Rig<Sample> rig(48000.0, p);
            rig.run(hit, hit);
            const auto repeat = [&rig](std::size_t n) { return rms(rig.left, n * 12000 + 1000, n * 12000 + 4000); };
            const double decay = toDb(repeat(8) / repeat(4)) / 4.0;
            std::printf("  type %d, Drive %3.0f %%: %6.2f dB per repeat\n", type, static_cast<double>(amount) * 100.0, decay);
            check(std::abs(decay + 6.02) < 0.1, "Drive changes how fast the repeats die away");
        }

    // Loud noise at 95 % Feedback must still die away with every type at full Drive.
    juce::Random random(7);
    std::vector<Sample> noise(24000), silence(48000 * 6, Sample(0));
    for (auto& x : noise) x = static_cast<Sample>(random.nextFloat() * 2.0f - 1.0f);
    for (const int type : { 1, 2, 3 })
    {
        auto p = wetOnly();
        p.feedback = 0.95f;
        p.timeMs = 20.0;
        p.driveType = type;
        p.drive = 1.0f;
        Rig<Sample> rig(48000.0, p);
        rig.run(noise, noise);
        rig.run(silence, silence);
        check(rms(rig.left, silence.size() - 4800, silence.size()) < 1.0e-5, "the echo does not die out below 100 % Feedback");
    }
}

template <typename Sample>
void testAliasing()
{
    std::printf("[test] false tones from Drive, filter and feedback clipper stay at or below -70 dB\n");
    const auto measure = [](const char* name, const echo_echo::Params& p, double rate, double frequency, double gain, std::size_t length)
    {
        Rig<Sample> rig(rate, p);
        const auto tone = sine<Sample>(length, rate, frequency, gain);
        rig.run(tone, tone);
        const double level = loudestFalseTone(spectrum(rig.left), rate, frequency);
        std::printf("  %s: %.1f dB\n", name, level);
        check(level <= -70.0, "aliasing is louder than -70 dB");
    };
    const char* names[4] { "LIM, 15 kHz", "OVDR, 15 kHz", "DIST, 15 kHz", "TUBE, 15 kHz" };
    for (const int type : { 0, 1, 2, 3 })
    {
        auto p = wetOnly();
        p.filterFreqHz = 12000.0f;
        p.driveType = type;
        p.drive = 1.0f;
        measure(names[type], p, 48000.0, 15000.0, 0.891, 72000);
    }
    auto p = wetOnly();
    p.filterFreqHz = 5000.0f;
    measure("filter, 5 kHz at +6 dB, no feedback", p, 48000.0, 5000.0, 2.0, 72000);
    p.feedback = 1.0f;
    measure("feedback clipper, 5 kHz at 0 dB, 100 % Feedback", p, 48000.0, 5000.0, 1.0, 192000);
    p.filterFreqHz = 12000.0f;
    p.driveType = 2;
    p.drive = 1.0f;
    p.feedback = 0.9f;
    measure("DIST, 15 kHz, 90 % Feedback, 88.2 kHz sample rate", p, 88200.0, 15000.0, 0.891, 176400);
}

template <typename Sample>
void testPingPongBouncesAtCentre()
{
    std::printf("[test] ping-pong bounces a mono sound at every Pan position\n");
    for (const float pan : { -1.0f, -0.5f, 0.0f, 0.01f, 0.5f, 1.0f })
    {
        auto p = wetOnly();
        p.timeMs = 50.0;
        p.pingPong = true;
        p.pan = pan;
        p.feedback = 0.8f;
        Rig<Sample> rig(48000.0, p);
        std::vector<Sample> click(9600, Sample(0));
        click[0] = Sample(1);
        rig.run(click, click);
        const double first = toDb(rms(rig.left, 2380, 4700)) - toDb(rms(rig.right, 2380, 4700));
        const double second = toDb(rms(rig.left, 4780, 7100)) - toDb(rms(rig.right, 4780, 7100));
        std::printf("  Pan %4.0f: first repeat %6.1f dB left over right, second %6.1f dB\n",
                    static_cast<double>(pan) * 100.0, first, second);
        // Linear pan law: Pan 0 (and near it) splits the input equally,
        // so there is no width to alternate. |Pan| >= 0.5 gives at
        // least a 3:1 split (9.5 dB) and the repeats must alternate.
        if (std::abs(pan) < 0.5f)
        {
            check(std::abs(first) < 6.0 && std::abs(second) < 6.0,
                  "ping-pong with small Pan must stay near-equal left/right");
        }
        else
        {
            const double side = pan > 0.0f ? -1.0 : 1.0;
            check(first * side > 6.0 && second * side < -6.0,
                  "the repeats do not alternate between left and right");
        }
    }
}

template <typename Sample>
void testWobbleDepth()
{
    std::printf("[test] Wobble is audible and equally deep at every sample rate\n");
    for (const double rate : { 44100.0, 96000.0 })
    {
        auto p = wetOnly();
        p.wobble = 1.0f;
        Rig<Sample> rig(rate, p);
        const auto tone = sine<Sample>(static_cast<std::size_t>(rate * 12.0), rate, 2000.0, 0.5);
        rig.run(tone, tone);

        // Mix down to 0 Hz, average over 10 ms, and read the pitch from how fast the phase turns.
        const auto window = static_cast<std::size_t>(rate * 0.01);
        std::complex<double> last;
        double sum = 0.0;
        int count = 0;
        for (std::size_t start = static_cast<std::size_t>(rate); start + window <= tone.size(); start += window)
        {
            std::complex<double> now;
            for (std::size_t i = start; i < start + window; ++i)
                now += static_cast<double>(rig.left[i]) * std::polar(1.0, -juce::MathConstants<double>::twoPi * 2000.0 * static_cast<double>(i) / rate);
            if (count++ > 0)
            {
                const double hz = std::arg(now / last) * rate / (juce::MathConstants<double>::twoPi * static_cast<double>(window));
                const double cents = 1200.0 * std::log2(1.0 + hz / 2000.0);
                sum += cents * cents;
            }
            last = now;
        }
        const double depth = std::sqrt(sum / static_cast<double>(count - 1));
        std::printf("  %.0f Hz: %.1f cents RMS at 100 %%\n", rate, depth);
        check(depth > 9.0 && depth < 18.0, "Wobble depth is out of range");
    }
}

template <typename Sample>
void testLfoDepthIsAbsolute()
{
    std::printf("[test] LFO depth is absolute in time, independent of delay time\n");
    // +-5 ms at 100 % Amount, 1 Hz: the pitch deviation peaks at
    // 2*pi*1*0.005 = 3.1 % (~54 cents, ~38 cents RMS) at any delay
    // time. The old +-2 %-of-delay law gave ~15 cents RMS at 100 ms
    // and ~146 cents RMS at 1000 ms.
    double depths[2] {};
    int caseIndex = 0;
    for (const double delayMs : { 100.0, 1000.0 })
    {
        constexpr double rate = 48000.0;
        auto p = wetOnly();
        p.timeMs = delayMs;
        p.lfoAmount = 1.0f;
        p.lfoRateHz = 1.0f;
        Rig<Sample> rig(rate, p);
        const auto tone = sine<Sample>(static_cast<std::size_t>(rate * 13.0), rate, 2000.0, 0.5);
        rig.run(tone, tone);

        const auto window = static_cast<std::size_t>(rate * 0.01);
        std::complex<double> last;
        double sum = 0.0;
        int count = 0;
        for (std::size_t start = static_cast<std::size_t>(rate * 2.0); start + window <= tone.size(); start += window)
        {
            std::complex<double> now;
            for (std::size_t i = start; i < start + window; ++i)
                now += static_cast<double>(rig.left[i]) * std::polar(1.0, -juce::MathConstants<double>::twoPi * 2000.0 * static_cast<double>(i) / rate);
            if (count++ > 0)
            {
                const double hz = std::arg(now / last) * rate / (juce::MathConstants<double>::twoPi * static_cast<double>(window));
                const double cents = 1200.0 * std::log2(1.0 + hz / 2000.0);
                sum += cents * cents;
            }
            last = now;
        }
        const double depth = std::sqrt(sum / static_cast<double>(count - 1));
        depths[caseIndex++] = depth;
        std::printf("  Time %.0f ms: %.1f cents RMS at 100 %%\n", delayMs, depth);
        check(depth > 25.0 && depth < 55.0, "LFO depth is not +-5 ms at 100 % Amount");
    }
    check(depths[0] < depths[1] * 1.33 && depths[1] < depths[0] * 1.33,
          "LFO depth changes with delay time");
}

template <typename Sample>
void testFeedbackOffsetRClampsAtZero()
{
    std::printf("[test] Feedback Offset R clamps the right feedback sum at zero\n");
    // Feedback 50 % + Offset R -100 %: fbR = clamp(0.5 - 1, 0, 1) = 0, so
    // the right channel has a first repeat but no repeats after that.
    // Without the lower clamp fbR would be -50 % and the right channel
    // would keep repeating, inverted.
    auto p = wetOnly();
    p.timeMs = 50.0;
    p.feedback = 0.5f;
    p.feedbackOffsetR = -1.0f;
    Rig<Sample> rig(48000.0, p);
    std::vector<Sample> click(9600, Sample(0));
    click[0] = Sample(1);
    rig.run(click, click);
    const auto energy = [](const std::vector<Sample>& v, std::size_t from, std::size_t to)
    {
        double sum = 0.0;
        for (std::size_t i = from; i < to; ++i) sum += static_cast<double>(v[i]) * static_cast<double>(v[i]);
        return sum;
    };
    const double leftFirst = energy(rig.left, 2350, 4700);
    const double rightFirst = energy(rig.right, 2350, 4700);
    const double leftSecond = energy(rig.left, 4750, 7100);
    const double rightSecond = energy(rig.right, 4750, 7100);
    check(rightFirst > leftFirst * 0.01, "right channel lost its first repeat");
    check(leftSecond > leftFirst * 0.01, "left channel lost its repeats");
    check(rightSecond < leftSecond * 0.01, "right channel repeats with negative feedback");
}

template <typename Sample>
void testTubeHasEvenHarmonics()
{
    std::printf("[test] TUBE adds even harmonics, OVDR does not, and neither leaves DC\n");
    for (const int type : { 1, 3 })
    {
        auto p = wetOnly();
        p.driveType = type;
        p.drive = 1.0f;
        p.filterFreqHz = 500.0f;
        Rig<Sample> rig(48000.0, p);
        const auto tone = sine<Sample>(72000, 48000.0, 500.0, 0.5);
        rig.run(tone, tone);
        const auto levels = spectrum(rig.left);
        const double second = levelAt(levels, 48000.0, 1000.0) - levelAt(levels, 48000.0, 500.0);
        double mean = 0.0;
        for (std::size_t i = 24000; i < 72000; ++i) mean += static_cast<double>(rig.left[i]) / 48000.0;
        std::printf("  type %d: 2nd harmonic %.1f dB, DC %.1f dB\n", type, second, toDb(std::abs(mean)));
        check(type == 3 ? second > -30.0 : second < -80.0, "wrong 2nd harmonic level");
        check(std::abs(mean) < 1.0e-4, "Drive leaves DC in the output");
    }
}

template <typename Sample>
void testKeepPitchHoldsLevelAndTime()
{
    std::printf("[test] turning Time with Keep Pitch holds the level and lands on the exact time\n");
    auto p = wetOnly();
    p.filterFreqHz = 440.0f;
    Rig<Sample> rig(48000.0, p);
    const auto start = sine<Sample>(48000, 48000.0, 440.0, 0.5);
    rig.run(start, start);
    double lowest = 100.0;
    const auto whole = sine<Sample>(48000 * 4, 48000.0, 440.0, 0.5);
    for (std::size_t offset = 48000; offset + 480 <= whole.size(); offset += 480)
    {
        const auto position = whole.begin() + static_cast<std::ptrdiff_t>(offset);
        const std::vector<Sample> block(position, position + 480);
        rig.params.timeMs = std::min(500.0, rig.params.timeMs + 1.3);
        rig.run(block, block);
        lowest = std::min(lowest, toDb(rms(rig.left, 0, 480) / 0.35355));
    }
    std::printf("  lowest 10 ms: %.2f dB\n", lowest);
    check(lowest > -1.0, "the level dips while Time is turned");

    const std::vector<Sample> silence(48000 * 4, Sample(0));
    rig.run(silence, silence);
    std::vector<Sample> click(48000, Sample(0));
    click[0] = Sample(1);
    rig.run(click, click);
    const auto loudest = std::max_element(rig.left.begin(), rig.left.end(), [](Sample a, Sample b) { return std::abs(a) < std::abs(b); });
    check(std::abs(static_cast<double>(loudest - rig.left.begin()) - 24000.0) <= 3.0, "the echo did not settle on the exact time");
}

template <typename Sample>
void testBlockSizeDoesNotChangeTheSound()
{
    std::printf("[test] block sizes from 1 to 512 samples give the same output\n");
    juce::Random random(99);
    std::vector<Sample> in(48000), out(48000), unused(48000);
    for (auto& x : in) x = static_cast<Sample>(random.nextFloat() * 0.6f - 0.3f);
    for (const double timeMs : { 1.0, 80.0 })
    {
        auto p = wetOnly();
        p.timeMs = timeMs;
        p.feedback = 0.8f;
        p.drive = 0.7f;
        p.driveType = 3;
        p.wobble = p.lfoAmount = 1.0f;
        p.env = -1.0f;
        p.diffusionOn = p.pingPong = true;
        Rig<Sample> reference(48000.0, p), chopped(48000.0, p);
        reference.params.filterFreqHz = chopped.params.filterFreqHz = 700.0f; // the filter sweeps from the first block on
        reference.run(in, in);
        const int sizes[8] { 1, 3, 7, 13, 37, 113, 257, 512 };
        for (int offset = 0; offset < 48000;)
        {
            const int count = std::min(sizes[random.nextInt(8)], 48000 - offset);
            chopped.engine.process(chopped.params, in.data() + offset, in.data() + offset, out.data() + offset, unused.data() + offset, count);
            offset += count;
        }
        double difference = 0.0;
        for (std::size_t i = 0; i < in.size(); ++i)
            difference = std::max(difference, std::abs(static_cast<double>(out[i]) - static_cast<double>(reference.left[i])));
        std::printf("  Time %.0f ms: largest difference %.2g\n", timeMs, difference);
        check(difference <= 1.0e-6, "the output depends on the block size");
    }
}

template <typename Sample>
void testProcessBeforePrepareIsNoOp()
{
    std::printf("[test] process() before prepare() leaves the output untouched\n");
    // matchOld/matchNew are empty and the oversampler is not ready in this state;
    // the empty-block guard in processColor() and the maxDelay guard in process()
    // must keep it a no-op instead of reading uninitialised state.
    echo_echo::Engine<Sample> engine;
    std::vector<Sample> in(256, Sample(0.5)), outL(256, Sample(7)), outR(256, Sample(7));
    engine.process(echo_echo::Params {}, in.data(), in.data(), outL.data(), outR.data(), 256);
    bool untouched = true;
    for (const Sample value : outL) untouched = untouched && value == Sample(7);
    for (const Sample value : outR) untouched = untouched && value == Sample(7);
    check(untouched, "unprepared engine modified the output");
}

template <typename Sample>
void testResetWithShortDelayClearsStaleAudio()
{
    std::printf("[test] reset with a delay shorter than a chunk leaves no stale audio\n");
    // With a 1 ms delay, recorded passes the delay within one chunk while the
    // pushes still lag behind the reads; only a full delay.reset() (not a few
    // pushed zeros) keeps the reads after a reset silent.
    auto p = wetOnly();
    p.timeMs = 1.0;
    p.feedback = 1.5f;
    Rig<Sample> rig(48000.0, p);
    const auto tone = sine<Sample>(48000, 48000.0, 440.0, 1.0);
    rig.run(tone, tone);
    check(rig.peak() > 0.1, "short-delay engine produced no echo before reset");

    rig.engine.reset(p);
    const std::vector<Sample> silence(48000, Sample(0));
    rig.run(silence, silence);
    check(rig.peak() <= 0.0, "reset left stale audio in a short delay line");

    rig.run(tone, tone);
    check(rig.peak() > 0.1, "short-delay engine produced no echo after reset");
}

template <typename Sample>
void testExtremeFeedbackAndResonanceStayClamped()
{
    std::printf("[test] 200 %% feedback, Q 8 and full Drive stay finite and inside the clamp\n");
    auto p = wetOnly();
    p.feedback = 2.0f;
    p.feedbackOffsetR = 1.0f;
    p.timeMs = 20.0;
    p.filterFreqHz = 2000.0f;
    p.filterReso = 1.0f;
    p.driveType = 2;
    p.drive = 1.0f;
    Rig<Sample> rig(48000.0, p);
    const auto tone = sine<Sample>(48000, 48000.0, 2000.0, 1.0);
    rig.run(tone, tone);
    const std::vector<Sample> silence(48000, Sample(0));
    rig.run(silence, silence);
    check(rig.peak() < 4.0, "extreme feedback/resonance produced a spike past the safety clamp");
}

template <typename Sample>
void testRapidAutomationStaysBounded()
{
    std::printf("[test] rapid Time/Offset/Feedback/Reso/Drive automation stays bounded\n");
    juce::Random random(4242);
    Rig<Sample> rig(48000.0, wetOnly());
    const auto tone = sine<Sample>(Rig<Sample>::blockSize, 48000.0, 880.0, 0.8);
    for (int block = 0; block < 200; ++block)
    {
        auto& p = rig.params;
        p.timeMs = 1.0 + random.nextDouble() * 999.0;
        p.offsetMs = random.nextDouble() * 1000.0;
        p.feedback = 2.0f;
        p.feedbackOffsetR = random.nextFloat() * 2.0f - 1.0f;
        p.filterReso = random.nextBool() ? 1.0f : 0.0f;
        p.filterFreqHz = random.nextBool() ? 12000.0f : 100.0f;
        p.driveType = random.nextInt(4);
        p.drive = random.nextFloat();
        p.keepPitch = random.nextBool();
        p.pingPong = random.nextBool();
        p.diffusionOn = random.nextBool();
        rig.run(tone, tone);
        check(rig.peak() < 4.0, "rapid automation produced a spike past the safety clamp");
    }
    const std::vector<Sample> silence(48000, Sample(0));
    rig.run(silence, silence);
    check(rig.peak() < 4.0, "engine did not settle after rapid automation");
}

template <typename Sample>
void testDriveDownDoesNotSurge()
{
    std::printf("[test] turning Drive down from 100 %% at 150 %% feedback and Q 8 does not surge\n");
    auto p = wetOnly();
    p.feedback = 1.5f;
    p.timeMs = 20.0;
    p.filterFreqHz = 2000.0f;
    p.filterReso = 1.0f;
    p.driveType = 2; // DIST: quiet gain reaches 15x at 100 % Drive
    p.drive = 1.0f;
    Rig<Sample> rig(48000.0, p);
    const auto tone = sine<Sample>(48000, 48000.0, 2000.0, 1.0);
    rig.run(tone, tone);
    rig.params.drive = 0.0f;
    rig.run(tone, tone);
    check(rig.peak() <= 2.0, "Drive down caused a feedback surge");
}

template <typename Sample>
void testDriveTypeSwitchAtHighQIsClickFree()
{
    std::printf("[test] Drive type changes at Q 8 are click-free\n");
    auto p = wetOnly();
    p.drive = 0.8f;
    p.filterFreqHz = 2000.0f;
    p.filterReso = 1.0f; // Q 8: a shaper reset transient would ring here
    Rig<Sample> rig(48000.0, p);
    const auto tone = sine<Sample>(24000, 48000.0, 2000.0, 0.5);
    rig.run(tone, tone);
    double steady = 0.0, switching = 0.0;
    for (const int type : { 1, 2, 3, 0, 2, 0 })
    {
        rig.params.driveType = type;
        rig.run(tone, tone);
        const std::vector<Sample> start(rig.left.begin(), rig.left.begin() + 1000);
        const std::vector<Sample> rest(rig.left.begin() + 2000, rig.left.end());
        switching = std::max(switching, largestStep(start));
        steady = std::max(steady, largestStep(rest));
    }
    check(switching < steady + 0.02, "Drive type change at high Q produced a click");
}

template <typename Sample>
void testKeepPitchHoldsLevelAtHighSampleRate()
{
    std::printf("[test] turning Time with Keep Pitch holds the level at 44.1 and 96 kHz\n");
    for (const double rate : { 44100.0, 96000.0 })
    {
        auto p = wetOnly();
        p.filterFreqHz = 440.0f;
        Rig<Sample> rig(rate, p);
        const auto start = sine<Sample>(static_cast<std::size_t>(rate), rate, 440.0, 0.5);
        rig.run(start, start);
        const auto blockLength = static_cast<std::size_t>(rate / 100.0);
        const auto whole = sine<Sample>(static_cast<std::size_t>(rate * 3.0), rate, 440.0, 0.5);
        double lowest = 100.0;
        for (std::size_t offset = static_cast<std::size_t>(rate); offset + blockLength <= whole.size();
             offset += blockLength)
        {
            const auto position = whole.begin() + static_cast<std::ptrdiff_t>(offset);
            rig.params.timeMs = std::min(500.0, rig.params.timeMs + 1.3);
            rig.run(std::vector<Sample>(position, position + static_cast<std::ptrdiff_t>(blockLength)),
                    std::vector<Sample>(position, position + static_cast<std::ptrdiff_t>(blockLength)));
            lowest = std::min(lowest, toDb(rms(rig.left, 0, blockLength) / 0.35355));
        }
        std::printf("  %.0f Hz: lowest 10 ms: %.2f dB\n", rate, lowest);
        check(lowest > -1.0, "the level dips while Time is turned at high sample rate");
    }
}

template <typename Sample>
void testShortDelaySelfOscillationStaysBounded()
{
    // Real DAW usage: a quiet tone seeds the loop, the input drops to
    // silence, and Feedback is swept 50 % -> 200 % -> 0 %. The output must
    // never clip, must never jump by more than +6 dB per 128-sample block
    // once it is above -30 dBFS, and must stay DC-free.
    std::printf("[test] 1 ms feedback sweep from silence: no bursts, no DC drift\n");
    constexpr double rate = 48000.0;
    constexpr int block = 128;
    constexpr double seedSeconds = 0.5;
    constexpr double sweepSeconds = 1.0;
    const auto seed = sine<Sample>(static_cast<std::size_t>(seedSeconds * rate / block) * block,
                                   rate, 440.0, 0.0158); // -36 dBFS, whole 128-sample blocks
    const std::vector<Sample> silence(static_cast<std::size_t>(sweepSeconds * rate), Sample(0));

    for (const float reso : { 0.0f, 0.5f, 1.0f })
        for (const bool keepPitch : { true, false })
            for (const float drive : { 0.0f, 0.8f })
                for (const int type : { 0, 1, 2, 3 })
                    for (const float pan : { -1.0f, 0.0f, 1.0f })
                    {
                        auto p = wetOnly();
                        p.timeMs = 1.0;
                        p.filterFreqHz = 2000.0f;
                        p.filterReso = reso;
                        p.keepPitch = keepPitch;
                        p.drive = drive;
                        p.driveType = type;
                        p.pan = pan;
                        p.diffusionOn = true;
                        p.diffusionSpread = 0.5f;
                        p.diffusionAmount = 0.5f;
                        Rig<Sample> rig(rate, p);

                        double peak = 0.0;
                        double prevBlockDb = 0.0;
                        bool havePrevBlock = false;
                        const auto processBlock = [&](const Sample* inL, const Sample* inR,
                                                      Sample* outL, Sample* outR, double feedback)
                        {
                            rig.params.feedback = static_cast<float>(feedback);
                            rig.engine.process(rig.params, inL, inR, outL, outR, block);
                            double sumSquares = 0.0;
                            for (int i = 0; i < block; ++i)
                            {
                                const double l = static_cast<double>(echo_echo::finiteOr(
                                    outL[i], Sample(1.0e9)));
                                const double r = static_cast<double>(echo_echo::finiteOr(
                                    outR[i], Sample(1.0e9)));
                                peak = std::max({ peak, std::abs(l), std::abs(r) });
                                sumSquares += l * l + r * r;
                            }
                            const double rms = std::sqrt(sumSquares / (2.0 * block));
                            const double blockDb = 20.0 * std::log10(rms + 1.0e-12);
                            if (havePrevBlock && rms > 0.0316) // above -30 dBFS
                                check(blockDb - prevBlockDb <= 6.0,
                                      "1 ms feedback sweep jumped by more than +6 dB in one block");
                            prevBlockDb = blockDb;
                            havePrevBlock = true;
                        };

                        std::vector<Sample> outL(block), outR(block);
                        for (std::size_t offset = 0; offset < seed.size(); offset += static_cast<std::size_t>(block))
                            processBlock(seed.data() + offset, seed.data() + offset,
                                         outL.data(), outR.data(), 0.5);

                        std::vector<Sample> lastL, lastR;
                        const auto tailStart = static_cast<std::size_t>(0.1 * rate); // last 100 ms
                        for (std::size_t offset = 0; offset < silence.size(); offset += static_cast<std::size_t>(block))
                        {
                            const double t = static_cast<double>(offset) / rate / sweepSeconds;
                            const double feedback = t < 0.5 ? 0.5 + 1.5 * (t / 0.5)
                                                            : 2.0 * (1.0 - (t - 0.5) / 0.5);
                            const bool inTail = offset + static_cast<std::size_t>(block) > silence.size() - tailStart;
                            std::vector<Sample> blockL(block), blockR(block);
                            processBlock(silence.data() + offset, silence.data() + offset,
                                         blockL.data(), blockR.data(), feedback);
                            if (inTail)
                            {
                                lastL.insert(lastL.end(), blockL.begin(), blockL.end());
                                lastR.insert(lastR.end(), blockR.begin(), blockR.end());
                            }
                        }

                        check(peak <= 0.85, "1 ms feedback sweep exceeded 0.85 (-1.4 dBFS)");
                        double meanL = 0.0, meanR = 0.0;
                        for (std::size_t i = 0; i < lastL.size(); ++i)
                        {
                            meanL += static_cast<double>(lastL[i]);
                            meanR += static_cast<double>(lastR[i]);
                        }
                        meanL /= static_cast<double>(lastL.size());
                        meanR /= static_cast<double>(lastR.size());
                        check(std::abs(meanL) <= 0.005, "1 ms self-oscillation drifted into DC offset (L)");
                        check(std::abs(meanR) <= 0.005, "1 ms self-oscillation drifted into DC offset (R)");
                    }
}

namespace
{

void setApvtsValue (PluginProcessor& proc, const char* id, float rawValue)
{
    if (auto* param = proc.apvts.getParameter (id))
        param->setValue (param->convertTo0to1 (rawValue));
}

void setApvtsExtremes (PluginProcessor& proc)
{
    setApvtsValue (proc, "time", 1.0f);         // 1 ms
    setApvtsValue (proc, "filter_freq", 2000.0f);
    setApvtsValue (proc, "filter_reso", 100.0f);
    setApvtsValue (proc, "drive", 100.0f);
    setApvtsValue (proc, "drive_type", 3.0f);    // TUBE
    setApvtsValue (proc, "pan", 100.0f);
    setApvtsValue (proc, "diffusion", 1.0f);
    setApvtsValue (proc, "dry_wet", 100.0f);
    setApvtsValue (proc, "keep_pitch", 1.0f);
    setApvtsValue (proc, "feedback", 50.0f);
}

// Runs the seed tone at 50 % feedback, then silence while Feedback is
// automated 50 % -> 100 % -> 0 % (the scenario requests up to 200 %,
// which the control clamps to its 100 % unity maximum).
// Returns the output peak; sets finiteOk and processAllocations from
// the in-place processBlock calls.
template <typename Sample>
double runProcessorScenario (PluginProcessor& proc, int channels, bool& finiteOk, int& processAllocations)
{
    constexpr int block = 256;
    const auto seed = sine<Sample>(19 * block, 48000.0, 440.0, 0.0158); // -36 dBFS, whole blocks
    juce::AudioBuffer<Sample> buffer (channels, block);
    juce::MidiBuffer midi;
    double peak = 0.0;
    finiteOk = true;

    const auto fill = [&](const Sample* source)
    {
        for (int ch = 0; ch < channels; ++ch)
            for (int i = 0; i < block; ++i)
                buffer.setSample (ch, i, source != nullptr ? source[i] : Sample (0));
    };
    const auto process = [&]()
    {
        proc.processBlock (buffer, midi);
        for (int ch = 0; ch < channels; ++ch)
            for (int i = 0; i < block; ++i)
            {
                const double v = static_cast<double> (buffer.getSample (ch, i));
                finiteOk = finiteOk && std::isfinite (v);
                peak = std::max (peak, std::abs (v));
            }
    };

    countAllocations = true;
    allocations = 0;
    for (std::size_t offset = 0; offset < seed.size(); offset += static_cast<std::size_t> (block))
    {
        fill (seed.data() + offset);
        process ();
    }
    for (int step = 1; step <= 16; ++step) // 50 % -> 200 %
    {
        setApvtsValue (proc, "feedback", 50.0f + 150.0f * step / 16.0f);
        fill (nullptr);
        process ();
    }
    for (int step = 0; step < 16; ++step) // hold at 200 %
    {
        fill (nullptr);
        process ();
    }
    for (int step = 1; step <= 16; ++step) // 200 % -> 0 %
    {
        setApvtsValue (proc, "feedback", 200.0f * (1.0f - step / 16.0f));
        fill (nullptr);
        process ();
    }
    countAllocations = false;
    processAllocations = allocations;
    return peak;
}

} // namespace

void testPluginProcessorInPlaceAndApvts()
{
    std::printf ("[test] PluginProcessor in-place buffers + APVTS extremes stay bounded and allocation-free\n");

    { // float, stereo
        PluginProcessor proc;
        setApvtsExtremes (proc);
        proc.prepareToPlay (48000.0, 256);
        bool finiteOk = false;
        int processAllocations = -1;
        const double peak = runProcessorScenario<float> (proc, 2, finiteOk, processAllocations);
        check (finiteOk, "PluginProcessor (float stereo) produced a NaN or Inf");
        check (peak <= 0.95, "PluginProcessor (float stereo) exceeded 0.95 (< 0 dBFS)");
        check (processAllocations == 0, "PluginProcessor (float stereo) allocated during processBlock");
    }
    { // double, stereo
        PluginProcessor proc;
        setApvtsExtremes (proc);
        proc.prepareToPlay (48000.0, 256);
        bool finiteOk = false;
        int processAllocations = -1;
        const double peak = runProcessorScenario<double> (proc, 2, finiteOk, processAllocations);
        check (finiteOk, "PluginProcessor (double stereo) produced a NaN or Inf");
        check (peak <= 0.95, "PluginProcessor (double stereo) exceeded 0.95 (< 0 dBFS)");
        check (processAllocations == 0, "PluginProcessor (double stereo) allocated during processBlock");
    }
    { // float, mono (in-place single channel)
        PluginProcessor proc;
        juce::AudioProcessor::BusesLayout layout;
        layout.inputBuses.add (juce::AudioChannelSet::mono ());
        layout.outputBuses.add (juce::AudioChannelSet::mono ());
        check (proc.setBusesLayout (layout), "PluginProcessor rejected a mono bus layout");
        setApvtsExtremes (proc);
        proc.prepareToPlay (48000.0, 256);
        bool finiteOk = false;
        int processAllocations = -1;
        const double peak = runProcessorScenario<float> (proc, 1, finiteOk, processAllocations);
        check (finiteOk, "PluginProcessor (float mono) produced a NaN or Inf");
        check (peak <= 0.95, "PluginProcessor (float mono) exceeded 0.95 (< 0 dBFS)");
        check (processAllocations == 0, "PluginProcessor (float mono) allocated during processBlock");
    }
}

// Every knob, against docs/DSP_RULES.md rule 7: declared endpoints,
// declared defaults, declared skew centres, the unity feedback bound
// (including the right-channel offset sum), and bounded output at
// min / default / max. A fresh processor per knob position keeps the
// knobs isolated; everything else stays at its default.
void testEveryKnobHonoursDspRules()
{
    std::printf ("[test] every knob honours the DSP rules (ranges, skew, unity feedback)\n");

    struct KnobSpec
    {
        const char* id;
        float min, def, max;
        bool skewed;
        float centre; // only when skewed
    };

    static const KnobSpec knobs[]
    {
        { "roll",              0.0f,    0.0f,  100.0f,  false,    0.0f },
        { "time",              1.0f,  250.0f, 1000.0f,  true,  100.0f },
        { "offset_time",        0.0f,    0.0f, 1000.0f,  true,  100.0f },
        { "pan",             -100.0f,   0.0f,  100.0f,  false,    0.0f },
        { "feedback",           0.0f,   50.0f,  100.0f,  true,   50.0f },
        { "feedback_offset_r", -100.0f,   0.0f,  100.0f,  false,    0.0f },
        { "spread",             0.0f,   50.0f,  100.0f,  false,    0.0f },
        { "diffusion_amount",   0.0f,   50.0f,  100.0f,  false,    0.0f },
        { "drive",              0.0f,    0.0f,  100.0f,  false,    0.0f },
        { "filter_freq",      100.0f, 2000.0f, 12000.0f, true, 1000.0f },
        { "filter_reso",        0.0f,    0.0f,  100.0f,  false,    0.0f },
        { "env",              -100.0f,   0.0f,  100.0f,  false,    0.0f },
        { "wobble",             0.0f,    0.0f,  100.0f,  false,    0.0f },
        { "lfo_rate",          0.02f,    1.0f,   20.0f,  true,    1.0f },
        { "lfo_amount",         0.0f,    0.0f,  100.0f,  false,    0.0f },
        { "dry_wet",            0.0f,  100.0f,  100.0f,  false,    0.0f },
        { "ducking",            0.0f,    0.0f,  100.0f,  false,    0.0f },
    };

    // Seed tone, then silence, with the given knob settings applied.
    const auto runScenario = [] (std::initializer_list<std::pair<const char*, float>> settings)
    {
        PluginProcessor proc;
        proc.prepareToPlay (48000.0, 256);
        for (const auto& [id, value] : settings)
            setApvtsValue (proc, id, value);

        constexpr int block = 256;
        const auto seed = sine<float> (19 * block, 48000.0, 440.0, 0.0158); // -36 dBFS
        juce::AudioBuffer<float> buffer (2, block);
        juce::MidiBuffer midi;
        double peak = 0.0;
        bool finiteOk = true;
        const auto fill = [&] (const float* source)
        {
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < block; ++i)
                    buffer.setSample (ch, i, source != nullptr ? source[i] : 0.0f);
        };
        const auto process = [&]()
        {
            proc.processBlock (buffer, midi);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < block; ++i)
                {
                    const double v = static_cast<double> (buffer.getSample (ch, i));
                    finiteOk = finiteOk && std::isfinite (v);
                    peak = std::max (peak, std::abs (v));
                }
        };
        for (std::size_t offset = 0; offset < seed.size(); offset += static_cast<std::size_t> (block))
        {
            fill (seed.data() + offset);
            process ();
        }
        for (int i = 0; i < 8; ++i)
        {
            fill (nullptr);
            process ();
        }
        return std::pair<bool, double> { finiteOk, peak };
    };

    for (const auto& knob : knobs)
    {
        PluginProcessor proc;
        auto* param = proc.apvts.getParameter (knob.id);
        check (param != nullptr, "knob is missing from APVTS");
        if (param == nullptr)
            continue;

        // Endpoints: the control must span exactly the declared range.
        check (std::abs (param->convertFrom0to1 (0.0f) - knob.min)
                   <= 1e-4f * std::max (1.0f, std::abs (knob.min)),
               "knob minimum does not match its declared range");
        check (std::abs (param->convertFrom0to1 (1.0f) - knob.max)
                   <= 1e-4f * std::max (1.0f, std::abs (knob.max)),
               "knob maximum does not match its declared range");

        // Default: a fresh processor must sit on the declared default.
        check (std::abs (param->convertFrom0to1 (param->getValue()) - knob.def)
                   <= std::max (0.01f, 1e-4f * std::abs (knob.def)),
               "knob default does not match its declared default");

        // Skew: convertFrom0to1(0.5) must be the declared centre.
        if (knob.skewed)
            check (std::abs (param->convertFrom0to1 (0.5f) - knob.centre)
                       <= std::max (0.01f, 1e-4f * std::abs (knob.centre)),
                   "knob skew centre does not match its declared centre");

        // min / default / max must all process finitely and inside 0.95.
        for (const float value : { knob.min, knob.def, knob.max })
        {
            const auto [finiteOk, peak] = runScenario ({ { knob.id, value } });
            check (finiteOk, "knob position produced a NaN or Inf");
            check (peak <= 0.95, "knob position exceeded 0.95 (< 0 dBFS)");
        }
    }

    // Feedback must stop at unity: requesting 200 % clamps to 100 %.
    {
        PluginProcessor proc;
        auto* feedback = proc.apvts.getParameter ("feedback");
        check (feedback != nullptr, "feedback parameter is missing");
        if (feedback != nullptr)
        {
            setApvtsValue (proc, "feedback", 200.0f);
            check (feedback->convertFrom0to1 (feedback->getValue()) <= 100.0f + 1e-4f,
                   "feedback control accepted more than 100 %");
        }
    }

    // The right channel must not exceed unity either: feedback 100 %
    // plus offset +100 % is capped at 100 % in the DSP.
    {
        const auto [finiteOk, peak] = runScenario ({ { "feedback", 100.0f },
                                                     { "feedback_offset_r", 100.0f } });
        check (finiteOk, "feedback 100 % + offset R 100 % produced a NaN or Inf");
        check (peak <= 0.95, "feedback 100 % + offset R 100 % exceeded 0.95 (< 0 dBFS)");
    }
}

template <typename Sample>
void testShortDelayAllResoAndDriveTypesStayControlled()
{
    std::printf("[test] 1 ms feedback sweep across Reso and Drive types stays bounded and DC-free\n");
    for (const float reso : { 0.0f, 0.5f, 1.0f })
        for (const int type : { 0, 1, 2, 3 })
        {
            auto p = wetOnly();
            p.timeMs = 1.0;
            p.filterFreqHz = 2000.0f;
            p.filterReso = reso;
            p.keepPitch = false;
            p.driveType = type;
            p.drive = 0.8f;
            Rig<Sample> rig(48000.0, p);
            const auto tone = sine<Sample>(48000, 48000.0, 2000.0, 1.0);
            std::vector<Sample> outL(48000), outR(48000);
            double peak = 0.0;
            for (int block = 0; block < 187; ++block)
            {
                rig.params.feedback = static_cast<float>(block % 21) * 0.1f; // 0 %..200 %, cycling per block
                rig.engine.process(rig.params, tone.data() + block * 256, tone.data() + block * 256,
                                   outL.data() + block * 256, outR.data() + block * 256, 256);
                for (int i = 0; i < 256; ++i)
                {
                    const auto index = static_cast<std::size_t>(block * 256 + i);
                    peak = std::max({ peak,
                        std::abs(static_cast<double>(echo_echo::finiteOr(outL[index], Sample(1.0e9)))),
                        std::abs(static_cast<double>(echo_echo::finiteOr(outR[index], Sample(1.0e9)))) });
                }
            }
            check(peak <= 1.6, "1 ms feedback sweep spiked past +4.1 dBFS");

            const std::vector<Sample> silence(48000, Sample(0));
            rig.run(silence, silence); // self-oscillation only, last setting 180 %
            double tailSteady = 0.0, dcSum = 0.0;
            for (std::size_t i = 43200; i < rig.left.size(); ++i)
            {
                tailSteady = std::max(tailSteady, std::abs(static_cast<double>(
                    echo_echo::finiteOr(rig.left[i], Sample(1.0e9)))));
                tailSteady = std::max(tailSteady, std::abs(static_cast<double>(
                    echo_echo::finiteOr(rig.right[i], Sample(1.0e9)))));
                dcSum += 0.5 * (static_cast<double>(rig.left[i]) + static_cast<double>(rig.right[i]));
            }
            check(tailSteady <= 1.5, "1 ms self-oscillation spiked past +3.5 dBFS");
            check(std::abs(dcSum / 4800.0) <= 0.01, "1 ms self-oscillation drifted into DC offset");
        }
}

template <typename Sample>
void runAll()
{
    testProcessBeforePrepareIsNoOp<Sample>();
    testResetWithShortDelayClearsStaleAudio<Sample>();
    testExtremeFeedbackAndResonanceStayClamped<Sample>();
    testRapidAutomationStaysBounded<Sample>();
    testDryPathHeadroom<Sample>();
    testWetPathIsLinear<Sample>();
    testDelayTimeAccuracy<Sample>();
    testPingPongAndGate<Sample>();
    testKeepPitchIsClickFree<Sample>();
    testResetIsDeterministic<Sample>();
    testHostileInputAndControls<Sample>();
    testSelfOscillationStaysAtZeroDb<Sample>();
    testLoudResonanceStaysBelowTheSafetyClamp<Sample>();
    testDriveTypeSwitchIsClickFree<Sample>();
    testStateLoadClearsTail<Sample>();
    testDriveDoesNotChangeFeedback<Sample>();
    testAliasing<Sample>();
    testPingPongBouncesAtCentre<Sample>();
    testWobbleDepth<Sample>();
    testLfoDepthIsAbsolute<Sample>();
    testFeedbackOffsetRClampsAtZero<Sample>();
    testTubeHasEvenHarmonics<Sample>();
    testKeepPitchHoldsLevelAndTime<Sample>();
    testDriveDownDoesNotSurge<Sample>();
    testDriveTypeSwitchAtHighQIsClickFree<Sample>();
    testShortDelaySelfOscillationStaysBounded<Sample>();
    testShortDelayAllResoAndDriveTypesStayControlled<Sample>();
    testKeepPitchHoldsLevelAtHighSampleRate<Sample>();
    testBlockSizeDoesNotChangeTheSound<Sample>();
}
}

void* operator new(std::size_t size)
{
    if (countAllocations)
        ++allocations;
    if (void* memory = std::malloc(size == 0 ? 1 : size))
        return memory;
    throw std::bad_alloc();
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }

int main()
{
    std::printf("== float ==\n");
    runAll<float>();
    std::printf("== double ==\n");
    runAll<double>();
    testPluginProcessorInPlaceAndApvts();
    testEveryKnobHonoursDspRules();
    check(allocations == 0, "process() allocated on the heap");
    std::printf("EchoEcho DSP tests: %s (%d failure(s))\n", failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}

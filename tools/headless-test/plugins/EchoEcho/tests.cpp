// ASan+UBSan DSP regression suite for EchoEcho.
//
// EchoEcho's processor uses APVTS, so the generic host-wrapper harness is not
// suitable. This suite builds the engine header against the pinned JUCE modules
// and does not instantiate the APVTS or GUI wrapper.

#include "EchoEchoDSP.h"

#include <algorithm>
#include <cmath>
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
        check(std::abs(loudest(rig.left) - rate * 0.100) <= 2.0, "left echo arrived at the wrong time");
        check(std::abs(loudest(rig.right) - rate * 0.150) <= 2.0, "right echo arrived at the wrong time");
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
            check(rig.peak() > 0.3, "feedback loop died");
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

template <typename Sample>
void runAll()
{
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
    check(allocations == 0, "process() allocated on the heap");
    std::printf("EchoEcho DSP tests: %s (%d failure(s))\n", failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}

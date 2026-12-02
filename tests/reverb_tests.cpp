#include "reverb.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

int failures = 0;

void check (bool condition, const char* message) {
    if (!condition) {
        std::fprintf (stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

double measureRt60 (const std::vector<float>& samples, double sampleRate) {
    std::vector<double> edc (samples.size () + 1, 0.0);
    for (size_t i = samples.size (); i-- > 0;)
        edc[i] = edc[i + 1] + (double) samples[i] * samples[i];
    if (edc[0] <= 0.0) return 0.0;

    double sumX = 0.0, sumY = 0.0, sumXX = 0.0, sumXY = 0.0;
    int count = 0;
    for (size_t i = 0; i < samples.size (); ++i) {
        const double db = 10.0 * std::log10 (edc[i] / edc[0] + 1e-30);
        if (db <= -5.0 && db >= -35.0) {
            const double x = (double) i / sampleRate;
            sumX += x;
            sumY += db;
            sumXX += x * x;
            sumXY += x * db;
            ++count;
        }
    }
    const double divisor = count * sumXX - sumX * sumX;
    if (count < 2 || std::abs (divisor) < 1e-20) return 0.0;
    const double slope = (count * sumXY - sumX * sumY) / divisor;
    return slope < 0.0 ? -60.0 / slope : 0.0;
}

void testTailIncludesPreDelay () {
    Reverb reverb;
    reverb.setup (48000.0);
    Reverb::Params p;
    p.preDelayMs = 500.f;
    p.size = 0.f;
    p.superSize = 0.f;
    p.decay = 0.1f;
    reverb.setParams (p);
    reverb.reset ();

    // Smallest room: 0.1 s * 0.1 size factor, plus 0.5 s pre-delay.
    check (std::abs (reverb.tailSeconds () - 0.51) < 1e-5,
           "reported tail includes pre-delay and scaled decay");
}

void testDecayAcrossSampleRates () {
    for (double sampleRate : { 44100.0, 48000.0, 96000.0, 192000.0 }) {
        Reverb reverb;
        reverb.setup (sampleRate);
        Reverb::Params p;
        p.decay = 2.f;
        p.mix = 1.f;
        reverb.setParams (p);
        reverb.reset ();

        std::vector<float> audio ((size_t) (sampleRate * 4.0), 0.f);
        audio[0] = 1.f;
        float* channels[] = { audio.data () };
        reverb.process (channels, 1, (int) audio.size ());

        bool finite = true;
        for (float sample : audio) finite = finite && std::isfinite (sample);
        check (finite, "impulse response remains finite");

        const double rt60 = measureRt60 (audio, sampleRate);
        std::printf ("%6.0f Hz: measured RT60 %.3f s\n", sampleRate, rt60);
        check (rt60 > 1.5 && rt60 < 2.6, "measured RT60 follows the two-second setting");
    }
}

void testExtremeSettingsRemainFinite () {
    Reverb reverb;
    reverb.setup (48000.0);
    Reverb::Params p;
    p.preDelayMs = 500.f;
    p.size = 1.f;
    p.superSize = 1.f;
    p.decay = 100.f;
    p.wide = 1.5f;
    p.sub = 1.f;
    p.hpHz = 1000.f;
    p.lpHz = 500.f;
    p.mix = 1.f;
    reverb.setParams (p);
    reverb.reset ();

    std::vector<float> left (48000, 0.f), right (48000, 0.f);
    left[0] = right[0] = 1.f;
    float* channels[] = { left.data (), right.data () };
    reverb.process (channels, 2, (int) left.size ());

    bool finite = true;
    for (size_t i = 0; i < left.size (); ++i)
        finite = finite && std::isfinite (left[i]) && std::isfinite (right[i]);
    check (finite, "extreme settings and cubic tank reads remain finite");
}

} // namespace

int main () {
    testTailIncludesPreDelay ();
    testDecayAcrossSampleRates ();
    testExtremeSettingsRemainFinite ();

    if (failures == 0) std::printf ("All headless DSP tests passed.\n");
    return failures == 0 ? 0 : 1;
}

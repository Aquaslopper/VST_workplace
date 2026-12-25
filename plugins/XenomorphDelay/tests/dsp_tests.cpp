#include "../source/XenomorphDelayDSP.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>

template <typename Sample>
static void runBoundedTest(double sampleRate, const typename XenomorphDelayDSP<Sample>::Params& params, const char* label)
{
    XenomorphDelayDSP<Sample> dsp;
    dsp.prepare(sampleRate, 2);

    Sample left = Sample(0);
    Sample right = Sample(0);
    Sample* ptrs[2] = { &left, &right };

    double maxAbs = 0.0;
    const int numSamples = static_cast<int>(sampleRate * 2.0);
    for (int i = 0; i < numSamples; ++i)
    {
        // Impulse + sustained sine + DC bias stress
        const double t = static_cast<double>(i) / sampleRate;
        const double sig = (i == 0 ? 1.0 : 0.0) + 0.5 * std::sin(2.0 * 3.14159265358979323846 * 220.0 * t) + 0.25;
        left = static_cast<Sample>(sig);
        right = static_cast<Sample>(sig);
        dsp.processFrame(ptrs, 2, params);

        const double absL = std::abs(static_cast<double>(left));
        const double absR = std::abs(static_cast<double>(right));
        assert(absL <= 2.0001 && absR <= 2.0001);
        if (absL > maxAbs) maxAbs = absL;
        if (absR > maxAbs) maxAbs = absR;
    }

    std::printf("[PASS] %s (maxAbs=%.4f)\n", label, maxAbs);
}

static void runNaNRecoveryTest()
{
    XenomorphDelayDSP<float> dsp;
    dsp.prepare(48000.0, 2);
    XenomorphDelayDSP<float>::Params p;
    p.feedback = 1.0;
    p.acid = 1.0;
    p.exo = 1.0;

    float l = std::numeric_limits<float>::quiet_NaN();
    float r = std::numeric_limits<float>::infinity();
    float* ptrs[2] = { &l, &r };
    dsp.processFrame(ptrs, 2, p);
    assert(std::isfinite(l) && std::isfinite(r));

    for (int i = 0; i < 4096; ++i)
    {
        l = 0.0f;
        r = 0.0f;
        dsp.processFrame(ptrs, 2, p);
        assert(std::isfinite(l) && std::isfinite(r));
        assert(std::abs(l) <= 2.0f && std::abs(r) <= 2.0f);
    }

    std::printf("[PASS] NaN/Inf recovery\n");
}

int main()
{
    XenomorphDelayDSP<float>::Params minP { 1.0, 0.0, 0.0, 0.0, 0.0, 0.0, 200.0, 0.0 };
    XenomorphDelayDSP<float>::Params defP {};
    XenomorphDelayDSP<float>::Params maxShortP { 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 18000.0, 1.0 };
    XenomorphDelayDSP<float>::Params maxLongP { 2000.0, 1.0, 1.0, 1.0, 1.0, 1.0, 18000.0, 1.0 };

    runBoundedTest<float>(44100.0, minP, "float min params");
    runBoundedTest<float>(44100.0, defP, "float default params");
    runBoundedTest<float>(48000.0, maxShortP, "float max params @ 1ms feedback=100%");
    runBoundedTest<float>(48000.0, maxLongP, "float max params @ 2000ms feedback=100%");

    XenomorphDelayDSP<double>::Params maxShortD { 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 18000.0, 1.0 };
    runBoundedTest<double>(48000.0, maxShortD, "double max params @ 1ms feedback=100%");

    runNaNRecoveryTest();
    std::printf("ALL XENOMORPH DELAY DSP TESTS PASSED\n");
    return 0;
}

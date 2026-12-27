// Where do the 6 MB of prepare() go? Attribute them to the actual structures.
#include <juce_dsp/juce_dsp.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_events/juce_events.h>
#include <juce_core/juce_core.h>
#define private public
#include "DispersionPianoDSP.h"
#undef private
#include <cstdio>
#include <fstream>
#include <string>

static long rssKb() {
    std::ifstream f("/proc/self/status"); std::string l;
    while (std::getline(f, l)) if (l.rfind("VmRSS:", 0) == 0) return std::atol(l.c_str() + 6);
    return -1;
}
using namespace aether;

int main() {
    std::printf("sizeof(KeyCoeffs)   %8zu B  x88 = %6.2f MB per slot\n", sizeof(KeyCoeffs), sizeof(KeyCoeffs) * 88.0 / 1048576);
    std::printf("  WaveguideCoeffs   %8zu B\n", sizeof(WaveguideCoeffs));
    std::printf("  ModalString       %8zu B   (kMaxStringModes %d)\n", sizeof(ModalString), int(kMaxStringModes));
    std::printf("  DuplexCoeffs      %8zu B\n", sizeof(DuplexCoeffs));
    std::printf("sizeof(CoeffSet)    %8zu B  = %6.2f MB  x3 slots = %6.2f MB\n",
        sizeof(CoeffSet), sizeof(CoeffSet) / 1048576.0, 3.0 * sizeof(CoeffSet) / 1048576.0);
    std::printf("StrState            %8zu B  x88 = %6.2f MB\n", sizeof(DispersionEngine::StrState), sizeof(DispersionEngine::StrState) * 88.0 / 1048576);

    const long r0 = rssKb();
    dispersion::DispersionEngine e;
    const long r1 = rssKb();
    dispersion::Params p; p.stiffness = 0.90f;
    e.prepare(48000.0, 512, 0.90f);
    e.snapParameters(p);
    const long r2 = rssKb();
    long long lineSamples = 0;
    for (int k = 0; k < kNumKeys; ++k)
        for (int s = 0; s < 3; ++s) lineSamples += e.core->chorus_[k].cap[s] * (k < 0 ? 1 : 1);
    std::printf("\nRSS: construct %ld kB (+%.2f MB), prepare+snap %ld kB (+%.2f MB)\n",
        r1, (r1 - r0) / 1024.0, r2, (r2 - r1) / 1024.0);
    std::printf("string delay lines %lld samples = %.2f MB\n", lineSamples, lineSamples * 4.0 / 1048576);
    return 0;
}

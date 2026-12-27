// The loudest normal case (7-note fff chord), to see what a clamp on the bus
// feedback does to the instrument itself: rms and peak, not just a hash.
#include "aether/AetherCore.hpp"
#include <cmath>
#include <cstdio>
#include <vector>

int main() {
    const double sr = 48000.0;
    aether::InstrumentDesc desc = aether::makeConcertGrand();
    std::string err;
    aether::applyInstrumentOverride(desc, aether::calibratedGrandJson(), &err);
    aether::EngineOptions opt;
    opt.workers = 0; opt.subBlock = 8; opt.modalFromKey = 64; opt.busMode = 2;
    opt.horizontal = true; opt.sleepEnabled = true; opt.designThreads = 1;
    aether::Engine e;
    e.setInstrument(desc);
    e.prepare(sr, 8, opt);
    e.setParam(aether::ParamId::Quality, 1.0f);
    e.updateCoefficients();

    std::vector<aether::Event> ev;
    for (int n : {36, 48, 55, 60, 64, 72, 84}) {
        aether::Event x; x.frame = 0; x.type = aether::EventType::NoteOn;
        x.data1 = uint8_t(n); x.data2 = 96; ev.push_back(x);
    }
    std::vector<float> L(256), R(256);
    e.process(L.data(), R.data(), 8, ev.data(), int(ev.size()));
    double sum = 0, peak = 0; long n = 0;
    for (int b = 8; b < 600 * 256; b += 8) {
        e.process(L.data(), R.data(), 8, nullptr, 0);
        for (int i = 0; i < 8; ++i) {
            const double x = 0.5 * (double(L[size_t(i)]) + double(R[size_t(i)]));
            sum += x * x; peak = std::max(peak, std::fabs(x)); ++n;
        }
    }
    std::printf("7-note fff chord: rms %.6f  peak %.6f\n", std::sqrt(sum / double(n)), peak);
    return 0;
}

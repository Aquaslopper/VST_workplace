// Characterises the "Iron Cathedral" artefact: is it a click, a discrete tone,
// or broadband hash?  Named arguments only (positional parsing has bitten twice).
//   bench_burst stiffness=0.90 note=60 secs=4.0
#include "DispersionPianoDSP.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstddef>
#include <algorithm>
#include <string>
#include <vector>

static double argd(int argc, char** argv, const char* key, double def) {
    const std::size_t n = std::strlen(key);
    for (int i = 1; i < argc; ++i)
        if (std::strncmp(argv[i], key, n) == 0 && argv[i][n] == '=')
            return std::atof(argv[i] + n + 1);
    return def;
}

// Iterative radix-2 FFT, in place.
static void fft(std::vector<double>& re, std::vector<double>& im) {
    const std::size_t n = re.size();
    for (std::size_t i = 1, j = 0; i < n; ++i) {
        std::size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
    }
    for (std::size_t len = 2; len <= n; len <<= 1) {
        const double ang = -2.0 * M_PI / double(len);
        for (std::size_t i = 0; i < n; i += len) {
            for (std::size_t k = 0; k < len / 2; ++k) {
                const double c = std::cos(ang * double(k)), s = std::sin(ang * double(k));
                const double ar = re[i + k + len / 2], ai = im[i + k + len / 2];
                const double br = ar * c - ai * s, bi = ar * s + ai * c;
                re[i + k + len / 2] = re[i + k] - br; im[i + k + len / 2] = im[i + k] - bi;
                re[i + k] += br;                      im[i + k] += bi;
            }
        }
    }
}

int main(int argc, char** argv) {
    const double sr = argd(argc, argv, "sr", 48000.0);
    const double stiffness = argd(argc, argv, "stiffness", 0.90);
    const int note = int(argd(argc, argv, "note", 60));
    const double secs = argd(argc, argv, "secs", 4.0);
    const double vel = argd(argc, argv, "vel", 0.95);
    const int noExc = int(argd(argc, argv, "noexc", 0));

    dispersion::Params p;
    p.hardness = 0.68f; p.mass = 0.64f; p.scrape = 0.24f; p.pulsePhase = 0.50f; p.strikePos = 0.16f;
    p.stiffness = float(stiffness); p.stages = 8; p.decaySec = 28.0f; p.damping = 0.18f;
    p.keytrackDamp = 0.10f; p.drive = 0.58f; p.asymmetry = -0.35f; p.curve = 0.62f; p.velDrive = 0.70f;
    p.wear = 0.48f; p.pitchDrift = 0.36f; p.dampDrift = 0.52f; p.chaosRateHz = 0.34f; p.chaosSpread = 1.00f;
    p.velHardness = 0.70f; p.unisonCents = 12.0f;

    // Named overrides, e.g. scrape=0 wear=0 drift=0 unison=0 damp=0.18 kt=0.1
    if (argd(argc, argv, "scrape", -1) >= 0) p.scrape = float(argd(argc, argv, "scrape", 0));
    if (argd(argc, argv, "unison", -1) >= 0) p.unisonCents = float(argd(argc, argv, "unison", 0));
    if (argd(argc, argv, "damp", -1) >= 0) p.damping = float(argd(argc, argv, "damp", 0));
    if (argd(argc, argv, "kt", -1) >= 0) p.keytrackDamp = float(argd(argc, argv, "kt", 0));
    if (argd(argc, argv, "decay", -1) >= 0) p.decaySec = float(argd(argc, argv, "decay", 0));
    if (argd(argc, argv, "stages", -1) >= 0) p.stages = int(argd(argc, argv, "stages", 8));
    if (argd(argc, argv, "wear", -1) >= 0) p.wear = float(argd(argc, argv, "wear", 0));
    if (argd(argc, argv, "pitchdrift", -1) >= 0) p.pitchDrift = float(argd(argc, argv, "pitchdrift", 0));
    if (argd(argc, argv, "dampdrift", -1) >= 0) p.dampDrift = float(argd(argc, argv, "dampdrift", 0));
    if (argd(argc, argv, "strike", -1) >= 0) p.strikePos = float(argd(argc, argv, "strike", 0.22));
    if (argd(argc, argv, "drive", -1) >= 0) p.drive = float(argd(argc, argv, "drive", 0));
    if (argd(argc, argv, "veldrive", -1) >= 0) p.velDrive = float(argd(argc, argv, "veldrive", 0));
    if (argd(argc, argv, "asym", -1) >= 0) p.asymmetry = float(argd(argc, argv, "asym", 0));
    if (argd(argc, argv, "hardness", -1) >= 0) p.hardness = float(argd(argc, argv, "hardness", 0.5));
    if (argd(argc, argv, "mass", -1) >= 0) p.mass = float(argd(argc, argv, "mass", 0.5));
    if (argd(argc, argv, "velhard", -1) >= 0) p.velHardness = float(argd(argc, argv, "velhard", 0));

    dispersion::DispersionEngine e;
    e.prepare(sr, 512, p.stiffness);
    if (argd(argc, argv, "noretime", 0) == 0) e.snapParameters(p);
    const int total = int(secs * sr);
    std::vector<float> out(std::size_t(total), 0.0f);
    if (!noExc) e.noteOn(note, vel, p);
    for (int i = 0; i < total; ++i) { double l = 0, r = 0; e.processSample(p, l, r); out[std::size_t(i)] = float(0.5 * (l + r)); }

    // RMS per 0.5 s window: does it start at once, or grow?
    std::printf("stiffness %.2f  note %d   rms per 0.5 s:", stiffness, note);
    const int w = int(0.5 * sr);
    double prev = 0; int flips = 0, steps = 0; double peak = 0;
    for (int b = 0; b < total; b += w) {
        double s = 0; int n = 0;
        for (int i = b; i < std::min(total, b + w); ++i, ++n) { s += double(out[std::size_t(i)]) * out[std::size_t(i)]; }
        std::printf(" %.4f", n ? std::sqrt(s / n) : 0.0);
    }
    std::printf("\n");
    for (int i = 1; i < total; ++i) {
        const double d = out[std::size_t(i)];
        if ((d > 0) != (prev > 0)) ++flips;
        if (std::fabs(d - prev) > 0.20) ++steps;
        peak = std::max(peak, std::fabs(d));
        prev = d;
    }
    // A clean low tone flips sign ~2*f0/fs of the time; fs/2 hash flips ~100 %.
    std::printf("   peak %.3f   steps>0.2 %d   sign flips %.1f %% (clean tone ~0.5 %%, fs/2 hash ~100 %%)\n",
                peak, steps, 100.0 * flips / double(total - 1));

    // High-frequency envelope: rms of x and of its first difference (a crude
    // high-pass), first 40 ms in 2 ms steps, then the whole run in 0.25 s steps.
    std::printf("   hf envelope, first 40 ms (2 ms rms of x / of dx):\n   ");
    for (int b = 0; b + int(0.002 * sr) < std::min(total, int(0.04 * sr)); b += int(0.002 * sr)) {
        const int n = int(0.002 * sr); double s1 = 0, s2 = 0;
        for (int i = b; i < b + n; ++i) {
            s1 += double(out[std::size_t(i)]) * out[std::size_t(i)];
            const double d = double(out[std::size_t(i)]) - (i ? double(out[std::size_t(i - 1)]) : 0.0);
            s2 += d * d;
        }
        std::printf("%.3f/%.3f ", std::sqrt(s1 / n), std::sqrt(s2 / n));
    }
    std::printf("\n   hf envelope, whole run (0.25 s rms of x / of dx):\n   ");
    for (int b = 0; b + int(0.25 * sr) < total; b += int(0.25 * sr)) {
        const int n = int(0.25 * sr); double s1 = 0, s2 = 0;
        for (int i = b; i < b + n; ++i) {
            s1 += double(out[std::size_t(i)]) * out[std::size_t(i)];
            const double d = double(out[std::size_t(i)]) - double(out[std::size_t(i - 1)]);
            s2 += d * d;
        }
        std::printf("%.3f/%.3f ", std::sqrt(s1 / n), std::sqrt(s2 / n));
    }
    std::printf("\n");
    // Is the artefact periodic (a tone) or aperiodic (noise)?  Normalised
    // autocorrelation at lags 1..12, taken 1 s in.
    {
        const int start = std::min(total - 4096, int(1.0 * sr));
        double r0 = 0; for (int i = start; i < start + 4096; ++i) r0 += double(out[std::size_t(i)]) * out[std::size_t(i)];
        std::printf("   autocorrelation at lag 1..12:");
        for (int L = 1; L <= 12; ++L) {
            double s2 = 0;
            for (int i = start; i < start + 4096; ++i) s2 += double(out[std::size_t(i)]) * out[std::size_t(i + L)];
            std::printf(" %+.2f", r0 > 0 ? s2 / r0 : 0.0);
        }
        std::printf("\n");
    }
    // Octave-band energy of a 8192-sample window taken 1 s in (after the attack).
    const int N = 8192;
    const int start = std::min(total - N - 1, int(1.0 * sr));
    if (start > 0) {
        std::vector<double> re(N), im(N, 0.0);
        for (int i = 0; i < N; ++i) {
            const double hann = 0.5 - 0.5 * std::cos(2.0 * M_PI * i / (N - 1));
            re[std::size_t(i)] = double(out[std::size_t(start + i)]) * hann;
        }
        fft(re, im);
        const double binHz = sr / N;
        const double edges[] = {0, 250, 500, 1000, 2000, 4000, 8000, 16000, 24000};
        double totalE = 0; double band[8] = {0};
        for (int k = 1; k < N / 2; ++k) {
            const double m = re[std::size_t(k)] * re[std::size_t(k)] + im[std::size_t(k)] * im[std::size_t(k)];
            totalE += m;
            for (int b = 0; b < 8; ++b) if (k * binHz >= edges[b] && k * binHz < edges[b + 1]) band[b] += m;
        }
        std::printf("   energy by band 1 s in (%% of total): ");
        for (int b = 0; b < 8; ++b)
            std::printf("%g-%gk %.1f  ", edges[b] / 1000.0, edges[b + 1] / 1000.0, totalE > 0 ? 100.0 * band[b] / totalE : 0.0);
        std::printf("\n");
        int topK = 1; double topM = 0;
        for (int k = 1; k < N / 2; ++k) {
            const double m = re[std::size_t(k)] * re[std::size_t(k)] + im[std::size_t(k)] * im[std::size_t(k)];
            if (m > topM) { topM = m; topK = k; }
        }
        std::printf("   strongest bin %.0f Hz\n", topK * binHz);
    }
    return 0;
}

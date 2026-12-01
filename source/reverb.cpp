#include "reverb.h"
#include <algorithm>
#include <cmath>

namespace {

// Delay-line lengths of the room at size 1 (ms). Spread ~1:3.4, not harmonically related.
constexpr float kBaseMs[8] = { 43.7f, 57.1f, 68.3f, 79.7f, 93.1f, 109.3f, 127.7f, 149.9f };
constexpr float kSizeMin      = 0.1f;    // SIZE 0 %         -> x0.1
constexpr float kSuperMax     = 10.f;    // SUPER SIZE 100 % -> x10
constexpr float kPreDelayMaxS = 0.5;     // 500 ms
constexpr float kInvSqrt8     = 0.35355339f;
constexpr float kOutTrim      = 1.75f;   // output tap gain: default setting (decay 2 s, size 100 %) sits near 0 dB
constexpr float kDenormalFloor = 1e-30f; // Freeverb-style flush-to-zero threshold (denormals.h): below this, states are zeroed

// Input diffusion: Dattorro's plate diffusor delays (samples at 44.1 kHz) and gains.
// Delays and the 0.75 / 0.625 gain split follow el-visio/dattorro-verb (verb.c) and
// khoin/DattorroReverbNode, both faithful to Dattorro's paper: first two allpasses use
// inputDiffusion1 (0.75), last two use inputDiffusion2 (0.625).
constexpr float kDiffuserS[4] = { 142.f / 44100.f, 107.f / 44100.f, 379.f / 44100.f, 277.f / 44100.f };
constexpr float kDiffuserGain[4] = { 0.75f, 0.75f, 0.625f, 0.625f };
constexpr float kInHpHz       = 15.f;

constexpr float kPi = 3.14159265f;

inline float onePoleCoef (double hz, double sampleRate) { return 1.f - std::exp ((float) (-2.0 * 3.14159265358979 * hz / sampleRate)); }
inline float smoothCoef (double seconds, double sampleRate) { return 1.f - std::exp ((float) (-1.0 / (seconds * sampleRate))); }
inline float clamp01 (float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }
// Freeverb denormals.h equivalent: flush denormal-range values to zero instead of
// injecting a constant DC offset (which builds up in the feedback loop).
inline float flushDenormal (float v) { return std::fabs (v) < kDenormalFloor ? 0.f : v; }

// In-place Walsh-Hadamard transform (8x8 +/-1 matrix, lossless feedback mixing).
inline void hadamard8 (float* v) {
    for (int i = 0; i < 8; i += 2) { const float a = v[i], b = v[i + 1]; v[i] = a + b; v[i + 1] = a - b; }
    for (int i = 0; i < 8; i += 4)
        for (int j = 0; j < 2; ++j) { const float a = v[i + j], b = v[i + j + 2]; v[i + j] = a + b; v[i + j + 2] = a - b; }
    for (int j = 0; j < 4; ++j) { const float a = v[j], b = v[j + 4]; v[j] = a + b; v[j + 4] = a - b; }
}

} // namespace

//------------------------------------------------------------------------
// Reverb::Delay
//------------------------------------------------------------------------
void Reverb::Delay::alloc (int maxDelaySamples) {
    size = 4;
    while (size < maxDelaySamples + 4) size <<= 1;
    mask = size - 1;
    buffer.assign ((size_t) size, 0.f);
    writePos = 0;
}

void Reverb::Delay::clear () {
    std::fill (buffer.begin (), buffer.end (), 0.f);
    writePos = 0;
}

float Reverb::Delay::read (float delaySamples) const {
    // Integer delay + fractional interpolation (Airwindows / Dattorro style). Avoids
    // float32 position rounding, which loses up to ~0.1 sample at large buffers / high rates.
    const int d0 = (int) delaySamples;
    const float frac = delaySamples - (float) d0;
    const int i0 = (writePos + size - d0) & mask;   // delay d0: last written sample sits at writePos-1
    const int i1 = (i0 - 1) & mask;                  // delay d0+1
    const float s0 = buffer[(size_t) i0];
    const float s1 = buffer[(size_t) i1];
    return flushDenormal (s0 + frac * (s1 - s0));
}

void Reverb::Delay::write (float x) {
    buffer[(size_t) writePos] = x;
    writePos = (writePos + 1) & mask;
}

//------------------------------------------------------------------------
// Reverb::Allpass
//------------------------------------------------------------------------
void Reverb::Allpass::setup (double seconds, double sampleRate, float gain) {
    delay = std::max (1, (int) (seconds * sampleRate + 0.5));
    g = gain;
    d.alloc (delay + 1);
}

float Reverb::Allpass::process (float x) {
    const float y = -g * x + d.read ((float) delay);
    d.write (x + g * y);
    return y;
}

//------------------------------------------------------------------------
// Reverb::SubHarmonic
//------------------------------------------------------------------------
void Reverb::SubHarmonic::setup (double sampleRate) {
    aHp = onePoleCoef (30.0, sampleRate);
    aBand = onePoleCoef (200.0, sampleRate);
    aAttack = smoothCoef (0.002, sampleRate);
    aRelease = smoothCoef (0.060, sampleRate);
    aOut = onePoleCoef (140.0, sampleRate);
    clear ();
}

void Reverb::SubHarmonic::clear () {
    hp = lp1 = lp2 = env = out1 = out2 = 0.f;
    flip = 1.f;
    wasPositive = false;
}

float Reverb::SubHarmonic::process (float x) {
    hp += aHp * (x - hp);                 // remove DC / rumble so the divider always sees crossings
    lp1 += aBand * ((x - hp) - lp1);
    lp2 += aBand * (lp1 - lp2);           // band-limited drive signal
    const bool positive = lp2 > 0.f;
    if (positive && !wasPositive) flip = -flip;   // toggle once per cycle: frequency / 2
    wasPositive = positive;
    const float level = std::fabs (lp2);
    env += (level > env ? aAttack : aRelease) * (level - env);
    const float square = flip * env * 0.8f;
    out1 += aOut * (square - out1);
    out2 += aOut * (out1 - out2);
    return out2;
}

//------------------------------------------------------------------------
// Reverb
//------------------------------------------------------------------------
void Reverb::setup (double sampleRate) {
    this->sampleRate = sampleRate;
    preDelay.alloc ((int) (kPreDelayMaxS * sampleRate) + 2);
    for (int i = 0; i < kNumDiffusers; ++i) diffuser[i].setup (kDiffuserS[i], sampleRate, kDiffuserGain[i]);
    const int maxLine = (int) (kBaseMs[kNumLines - 1] * 1e-3 * kSuperMax * sampleRate) + 8;
    for (int i = 0; i < kNumLines; ++i) line[i].alloc (maxLine);
    sub.setup (sampleRate);
    inHpA = onePoleCoef (kInHpHz, sampleRate);
    kLen = smoothCoef (0.05, sampleRate);   // room-size glide
    kFast = smoothCoef (0.02, sampleRate);  // filter / gain coefficients
    kMix = smoothCoef (0.01, sampleRate);   // mix and power
    reset ();
}

void Reverb::reset () {
    preDelay.clear ();
    for (auto& a : diffuser) a.d.clear ();
    for (auto& l : line) l.clear ();
    sub.clear ();
    inHpState = hpL1 = hpL2 = hpR1 = hpR2 = 0.f;
    for (auto& s : lpState) s = 0.f;
    updateTargets ();
    preDelayCur = preDelayTarget;
    lpACur = lpATarget;
    hpACur = hpATarget;
    dryCur = dryTarget;
    wetCur = wetTarget;
    powerCur = powerTarget;
    for (int i = 0; i < kNumLines; ++i) { lenCur[i] = lenTarget[i]; gainCur[i] = gainTarget[i]; }
}

void Reverb::updateTargets () {
    const Params p = params;
    const float sizeFactor = (kSizeMin + (1.f - kSizeMin) * clamp01 (p.size)) * (1.f + (kSuperMax - 1.f) * clamp01 (p.superSize));
    const float decay = std::max (0.01f, p.decay);
    for (int i = 0; i < kNumLines; ++i) {
        const float baseS = kBaseMs[i] * 1e-3f;
        lenTarget[i] = std::max (4.f, baseS * sizeFactor * (float) sampleRate);
        // Gain per round trip for the base room. With the room scaled, the tail time scales with it.
        gainTarget[i] = std::pow (10.f, -3.f * baseS / decay);
    }
    tail = decay * sizeFactor;
    preDelayTarget = std::max (1.f, std::max (0.f, p.preDelayMs) * 1e-3f * (float) sampleRate);
    // Absorption one-pole, direct coefficient like Freeverb comb damp / Dattorro damping /
    // Airwindows lowpass. Normalizing by onePoleCoef(20 kHz) made the effective cutoff drift
    // ~2x between 44.1 kHz and 192 kHz (e.g. 500 Hz knob -> 532 Hz at 44.1 k, 1050 Hz at 192 k).
    lpATarget = onePoleCoef (std::max ((double) p.lpHz, 20.0), sampleRate);
    hpATarget = onePoleCoef (std::min ((double) std::max (p.hpHz, 10.f), 0.45 * sampleRate), sampleRate);
    const float mix = clamp01 (p.mix) * (0.5f * kPi);
    dryTarget = std::cos (mix);
    wetTarget = std::sin (mix);
    powerTarget = p.power ? 1.f : 0.f;
    width = std::max (0.f, p.wide);
    subAmount = clamp01 (p.sub);
}

void Reverb::process (float** channels, int numChannels, int numSamples) {
    updateTargets ();
    const bool useSub = subAmount > 0.f;

    for (int n = 0; n < numSamples; ++n) {
        const float inL = channels[0][n];
        const float inR = numChannels > 1 ? channels[1][n] : inL;

        // smoothed controls
        preDelayCur += kLen * (preDelayTarget - preDelayCur);
        lpACur += kFast * (lpATarget - lpACur);
        hpACur += kFast * (hpATarget - hpACur);
        dryCur += kMix * (dryTarget - dryCur);
        wetCur += kMix * (wetTarget - wetCur);
        powerCur += kMix * (powerTarget - powerCur);

        // input: pre-delay -> DC blocker -> diffusion -> spread into the lines
        float x = preDelay.read (preDelayCur);
        preDelay.write (0.5f * (inL + inR));
        inHpState += inHpA * (x - inHpState);
        x -= inHpState;
        for (int i = 0; i < kNumDiffusers; ++i) x = diffuser[i].process (x);
        x = x * kInvSqrt8;

        // tank: read -> absorb (LP) -> tap outputs -> gain -> Hadamard mix -> write
        float damped[kNumLines], fb[kNumLines];
        float wetL = 0.f, wetR = 0.f;
        for (int i = 0; i < kNumLines; ++i) {
            lenCur[i] += kLen * (lenTarget[i] - lenCur[i]);
            gainCur[i] += kFast * (gainTarget[i] - gainCur[i]);
            const float y = line[i].read (lenCur[i]);
            lpState[i] = flushDenormal (lpState[i] + lpACur * (y - lpState[i]));
            damped[i] = lpState[i];
            fb[i] = damped[i] * gainCur[i];
            wetL = (i & 1) ? wetL - damped[i] : wetL + damped[i];
            wetR = (i & 2) ? wetR - damped[i] : wetR + damped[i];
        }
        hadamard8 (fb);
        for (int i = 0; i < kNumLines; ++i) line[i].write (x + fb[i] * kInvSqrt8);
        wetL *= kOutTrim;
        wetR *= kOutTrim;

        // wet high-pass, two cascaded one-poles per channel (12 dB/oct)
        hpL1 += hpACur * (wetL - hpL1); wetL -= hpL1;
        hpL2 += hpACur * (wetL - hpL2); wetL -= hpL2;
        hpR1 += hpACur * (wetR - hpR1); wetR -= hpR1;
        hpR2 += hpACur * (wetR - hpR2); wetR -= hpR2;

        // mid/side: the sub-harmonic is added to the mid only, width scales the side only
        float mid = 0.5f * (wetL + wetR);
        float side = 0.5f * (wetL - wetR);
        if (useSub) mid += subAmount * sub.process (mid);
        side *= width;

        // power, mix, output (dry path untouched: zero latency)
        const float wet = powerCur * wetCur;
        const float outL = dryCur * inL + wet * (mid + side);
        const float outR = dryCur * inR + wet * (mid - side);
        if (numChannels > 1) { channels[0][n] = outL; channels[1][n] = outR; }
        else channels[0][n] = 0.5f * (outL + outR);
    }
}

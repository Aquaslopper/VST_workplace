#pragma once
#include <vector>

// Stereo feedback-delay-network reverb. Pure C++, no VST3 types.
// setup() allocates everything; process() never allocates, locks, or does file I/O.
class Reverb {
public:
    struct Params {
        float preDelayMs = 0.f;      // 0..500
        float size       = 1.f;      // 0..1   (1 = normal room, 0 = smallest)
        float superSize  = 0.f;      // 0..1   multiplies the room, up to x10
        float decay      = 2.f;      // seconds: tail time at size 1 / superSize 0; stretches with room size
        float wide       = 1.f;      // 0..1.5 stereo width of the wet signal
        float sub        = 0.f;      // 0..1   sub-harmonic (octave below) of the mid only
        float hpHz       = 20.f;     // high-pass on the wet signal
        float lpHz       = 20000.f;  // low-pass (wall absorption) inside the feedback loop
        float mix        = 1.f;      // 0..1   equal-power dry/wet
        bool  power      = true;     // wet on/off
    };

    void setup (double sampleRate);                     // allocates for the given rate
    void reset ();                                      // clears the tail
    void setParams (const Params& p) { params = p; }    // audio thread only
    void process (float** channels, int numChannels, int numSamples);   // in place, 1 or 2 channels
    double tailSeconds () const { return tail; } // current tail estimate for the host

private:
    // Power-of-two delay buffer with fractional (linear-interpolated) reads.
    struct Delay {
        void alloc (int maxDelaySamples);   // rounds the buffer up to a power of two
        void clear ();
        float read (float delaySamples) const;          // y[n] = x[n - delay], delay >= 1
        float readCubic (float delaySamples) const;     // four-point read for the feedback tank, delay >= 4
        void write (float x);
        std::vector<float> buffer;
        int size = 0, mask = 0, writePos = 0;
    };

    // Schroeder allpass: y = -g*x + d[n-D], d[n] = x + g*y. Diffuses the tank input.
    struct Allpass {
        void setup (double seconds, double sampleRate, float gain);
        float process (float x);
        Delay d;
        int delay = 1;
        float g = 0.f;
    };

    // Sub-harmonic synthesizer (octave below): zero-crossing frequency divider driven by the
    // band-limited signal, scaled by an envelope follower, smoothed by a low-pass.
    struct SubHarmonic {
        void setup (double sampleRate);
        void clear ();
        float process (float x);
        float hp = 0.f, lp1 = 0.f, lp2 = 0.f;                 // band-limit states (30 Hz HP, 200 Hz LP x2)
        float env = 0.f, out1 = 0.f, out2 = 0.f;              // envelope follower and output LP states
        float flip = 1.f;
        bool wasPositive = false;
        float aHp = 0.01f, aBand = 0.03f, aAttack = 0.1f, aRelease = 0.01f, aOut = 0.02f;
    };

    void updateTargets ();

    static constexpr int kNumLines = 8;
    static constexpr int kNumDiffusers = 4;

    Params params;
    double sampleRate = 48000.0;
    double tail = 0.0;

    Delay preDelay;
    Allpass diffuser[kNumDiffusers];
    Delay line[kNumLines];
    SubHarmonic sub;

    // smoothed per-line / per-block state
    float lenTarget[kNumLines] {}, lenCur[kNumLines] {};
    float gainTarget[kNumLines] {}, gainCur[kNumLines] {};
    float lpState[kNumLines] {};
    float lpATarget = 1.f, lpACur = 1.f;           // absorption one-pole coefficient
    float hpATarget = 0.f, hpACur = 0.f;           // wet high-pass one-pole coefficient
    float hpL1 = 0.f, hpL2 = 0.f, hpR1 = 0.f, hpR2 = 0.f;
    float inHpA = 0.f, inHpState = 0.f;            // fixed DC blocker in front of the tank
    float preDelayTarget = 1.f, preDelayCur = 1.f;
    float dryTarget = 0.f, wetTarget = 1.f, dryCur = 0.f, wetCur = 1.f;
    float powerTarget = 1.f, powerCur = 1.f;
    float width = 1.f, subAmount = 0.f;
    float kLen = 0.001f, kFast = 0.001f, kMix = 0.001f;   // one-pole smoothing coefficients
};

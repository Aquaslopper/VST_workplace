#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <algorithm>
#include <cmath>
#include <memory>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;

const juce::StringArray kWaveChoices { "Sine", "Tri", "Saw", "Pulse", "Super" };
const juce::StringArray kDistChoices { "Tube", "Tape", "Mech", "Amp", "Fold", "FM", "Bit" };
const juce::StringArray kFilterModeChoices { "LP24", "LP12", "BP12", "HP12" };

inline double polyBlep(double t, double dt) noexcept
{
    if (dt <= 0.0 || dt >= 0.5)
        return 0.0;
    if (t < dt)
    {
        const double x = t / dt;
        return x + x - x * x - 1.0;
    }
    if (t > 1.0 - dt)
    {
        const double x = (t - 1.0) / dt;
        return x * x + x + x + 1.0;
    }
    return 0.0;
}

inline double polyBlamp(double t, double dt) noexcept
{
    if (dt <= 0.0 || dt >= 0.5)
        return 0.0;
    if (t < dt)
    {
        const double u = t / dt - 1.0;
        return -dt * (u * u * u) / 3.0;
    }
    if (t > 1.0 - dt)
    {
        const double u = (t - 1.0) / dt + 1.0;
        return dt * (u * u * u) / 3.0;
    }
    return 0.0;
}

inline double midiNoteToHz(int note, double semisOffset) noexcept
{
    return 440.0 * std::pow(2.0, (static_cast<double>(note) + semisOffset - 69.0) / 12.0);
}
inline double langevin(double x) noexcept
{
    const double ax = std::abs(x);
    if (ax < 1.0e-4)
        return x / 3.0;
    if (ax > 20.0)
        return (x > 0.0 ? 1.0 : -1.0) - (1.0 / x);
    return (1.0 / std::tanh(x)) - (1.0 / x);
}

inline double dLangevin(double x) noexcept
{
    const double ax = std::abs(x);
    if (ax < 1.0e-4)
        return 1.0 / 3.0;
    if (ax > 20.0)
        return 1.0 / (x * x);
    const double s = std::sinh(x);
    return (1.0 / (x * x)) - (1.0 / (s * s));
}


// SuperSaw: center saw + 2 detuned stereo partners (3 saws total)
constexpr std::array<double, 2> kSuperDetune { 0.9890, 1.0110 };
constexpr std::array<double, 2> kSuperPanSign { -1.0, 1.0 };

} // namespace

void PluginProcessor::DistStage::updateConstants(double sampleRate, double dEff) noexcept
{
    // Every exp/tan below depends only on the sample rate (and, for the Tube Miller
    // rolloff, on circuit intensity), so they are computed once per (sr, dEff)
    // change instead of on every process() call. Expressions are copied verbatim
    // from the original inline code, so results stay bit-identical.
    ksr = sampleRate;
    kdEff = dEff;

    cPreR = 1.0 - std::exp(-kTwoPi * std::min(280.0, 0.35 * sampleRate) / sampleRate);
    cSagAtt = 1.0 - std::exp(-1.0 / (0.012 * sampleRate));
    cSagRel = 1.0 - std::exp(-1.0 / (0.090 * sampleRate));
    cDcR = 1.0 - std::exp(-kTwoPi * 9.0 / sampleRate);

    // Tube
    const double stageAv = 20.0 + dEff * 40.0;
    const double cmiller = 1.6e-12 * (1.0 + stageAv);
    const double millerFc = std::min(1.0 / (kTwoPi * 100000.0 * cmiller), 0.45 * sampleRate);
    cTubeMillerC = 1.0 - std::exp(-kTwoPi * millerFc / sampleRate);
    cTubeChg = 1.0 - std::exp(-1.0 / (0.002 * sampleRate));
    cTubeRel = 1.0 - std::exp(-1.0 / (0.025 * sampleRate));
    cTubeC2R = 1.0 - std::exp(-kTwoPi * std::min(190.0, 0.35 * sampleRate) / sampleRate);

    // Tape
    cTapePreC = 1.0 - std::exp(-kTwoPi * std::min(1200.0, 0.42 * sampleRate) / sampleRate);
    cTapeBumpG = std::tan(kPi * std::min(115.0, 0.35 * sampleRate) / sampleRate);

    // Amp
    cAmpHpR = 1.0 - std::exp(-kTwoPi * std::min(150.0, 0.35 * sampleRate) / sampleRate);
    cAmpLowC = 1.0 - std::exp(-kTwoPi * std::min(150.0, 0.35 * sampleRate) / sampleRate);
    cAmpMidC = 1.0 - std::exp(-kTwoPi * std::min(620.0, 0.35 * sampleRate) / sampleRate);
    cAmpTanG = std::tan(kPi * std::min(900.0, 0.40 * sampleRate) / sampleRate);
    cAmpCabC = 1.0 - std::exp(-kTwoPi * std::min(3500.0, 0.42 * sampleRate) / sampleRate);
    cAmpCabMidC = 1.0 - std::exp(-kTwoPi * std::min(1250.0, 0.42 * sampleRate) / sampleRate);
}

double PluginProcessor::DistStage::process(double x, int type, double drive, double sat, double bias, double sampleRate) noexcept
{
    const double d = std::clamp(drive, 0.0, 1.0);
    const double s = std::clamp(sat, 0.0, 1.0);
    const double b = std::clamp(bias, -1.0, 1.0);

    // Effective circuit intensity: Drive is primary, Saturation pushes the circuit deeper.
    // Kept separate from the wet mix so the Sat knob keeps reshaping the tone even when
    // the mix itself is already fully open — neither knob ever degrades into a level control.
    const double dEff = std::clamp(d + 0.5 * s, 0.0, 1.0);

    // Drive = circuit intensity, Saturation = wet amount of the shaped signal.
    // Both at zero = fully clean bypass. While the stage is active the model ALWAYS shapes:
    // neither knob is ever a plain gain stage, and nothing here is allowed to tame the distortion —
    // the only limiter in the plugin is Gain Red at the end of the chain.
    if (d <= 0.0005 && s <= 0.0005)
    {
        prevIn = x;
        jaHPrev = 0.0;
        return x;
    }

    if (ksr != sampleRate || kdEff != dEff)
        updateConstants(sampleRate, dEff);

    // Input coupling capacitor HPF (~280 Hz) + supply sag envelope
    const double preR = cPreR;
    const double preHp = x - preHpX1 + (1.0 - preR) * preHpY1;
    preHpX1 = x;
    preHpY1 = preHp;

    const double sagAtt = cSagAtt;
    const double sagRel = cSagRel;
    const double absX = std::abs(x);
    envSag += ((absX > envSag) ? sagAtt : sagRel) * (absX - envSag);

    double shaped = x;

    switch (type)
    {
        case 0: // Tube: Two-stage Class-A 12AX7 triode with Miller RC + grid conduction bias excursion
        {
            // 12AX7 Miller rolloff: Cgp = 1.6 pF (datasheet), Cm = Cgp*(1+|Av|), fc = 1/(2*pi*Rs*Cm), Rs ~ 100k.
            // Higher drive -> higher stage gain -> larger Miller capacitance -> lower fc.
            lpState += cTubeMillerC * (preHp - lpState);
            const double gridIn1 = lpState;

            // Grid current charges coupling cap negative -> dynamic duty-cycle shift & even harmonics
            const double g1 = 1.2 + dEff * 2.8;
            const double v1Raw = gridIn1 * g1 + b * 0.90 - gridCapBias;
            if (v1Raw > 0.05)
            {
                const double ig = (v1Raw - 0.05) * (0.55 + 0.95 * dEff);
                const double chg = cTubeChg;
                gridCapBias += chg * (ig * 0.65 - gridCapBias);
            }
            else
            {
                const double rel = cTubeRel;
                gridCapBias *= (1.0 - rel);
            }


            const double vg1 = v1Raw - 0.42 * dEff;
            const double s1 = (vg1 >= 0.0)
                ? (vg1 / (1.0 + 0.40 * vg1))
                : (-0.48 * (1.0 - std::exp(std::max(-12.0, vg1 * (1.3 + 0.8 * dEff) / 0.48))));

            // Interstage coupling cap (~190 Hz) into Stage 2 inverting triode
            const double c2R = cTubeC2R;
            const double s1Ac = s1 - c2X1 + (1.0 - c2R) * c2Y1;
            c2X1 = s1;
            c2Y1 = s1Ac;

            const double vg2 = -s1Ac * (1.45 + dEff * 2.4) - 0.25 * dEff + b * 0.35;
            const double s2 = (vg2 >= 0.0)
                ? (vg2 / (1.0 + 0.25 * vg2) + 0.15 * vg2)
                : (-0.65 * (1.0 - std::exp(std::max(-12.0, vg2 * 1.40 / 0.65))) + 0.12 * vg2);

            shaped = -s2 * (2.10 + 0.75 * dEff);
            break;
        }

        case 1: // Tape: Record Pre-Emphasis -> Jiles-Atherton Hysteresis -> Slew Saturation -> Head Bump
        {
            const double preC = cTapePreC;
            lpState += preC * (x - lpState);
            const double xRec = x + (0.45 + 1.25 * dEff) * (x - lpState);

            // Jiles-Atherton magnetic hysteresis (4x RK2 substeps)
            const double hTarget = xRec * (0.95 + dEff * 3.0) + b * 0.75 + 0.18 * dEff;
            const double dHTotal = hTarget - jaHPrev;

            constexpr double a = 0.65;
            constexpr double alpha = 0.10;
            const double c = 0.14 + 0.18 * std::max(0.0, b);
            const double k = 0.55 + 0.65 * std::max(0.0, -b) + 0.45 * dEff;

            constexpr int substeps = 4;
            const double dH = dHTotal / substeps;
            const double delta = (dH >= 0.0) ? 1.0 : -1.0;
            double H = jaHPrev;

            for (int sStep = 0; sStep < substeps; ++sStep)
            {
                auto deriv = [&](double hVal, double mVal) noexcept
                {
                    const double he = hVal + alpha * mVal;
                    const double mAn = langevin(he / a);
                    const double dmAn = dLangevin(he / a) / a;
                    const double diff = mAn - mVal;
                    const double deltaM = ((delta * diff) > 0.0) ? 1.0 : 0.0;
                    const double rawDenom = k * delta - alpha * diff;
                    const double denom = (delta > 0.0) ? std::max(0.05, rawDenom) : std::min(-0.05, rawDenom);
                    const double dMirr = deltaM * (1.0 - c) * diff / denom;
                    const double res = (dMirr + c * dmAn) / (1.0 + c - alpha * dMirr);
                    return std::clamp(res, 0.0, 2.5);
                };

                const double k1 = deriv(H, jaM) * dH;
                const double k2 = deriv(H + 0.5 * dH, std::clamp(jaM + 0.5 * k1, -1.8, 1.8)) * dH;
                H += dH;
                jaM = std::clamp(jaM + k2, -1.8, 1.8);
            }
            jaHPrev = hTarget;

            // Magnetic flux self-erasure / slew saturation (preserves transient punch)
            const double maxSlew = (0.40 - 0.28 * dEff) * (44100.0 / sampleRate);
            slewM += std::clamp(jaM - slewM, -maxSlew, maxSlew);

            // Resonant ~115 Hz head bump + un-limited magnetic oxide harmonic push
            const double g = cTapeBumpG;
            constexpr double kBump = 0.72;
            const double a1 = 1.0 / (1.0 + g * (g + kBump));
            const double a2 = g * a1;
            const double a3 = g * a2;
            const double v3 = slewM - svfIc2;
            const double bumpBp = a1 * svfIc1 + a2 * v3;
            const double bumpLp = svfIc2 + a2 * svfIc1 + a3 * v3;
            svfIc1 = 2.0 * bumpBp - svfIc1;
            svfIc2 = 2.0 * bumpLp - svfIc2;

            const double tapeWarm = 0.75 * std::sin(slewM * (0.9 + 0.55 * dEff)) + 0.45 * slewM + 0.35 * dEff * slewM * slewM;
            // Output makeup keeps tape near unity at small signal (ChowTape-style makeup gain principle).
            shaped = (tapeWarm + (0.30 + 0.35 * dEff) * bumpBp) * (1.4 + 0.6 * dEff);
            break;
        }

        case 2: // Mech: steep coupling droop + pre-gain deadzone gate + edge-struck gear/spring chatter
        {
            const double sloped = 0.25 * x + 0.75 * preHp;
            const double edge = std::min(3.5, std::abs(x - prevIn));

            // Damped physical spring/gear resonator struck by waveform transitions
            const double omega = kTwoPi * std::min(360.0 + dEff * 880.0, 0.35 * sampleRate) / sampleRate;
            springVel += edge * omega * (0.45 + 0.90 * dEff) * (x >= prevIn ? 1.0 : -1.0);
            springVel -= omega * omega * springPos;
            springVel *= std::clamp(1.0 - (45.0 + (1.0 - dEff) * 140.0) / sampleRate, 0.75, 0.9995);
            springPos = std::clamp(springPos + springVel, -3.5, 3.5);

            rattlePhase += (35.0 + dEff * 125.0) / sampleRate;
            if (rattlePhase >= 1.0)
                rattlePhase -= 1.0;
            const double am = 0.65 + 0.35 * std::sin(kTwoPi * rattlePhase);

            const double thresh = 0.10 + dEff * 0.82;
            const double biased = sloped + b * 0.55;
            double dz = 0.0;
            if (biased > thresh)
                dz = biased - thresh;
            else if (biased < -thresh)
                dz = biased + thresh;

            const double gain = 1.0 + dEff * 8.0;
            shaped = (dz * gain * am) + springPos * (0.55 + 0.85 * dEff);
            break;
        }

        case 3: // Amp: Cascaded 12AX7 Triodes + Interstage FMV Tone Stack + 900 Hz Mid-Push + 4x12 Cab
        {
            const double ampHpR = cAmpHpR;
            const double ampIn = x - c2X1 + (1.0 - ampHpR) * c2Y1;
            c2X1 = x;
            c2Y1 = ampIn;

            const double g1 = 1.4 + dEff * 5.5;
            const double v1 = ampIn * g1 + b * 0.70 - envSag * 0.28 * dEff;
            const double s1 = (v1 >= 0.0) ? (v1 / (1.0 + 0.55 * v1) + 0.12 * v1) : (std::tanh(v1 * 1.1) + 0.10 * v1);

            const double lowC = cAmpLowC;
            const double midC = cAmpMidC;
            fmvLow += lowC * (s1 - fmvLow);
            fmvMid += midC * (s1 - fmvMid);
            const double midBand = fmvMid - fmvLow;
            const double highBand = s1 - fmvMid;

            const double g = cAmpTanG;
            constexpr double kMid = 0.85;
            const double a1 = 1.0 / (1.0 + g * (g + kMid));
            const double a2 = g * a1;
            const double a3 = g * a2;
            const double v3 = s1 - svfIc2;
            const double svfBp = a1 * svfIc1 + a2 * v3;
            const double svfLp = svfIc2 + a2 * svfIc1 + a3 * v3;
            svfIc1 = 2.0 * svfBp - svfIc1;
            svfIc2 = 2.0 * svfLp - svfIc2;

            const double toneOut = 0.65 * fmvLow - 0.30 * midBand
                                 + (1.30 + 0.90 * dEff) * highBand
                                 + (0.85 + 1.15 * dEff) * svfBp;

            const double g2 = 1.5 + dEff * 5.0;
            const double v2 = toneOut * g2 - b * 0.35;
            const double s2 = (v2 >= 0.0) ? (std::tanh(v2) + 0.15 * v2) : (v2 / (1.0 - 0.65 * v2));

            const double cabC = cAmpCabC;
            const double cabMidC = cAmpCabMidC;
            cabLp += cabC * (s2 - cabLp);
            cabMid += cabMidC * (cabLp - cabMid);
            shaped = (0.78 * cabLp + (0.50 + 0.50 * dEff) * (cabLp - cabMid)) * (1.35 + 0.40 * dEff);
            break;
        }

        case 4: // Fold: multi-stage West-Coast wavefolder (pre-tilted so Pulse folds across full cycle)
        {
            const double sloped = 0.65 * x + 0.35 * preHp;
            const double foldGain = 1.0 + dEff * 24.0;
            const double v = (sloped * foldGain) + b * 2.2;
            shaped = std::sin(v * 1.55);
            break;
        }

        case 5: // FM: unclamped feedback self-phase modulation growl
        {
            const double gain = 1.0 + dEff * 18.0;
            const double phaseArg = kPi * (x * gain + fmState * (0.55 + dEff * 1.65) + b * 1.2);
            const double mod = std::sin(phaseArg);
            fmState = 0.45 * fmState + 0.55 * mod;
            shaped = mod;
            break;
        }

        case 6: // Bit: aggressive sample-rate decimation + bit steps + rectification
        default:
        {
            const double stepSamples = 1.0 + dEff * dEff * 48.0 * (sampleRate / 44100.0);
            holdCounter += 1.0;
            if (holdCounter >= stepSamples)
            {
                holdCounter -= stepSamples;
                const double levels = 1.5 + (1.0 - dEff) * 22.0;
                const double biased = x + b * 0.65;
                const double rect = biased + std::abs(b) * 0.55 * (std::abs(biased) - biased);
                holdSample = std::round(rect * levels) / levels;
            }
            shaped = holdSample;
            break;
        }
    }

    prevIn = x;

    // Wet mix: Drive opens the mix (as it always did), Saturation adds its own wet amount.
    // No output trim and no clamp on the shaped signal — Gain Red at the end of the chain
    // is the only limiter in the plugin.
    const double blend = std::clamp(d * 3.5 + s * 1.5, 0.0, 1.0);
    const double blended = x + blend * (shaped - x);

    // DC blocker (~9 Hz), ALWAYS active while the stage is, and applied to the FINAL signal:
    // asymmetric triode curves and Pulse waves shift the speaker center otherwise, and the dry
    // part of the mix carries that DC too. This removes 0 Hz only — it never touches the
    // distortion itself (it is a DC blocker, not a limiter).
    const double r = cDcR;
    const double dcOut = blended - dcX1 + (1.0 - r) * dcY1;
    dcX1 = blended;
    dcY1 = dcOut;
    return dcOut;
}

void PluginProcessor::Pressure5Bus::prepare(double sampleRate) noexcept
{
    // Constant factors of the vari-mu stage: computed once per block, not per sample.
    const double overallscale = std::max(0.25, sampleRate / 44100.0);
    cRelease = std::pow(1.28 - 0.50, 5.0) * 32768.0;
    cFastest = std::sqrt(cRelease) / overallscale;
    cRelease /= overallscale;
    cMewiness = std::sin(0.55);
}

void PluginProcessor::Pressure5Bus::process(double& L, double& R, double sampleRate) noexcept
{
    // Airwindows Pressure5 vari-mu compressor (WITHOUT ClipOnly2 safety limiter!)
    // Constant factors come from prepare(); sampleRate is only needed there.
    juce::ignoreUnused(sampleRate);
    constexpr double threshold = 1.0 - (0.65 * 0.95); // 0.3825
    constexpr double muMakeupGain = 1.0 / threshold;  // 2.614 into vari-mu stage
    const double release = cRelease;
    const double fastest = cFastest;

    double inL = L * muMakeupGain;
    double inR = R * muMakeupGain;
    const double inputSense = std::max(std::abs(inL), std::abs(inR));

    double mewiness = cMewiness;
    bool positivemu = true;
    if (mewiness < 0.0)
    {
        positivemu = false;
        mewiness = -mewiness;
    }

    if (flip)
    {
        if (inputSense > threshold)
        {
            const double muVary = threshold / inputSense;
            const double muAttack = std::sqrt(std::abs(muSpeedA));
            muCoeffA = muCoeffA * (muAttack - 1.0) + ((muVary < threshold) ? threshold : muVary);
            muCoeffA /= muAttack;
        }
        else
        {
            muCoeffA = (muCoeffA * ((muSpeedA * muSpeedA) - 1.0) + 1.0) / (muSpeedA * muSpeedA);
        }
        const double muNewSpeed = muSpeedA * (muSpeedA - 1.0) + std::abs(inputSense * release) + fastest;
        muSpeedA = muNewSpeed / muSpeedA;
    }
    else
    {
        if (inputSense > threshold)
        {
            const double muVary = threshold / inputSense;
            const double muAttack = std::sqrt(std::abs(muSpeedB));
            muCoeffB = muCoeffB * (muAttack - 1.0) + ((muVary < threshold) ? threshold : muVary);
            muCoeffB /= muAttack;
        }
        else
        {
            muCoeffB = (muCoeffB * ((muSpeedB * muSpeedB) - 1.0) + 1.0) / (muSpeedB * muSpeedB);
        }
        const double muNewSpeed = muSpeedB * (muSpeedB - 1.0) + std::abs(inputSense * release) + fastest;
        muSpeedB = muNewSpeed / muSpeedB;
    }

    const double baseCoeff = flip ? muCoeffA : muCoeffB;
    const double shapedCoeff = positivemu ? (baseCoeff * baseCoeff) : std::sqrt(baseCoeff);
    const double coeff = (shapedCoeff * mewiness) + (baseCoeff * (1.0 - mewiness));
    inL *= coeff;
    inR *= coeff;
    flip = !flip;

    slewMax = std::max(std::abs(inL - lastL), std::abs(inR - lastR));
    lastL = inL;
    lastR = inR;
    L = inL;
    R = inR;
}

void PluginProcessor::TptSvf::process(double v0, double g, double resNorm, double drive, double clipDrive,
                                      double& lpOut, double& bpOut, double& hpOut) noexcept
{
    const double k = std::max(0.03, 2.0 - 2.02 * std::clamp(resNorm, 0.0, 0.96));

    // Flt Drive: gain into the filter. Clp Drive blends in soft clipping (0% = pure gain, 100% = clipped).
    const double gain = 1.0 + drive * 3.5;
    const double gained = v0 * gain;
    const double clipped = (drive > 0.001)
        ? (gained / (1.0 + 0.22 * drive * std::abs(gained)))
        : gained;
    const double drivenIn = gained + std::clamp(clipDrive, 0.0, 1.0) * (clipped - gained);

    const double a1 = 1.0 / (1.0 + g * (g + k));
    const double a2 = g * a1;
    const double a3 = g * a2;

    const double v3 = drivenIn - ic2eq;
    const double v1 = a1 * ic1eq + a2 * v3;
    const double v2 = ic2eq + a2 * ic1eq + a3 * v3;

    // Standard TPT SVF state update (Cytomic/Simper linear trapezoidal SVF).
    ic1eq = 2.0 * v1 - ic1eq;
    ic2eq = 2.0 * v2 - ic2eq;

    lpOut = v2;
    bpOut = v1;
    hpOut = drivenIn - k * v1 - v2;
}

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    const auto pctAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(juce::roundToInt(v * 100.0f)) + "%";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            if (trimmed.endsWithChar('%'))
                return trimmed.dropLastCharacters(1).trim().getFloatValue() / 100.0f;
            return trimmed.getFloatValue();
        });

    const auto signedPctAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            const int pct = juce::roundToInt(v * 100.0f);
            return (pct > 0 ? "+" : "") + juce::String(pct) + "%";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            if (trimmed.endsWithChar('%'))
                return trimmed.dropLastCharacters(1).trim().getFloatValue() / 100.0f;
            return trimmed.getFloatValue();
        });

    const auto semiAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            const int st = juce::roundToInt(v);
            return (st > 0 ? "+" : "") + juce::String(st) + " st";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });

    const auto centsAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            const int ct = juce::roundToInt(v);
            return (ct > 0 ? "+" : "") + juce::String(ct) + " ct";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });

    const auto freqAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            if (v >= 1000.0f)
                return juce::String(v / 1000.0f, 1) + " kHz";
            return juce::String(juce::roundToInt(v)) + " Hz";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            if (trimmed.endsWithIgnoreCase("kHz"))
                return trimmed.dropLastCharacters(3).trim().getFloatValue() * 1000.0f;
            return trimmed.getFloatValue();
        });

    const auto lfoFreqAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(v, 2) + " Hz";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });

    const auto msAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            if (v >= 1000.0f)
                return juce::String(v / 1000.0f, 2) + " s";
            return juce::String(juce::roundToInt(v)) + " ms";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto trimmed = text.trim();
            if (trimmed.endsWithIgnoreCase("ms"))
                return trimmed.dropLastCharacters(2).trim().getFloatValue();
            if (trimmed.endsWithIgnoreCase("s"))
                return trimmed.dropLastCharacters(1).trim().getFloatValue() * 1000.0f;
            return trimmed.getFloatValue();
        });

    const auto dbAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            return (v > 0.05f ? "+" : "") + juce::String(v, 1) + " dB";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });

    // Columns 1-3: OSC 1, OSC 2, OSC 3
    const std::array<int, numOscs> defaultWaves { 2, 4, 2 }; // Saw, Super, Saw
    const std::array<float, numOscs> defaultPitch { 0.0f, 0.0f, -12.0f };
    const std::array<float, numOscs> defaultFine  { 0.0f, 9.0f, -6.0f };
    const std::array<float, numOscs> defaultLevel { 0.85f, 0.60f, 0.55f };
    const std::array<int, numOscs> defaultDist    { 0, 1, 3 }; // Tube, Tape, Amp
    const std::array<float, numOscs> defaultDrive { 0.25f, 0.30f, 0.20f }; // audible distortion out of the box

    for (int o = 0; o < numOscs; ++o)
    {
        const size_t idx = static_cast<size_t>(o);
        const auto num = juce::String(o + 1);
        const auto groupName = "Osc " + num;
        auto oscGroup = std::make_unique<juce::AudioProcessorParameterGroup>("osc" + num, groupName, "|");

        auto wave = std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("osc" + num + "_wave", 1), groupName + " Wave", kWaveChoices, defaultWaves[idx]);
        auto pitch = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("osc" + num + "_pitch", 1), groupName + " Pitch",
            juce::NormalisableRange<float>(-24.0f, 24.0f, 1.0f), defaultPitch[idx], semiAttrs);

        auto tuneRow = std::make_unique<juce::AudioProcessorParameterGroup>("osc" + num + "_tunerow", groupName + " Tune", "|");
        auto fine = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("osc" + num + "_fine", 1), groupName + " Fine",
            juce::NormalisableRange<float>(-100.0f, 100.0f, 1.0f), defaultFine[idx], centsAttrs);
        auto level = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("osc" + num + "_level", 1), groupName + " Level",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), defaultLevel[idx], pctAttrs);

        auto distType = std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("osc" + num + "_type", 1), groupName + " Type", kDistChoices, defaultDist[idx]);
        auto drive = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("osc" + num + "_drive", 1), groupName + " Drive",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), defaultDrive[idx], pctAttrs);

        auto distRow = std::make_unique<juce::AudioProcessorParameterGroup>("osc" + num + "_distrow", groupName + " Dist", "|");
        auto sat = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("osc" + num + "_sat", 1), groupName + " Saturation",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.0f, pctAttrs);
        auto bias = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("osc" + num + "_bias", 1), groupName + " Bias",
            juce::NormalisableRange<float>(-1.0f, 1.0f, 0.0f), 0.0f, signedPctAttrs);

        oscParams[idx].wave = wave.get();
        oscParams[idx].pitch = pitch.get();
        oscParams[idx].fine = fine.get();
        oscParams[idx].level = level.get();
        oscParams[idx].distType = distType.get();
        oscParams[idx].drive = drive.get();
        oscParams[idx].sat = sat.get();
        oscParams[idx].bias = bias.get();

        tuneRow->addChild(std::move(fine));
        tuneRow->addChild(std::move(level));
        distRow->addChild(std::move(sat));
        distRow->addChild(std::move(bias));

        oscGroup->addChild(std::move(wave));
        oscGroup->addChild(std::move(pitch));
        oscGroup->addChild(std::move(tuneRow));
        oscGroup->addChild(std::move(distType));
        oscGroup->addChild(std::move(drive));
        oscGroup->addChild(std::move(distRow));
        addParameterGroup(std::move(oscGroup));
    }

    // Column 4: Filter
    auto fltGroup = std::make_unique<juce::AudioProcessorParameterGroup>("filter", "Filter", "|");
    {
        auto cutoff = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("flt_cutoff", 1), "Cutoff",
            juce::NormalisableRange<float>(20.0f, 20000.0f, 0.0f, 0.28f), 1800.0f, freqAttrs);
        auto reso = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("flt_reso", 1), "Reso",
            juce::NormalisableRange<float>(0.0f, 0.95f, 0.0f), 0.35f, pctAttrs);
        auto envAmt = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("flt_env", 1), "Env Amt",
            juce::NormalisableRange<float>(-1.0f, 1.0f, 0.0f), 0.35f, signedPctAttrs);
        auto fltDrive = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("flt_drive", 1), "Flt Drive",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.0f, pctAttrs);
        auto fltClip = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("flt_clip", 1), "Clp Drive",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.0f, pctAttrs);

        auto fltSub = std::make_unique<juce::AudioProcessorParameterGroup>("flt_sub", "Filter Mode", "|");
        auto mode = std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("flt_mode", 1), "Mode", kFilterModeChoices, 0);
        auto keyTrk = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("flt_keytrk", 1), "KeyTrk",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.35f, pctAttrs);

        cutoffParam = cutoff.get();
        resoParam = reso.get();
        envAmtParam = envAmt.get();
        fltDriveParam = fltDrive.get();
        fltClipParam = fltClip.get();
        fltModeParam = mode.get();
        keyTrkParam = keyTrk.get();

        fltSub->addChild(std::move(mode));
        fltSub->addChild(std::move(keyTrk));

        fltGroup->addChild(std::move(cutoff));
        fltGroup->addChild(std::move(reso));
        fltGroup->addChild(std::move(envAmt));
        fltGroup->addChild(std::move(fltDrive));
        fltGroup->addChild(std::move(fltClip));
        fltGroup->addChild(std::move(fltSub));
        addParameterGroup(std::move(fltGroup));
    }

    // Column 5: Env & LFO (with LFO Warp distortion)
    auto modGroup = std::make_unique<juce::AudioProcessorParameterGroup>("envlfo", "Env & LFO", "|");
    {
        auto envRow1 = std::make_unique<juce::AudioProcessorParameterGroup>("env_row1", "AD", "|");
        auto att = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("env_att", 1), "Attack",
            juce::NormalisableRange<float>(1.0f, 4000.0f, 0.0f, 0.35f), 8.0f, msAttrs);
        auto dec = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("env_dec", 1), "Decay",
            juce::NormalisableRange<float>(5.0f, 5000.0f, 0.0f, 0.35f), 320.0f, msAttrs);

        auto envRow2 = std::make_unique<juce::AudioProcessorParameterGroup>("env_row2", "SR", "|");
        auto sus = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("env_sus", 1), "Sustain",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.72f, pctAttrs);
        auto rel = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("env_rel", 1), "Release",
            juce::NormalisableRange<float>(5.0f, 6000.0f, 0.0f, 0.35f), 260.0f, msAttrs);

        auto lfoRate = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("lfo_rate", 1), "LFO Rate",
            juce::NormalisableRange<float>(0.0f, 25.0f, 0.0f, 0.35f), 2.4f, lfoFreqAttrs);
        auto lfoWarp = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("lfo_warp", 1), "LFO Warp",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.15f, pctAttrs);

        auto lfoDest = std::make_unique<juce::AudioProcessorParameterGroup>("lfo_dest", "LFO Dest", "|");
        auto toPitch = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("lfo_pitch", 1), "To Pitch",
            juce::NormalisableRange<float>(-1.0f, 1.0f, 0.0f), 0.0f, signedPctAttrs);
        auto toCut = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("lfo_cut", 1), "To Cut",
            juce::NormalisableRange<float>(-1.0f, 1.0f, 0.0f), 0.0f, signedPctAttrs);

        // Depth knobs under To Pitch / To Cut: full real range of what they modulate
        // (pitch = +/-2 octaves like the osc pitch knobs, cut = the whole 20 Hz..20 kHz
        // filter span in octaves). Defaults keep the old hardcoded 6.0 st / 3.5 oct.
        const auto depthStAttrs = juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float v, int)
            {
                return (v > 0.0f ? "+" : "") + juce::String(v, 1) + " st";
            })
            .withValueFromStringFunction([](const juce::String& text)
            {
                return text.trim().getFloatValue();
            });
        const auto depthOctAttrs = juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float v, int)
            {
                return (v > 0.0f ? "+" : "") + juce::String(v, 1) + " oct";
            })
            .withValueFromStringFunction([](const juce::String& text)
            {
                return text.trim().getFloatValue();
            });

        auto lfoDepth = std::make_unique<juce::AudioProcessorParameterGroup>("lfo_depth", "LFO Depth", "|");
        auto pitchDepth = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("lfo_pitchdepth", 1), "Pitch Depth",
            juce::NormalisableRange<float>(-24.0f, 24.0f, 0.1f), 6.0f, depthStAttrs);
        auto cutDepth = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("lfo_cutdepth", 1), "Cut Depth",
            juce::NormalisableRange<float>(-10.0f, 10.0f, 0.1f), 3.5f, depthOctAttrs);

        attackParam = att.get();
        decayParam = dec.get();
        sustainParam = sus.get();
        releaseParam = rel.get();
        lfoRateParam = lfoRate.get();
        lfoWarpParam = lfoWarp.get();
        lfoToPitchParam = toPitch.get();
        lfoToCutoffParam = toCut.get();
        lfoPitchDepthParam = pitchDepth.get();
        lfoCutDepthParam = cutDepth.get();

        envRow1->addChild(std::move(att));
        envRow1->addChild(std::move(dec));
        envRow2->addChild(std::move(sus));
        envRow2->addChild(std::move(rel));
        lfoDest->addChild(std::move(toPitch));
        lfoDest->addChild(std::move(toCut));
        lfoDepth->addChild(std::move(pitchDepth));
        lfoDepth->addChild(std::move(cutDepth));

        modGroup->addChild(std::move(envRow1));
        modGroup->addChild(std::move(envRow2));
        modGroup->addChild(std::move(lfoRate));
        modGroup->addChild(std::move(lfoWarp));
        modGroup->addChild(std::move(lfoDest));
        modGroup->addChild(std::move(lfoDepth));
        addParameterGroup(std::move(modGroup));
    }

    // Column 6: NY Parallel & Output
    const auto gainRedAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int)
        {
            if (v < 0.05f)
                return juce::String("0.0 dB");
            return "-" + juce::String(v, 1) + " dB";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return std::abs(text.trim().getFloatValue());
        });

    auto nyGroup = std::make_unique<juce::AudioProcessorParameterGroup>("nyparallel", "NY Parallel", "|");
    {
        auto flavor = std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("bus_flavor", 1), "Flavor", kDistChoices, 0);
        auto busDrive = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("bus_drive", 1), "Bus Drive",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.45f, pctAttrs);
        auto nyParallel = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("ny_parallel", 1), "NY Parallel",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.35f, pctAttrs);
        auto gainRed = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("gain_red", 1), "Gain Red",
            juce::NormalisableRange<float>(0.0f, 24.0f, 0.1f), 1.0f, gainRedAttrs);
        auto vol = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("out_vol", 1), "Vol",
            juce::NormalisableRange<float>(-24.0f, 12.0f, 0.1f), 0.0f, dbAttrs);

        auto nySub = std::make_unique<juce::AudioProcessorParameterGroup>("ny_sub", "Output Detail", "|");
        auto spread = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("out_spread", 1), "Spread",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.40f, pctAttrs);
        auto glide = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("out_glide", 1), "Glide",
            juce::NormalisableRange<float>(0.0f, 500.0f, 0.0f, 0.45f), 0.0f, msAttrs);

        busFlavorParam = flavor.get();
        busDriveParam = busDrive.get();
        nyParallelParam = nyParallel.get();
        gainRedParam = gainRed.get();
        volParam = vol.get();
        spreadParam = spread.get();
        glideParam = glide.get();

        nySub->addChild(std::move(spread));
        nySub->addChild(std::move(glide));

        nyGroup->addChild(std::move(flavor));
        nyGroup->addChild(std::move(busDrive));
        nyGroup->addChild(std::move(nyParallel));
        nyGroup->addChild(std::move(gainRed));
        nyGroup->addChild(std::move(vol));
        nyGroup->addChild(std::move(nySub));
        addParameterGroup(std::move(nyGroup));
    }

    resetSynthState();
}

PluginProcessor::~PluginProcessor() = default;

const juce::String PluginProcessor::getName() const
{
    return JucePlugin_Name;
}

bool PluginProcessor::acceptsMidi() const
{
#if JucePlugin_WantsMidiInput
    return true;
#else
    return false;
#endif
}

bool PluginProcessor::producesMidi() const
{
#if JucePlugin_ProducesMidiOutput
    return true;
#else
    return false;
#endif
}

bool PluginProcessor::isMidiEffect() const
{
#if JucePlugin_IsMidiEffect
    return true;
#else
    return false;
#endif
}

double PluginProcessor::getTailLengthSeconds() const
{
    return 2.0;
}

int PluginProcessor::getNumPrograms()
{
    return 1;
}

int PluginProcessor::getCurrentProgram()
{
    return 0;
}

void PluginProcessor::setCurrentProgram(int index)
{
    juce::ignoreUnused(index);
}

const juce::String PluginProcessor::getProgramName(int index)
{
    juce::ignoreUnused(index);
    // Steinberg's VST3 validator fails plugins whose single default program has no name
    return "Default";
}

void PluginProcessor::changeProgramName(int index, const juce::String& newName)
{
    juce::ignoreUnused(index, newName);
}

void PluginProcessor::resetSynthState()
{
    for (auto& v : voices)
        v.reset();

    for (auto& d : busDist)
        d.reset();

    voiceCounter = 0;
    sustainPedal = false;
    pitchBendSemis = 0.0;
    modWheel = 0.0;
    lastPlayedHz = 0.0;
    lfoPhase = 0.0;
    lfoSmooth = 0.0;
    nyPressure.reset();
    nyHpX1.fill(0.0);
    nyHpY1.fill(0.0);
    nyLowState.fill(0.0);
    nyMidState.fill(0.0);
    nyHighState.fill(0.0);
    limiterGrDb = 0.0;
    // Size the Haas delay line to the actual sample rate (power of two, just big
    // enough for the 40 ms maximum): 64 KB fixed array -> 16 KB at 44.1/48 kHz.
    size_t spreadLen = 64;
    while (spreadLen < static_cast<size_t>(0.040 * currentSampleRate) + 4)
        spreadLen <<= 1;
    spreadBufM.assign(spreadLen, 0.0);
    spreadMask = spreadLen - 1;
    spreadWriteIdx = 0;
    superCachedSpread = -1.0;

    for (int o = 0; o < numOscs; ++o)
    {
        const size_t idx = static_cast<size_t>(o);
        oscLevelA[idx] = static_cast<double>(oscParams[idx].level->get());
        oscDriveA[idx] = static_cast<double>(oscParams[idx].drive->get());
        oscSatA[idx] = static_cast<double>(oscParams[idx].sat->get());
        oscBiasA[idx] = static_cast<double>(oscParams[idx].bias->get());
    }

    cutoffA = static_cast<double>(cutoffParam->get());
    resoA = static_cast<double>(resoParam->get());
    envAmtA = static_cast<double>(envAmtParam->get());
    fltDriveA = static_cast<double>(fltDriveParam->get());
    fltClipA = static_cast<double>(fltClipParam->get());
    keyTrkA = static_cast<double>(keyTrkParam->get());
    sustainA = static_cast<double>(sustainParam->get());
    lfoRateA = static_cast<double>(lfoRateParam->get());
    lfoWarpA = static_cast<double>(lfoWarpParam->get());
    lfoToPitchA = static_cast<double>(lfoToPitchParam->get());
    lfoToCutoffA = static_cast<double>(lfoToCutoffParam->get());
    lfoPitchDepthA = static_cast<double>(lfoPitchDepthParam->get());
    lfoCutDepthA = static_cast<double>(lfoCutDepthParam->get());
    nyParallelA = static_cast<double>(nyParallelParam->get());
    busDriveA = static_cast<double>(busDriveParam->get());
    gainRedA = static_cast<double>(gainRedParam->get());
    spreadA = static_cast<double>(spreadParam->get());
    volGainA = std::pow(10.0, static_cast<double>(volParam->get()) / 20.0);
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    resetSynthState();
}

void PluginProcessor::releaseResources()
{
    resetSynthState();
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    if (!layouts.getMainInputChannelSet().isDisabled())
        return false;

    const auto& outSet = layouts.getMainOutputChannelSet();
    return outSet == juce::AudioChannelSet::mono() || outSet == juce::AudioChannelSet::stereo();
}

bool PluginProcessor::supportsDoublePrecisionProcessing() const
{
    return true;
}

void PluginProcessor::startVoice(int noteNumber, float velocity)
{
    int chosenIdx = -1;
    // Reuse same note if already sounding
    for (int i = 0; i < maxVoices; ++i)
    {
        if (voices[static_cast<size_t>(i)].active && voices[static_cast<size_t>(i)].noteNumber == noteNumber)
        {
            chosenIdx = i;
            break;
        }
    }

    // Otherwise pick an idle voice
    if (chosenIdx < 0)
    {
        for (int i = 0; i < maxVoices; ++i)
        {
            if (!voices[static_cast<size_t>(i)].active)
            {
                chosenIdx = i;
                break;
            }
        }
    }

    // Otherwise steal quietest/oldest releasing voice, or oldest active voice
    if (chosenIdx < 0)
    {
        double lowestScore = 1e9;
        for (int i = 0; i < maxVoices; ++i)
        {
            const auto& v = voices[static_cast<size_t>(i)];
            const double releaseBias = (v.envStage == Voice::EnvStage::release) ? 0.0 : 10.0;
            const double score = releaseBias + v.envLevel + static_cast<double>(v.noteAge) * 1e-9;
            if (score < lowestScore)
            {
                lowestScore = score;
                chosenIdx = i;
            }
        }
    }

    auto& voice = voices[static_cast<size_t>(std::max(0, chosenIdx))];
    const double glideMs = static_cast<double>(glideParam->get());
    const double newHz = midiNoteToHz(noteNumber, 0.0);

    // Find most recent pitch (active or last played) if glide is enabled, plus active count for Diverge stereo pan
    double prevFreq = newHz;
    int activeOthers = 0;
    uint64_t newestAge = 0;
    for (int i = 0; i < maxVoices; ++i)
    {
        const auto& other = voices[static_cast<size_t>(i)];
        if (i != chosenIdx && other.active)
        {
            ++activeOthers;
            if (other.noteAge > newestAge)
            {
                newestAge = other.noteAge;
                prevFreq = other.currentFreqHz;
            }
        }
    }
    if (glideMs > 1.0 && newestAge == 0 && lastPlayedHz > 0.0)
        prevFreq = lastPlayedHz;

    const bool retrigger = !voice.active;
    if (retrigger)
    {
        voice.reset();
        voice.currentFreqHz = prevFreq;
    }

    // Novation Summit-style Diverge voice pan: 1st held note centered, polyphonic notes fan symmetrically L/R
    static constexpr std::array<double, maxVoices> kDivergePan { 0.0, -0.55, 0.55, -0.85, 0.85, -0.30 };
    voice.panPos = kDivergePan[static_cast<size_t>(std::min(activeOthers, maxVoices - 1))];

    voice.active = true;
    voice.sustained = false;
    voice.noteNumber = noteNumber;
    voice.noteAge = ++voiceCounter;
    voice.velocity = std::clamp(static_cast<double>(velocity), 0.05, 1.0);
    voice.targetFreqHz = newHz;
    lastPlayedHz = newHz;
    if (glideMs <= 1.0)
        voice.currentFreqHz = newHz;

    voice.envStage = Voice::EnvStage::attack;
}

void PluginProcessor::releaseVoice(int noteNumber)
{
    for (auto& voice : voices)
    {
        if (voice.active && voice.noteNumber == noteNumber && voice.envStage != Voice::EnvStage::release)
        {
            if (sustainPedal)
            {
                voice.sustained = true;
            }
            else
            {
                voice.envStage = Voice::EnvStage::release;
                voice.envReleaseStart = voice.envLevel;
                voice.envReleasePos = 0.0;
            }
        }
    }
}

void PluginProcessor::handleMidiMessage(const juce::MidiMessage& msg)
{
    if (msg.isNoteOn())
    {
        if (msg.getFloatVelocity() <= 0.0f)
            releaseVoice(msg.getNoteNumber());
        else
            startVoice(msg.getNoteNumber(), msg.getFloatVelocity());
    }
    else if (msg.isNoteOff())
    {
        releaseVoice(msg.getNoteNumber());
    }
    else if (msg.isPitchWheel())
    {
        const double norm = (static_cast<double>(msg.getPitchWheelValue()) - 8192.0) / 8192.0;
        pitchBendSemis = std::clamp(norm, -1.0, 1.0) * 2.0;
    }
    else if (msg.isController())
    {
        if (msg.getControllerNumber() == 1)
        {
            modWheel = static_cast<double>(msg.getControllerValue()) / 127.0;
        }
        else if (msg.getControllerNumber() == 64)
        {
            const bool down = msg.getControllerValue() >= 64;
            if (!down && sustainPedal)
            {
                for (auto& v : voices)
                {
                    if (v.active && v.sustained)
                    {
                        v.sustained = false;
                        v.envStage = Voice::EnvStage::release;
                        v.envReleaseStart = v.envLevel;
                        v.envReleasePos = 0.0;
                    }
                }
            }
            sustainPedal = down;
        }
        else if (msg.getControllerNumber() == 120 || msg.getControllerNumber() == 123)
        {
            for (auto& v : voices)
                v.reset();
            sustainPedal = false;
        }
    }
    else if (msg.isAllNotesOff() || msg.isAllSoundOff())
    {
        for (auto& v : voices)
            v.reset();
        sustainPedal = false;
    }
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    processAudio(buffer, midiMessages);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    processAudio(buffer, midiMessages);
}

template <typename SampleType>
void PluginProcessor::processAudio(juce::AudioBuffer<SampleType>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = buffer.getNumSamples();
    buffer.clear();

    if (numSamples <= 0)
        return;

    auto* outBus = getBus(false, 0);
    if (outBus == nullptr || !outBus->isEnabled())
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    const int numOutChannels = mainOutput.getNumChannels();
    if (numOutChannels <= 0)
        return;

    SampleType* outL = mainOutput.getWritePointer(0);
    SampleType* outR = (numOutChannels > 1) ? mainOutput.getWritePointer(1) : nullptr;

    // Cache block parameters
    std::array<int, numOscs> oscWave {};
    std::array<double, numOscs> oscPitchSemi {};
    std::array<double, numOscs> oscLevelB {};
    std::array<int, numOscs> oscDistType {};
    std::array<double, numOscs> oscDriveB {};
    std::array<double, numOscs> oscSatB {};
    std::array<double, numOscs> oscBiasB {};

    for (int o = 0; o < numOscs; ++o)
    {
        const size_t idx = static_cast<size_t>(o);
        oscWave[idx] = oscParams[idx].wave->getIndex();
        oscPitchSemi[idx] = static_cast<double>(oscParams[idx].pitch->get())
                          + static_cast<double>(oscParams[idx].fine->get()) * 0.01;
        oscLevelB[idx] = static_cast<double>(oscParams[idx].level->get());
        oscDistType[idx] = oscParams[idx].distType->getIndex();
        oscDriveB[idx] = static_cast<double>(oscParams[idx].drive->get());
        oscSatB[idx] = static_cast<double>(oscParams[idx].sat->get());
        oscBiasB[idx] = static_cast<double>(oscParams[idx].bias->get());
    }

    // Oscillator pitch ratios are block-constant: one pow per block, not per voice
    std::array<double, numOscs> oscPitchRatio {};
    for (int o = 0; o < numOscs; ++o)
        oscPitchRatio[static_cast<size_t>(o)] = std::pow(2.0, oscPitchSemi[static_cast<size_t>(o)] / 12.0);

    const double cutoffB = static_cast<double>(cutoffParam->get());
    const double resoB = static_cast<double>(resoParam->get());
    const double envAmtB = static_cast<double>(envAmtParam->get());
    const double fltDriveB = static_cast<double>(fltDriveParam->get());
    const double fltClipB = static_cast<double>(fltClipParam->get());
    const int fltMode = fltModeParam->getIndex();
    const double keyTrkB = static_cast<double>(keyTrkParam->get());

    const double attackSec = std::max(0.001, static_cast<double>(attackParam->get()) * 0.001);
    const double decaySec = std::max(0.005, static_cast<double>(decayParam->get()) * 0.001);
    const double sustainB = static_cast<double>(sustainParam->get());
    const double releaseSec = std::max(0.005, static_cast<double>(releaseParam->get()) * 0.001);

    const double attackInc = 1.0 / (attackSec * currentSampleRate);
    const double decayCoef = 1.0 - std::exp(-4.5 / (decaySec * currentSampleRate));
    const double releaseInc = 1.0 / (releaseSec * currentSampleRate);

    const double lfoRateB = static_cast<double>(lfoRateParam->get());
    const double lfoWarpB = static_cast<double>(lfoWarpParam->get());
    const double lfoToPitchB = static_cast<double>(lfoToPitchParam->get());
    const double lfoToCutoffB = static_cast<double>(lfoToCutoffParam->get());
    const double lfoPitchDepthB = static_cast<double>(lfoPitchDepthParam->get());
    const double lfoCutDepthB = static_cast<double>(lfoCutDepthParam->get());

    const int busFlavor = busFlavorParam->getIndex();
    const double busDriveB = static_cast<double>(busDriveParam->get());
    const double nyParallelB = static_cast<double>(nyParallelParam->get());
    const double gainRedB = static_cast<double>(gainRedParam->get());
    const double spreadB = static_cast<double>(spreadParam->get());
    const double volGainB = std::pow(10.0, static_cast<double>(volParam->get()) / 20.0);
    const double glideMs = static_cast<double>(glideParam->get());
    const double glideCoef = (glideMs > 1.0)
        ? (1.0 - std::exp(-4.6 / (glideMs * 0.001 * currentSampleRate)))
        : 1.0;

    // Output Peak Limiter release (80 ms exponential recovery in dB domain)
    const double limRelCoef = std::exp(-1.0 / (0.080 * currentSampleRate));
    // LFO stop: glide-to-zero time constant (100 ms) once Rate is turned off
    const double lfoStopCoef = 1.0 - std::exp(-1.0 / (0.10 * currentSampleRate));
    // Pressure5 vari-mu constant factors (once per block, not per sample)
    nyPressure.prepare(currentSampleRate);
    // Limiter ceiling: hoisted while Gain Red isn't moving between blocks
    const bool gainRedStatic = (gainRedA == gainRedB);
    const double gainRedCeiling = gainRedStatic ? std::pow(10.0, -gainRedA / 20.0) : 0.0;
    // Classic NY Smile EQ crossovers (55 Hz HPF, 140 Hz low-shelf, 750 Hz mid-scoop, 6.5 kHz air-shelf)
    const double nyHpR = 1.0 - std::exp(-kTwoPi * std::min(55.0, 0.35 * currentSampleRate) / currentSampleRate);
    const double nyLowC = 1.0 - std::exp(-kTwoPi * std::min(140.0, 0.35 * currentSampleRate) / currentSampleRate);
    const double nyMidC = 1.0 - std::exp(-kTwoPi * std::min(750.0, 0.35 * currentSampleRate) / currentSampleRate);
    const double nyHighC = 1.0 - std::exp(-kTwoPi * std::min(6500.0, 0.42 * currentSampleRate) / currentSampleRate);

    auto midiIt = midiMessages.cbegin();
    const auto midiEnd = midiMessages.cend();
    const double invNumSamples = 1.0 / static_cast<double>(numSamples);

    for (int i = 0; i < numSamples; ++i)
    {
        while (midiIt != midiEnd && (*midiIt).samplePosition <= i)
        {
            handleMidiMessage((*midiIt).getMessage());
            ++midiIt;
        }

        const double ramp = static_cast<double>(i + 1) * invNumSamples;
        const double cutoffBase = cutoffA + (cutoffB - cutoffA) * ramp;
        const double reso = resoA + (resoB - resoA) * ramp;
        const double envAmt = envAmtA + (envAmtB - envAmtA) * ramp;
        const double fltDrive = fltDriveA + (fltDriveB - fltDriveA) * ramp;
        const double fltClip = fltClipA + (fltClipB - fltClipA) * ramp;
        const double keyTrk = keyTrkA + (keyTrkB - keyTrkA) * ramp;
        const double sustainLvl = sustainA + (sustainB - sustainA) * ramp;
        const double lfoRate = lfoRateA + (lfoRateB - lfoRateA) * ramp;
        const double lfoInc = lfoRate / currentSampleRate;
        const double lfoWarp = lfoWarpA + (lfoWarpB - lfoWarpA) * ramp;
        const double lfoToPitch = lfoToPitchA + (lfoToPitchB - lfoToPitchA) * ramp;
        const double lfoToCutoff = lfoToCutoffA + (lfoToCutoffB - lfoToCutoffA) * ramp;
        const double lfoPitchDepth = lfoPitchDepthA + (lfoPitchDepthB - lfoPitchDepthA) * ramp;
        const double lfoCutDepth = lfoCutDepthA + (lfoCutDepthB - lfoCutDepthA) * ramp;
        const double nyParallel = nyParallelA + (nyParallelB - nyParallelA) * ramp;
        const double busDrive = busDriveA + (busDriveB - busDriveA) * ramp;
        const double gainRed = gainRedA + (gainRedB - gainRedA) * ramp;
        const double spread = spreadA + (spreadB - spreadA) * ramp;
        const double masterVol = volGainA + (volGainB - volGainA) * ramp;

        // Global LFO with zero-DC symmetric FM/harmonic Warp (never pulls pitch/cutoff negative)
        double lfoTarget = 0.0;

        if (lfoRate > 0.001) // LFO is running
        {
            lfoPhase += lfoInc;
            if (lfoPhase >= 1.0)
                lfoPhase -= 1.0;
            const double lfoTheta = kTwoPi * lfoPhase;
            lfoTarget = std::sin(lfoTheta);
            if (lfoWarp > 0.001)
            {
                const double warped = std::sin(lfoTheta + lfoWarp * 1.2 * std::sin(lfoTheta))
                                    + lfoWarp * 0.35 * std::sin(3.0 * lfoTheta + lfoWarp * 1.5 * std::sin(lfoTheta));
                lfoTarget = warped / (1.0 + lfoWarp * 0.28);
            }
            lfoSmooth = lfoTarget; // track exactly while running
        }
        else
        {
            // LFO stopped: glide the frozen value back to 0 (no click, no stuck offset)
            lfoSmooth += (0.0 - lfoSmooth) * lfoStopCoef;
            lfoTarget = lfoSmooth;
            if (std::abs(lfoSmooth) < 0.0001)
            {
                lfoSmooth = 0.0;
                lfoPhase = 0.0; // clean start for the next time you turn it up
            }
        }

        const double lfoVal = lfoTarget;

        const double lfoModDepth = 1.0 + modWheel * 1.5;
        const double lfoPitchSemis = lfoVal * lfoToPitch * lfoPitchDepth * lfoModDepth;
        const double lfoCutOctaves = lfoVal * lfoToCutoff * lfoCutDepth * lfoModDepth;

        // Per-sample values shared by every voice (hoisted out of the voice loop)
        std::array<double, numOscs> curOscLevel {};
        std::array<double, numOscs> curOscDrive {};
        std::array<double, numOscs> curOscSat {};
        std::array<double, numOscs> curOscBias {};
        for (int o = 0; o < numOscs; ++o)
        {
            const size_t idx = static_cast<size_t>(o);
            curOscLevel[idx] = oscLevelA[idx] + (oscLevelB[idx] - oscLevelA[idx]) * ramp;
            curOscDrive[idx] = oscDriveA[idx] + (oscDriveB[idx] - oscDriveA[idx]) * ramp;
            curOscSat[idx] = oscSatA[idx] + (oscSatB[idx] - oscSatA[idx]) * ramp;
            curOscBias[idx] = oscBiasA[idx] + (oscBiasB[idx] - oscBiasA[idx]) * ramp;
        }

        const double pitchRatio = std::pow(2.0, (pitchBendSemis + lfoPitchSemis) / 12.0);

        // SuperSaw stereo gain table + normalizer depend on Spread alone
        if (spread != superCachedSpread)
        {
            superCachedSpread = spread;
            double normSq = 0.55 * 0.55;
            for (size_t v = 0; v < 2; ++v)
            {
                const double theta = (kSuperPanSign[v] * spread + 1.0) * (kPi * 0.25);
                superGL[v] = std::cos(theta) * 0.52;
                superGR[v] = std::sin(theta) * 0.52;
                normSq += superGL[v] * superGL[v];
            }
            superNorm = 1.0 / std::sqrt(normSq);
        }

        double sumL = 0.0;
        double sumR = 0.0;

        for (auto& voice : voices)
        {
            if (!voice.active)
                continue;

            // Envelope advance
            switch (voice.envStage)
            {
                case Voice::EnvStage::attack:
                    voice.envLevel += attackInc;
                    if (voice.envLevel >= 1.0)
                    {
                        voice.envLevel = 1.0;
                        voice.envStage = Voice::EnvStage::decay;
                    }
                    break;

                case Voice::EnvStage::decay:
                    voice.envLevel += decayCoef * (sustainLvl - voice.envLevel);
                    if (std::abs(voice.envLevel - sustainLvl) < 1e-4)
                        voice.envStage = Voice::EnvStage::sustain;
                    break;

                case Voice::EnvStage::sustain:
                    voice.envLevel = sustainLvl;
                    break;

                case Voice::EnvStage::release:
                    voice.envReleasePos += releaseInc;
                    if (voice.envReleasePos >= 1.0)
                    {
                        voice.reset();
                        continue;
                    }
                    voice.envLevel = voice.envReleaseStart * std::pow(1.0 - voice.envReleasePos, 1.8);
                    break;

                case Voice::EnvStage::idle:
                default:
                    continue;
            }

            if (glideMs > 1.0)
                voice.currentFreqHz += glideCoef * (voice.targetFreqHz - voice.currentFreqHz);
            else
                voice.currentFreqHz = voice.targetFreqHz;

            const double baseVoiceHz = voice.currentFreqHz * pitchRatio;
            double voiceL = 0.0;
            double voiceR = 0.0;

            for (int o = 0; o < numOscs; ++o)
            {
                const size_t idx = static_cast<size_t>(o);
                if (curOscLevel[idx] <= 0.0005)
                    continue;

                const double oscFreq = std::clamp(baseVoiceHz * oscPitchRatio[idx], 8.0, 0.45 * currentSampleRate);
                const double dt = oscFreq / currentSampleRate;

                double& p = voice.phases[idx];
                p += dt;
                if (p >= 1.0)
                    p -= 1.0;

                double oscSampleL = 0.0;
                double oscSampleR = 0.0;
                bool isStereoOsc = false;

                switch (oscWave[idx])
                {
                    case 0: // Sine
                        oscSampleL = std::sin(kTwoPi * p);
                        oscSampleR = oscSampleL;
                        break;

                    case 1: // Exact PolyBLAMP Band-Limited Triangle (uniform amplitude across all frequencies)
                    {
                        double tri = (p < 0.5) ? (4.0 * p - 1.0) : (3.0 - 4.0 * p);
                        tri += 8.0 * polyBlamp(p, dt);
                        double pm = p + 0.5;
                        if (pm >= 1.0)
                            pm -= 1.0;
                        tri -= 8.0 * polyBlamp(pm, dt);
                        oscSampleL = tri;
                        oscSampleR = tri;
                        break;
                    }

                    case 2: // PolyBLEP Saw
                        oscSampleL = (2.0 * p - 1.0) - polyBlep(p, dt);
                        oscSampleR = oscSampleL;
                        break;

                    case 3: // PolyBLEP 35% Pulse
                    {
                        constexpr double pw = 0.35;
                        oscSampleL = (p < pw) ? 1.0 : -1.0;
                        oscSampleL += polyBlep(p, dt);
                        double pp = p + (1.0 - pw);
                        if (pp >= 1.0)
                            pp -= 1.0;
                        oscSampleL -= polyBlep(pp, dt);
                        oscSampleR = oscSampleL;
                        break;
                    }

                    case 4: // 3-Voice Detuned Stereo SuperSaw (center + 2 partners, constant-power stereo)
                    default:
                    {
                        const double sCenter = (2.0 * p - 1.0) - polyBlep(p, dt);
                        double superL = 0.55 * sCenter;
                        double superR = 0.55 * sCenter;

                        for (size_t v = 0; v < 2; ++v)
                        {
                            const double dtV = std::clamp(dt * kSuperDetune[v], 0.0, 0.45);
                            double& pv = voice.superPhases[idx][v];
                            pv += dtV;
                            if (pv >= 1.0)
                                pv -= 1.0;
                            const double sv = (2.0 * pv - 1.0) - polyBlep(pv, dtV);
                            superL += sv * superGL[v];
                            superR += sv * superGR[v];
                        }
                        oscSampleL = superL * superNorm * 0.72;
                        oscSampleR = superR * superNorm * 0.72;
                        isStereoOsc = true;
                        break;
                    }
                }

                // Per-Oscillator Drive & Saturation Stage (before Filter!)
                oscSampleL = voice.oscDist[idx].process(oscSampleL, oscDistType[idx], curOscDrive[idx], curOscSat[idx], curOscBias[idx], currentSampleRate) * curOscLevel[idx];
                if (isStereoOsc)
                    oscSampleR = voice.oscDistR[idx].process(oscSampleR, oscDistType[idx], curOscDrive[idx], curOscSat[idx], curOscBias[idx], currentSampleRate) * curOscLevel[idx];
                else
                    oscSampleR = oscSampleL;

                voiceL += oscSampleL;
                voiceR += oscSampleR;
            }

            const double preFltL = voiceL;
            const double preFltR = voiceR;

            // Key tracking + Env + Warped LFO filter modulation.
            // Transcendentals are cached per voice and only recomputed when their
            // inputs change, so sustained notes pay nothing per sample.
            if (voice.kfFreq != voice.currentFreqHz || voice.kfTrk != keyTrk)
            {
                voice.kfFreq = voice.currentFreqHz;
                voice.kfTrk = keyTrk;
                voice.kfVal = std::pow(voice.currentFreqHz / 261.63, keyTrk);
            }
            const double keyFactor = voice.kfVal;

            const double cutX = voice.envLevel * envAmt * 5.0 + lfoCutOctaves;
            if (!voice.cutPowValid || voice.cutX != cutX)
            {
                voice.cutX = cutX;
                voice.cutPowVal = std::pow(2.0, cutX);
                voice.cutPowValid = true;
            }
            const double modCutoff = cutoffBase * keyFactor * voice.cutPowVal;
            const double clampedCutoff = std::clamp(modCutoff, 20.0, 0.44 * currentSampleRate);

            // One tan per voice, shared by both channels and both LP24 stages
            if (voice.svfFC != clampedCutoff)
            {
                voice.svfFC = clampedCutoff;
                voice.svfG = std::tan(kPi * clampedCutoff / currentSampleRate);
            }

            double lp1L = 0.0, bp1L = 0.0, hp1L = 0.0;
            double lp1R = 0.0, bp1R = 0.0, hp1R = 0.0;
            voice.svf1L.process(preFltL, voice.svfG, reso, fltDrive, fltClip, lp1L, bp1L, hp1L);
            voice.svf1R.process(preFltR, voice.svfG, reso, fltDrive, fltClip, lp1R, bp1R, hp1R);

            double filteredL = lp1L;
            double filteredR = lp1R;
            if (fltMode == 0) // LP24: dual cascaded resonant stages
            {
                double lp2L = 0.0, bp2L = 0.0, hp2L = 0.0;
                double lp2R = 0.0, bp2R = 0.0, hp2R = 0.0;
                voice.svf2L.process(lp1L, voice.svfG, reso * 0.85, 0.0, 0.0, lp2L, bp2L, hp2L);
                voice.svf2R.process(lp1R, voice.svfG, reso * 0.85, 0.0, 0.0, lp2R, bp2R, hp2R);
                filteredL = lp2L;
                filteredR = lp2R;
            }
            else if (fltMode == 2) // BP12
            {
                filteredL = bp1L;
                filteredR = bp1R;
            }
            else if (fltMode == 3) // HP12
            {
                filteredL = hp1L;
                filteredR = hp1R;
            }

            const double amp = voice.envLevel * (0.45 + 0.55 * voice.velocity);
            sumL += filteredL * amp;
            sumR += filteredR * amp;
        }

        // M/S-anchored Haas spread: the delay is applied to the MID only (curved 0 -> 40 ms
        // by spread^2) and the dry-vs-delayed difference is injected antisymmetrically
        // (+L / -R), so the effect scales smoothly instead of jumping, mono content actually
        // widens, the image never pulls to the left, and the mono sum stays echo-free.
        const double midNow = 0.5 * (sumL + sumR);
        spreadBufM[spreadWriteIdx] = midNow;
        if (spread > 1.0e-5)
        {
            const double sr = (currentSampleRate > 0.0) ? currentSampleRate : 44100.0;
            const double delaySec = 0.040 * spread * spread;
            const double delaySamples = std::clamp(delaySec * sr, 0.0, static_cast<double>(spreadMask));
            const double readPos = static_cast<double>(spreadWriteIdx) - delaySamples;
            const double wrapped = (readPos < 0.0) ? (readPos + static_cast<double>(spreadMask + 1)) : readPos;
            const size_t idx0 = static_cast<size_t>(wrapped) & spreadMask;
            const size_t idx1 = (idx0 + 1) & spreadMask;
            const double frac = wrapped - std::floor(wrapped);
            const double midDelayed = spreadBufM[idx0] + frac * (spreadBufM[idx1] - spreadBufM[idx0]);
            const double ghost = 0.5 * spread * (midNow - midDelayed);
            sumL += ghost;
            sumR -= ghost;
        }
        spreadWriteIdx = (spreadWriteIdx + 1) & spreadMask;

        // Gentle Airwindows-style anti-denormal dither before bus compression
        if (std::abs(sumL) < 1.18e-23)
            sumL = static_cast<double>(fpdL) * 1.18e-17;
        if (std::abs(sumR) < 1.18e-23)
            sumR = static_cast<double>(fpdR) * 1.18e-17;

        // Signature NY PARALLEL Bus: Dry stays 100% UNTOUCHED; Parallel aux runs Airwindows Pressure5 + Smile EQ + Flavor/Bus Drive
        double outSampleL = sumL;
        double outSampleR = sumR;

        if (nyParallel > 0.0005)
        {
            double nyL = sumL;
            double nyR = sumR;
            nyPressure.process(nyL, nyR, currentSampleRate);

            // Classic NY "Smile" EQ on the parallel bus (55 Hz HPF + 140 Hz body + 750 Hz mid dip + 6.5 kHz air)
            auto applySmile = [&](double in, size_t ch) noexcept
            {
                const double hp = in - nyHpX1[ch] + (1.0 - nyHpR) * nyHpY1[ch];
                nyHpX1[ch] = in;
                nyHpY1[ch] = hp;
                nyLowState[ch] += nyLowC * (hp - nyLowState[ch]);
                nyMidState[ch] += nyMidC * (hp - nyMidState[ch]);
                nyHighState[ch] += nyHighC * (hp - nyHighState[ch]);
                const double boxBand = nyMidState[ch] - nyLowState[ch];
                const double airBand = hp - nyHighState[ch];
                return hp + 0.55 * nyLowState[ch] - 0.25 * boxBand + 0.65 * airBand;
            };

            const double eqL = applySmile(nyL, 0);
            const double eqR = applySmile(nyR, 1);

            const double stereoBias = 0.08 * busDrive * spread;
            const double texL = busDist[0].process(eqL, busFlavor, busDrive, busDrive, stereoBias, currentSampleRate);
            const double texR = busDist[1].process(eqR, busFlavor, busDrive, busDrive, -stereoBias, currentSampleRate);

            // True New York Parallel: Dry stays 100% untouched (1.0), parallel return adds on top (0% -> 100%)
            outSampleL = sumL + nyParallel * texL;
            outSampleR = sumR + nyParallel * texR;
        }
        else
        {
            nyPressure.reset();
            nyHpX1.fill(0.0);
            nyHpY1.fill(0.0);
            nyLowState.fill(0.0);
            nyMidState.fill(0.0);
            nyHighState.fill(0.0);
        }

        double finalL = std::isfinite(outSampleL) ? outSampleL : 0.0;
        double finalR = std::isfinite(outSampleR) ? outSampleR : 0.0;

        // THE ONLY LIMITER: Stereo-linked brickwall peak limiter at the end of the chain (before Vol).
        // At 0.0 dB (gainRed < 0.05), the limiter is completely OFF/bypassed so the synth can clip freely.
        // Turning Gain Red up engages limiting at that ceiling (0 ms attack, 80 ms release).
        double targetGrDb = 0.0;
        if (gainRed >= 0.05)
        {
            const double outPeak = std::max(std::abs(finalL), std::abs(finalR));
            const double ceilingLin = gainRedStatic ? gainRedCeiling : std::pow(10.0, -gainRed / 20.0);
            targetGrDb = (outPeak > ceilingLin) ? (20.0 * std::log10(outPeak / ceilingLin)) : 0.0;
        }
        if (targetGrDb > limiterGrDb)
            limiterGrDb = targetGrDb;
        else
            limiterGrDb *= limRelCoef;
        if (limiterGrDb < 1.0e-7)
            limiterGrDb = 0.0;
        if (limiterGrDb > 0.0)
        {
            const double limGain = std::pow(10.0, -limiterGrDb / 20.0);
            finalL *= limGain;
            finalR *= limGain;
        }

        // Output Gain (Vol) applied after the limiter so it always scales the final output level
        finalL *= masterVol;
        finalR *= masterVol;

        if (numOutChannels > 1)
        {
            outL[i] = static_cast<SampleType>(finalL);
            outR[i] = static_cast<SampleType>(finalR);
        }
        else
        {
            outL[i] = static_cast<SampleType>(0.5 * (finalL + finalR));
        }

        fpdL ^= fpdL << 13;
        fpdL ^= fpdL >> 17;
        fpdL ^= fpdL << 5;
        fpdR ^= fpdR << 13;
        fpdR ^= fpdR >> 17;
        fpdR ^= fpdR << 5;
    }

    // Drain any trailing MIDI events beyond numSamples-1
    while (midiIt != midiEnd)
    {
        handleMidiMessage((*midiIt).getMessage());
        ++midiIt;
    }

    oscLevelA = oscLevelB;
    oscDriveA = oscDriveB;
    oscSatA = oscSatB;
    oscBiasA = oscBiasB;
    cutoffA = cutoffB;
    resoA = resoB;
    envAmtA = envAmtB;
    fltDriveA = fltDriveB;
    fltClipA = fltClipB;
    keyTrkA = keyTrkB;
    sustainA = sustainB;
    lfoRateA = lfoRateB;
    lfoWarpA = lfoWarpB;
    lfoToPitchA = lfoToPitchB;
    lfoToCutoffA = lfoToCutoffB;
    lfoPitchDepthA = lfoPitchDepthB;
    lfoCutDepthA = lfoCutDepthB;
    nyParallelA = nyParallelB;
    busDriveA = busDriveB;
    gainRedA = gainRedB;
    spreadA = spreadB;
    volGainA = volGainB;
}

bool PluginProcessor::hasEditor() const
{
    return true;
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new BasePluginEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto xml = std::make_unique<juce::XmlElement>("newyorksynth");
    for (auto* param : getParameters())
    {
        if (auto* paramWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            xml->setAttribute(paramWithId->paramID, static_cast<double>(param->getValue()));
    }
    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName("newyorksynth"))
    {
        for (auto* param : getParameters())
        {
            if (auto* paramWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            {
                if (xmlState->hasAttribute(paramWithId->paramID))
                {
                    const float val = static_cast<float>(xmlState->getDoubleAttribute(paramWithId->paramID));
                    param->setValueNotifyingHost(std::clamp(val, 0.0f, 1.0f));
                }
            }
        }
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}

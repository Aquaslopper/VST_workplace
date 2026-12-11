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
} // namespace

double PluginProcessor::DistStage::process(double x, int type, double drive, double bias, double sampleRate) noexcept
{
    if (drive <= 0.0005)
    {
        prevIn = x;
        jaHPrev = 0.0;
        return x;
    }

    const double d = std::clamp(drive, 0.0, 1.0);
    const double b = std::clamp(bias, -1.0, 1.0);
    // Unified Ohmicide/JISHYN-style exponential pre-gain: 0 dB -> +30 dB (1.0x -> 31.62x)
    const double drvGain = std::pow(10.0, (d * 30.0) / 20.0);

    // Input coupling capacitor HPF (~280 Hz) + supply sag envelope
    const double preR = 1.0 - std::exp(-kTwoPi * std::min(280.0, 0.35 * sampleRate) / sampleRate);
    const double preHp = x - preHpX1 + (1.0 - preR) * preHpY1;
    preHpX1 = x;
    preHpY1 = preHp;

    const double sagAtt = 1.0 - std::exp(-1.0 / (0.012 * sampleRate));
    const double sagRel = 1.0 - std::exp(-1.0 / (0.090 * sampleRate));
    const double absX = std::abs(x);
    envSag += ((absX > envSag) ? sagAtt : sagRel) * (absX - envSag);

    double shaped = x;

    switch (type)
    {
        case 0: // Tube: Two-stage Class-A 12AX7 triode (+30 dB exponential drive + Miller + grid conduction)
        {
            const double millerFc = std::min(1400.0 - d * 550.0, 0.42 * sampleRate);
            const double millerC = 1.0 - std::exp(-kTwoPi * millerFc / sampleRate);
            lpState += millerC * ((0.45 * x + 0.55 * preHp) - lpState);
            const double gridIn1 = (1.0 - 0.65 * d) * x + (0.65 * d) * lpState;

            // Grid current charges coupling cap negative -> dynamic duty-cycle shift & even harmonics
            const double v1Raw = gridIn1 * (drvGain * 0.75) + b * 1.15 * d - gridCapBias;
            if (v1Raw > 0.06)
            {
                const double ig = (v1Raw - 0.06) * (0.45 + 0.90 * d);
                const double chg = 1.0 - std::exp(-1.0 / (0.002 * sampleRate));
                gridCapBias += chg * (ig * 0.55 - gridCapBias);
            }
            else
            {
                const double rel = 1.0 - std::exp(-1.0 / (0.025 * sampleRate));
                gridCapBias *= (1.0 - rel);
            }
            gridCapBias = std::clamp(gridCapBias, -1.8, 2.2);

            const double vg1 = v1Raw - 0.30 * d;
            const double s1 = (vg1 >= 0.0)
                ? std::tanh(vg1 * 0.95)
                : (-0.62 * (1.0 - std::exp(std::max(-14.0, vg1 * 1.45 / 0.62))));

            // Interstage coupling cap (~190 Hz) into Stage 2 inverting triode
            const double c2R = 1.0 - std::exp(-kTwoPi * std::min(190.0, 0.35 * sampleRate) / sampleRate);
            const double s1Ac = s1 - c2X1 + (1.0 - c2R) * c2Y1;
            c2X1 = s1;
            c2Y1 = s1Ac;

            const double vg2 = -s1Ac * (1.35 + d * 4.5) - 0.18 * d + b * 0.60 * d;
            shaped = -((vg2 >= 0.0)
                ? std::tanh(vg2 * 1.05)
                : (-0.72 * (1.0 - std::exp(std::max(-14.0, vg2 * 1.35 / 0.72)))));
            break;
        }

        case 1: // Tape: Record Pre-Emphasis -> Jiles-Atherton Hysteresis -> Slew Saturation -> Head Bump
        {
            const double preC = 1.0 - std::exp(-kTwoPi * std::min(1200.0, 0.42 * sampleRate) / sampleRate);
            lpState += preC * (x - lpState);
            const double xRec = (1.0 - 0.45 * d) * x + (0.45 * d) * preHp + (0.25 + 1.45 * d) * (x - lpState);

            // Jiles-Atherton magnetic hysteresis (4x RK2 substeps)
            const double hTarget = xRec * (0.90 * drvGain) + b * 0.95 * d + 0.14 * d;
            const double dHTotal = hTarget - jaHPrev;

            constexpr double a = 0.55;
            constexpr double alpha = 0.10;
            const double c = 0.18 + 0.18 * std::max(0.0, b);
            const double k = 0.45 + 0.65 * std::max(0.0, -b) + 0.45 * d;

            constexpr int substeps = 4;
            const double dH = dHTotal / substeps;
            const double delta = (dH >= 0.0) ? 1.0 : -1.0;
            double H = jaHPrev;

            for (int s = 0; s < substeps; ++s)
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
                    const double res = (dMirr + c * dmAn) / std::max(0.10, 1.0 + c - alpha * dMirr);
                    return std::clamp(res, 0.0, 2.5);
                };

                const double k1 = deriv(H, jaM) * dH;
                const double k2 = deriv(H + 0.5 * dH, std::clamp(jaM + 0.5 * k1, -1.8, 1.8)) * dH;
                H += dH;
                jaM = std::clamp(jaM + k2, -1.8, 1.8);
            }
            jaHPrev = hTarget;

            // Magnetic flux self-erasure / slew saturation (preserves transient punch)
            const double maxSlew = (0.90 - 0.58 * d) * (44100.0 / sampleRate);
            slewM += std::clamp(jaM - slewM, -maxSlew, maxSlew);

            // Resonant ~115 Hz head bump + soft-saturated magnetic oxide harmonic push
            const double g = std::tan(kPi * std::min(115.0, 0.35 * sampleRate) / sampleRate);
            constexpr double kBump = 0.72;
            const double a1 = 1.0 / (1.0 + g * (g + kBump));
            const double a2 = g * a1;
            const double a3 = g * a2;
            const double v3 = slewM - svfIc2;
            const double bumpBp = a1 * svfIc1 + a2 * v3;
            const double bumpLp = svfIc2 + a2 * svfIc1 + a3 * v3;
            svfIc1 = 2.0 * bumpBp - svfIc1;
            svfIc2 = 2.0 * bumpLp - svfIc2;

            shaped = std::tanh(slewM * (0.95 + 1.25 * d) + 0.25 * d * slewM * slewM + (0.22 + 0.45 * d) * bumpBp);
            break;
        }

        case 2: // Mech: coupling droop + deadzone gate + edge-struck gear/spring chatter + soft-bounded crunch
        {
            const double sloped = (1.0 - 0.55 * d) * x + (0.55 * d) * preHp;
            const double edge = std::min(3.0, std::abs(x - prevIn));

            // Damped physical spring/gear resonator struck by waveform transitions
            const double omega = kTwoPi * std::min(360.0 + d * 920.0, 0.35 * sampleRate) / sampleRate;
            springVel += edge * omega * (0.35 + 1.10 * d) * (x >= prevIn ? 1.0 : -1.0);
            springVel -= omega * omega * springPos;
            springVel *= std::clamp(1.0 - (40.0 + (1.0 - d) * 130.0) / sampleRate, 0.75, 0.9995);
            springPos = std::clamp(springPos + springVel, -2.5, 2.5);

            rattlePhase += (35.0 + d * 145.0) / sampleRate;
            if (rattlePhase >= 1.0)
                rattlePhase -= 1.0;
            const double am = (1.0 - 0.48 * d) + (0.48 * d) * std::sin(kTwoPi * rattlePhase);

            const double thresh = d * 0.26;
            const double biased = sloped + b * 0.65 * d;
            double dz = 0.0;
            if (biased > thresh)
                dz = biased - thresh;
            else if (biased < -thresh)
                dz = biased + thresh;

            shaped = std::tanh(dz * (drvGain * 0.65) * am + springPos * (0.65 * d));
            break;
        }

        case 3: // Amp: Cascaded 12AX7 Triodes + Interstage FMV Tone Stack + 900 Hz Mid-Push + 4x12 Cab
        {
            const double ampHpR = 1.0 - std::exp(-kTwoPi * std::min(150.0, 0.35 * sampleRate) / sampleRate);
            const double ampIn = (1.0 - 0.45 * d) * x + (0.45 * d) * (x - c2X1 + (1.0 - ampHpR) * c2Y1);
            c2X1 = x;
            c2Y1 = ampIn;

            const double v1 = ampIn * (drvGain * 0.95) + b * 0.95 * d - envSag * 0.25 * d;
            const double s1 = (v1 >= 0.0) ? std::tanh(v1 * 1.15) : (v1 / (1.0 - v1));

            const double lowC = 1.0 - std::exp(-kTwoPi * std::min(150.0, 0.35 * sampleRate) / sampleRate);
            const double midC = 1.0 - std::exp(-kTwoPi * std::min(620.0, 0.35 * sampleRate) / sampleRate);
            fmvLow += lowC * (s1 - fmvLow);
            fmvMid += midC * (s1 - fmvMid);
            const double midBand = fmvMid - fmvLow;
            const double highBand = s1 - fmvMid;

            const double g = std::tan(kPi * std::min(900.0, 0.40 * sampleRate) / sampleRate);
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
                                 + (1.20 + 0.95 * d) * highBand
                                 + (0.75 + 1.25 * d) * svfBp;

            const double v2 = toneOut * (1.35 + d * 4.8) - b * 0.45 * d;
            const double s2 = std::tanh(v2);

            const double cabC = 1.0 - std::exp(-kTwoPi * std::min(3600.0, 0.42 * sampleRate) / sampleRate);
            const double cabMidC = 1.0 - std::exp(-kTwoPi * std::min(1250.0, 0.42 * sampleRate) / sampleRate);
            cabLp += cabC * (s2 - cabLp);
            cabMid += cabMidC * (cabLp - cabMid);
            shaped = 0.78 * cabLp + (0.50 + 0.55 * d) * (cabLp - cabMid);
            break;
        }

        case 4: // Fold: Buchla 259-inspired 5-cell parallel wavefolder + West-Coast sine outer fold
        {
            const double sloped = (1.0 - 0.50 * d) * x + (0.50 * d) * preHp;
            const double inFold = sloped * (0.40 * drvGain) + b * 0.95 * d;
            auto foldCell = [](double v, double th) noexcept
            {
                if (v > th) return (v - th);
                if (v < -th) return (v + th);
                return 0.0;
            };
            const double c1 = foldCell(inFold, 0.42);
            const double c2 = foldCell(inFold, 0.80);
            const double c3 = foldCell(inFold, 1.20);
            const double c4 = foldCell(inFold, 1.62);
            const double c5 = foldCell(inFold, 2.06);
            const double folded = inFold - 1.65 * c1 + 1.65 * c2 - 1.55 * c3 + 1.45 * c4 - 1.30 * c5;
            shaped = (d < 0.08) ? (folded / 0.40) : std::sin(folded * 1.40);
            break;
        }

        case 5: // FM: tilted self-phase-modulation -> deep multi-radian metallic growl
        {
            const double sloped = (1.0 - 0.55 * d) * x + (0.55 * d) * preHp;
            const double eps = 0.28 * drvGain;
            const double fb = d * 1.75;
            const double denom = std::min(eps, 0.95);
            const double mod = std::sin(eps * sloped + fmState * fb + b * 1.2 * d) / denom;
            fmState = 0.45 * fmState + 0.55 * std::sin(eps * sloped + fmState * fb);
            shaped = mod;
            break;
        }

        case 6: // Bit: 12-bit -> 1.5-bit quantization + progressive sample-rate hold
        default:
        {
            const double stepSamples = 1.0 + d * 48.0 * (sampleRate / 44100.0);
            holdCounter += 1.0;
            if (holdCounter >= stepSamples)
            {
                holdCounter -= stepSamples;
                const double bits = 12.0 - 10.5 * std::pow(d, 0.50);
                const double levels = std::pow(2.0, bits);
                const double sloped = (1.0 - 0.35 * d) * x + (0.35 * d) * preHp;
                const double biased = sloped + b * 0.65 * d;
                const double rect = biased + std::abs(b) * 0.65 * d * (std::abs(biased) - biased);
                holdSample = std::round(rect * levels) / levels;
            }
            shaped = holdSample;
            break;
        }
    }

    prevIn = x;

    // DC blocker (~9 Hz) so asymmetric Bias never shifts speaker center
    const double r = 1.0 - std::exp(-kTwoPi * 9.0 / sampleRate);
    const double dcOut = shaped - dcX1 + (1.0 - r) * dcY1;
    dcX1 = shaped;
    dcY1 = dcOut;

    // Ohmicide-style real-time RMS power matching (consistent output power across all 7 types & 0-100% Drive)
    const double rmsCoef = 1.0 - std::exp(-1.0 / (0.045 * sampleRate));
    inRms2 += rmsCoef * (x * x - inRms2);
    outRms2 += rmsCoef * (dcOut * dcOut - outRms2);
    const double autoGain = std::clamp(std::sqrt((inRms2 + 1.0e-6) / (outRms2 + 1.0e-6)), 0.35, 3.0);
    const double matched = dcOut * autoGain;

    const double blend = std::min(1.0, d * 8.0);
    return x + blend * (matched - x);
}

void PluginProcessor::TptSvf::process(double v0, double cutoffHz, double resNorm, double drive, double sampleRate,
                                      double& lpOut, double& bpOut, double& hpOut) noexcept
{
    const double fc = std::clamp(cutoffHz, 20.0, 0.45 * sampleRate);
    const double g = std::tan(kPi * fc / sampleRate);
    const double k = std::max(0.03, 2.0 - 2.02 * std::clamp(resNorm, 0.0, 0.96));

    // Zoo-Tron / Oberheim OTA input saturation + zero-DC asymmetric even-harmonic warm bias
    double drivenIn = v0;
    if (drive > 0.0005)
    {
        const double drvGain = std::pow(10.0, (drive * 18.0) / 20.0); // 1x -> 7.94x (+18 dB)
        const double asym = 0.12 * drive;
        const double rawSat = std::tanh(v0 * drvGain + asym) - std::tanh(asym);
        drivenIn = rawSat / (1.0 + 0.30 * (drvGain - 1.0));
    }

    const double a1 = 1.0 / (1.0 + g * (g + k));
    const double a2 = g * a1;
    const double a3 = g * a2;

    const double v3 = drivenIn - ic2eq;
    const double v1 = a1 * ic1eq + a2 * v3;
    const double v2 = ic2eq + a2 * ic1eq + a3 * v3;

    // Nonlinear integrator headroom (Zoo-Tron style): linear at 0% Drive, warm analog compression as Flt Drive increases
    const double headroom = 100.0 / (1.0 + 70.0 * drive * drive);
    ic1eq = headroom * std::tanh((2.0 * v1 - ic1eq) / headroom);
    ic2eq = headroom * std::tanh((2.0 * v2 - ic2eq) / headroom);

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

    // Columns 1-3: OSC 1, OSC 2, OSC 3 (each with Ohmicide-style distortion strip)
    const std::array<int, numOscs> defaultWaves { 2, 4, 2 }; // Saw, Super, Saw
    const std::array<float, numOscs> defaultPitch { 0.0f, 0.0f, -12.0f };
    const std::array<float, numOscs> defaultFine  { 0.0f, 9.0f, -6.0f };
    const std::array<float, numOscs> defaultLevel { 0.85f, 0.60f, 0.55f };
    const std::array<int, numOscs> defaultDist    { 0, 1, 3 }; // Tube, Tape, Amp
    const std::array<float, numOscs> defaultDrive { 0.25f, 0.30f, 0.20f };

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

        auto distRow = std::make_unique<juce::AudioProcessorParameterGroup>("osc" + num + "_distrow", groupName + " Dist", "|");
        auto drive = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("osc" + num + "_drive", 1), groupName + " Drive",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), defaultDrive[idx], pctAttrs);
        auto bias = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("osc" + num + "_bias", 1), groupName + " Bias",
            juce::NormalisableRange<float>(-1.0f, 1.0f, 0.0f), 0.0f, signedPctAttrs);

        oscParams[idx].wave = wave.get();
        oscParams[idx].pitch = pitch.get();
        oscParams[idx].fine = fine.get();
        oscParams[idx].level = level.get();
        oscParams[idx].distType = distType.get();
        oscParams[idx].drive = drive.get();
        oscParams[idx].bias = bias.get();

        tuneRow->addChild(std::move(fine));
        tuneRow->addChild(std::move(level));
        distRow->addChild(std::move(drive));
        distRow->addChild(std::move(bias));

        oscGroup->addChild(std::move(wave));
        oscGroup->addChild(std::move(pitch));
        oscGroup->addChild(std::move(tuneRow));
        oscGroup->addChild(std::move(distType));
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
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.25f, pctAttrs);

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
        fltModeParam = mode.get();
        keyTrkParam = keyTrk.get();

        fltSub->addChild(std::move(mode));
        fltSub->addChild(std::move(keyTrk));

        fltGroup->addChild(std::move(cutoff));
        fltGroup->addChild(std::move(reso));
        fltGroup->addChild(std::move(envAmt));
        fltGroup->addChild(std::move(fltDrive));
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
            juce::NormalisableRange<float>(0.05f, 25.0f, 0.0f, 0.35f), 2.4f, lfoFreqAttrs);
        auto lfoWarp = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("lfo_warp", 1), "LFO Warp",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.15f, pctAttrs);

        auto lfoDest = std::make_unique<juce::AudioProcessorParameterGroup>("lfo_dest", "LFO Dest", "|");
        auto toPitch = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("lfo_pitch", 1), "To Pitch",
            juce::NormalisableRange<float>(-1.0f, 1.0f, 0.0f), 0.0f, signedPctAttrs);
        auto toCut = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("lfo_cut", 1), "To Cut",
            juce::NormalisableRange<float>(-1.0f, 1.0f, 0.0f), 0.18f, signedPctAttrs);

        attackParam = att.get();
        decayParam = dec.get();
        sustainParam = sus.get();
        releaseParam = rel.get();
        lfoRateParam = lfoRate.get();
        lfoWarpParam = lfoWarp.get();
        lfoToPitchParam = toPitch.get();
        lfoToCutoffParam = toCut.get();

        envRow1->addChild(std::move(att));
        envRow1->addChild(std::move(dec));
        envRow2->addChild(std::move(sus));
        envRow2->addChild(std::move(rel));
        lfoDest->addChild(std::move(toPitch));
        lfoDest->addChild(std::move(toCut));

        modGroup->addChild(std::move(envRow1));
        modGroup->addChild(std::move(envRow2));
        modGroup->addChild(std::move(lfoRate));
        modGroup->addChild(std::move(lfoWarp));
        modGroup->addChild(std::move(lfoDest));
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
            juce::NormalisableRange<float>(0.0f, 24.0f, 0.1f), 0.0f, gainRedAttrs);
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
    lfoShValue = 0.0;
    lfoPrevHalf = 0.0;
    nyCompEnv = 0.0;
    nyScHpX1.fill(0.0);
    nyScHpY1.fill(0.0);
    nyHpX1.fill(0.0);
    nyHpY1.fill(0.0);
    nyLowState.fill(0.0);
    nyMidState.fill(0.0);
    nyHighState.fill(0.0);
    busDriveEnv = 0.1;
    limiterGrDb = 0.0;

    cutoffA = static_cast<double>(cutoffParam->get());
    resoA = static_cast<double>(resoParam->get());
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
    static constexpr std::array<double, maxVoices> kDivergePan { 0.0, -0.55, 0.55, -0.85, 0.85, -0.30, 0.30, 1.0 };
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
    std::array<double, numOscs> oscLevel {};
    std::array<int, numOscs> oscDistType {};
    std::array<double, numOscs> oscDrive {};
    std::array<double, numOscs> oscBias {};

    for (int o = 0; o < numOscs; ++o)
    {
        const size_t idx = static_cast<size_t>(o);
        oscWave[idx] = oscParams[idx].wave->getIndex();
        oscPitchSemi[idx] = static_cast<double>(oscParams[idx].pitch->get())
                          + static_cast<double>(oscParams[idx].fine->get()) * 0.01;
        oscLevel[idx] = static_cast<double>(oscParams[idx].level->get());
        oscDistType[idx] = oscParams[idx].distType->getIndex();
        oscDrive[idx] = static_cast<double>(oscParams[idx].drive->get());
        oscBias[idx] = static_cast<double>(oscParams[idx].bias->get());
    }

    const double cutoffB = static_cast<double>(cutoffParam->get());
    const double resoB = static_cast<double>(resoParam->get());
    const double envAmt = static_cast<double>(envAmtParam->get());
    const double fltDrive = static_cast<double>(fltDriveParam->get());
    const int fltMode = fltModeParam->getIndex();
    const double keyTrk = static_cast<double>(keyTrkParam->get());

    const double attackSec = std::max(0.001, static_cast<double>(attackParam->get()) * 0.001);
    const double decaySec = std::max(0.005, static_cast<double>(decayParam->get()) * 0.001);
    const double sustainLvl = static_cast<double>(sustainParam->get());
    const double releaseSec = std::max(0.005, static_cast<double>(releaseParam->get()) * 0.001);

    const double attackInc = 1.0 / (attackSec * currentSampleRate);
    const double decayCoef = 1.0 - std::exp(-4.5 / (decaySec * currentSampleRate));
    const double releaseInc = 1.0 / (releaseSec * currentSampleRate);

    const double lfoInc = static_cast<double>(lfoRateParam->get()) / currentSampleRate;
    const double lfoWarp = static_cast<double>(lfoWarpParam->get());
    const double lfoToPitch = static_cast<double>(lfoToPitchParam->get());
    const double lfoToCutoff = static_cast<double>(lfoToCutoffParam->get());

    const int busFlavor = busFlavorParam->getIndex();
    const double busDriveB = static_cast<double>(busDriveParam->get());
    const double nyParallelB = static_cast<double>(nyParallelParam->get());
    const double gainRedB = static_cast<double>(gainRedParam->get());
    const double spreadB = static_cast<double>(spreadParam->get());
    const double volGainB = std::pow(10.0, static_cast<double>(volParam->get()) / 20.0);
    const double glideMs = static_cast<double>(glideParam->get());
    const double glideCoef = (glideMs > 1.0)
        ? (1.0 - std::exp(-1.0 / (glideMs * 0.001 * currentSampleRate)))
        : 1.0;

    // Stereo allpass dispersion poles for single-voice Spread (700 Hz L vs 2100 Hz R, flat magnitude)
    const double apTanL = std::tan(kPi * std::min(700.0, 0.42 * currentSampleRate) / currentSampleRate);
    const double apCoefL = (apTanL - 1.0) / (apTanL + 1.0);
    const double apTanR = std::tan(kPi * std::min(2100.0, 0.42 * currentSampleRate) / currentSampleRate);
    const double apCoefR = (apTanR - 1.0) / (apTanR + 1.0);

    // NY Parallel Compression (pure downward 4:1 SSL-style VCA: 20 ms punch attack / 160 ms release, 85 Hz SC HPF)
    const double nyAttCoef = 1.0 - std::exp(-1.0 / (0.020 * currentSampleRate));
    const double nyRelCoef = 1.0 - std::exp(-1.0 / (0.160 * currentSampleRate));
    const double nyScHpR = 1.0 - std::exp(-kTwoPi * std::min(85.0, 0.35 * currentSampleRate) / currentSampleRate);
    // Envelope-normalized Bus Drive tracker (6 ms attack / 220 ms release)
    const double busEnvAtt = 1.0 - std::exp(-1.0 / (0.006 * currentSampleRate));
    const double busEnvRel = 1.0 - std::exp(-1.0 / (0.220 * currentSampleRate));
    // Output Peak Limiter release (80 ms exponential recovery in dB domain)
    const double limRelCoef = std::exp(-1.0 / (0.080 * currentSampleRate));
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
        const double nyParallel = nyParallelA + (nyParallelB - nyParallelA) * ramp;
        const double busDrive = busDriveA + (busDriveB - busDriveA) * ramp;
        const double gainRed = gainRedA + (gainRedB - gainRedA) * ramp;
        const double spread = spreadA + (spreadB - spreadA) * ramp;
        const double masterVol = volGainA + (volGainB - volGainA) * ramp;

        // Global LFO with phase-skew + ChowPhaser LDR exponential power-curve Warp (zero tanh clipping)
        lfoPhase += lfoInc;
        if (lfoPhase >= 1.0)
            lfoPhase -= 1.0;

        double lfoVal = std::sin(kTwoPi * lfoPhase);
        if (lfoWarp > 0.001)
        {
            // Phase skew morphs symmetric Sine continuously toward steep-rise / long-fall wave (split: 0.5 -> 0.08)
            const double split = 0.5 - 0.42 * std::min(1.0, lfoWarp * 1.4);
            const double skewPhase = (lfoPhase < split)
                ? (0.5 * lfoPhase / split)
                : (0.5 + 0.5 * (lfoPhase - split) / (1.0 - split));
            const double skewedWave = std::sin(kTwoPi * skewPhase);

            // ChowPhaser-style exponential power curve + rhythmic S&H motion above 50%
            const double expPow = std::pow(2.0, lfoWarp * 2.2);
            const double uni = std::clamp(0.5 * (skewedWave + 1.0), 0.0, 1.0);
            const double curved = 2.0 * std::pow(uni, expPow) - 1.0;

            const double halfWrap = (lfoPhase < 0.5) ? 0.0 : 1.0;
            if (halfWrap != lfoPrevHalf)
            {
                lfoPrevHalf = halfWrap;
                lfoRng ^= lfoRng << 13;
                lfoRng ^= lfoRng >> 17;
                lfoRng ^= lfoRng << 5;
                lfoShValue = (static_cast<double>(lfoRng & 0xFFFFu) / 32767.5) - 1.0;
            }
            const double shMix = (lfoWarp > 0.5) ? ((lfoWarp - 0.5) * 0.70) : 0.0;
            lfoVal = curved + shMix * (lfoShValue - curved);
        }

        const double lfoModDepth = 1.0 + modWheel * 1.5;
        const double lfoPitchSemis = lfoVal * lfoToPitch * 6.0 * lfoModDepth;
        const double lfoCutOctaves = lfoVal * lfoToCutoff * 3.5 * lfoModDepth;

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

            const double baseVoiceHz = voice.currentFreqHz * std::pow(2.0, (pitchBendSemis + lfoPitchSemis) / 12.0);
            double voiceL = 0.0;
            double voiceR = 0.0;

            for (int o = 0; o < numOscs; ++o)
            {
                const size_t idx = static_cast<size_t>(o);
                if (oscLevel[idx] <= 0.0005)
                    continue;

                const double oscFreq = std::clamp(baseVoiceHz * std::pow(2.0, oscPitchSemi[idx] / 12.0), 8.0, 0.45 * currentSampleRate);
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

                    case 1: // Band-limited Triangle via integrated PolyBLEP square
                    {
                        double sq = (p < 0.5) ? 1.0 : -1.0;
                        sq += polyBlep(p, dt);
                        sq -= polyBlep(std::fmod(p + 0.5, 1.0), dt);
                        voice.triStates[idx] = dt * sq + (1.0 - dt * 0.5) * voice.triStates[idx];
                        oscSampleL = voice.triStates[idx] * 3.8;
                        oscSampleR = oscSampleL;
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
                        oscSampleL -= polyBlep(std::fmod(p + (1.0 - pw), 1.0), dt);
                        oscSampleR = oscSampleL;
                        break;
                    }

                    case 4: // 3-Voice Detuned Stereo SuperSaw (side saws fan L/R with Spread)
                    default:
                    {
                        const double dtA = std::clamp(dt * 0.9936, 0.0, 0.45);
                        const double dtB = std::clamp(dt * 1.0064, 0.0, 0.45);
                        double& pA = voice.superPhasesA[idx];
                        double& pB = voice.superPhasesB[idx];
                        pA += dtA; if (pA >= 1.0) pA -= 1.0;
                        pB += dtB; if (pB >= 1.0) pB -= 1.0;

                        const double s0 = (2.0 * p  - 1.0) - polyBlep(p,  dt);
                        const double s1 = (2.0 * pA - 1.0) - polyBlep(pA, dtA);
                        const double s2 = (2.0 * pB - 1.0) - polyBlep(pB, dtB);
                        if (spread > 0.0005)
                        {
                            const double sideNorm = 1.0 / std::sqrt(1.0 + spread * spread);
                            const double gMain = 0.5 * (1.0 + spread) * sideNorm;
                            const double gCross = 0.5 * (1.0 - spread) * sideNorm;
                            oscSampleL = (0.5 * s0 + s1 * gMain + s2 * gCross) * 0.90;
                            oscSampleR = (0.5 * s0 + s2 * gMain + s1 * gCross) * 0.90;
                            isStereoOsc = true;
                        }
                        else
                        {
                            oscSampleL = (s0 + s1 + s2) * 0.45;
                            oscSampleR = oscSampleL;
                        }
                        break;
                    }
                }

                // Per-Oscillator Ohmicide-style Distortion Stage (before Filter!)
                oscSampleL = voice.oscDist[idx].process(oscSampleL, oscDistType[idx], oscDrive[idx], oscBias[idx], currentSampleRate) * oscLevel[idx];
                if (isStereoOsc)
                    oscSampleR = voice.oscDistR[idx].process(oscSampleR, oscDistType[idx], oscDrive[idx], oscBias[idx], currentSampleRate) * oscLevel[idx];
                else
                    oscSampleR = oscSampleL;

                // Constant-power stereo spread: Osc 1 centered, Osc 2 & Osc 3 pan symmetrically opposite
                if (o == 0 || spread <= 0.0005)
                {
                    voiceL += oscSampleL;
                    voiceR += oscSampleR;
                }
                else
                {
                    constexpr double kSqrt2 = 1.4142135623730950488;
                    const double theta = spread * 0.65 * (kPi * 0.25);
                    const double panA = kSqrt2 * std::cos(kPi * 0.25 - theta);
                    const double panB = kSqrt2 * std::sin(kPi * 0.25 - theta);
                    if (o == 1)
                    {
                        voiceL += oscSampleL * panA;
                        voiceR += oscSampleR * panB;
                    }
                    else
                    {
                        voiceL += oscSampleL * panB;
                        voiceR += oscSampleR * panA;
                    }
                }
            }

            const double preFltL = voiceL * 0.21;
            const double preFltR = voiceR * 0.21;

            // Key tracking + Env + Warped LFO filter modulation + subtle analog L/R filter Spread
            const double keyFactor = std::pow(voice.currentFreqHz / 261.63, keyTrk);
            const double envOct = voice.envLevel * envAmt * 5.0;
            const double modCutoff = cutoffBase * keyFactor * std::pow(2.0, envOct + lfoCutOctaves);
            const double cutSpreadFactor = (spread > 0.0005) ? std::pow(2.0, 0.16 * spread) : 1.0;
            const double modCutoffL = modCutoff / cutSpreadFactor;
            const double modCutoffR = modCutoff * cutSpreadFactor;

            double lp1L = 0.0, bp1L = 0.0, hp1L = 0.0;
            double lp1R = 0.0, bp1R = 0.0, hp1R = 0.0;
            voice.svf1L.process(preFltL, modCutoffL, reso, fltDrive, currentSampleRate, lp1L, bp1L, hp1L);
            voice.svf1R.process(preFltR, modCutoffR, reso, fltDrive, currentSampleRate, lp1R, bp1R, hp1R);

            double filteredL = lp1L;
            double filteredR = lp1R;
            if (fltMode == 0) // LP24: dual paired resonant stages for bold analog peak
            {
                double lp2L = 0.0, bp2L = 0.0, hp2L = 0.0;
                double lp2R = 0.0, bp2R = 0.0, hp2R = 0.0;
                voice.svf2L.process(lp1L, modCutoffL, reso * 0.85, fltDrive * 0.5, currentSampleRate, lp2L, bp2L, hp2L);
                voice.svf2R.process(lp1R, modCutoffR, reso * 0.85, fltDrive * 0.5, currentSampleRate, lp2R, bp2R, hp2R);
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

            // Gentle L/R stereo allpass dispersion so even a solo Osc 1 note widens smoothly with Spread
            const double apOutL = apCoefL * filteredL + voice.apX1L - apCoefL * voice.apY1L;
            voice.apX1L = filteredL;
            voice.apY1L = apOutL;
            const double apOutR = apCoefR * filteredR + voice.apX1R - apCoefR * voice.apY1R;
            voice.apX1R = filteredR;
            voice.apY1R = apOutR;
            if (spread > 0.0005)
            {
                filteredL += spread * (apOutL - filteredL);
                filteredR += spread * (apOutR - filteredR);
            }

            // Constant-power polyphonic Diverge voice panning scaled by Spread
            constexpr double kSqrt2 = 1.4142135623730950488;
            const double voicePanAngle = (voice.panPos * spread + 1.0) * (kPi * 0.25);
            const double vPanL = kSqrt2 * std::cos(voicePanAngle);
            const double vPanR = kSqrt2 * std::sin(voicePanAngle);

            const double amp = voice.envLevel * (0.45 + 0.55 * voice.velocity);
            sumL += filteredL * vPanL * amp;
            sumR += filteredR * vPanR * amp;
        }

        // Gentle Airwindows-style anti-denormal dither before bus compression
        if (std::abs(sumL) < 1.18e-23)
            sumL = static_cast<double>(fpdL) * 1.18e-17;
        if (std::abs(sumR) < 1.18e-23)
            sumR = static_cast<double>(fpdR) * 1.18e-17;

        // Signature NY PARALLEL Bus: Pure Downward 4:1 Parallel Compressor + Smile EQ + Texture Saturation
        double outSampleL = sumL;
        double outSampleR = sumR;

        if (nyParallel > 0.0005)
        {
            // 1. Pure downward 4:1 VCA parallel compressor (85 Hz SC HPF, 0 dBFS threshold, 20 ms attack, 160 ms release)
            //    Strictly downward (compGain <= 1.0): NO upward boost and NO brickwall limiting
            const double scL = sumL - nyScHpX1[0] + (1.0 - nyScHpR) * nyScHpY1[0];
            nyScHpX1[0] = sumL;
            nyScHpY1[0] = scL;
            const double scR = sumR - nyScHpX1[1] + (1.0 - nyScHpR) * nyScHpY1[1];
            nyScHpX1[1] = sumR;
            nyScHpY1[1] = scR;

            const double det = std::max(std::abs(scL), std::abs(scR));
            const double envCoef = (det > nyCompEnv) ? nyAttCoef : nyRelCoef;
            nyCompEnv += envCoef * (det - nyCompEnv);

            const double envDb = 20.0 * std::log10(std::max(nyCompEnv, 1.0e-5));
            constexpr double threshDb = 0.0;
            constexpr double slope = 0.75; // 4:1 ratio

            const double grDb = (envDb > threshDb) ? (slope * (envDb - threshDb)) : 0.0;

            const double compGain = std::pow(10.0, -grDb / 20.0);
            const double compL = sumL * compGain;
            const double compR = sumR * compGain;

            // 2. Classic NY "Smile" EQ on the parallel bus (55 Hz HPF + 140 Hz body + 750 Hz mid dip + 6.5 kHz air, unity-trimmed)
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
                return (hp + 0.65 * nyLowState[ch] - 0.32 * boxBand + 0.75 * airBand) * 0.68;
            };

            const double eqL = applySmile(compL, 0);
            const double eqR = applySmile(compR, 1);

            // 3. Envelope-normalized Bus Drive Saturation (Flavor + Bus Drive) — consistent crunch across 1 note or chords, level-matched
            const double busPeak = std::max(std::abs(eqL), std::abs(eqR));
            const double busEnvCoef = (busPeak > busDriveEnv) ? busEnvAtt : busEnvRel;
            busDriveEnv += busEnvCoef * (busPeak - busDriveEnv);
            const double normScale = std::clamp(0.65 / std::max(busDriveEnv, 0.04), 0.45, 5.0);
            const double texL = busDist[0].process(eqL * normScale, busFlavor, busDrive, 0.08 * busDrive, currentSampleRate) / normScale;
            const double texR = busDist[1].process(eqR * normScale, busFlavor, busDrive, -0.08 * busDrive, currentSampleRate) / normScale;

            // 4. Balanced NY Aux Send blend:
            //    0% -> 50%: untouched dry (1.0) + parallel NY return rising underneath (0.0 -> 0.85)
            //    50% -> 100%: dry fades out (1.0 -> 0.0) as NY return rises to full solo (0.85 -> 1.0)
            const double cleanWeight = (nyParallel <= 0.5)
                ? 1.0
                : (1.0 - (nyParallel - 0.5) * 2.0);
            const double nyWeight = (nyParallel <= 0.5)
                ? (nyParallel * 2.0 * 0.85)
                : (0.85 + (nyParallel - 0.5) * 2.0 * 0.15);
            outSampleL = sumL * cleanWeight + texL * nyWeight;
            outSampleR = sumR * cleanWeight + texR * nyWeight;
        }
        else
        {
            nyCompEnv *= (1.0 - nyRelCoef);
            busDriveEnv += busEnvRel * (0.04 - busDriveEnv);
            nyScHpX1.fill(0.0);
            nyScHpY1.fill(0.0);
            nyHpX1.fill(0.0);
            nyHpY1.fill(0.0);
            nyLowState.fill(0.0);
            nyMidState.fill(0.0);
            nyHighState.fill(0.0);
        }

        // THE ONLY LIMITER: Stereo-linked transparent brickwall peak limiter after NY mix, before Vol
        // Gain Red = 0.0 dB..24.0 dB lowers ceiling from 0.0 dBFS down to -24.0 dBFS (0 ms attack, 80 ms dB-domain release)
        const double outPeak = std::max(std::abs(outSampleL), std::abs(outSampleR));
        const double ceilingLin = std::pow(10.0, -gainRed / 20.0);
        const double targetGrDb = (outPeak > ceilingLin) ? (20.0 * std::log10(outPeak / ceilingLin)) : 0.0;
        if (targetGrDb > limiterGrDb)
            limiterGrDb = targetGrDb;
        else
            limiterGrDb *= limRelCoef;
        if (limiterGrDb < 1.0e-7)
            limiterGrDb = 0.0;
        const double limGain = std::pow(10.0, -limiterGrDb / 20.0);
        outSampleL *= limGain;
        outSampleR *= limGain;

        // Output Gain (Vol) straight to the DAW (NaN/Inf safety only)
        const double finalL = std::isfinite(outSampleL) ? (outSampleL * masterVol) : 0.0;
        const double finalR = std::isfinite(outSampleR) ? (outSampleR * masterVol) : 0.0;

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

    cutoffA = cutoffB;
    resoA = resoB;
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

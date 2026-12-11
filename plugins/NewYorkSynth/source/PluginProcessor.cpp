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
} // namespace

PluginProcessor::WestCoastFolderADAA::WestCoastFolderADAA() noexcept
{
    // Exact breakpoints from Surge XT sst-waveshapers/Wavefolders.h (DAFx-17 Virtual Analog Buchla 259)
    static constexpr std::array<double, pts> xi {
        -10.0, -2.0, -1.0919091909190919, -0.815881588158816, -0.5986598659865987,
        -0.3598359835983597, -0.11981198119811971, 0.11981198119811971, 0.3598359835983597,
        0.5986598659865987, 0.8158815881588157, 1.0919091909190919, 2.0, 10.0
    };
    static constexpr std::array<double, pts> yi {
        1.0, 0.9, -0.679765619488133, 0.5309659972270625, -0.6255506631744251,
        0.5991799179917987, -0.5990599059905986, 0.5990599059905986, -0.5991799179917987,
        0.6255506631744251, -0.5309659972270642, 0.679765619488133, -0.9, -1.0
    };
    xs = xi;
    ys = yi;
    slopes[pts - 1] = 0.0;
    intercepts[0] = -xs[0] * ys[0];
    for (size_t i = 0; i < static_cast<size_t>(pts - 1); ++i)
    {
        const double dx = xs[i + 1] - xs[i];
        slopes[i] = (ys[i + 1] - ys[i]) / dx;
        const double vLeft = slopes[i] * dx * dx * 0.5 + ys[i] * xs[i + 1] + intercepts[i];
        const double vRight = ys[i + 1] * xs[i + 1];
        intercepts[i + 1] = -vRight + vLeft;
    }
}

double PluginProcessor::WestCoastFolderADAA::process(double x) noexcept
{
    const double xc = std::clamp(x, -9.99, 9.99);
    size_t idx = static_cast<size_t>(pts - 2);
    for (size_t i = 0; i < static_cast<size_t>(pts - 1); ++i)
    {
        if (xc < xs[i + 1])
        {
            idx = i;
            break;
        }
    }
    const double ox = xc - xs[idx];
    const double f = slopes[idx] * ox + ys[idx];
    const double ad = ox * ox * slopes[idx] * 0.5 + ys[idx] * xc + intercepts[idx];
    const double dx = xc - xPrev;
    double out = f;
    if (initialized && std::abs(dx) > 1.0e-5)
        out = (ad - adPrev) / dx;
    xPrev = xc;
    adPrev = ad;
    initialized = true;
    return out;
}

double PluginProcessor::DistStage::process(double x, int type, double drive, double bias, double sampleRate) noexcept
{
    if (drive <= 0.0005)
    {
        prevIn = x;
        tubePrev = x;
        lataLast1 = x;
        lataLast2 = x;
        lataLast3 = x;
        lataLastOut = x;
        drHeld = x;
        drLastIn = x;
        drLastOut = x;
        drLastDry = x;
        return x;
    }

    const double d = std::clamp(drive, 0.0, 1.0);
    const double b = std::clamp(bias, -1.0, 1.0);
    const double overallscale = std::max(0.25, sampleRate / 44100.0);

    double shaped = x;

    switch (type)
    {
        case 0: // Tube: Airwindows Tube2 (asymmetric sharpen + powerfactor + slew hysteresis, NO ±1.0/±0.52 brickwall clamp)
        {
            const double iterations = 1.0 - d;
            const double powerfactor = (9.0 * iterations) + 1.0;
            const double asymPad = powerfactor;
            const double gainscaling = 1.0 / (powerfactor + 1.0);
            const double outputscaling = 1.0 + (1.0 / powerfactor);

            const double u = x * (1.0 + d * 2.0) + b * 0.45 * d;
            double core = std::clamp(u, -1.0, 1.0);
            const double over = u - core;

            core /= asymPad;
            double sharpen = -core;
            sharpen = (sharpen > 0.0) ? (1.0 + std::sqrt(sharpen)) : (1.0 - std::sqrt(-sharpen));
            core -= core * std::abs(core) * sharpen * 0.25;
            core *= asymPad;

            const double mag = std::pow(std::abs(core), powerfactor);
            const double factor = ((core >= 0.0) ? mag : -mag) * gainscaling;
            core = (core - factor) * outputscaling;

            double out = core + over * gainscaling;
            const double slew = tubePrev - out;
            tubePrev = out;
            const double sNorm = std::min(4.0, std::abs(slew));
            const double slewMod = (slew > 0.0) ? (1.0 + std::sqrt(sNorm) * 0.5) : (1.0 - std::sqrt(sNorm) * 0.5);
            const double slewCore = std::clamp(out, -1.0, 1.0);
            out -= slewCore * std::abs(slewCore) * slewMod * gainscaling;
            shaped = out;
            break;
        }

        case 1: // Tape: Airwindows ToTape5 (pow(1+d,3) drive + 3-tap iirMidRoller + Soften + HeadBump + sin tape curve, no brickwall clamp)
        {
            const double inputGain = std::pow(1.0 + d, 3.0);
            const double softenControl = d * d;
            const double tempRandy = 0.06 + (softenControl * 0.10);
            const double rollAmount = std::clamp((1.0 - (softenControl * 0.45)) / overallscale, 0.05, 0.99);
            const double headBumpControl = softenControl * softenControl;
            const double headBumpFreq = 0.044 / overallscale;

            tapeRng ^= tapeRng << 13;
            tapeRng ^= tapeRng >> 17;
            tapeRng ^= tapeRng << 5;
            const double randy = (static_cast<double>(tapeRng) / 4294967295.0) * tempRandy;
            const double invrandy = 1.0 - randy;
            const double halfRandy = randy * 0.5;

            double inSample = x * inputGain + b * 0.45 * d;
            double highsSample = 0.0;
            if (tapeFlip < 1 || tapeFlip > 3)
                tapeFlip = 1;
            const size_t fIdx = static_cast<size_t>(tapeFlip - 1);
            const size_t fNext = (fIdx + 1) % 3;
            const size_t fPrev = (fIdx + 2) % 3;

            midRoller[fIdx] = (midRoller[fIdx] * (1.0 - rollAmount)) + (inSample * rollAmount);
            midRoller[fIdx] = (invrandy * midRoller[fIdx]) + (halfRandy * midRoller[fNext]) + (halfRandy * midRoller[fPrev]);
            highsSample = inSample - midRoller[fIdx];

            // Negative-density Soften on HighsSample (ToTape5)
            double br = std::min(1.57079633, std::abs(highsSample) * 1.57079633);
            double sub = 1.0 - std::cos(br);
            if (highsSample < 0.0)
                sub = -sub;
            inSample -= sub;

            // ToTape5 sin bridge-rectifier tape curve without hard brickwall at pi/2
            const double absIn = std::abs(inSample);
            if (absIn <= 1.57079633)
            {
                const double s = std::sin(absIn);
                inSample = (inSample >= 0.0) ? s : -s;
            }
            else
            {
                const double excess = absIn - 1.57079633;
                const double s = 1.0 + excess * 0.12;
                inSample = (inSample >= 0.0) ? s : -s;
            }

            // ToTape5 cubic iirHeadBump
            headBump[fIdx] += inSample * 0.05;
            headBump[fIdx] -= headBump[fIdx] * headBump[fIdx] * headBump[fIdx] * headBumpFreq;
            headBump[fIdx] = (invrandy * headBump[fIdx]) + (halfRandy * headBump[fNext]) + (halfRandy * headBump[fPrev]);
            const double headBumpSum = headBump[0] + headBump[1] + headBump[2];
            tapeFlip = (tapeFlip % 3) + 1;

            shaped = inSample + headBumpSum * (headBumpControl * 0.35);
            break;
        }

        case 2: // Mech: Airwindows Slew2 (2x oversampled ATA slew distortion — clamps slew rate dv/dt, NEVER amplitude!)
        {
            const double ataOverall = 2.0 * overallscale;
            const double threshold = std::pow(1.0 - d * 0.88, 4.0) / ataOverall;
            const double threshUp = threshold * (b >= 0.0 ? 1.0 : (1.0 + 0.75 * b));
            const double threshDn = threshold * (b <= 0.0 ? 1.0 : (1.0 - 0.75 * b));
            constexpr double ataHighTweak = 0.0041;
            constexpr double ataDecay = 0.915965594177219;

            const double dry = x;
            const double halfDry = (x + lataLast1 + ((-lataLast2 + lataLast3) * ataHighTweak)) * 0.5;
            double halfWay = halfDry;
            lataLast3 = lataLast2;
            lataLast2 = lataLast1;
            lataLast1 = x;

            double clamp = halfWay - lataLastOut;
            if (clamp > threshUp)
                halfWay = lataLastOut + threshUp;
            else if (-clamp > threshDn)
                halfWay = lataLastOut - threshDn;
            lataLastOut = halfWay;

            lataC = halfWay - halfDry;
            if (lataFlip) { lataA *= ataDecay; lataB *= ataDecay; lataA += lataC; lataB -= lataC; lataC = lataA; }
            else          { lataB *= ataDecay; lataA *= ataDecay; lataB += lataC; lataA -= lataC; lataC = lataB; }
            const double halfDiff = lataC * ataDecay;
            lataFlip = !lataFlip;

            double cur = x;
            clamp = cur - lataLastOut;
            if (clamp > threshUp)
                cur = lataLastOut + threshUp;
            else if (-clamp > threshDn)
                cur = lataLastOut - threshDn;
            lataLastOut = cur;

            lataC = cur - dry;
            if (lataFlip) { lataA *= ataDecay; lataB *= ataDecay; lataA += lataC; lataB -= lataC; lataC = lataA; }
            else          { lataB *= ataDecay; lataA *= ataDecay; lataB += lataC; lataA -= lataC; lataC = lataB; }
            const double fullDiff = lataC * ataDecay;
            lataFlip = !lataFlip;

            shaped = dry + ((fullDiff + halfDiff + lataPrevDiff) / 0.734);
            lataPrevDiff = fullDiff * 0.5;
            break;
        }

        case 3: // Amp: Airwindows Drive (interleaved IIR highpass + iterative cubic glitch=0.60, NO ±1.0 brickwall clamp)
        {
            const double driveone = std::pow(d * 2.0, 2.0);
            const double iirAmount = std::clamp(0.005 / overallscale, 0.0, 0.5);
            double s = x + b * 0.35 * d;
            if (drvFlip)
            {
                drvIirA = (drvIirA * (1.0 - iirAmount)) + (s * iirAmount);
                s -= drvIirA;
            }
            else
            {
                drvIirB = (drvIirB * (1.0 - iirAmount)) + (s * iirAmount);
                s -= drvIirB;
            }
            drvFlip = !drvFlip;

            double core = std::clamp(s, -1.0, 1.0);
            const double over = s - core;
            constexpr double glitch = 0.60;
            double out = driveone;
            while (out > glitch)
            {
                out -= glitch;
                core -= (core * (std::abs(core) * glitch) * (std::abs(core) * glitch));
                core *= (1.0 + glitch);
            }
            core -= (core * (std::abs(core) * out) * (std::abs(core) * out));
            core *= (1.0 + out);
            shaped = core + over;
            break;
        }

        case 4: // Fold: Surge XT sst-waveshapers DAFx-17 Buchla 259 ADAA Wavefolder (exact unity entry at d->0, zero clamping)
        {
            const double inFold = x * (0.20 + d * 2.40) + b * 0.35 * d;
            shaped = buchlaFolder.process(inFold);
            break;
        }

        case 5: // FM: 2x oversampled trigonometric self-phase modulation (zero clamping)
        {
            const double midX = 0.5 * (prevIn + x);
            const double eps = 1.2 + d * 6.5;
            const double fb = d * 1.1;
            const double m1 = std::sin(eps * midX + fmState * fb + b * d);
            fmState = 0.5 * fmState + 0.5 * m1;
            const double m2 = std::sin(eps * x + fmState * fb + b * d);
            fmState = 0.5 * fmState + 0.5 * m2;
            shaped = x + d * m2;
            break;
        }

        case 6: // Bit: Airwindows DeRez2 (continuous rate/bit derez + soften + dry-transition + uLaw, NO ±1.0 clamp)
        default:
        {
            const double rateParam = 1.0 - d * 0.90;
            const double bitParam = 1.0 - d * 0.88;
            const double targetA = std::min(1.0, std::pow(rateParam, 3.0) + 0.0005) / overallscale;
            const double soften = (1.0 + std::min(1.0, std::pow(rateParam, 3.0) + 0.0005)) * 0.5;
            const double targetB = std::pow(1.0 - bitParam, 3.0) / 3.0;
            constexpr double hard = 0.65;

            drIncA = ((drIncA * 99.0) + targetA) / 100.0;
            drIncB = ((drIncB * 99.0) + targetB) / 100.0;

            drPos += drIncA;
            double outSample = drHeld;
            if (drPos > 1.0)
            {
                drPos -= 1.0;
                drHeld = (drLastIn * drPos) + (x * (1.0 - drPos));
                outSample = (outSample * (1.0 - soften)) + (drHeld * soften);
            }
            drLastIn = x;

            if (outSample != drLastOut)
            {
                const double tmp = outSample;
                outSample = (outSample * hard) + (drLastDry * (1.0 - hard));
                drLastOut = tmp;
            }
            else
            {
                drLastOut = outSample;
            }
            drLastDry = x;

            double biased = outSample + b * 0.45 * d;
            if (drIncB > 0.0005)
            {
                biased -= std::fmod(biased, drIncB);
            }
            shaped = biased;
            break;
        }
    }

    prevIn = x;

    // 9 Hz DC blocker only when Bias is active so zero-bias Distortion preserves waveform DC purity
    if (std::abs(b) > 0.0005)
    {
        const double r = 1.0 - std::exp(-kTwoPi * 9.0 / sampleRate);
        const double dcOut = shaped - dcX1 + (1.0 - r) * dcY1;
        dcX1 = shaped;
        dcY1 = dcOut;
        return dcOut;
    }

    dcX1 = shaped;
    dcY1 = shaped;
    return shaped;
}

void PluginProcessor::Pressure5Bus::process(double& L, double& R, double sampleRate) noexcept
{
    // Airwindows Pressure5 vari-mu compressor (WITHOUT ClipOnly2 safety limiter!)
    const double overallscale = std::max(0.25, sampleRate / 44100.0);
    constexpr double threshold = 1.0 - (0.65 * 0.95); // 0.3825
    constexpr double muMakeupGain = 1.0 / threshold;  // 2.614 into vari-mu stage
    double release = std::pow(1.28 - 0.50, 5.0) * 32768.0;
    const double fastest = std::sqrt(release) / overallscale;
    release /= overallscale;
    constexpr double mewinessRef = 0.55;

    double inL = L * muMakeupGain;
    double inR = R * muMakeupGain;
    const double inputSense = std::max(std::abs(inL), std::abs(inR));

    double mewiness = std::sin(mewinessRef);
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

void PluginProcessor::TptSvf::process(double v0, double cutoffHz, double resNorm, double drive, double sampleRate,
                                      double& lpOut, double& bpOut, double& hpOut) noexcept
{
    const double fc = std::clamp(cutoffHz, 20.0, 0.45 * sampleRate);
    const double g = std::tan(kPi * fc / sampleRate);
    const double k = std::max(0.03, 2.0 - 2.02 * std::clamp(resNorm, 0.0, 0.96));

    // Zavalishin TPT ZDF SVF: purely linear at Flt Drive = 0%, smooth internal OTA feedback/integrator saturation when driven
    if (drive <= 0.0005)
    {
        const double a1 = 1.0 / (1.0 + g * (g + k));
        const double a2 = g * a1;
        const double a3 = g * a2;
        const double v3 = v0 - ic2eq;
        const double v1 = a1 * ic1eq + a2 * v3;
        const double v2 = ic2eq + a2 * ic1eq + a3 * v3;
        ic1eq = 2.0 * v1 - ic1eq;
        ic2eq = 2.0 * v2 - ic2eq;
        lpOut = v2;
        bpOut = v1;
        hpOut = v0 - k * v1 - v2;
        return;
    }

    const double preGain = 1.0 + drive * 3.0;
    const double inDriven = v0 * preGain;
    const double satScale = drive * 0.75;
    auto softOta = [satScale](double u) noexcept
    {
        return std::tanh(u * satScale) / satScale;
    };

    const double a1 = 1.0 / (1.0 + g * (g + k));
    const double a2 = g * a1;
    const double a3 = g * a2;
    const double v3 = inDriven - ic2eq;
    double v1 = a1 * ic1eq + a2 * v3;
    double v2 = ic2eq + a2 * ic1eq + a3 * v3;

    // 2-step Zavalishin nonlinear feedback refinement so resonant peaks saturate inside the VCF loop
    for (int it = 0; it < 2; ++it)
    {
        const double hp = softOta(inDriven - k * softOta(v1) - v2);
        v1 = softOta(ic1eq + g * hp);
        v2 = ic2eq + g * v1;
    }

    ic1eq = 2.0 * v1 - ic1eq;
    ic2eq = 2.0 * v2 - ic2eq;

    lpOut = v2;
    bpOut = v1;
    hpOut = inDriven - k * v1 - v2;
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
    nyPressure.reset();
    nyHpX1.fill(0.0);
    nyHpY1.fill(0.0);
    nyLowState.fill(0.0);
    nyMidState.fill(0.0);
    nyHighState.fill(0.0);
    limiterGrDb = 0.0;

    for (int o = 0; o < numOscs; ++o)
    {
        const size_t idx = static_cast<size_t>(o);
        oscLevelA[idx] = static_cast<double>(oscParams[idx].level->get());
        oscDriveA[idx] = static_cast<double>(oscParams[idx].drive->get());
        oscBiasA[idx] = static_cast<double>(oscParams[idx].bias->get());
    }

    cutoffA = static_cast<double>(cutoffParam->get());
    resoA = static_cast<double>(resoParam->get());
    envAmtA = static_cast<double>(envAmtParam->get());
    fltDriveA = static_cast<double>(fltDriveParam->get());
    keyTrkA = static_cast<double>(keyTrkParam->get());
    sustainA = static_cast<double>(sustainParam->get());
    lfoRateA = static_cast<double>(lfoRateParam->get());
    lfoWarpA = static_cast<double>(lfoWarpParam->get());
    lfoToPitchA = static_cast<double>(lfoToPitchParam->get());
    lfoToCutoffA = static_cast<double>(lfoToCutoffParam->get());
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
    std::array<double, numOscs> oscLevelB {};
    std::array<int, numOscs> oscDistType {};
    std::array<double, numOscs> oscDriveB {};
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
        oscBiasB[idx] = static_cast<double>(oscParams[idx].bias->get());
    }

    const double cutoffB = static_cast<double>(cutoffParam->get());
    const double resoB = static_cast<double>(resoParam->get());
    const double envAmtB = static_cast<double>(envAmtParam->get());
    const double fltDriveB = static_cast<double>(fltDriveParam->get());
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
        const double keyTrk = keyTrkA + (keyTrkB - keyTrkA) * ramp;
        const double sustainLvl = sustainA + (sustainB - sustainA) * ramp;
        const double lfoInc = (lfoRateA + (lfoRateB - lfoRateA) * ramp) / currentSampleRate;
        const double lfoWarp = lfoWarpA + (lfoWarpB - lfoWarpA) * ramp;
        const double lfoToPitch = lfoToPitchA + (lfoToPitchB - lfoToPitchA) * ramp;
        const double lfoToCutoff = lfoToCutoffA + (lfoToCutoffB - lfoToCutoffA) * ramp;
        const double nyParallel = nyParallelA + (nyParallelB - nyParallelA) * ramp;
        const double busDrive = busDriveA + (busDriveB - busDriveA) * ramp;
        const double gainRed = gainRedA + (gainRedB - gainRedA) * ramp;
        const double spread = spreadA + (spreadB - spreadA) * ramp;
        const double masterVol = volGainA + (volGainB - volGainA) * ramp;

        // Global LFO with zero-DC symmetric FM/harmonic Warp (never pulls pitch/cutoff negative)
        lfoPhase += lfoInc;
        if (lfoPhase >= 1.0)
            lfoPhase -= 1.0;

        const double lfoTheta = kTwoPi * lfoPhase;
        double lfoVal = std::sin(lfoTheta);
        if (lfoWarp > 0.001)
        {
            const double warped = std::sin(lfoTheta + lfoWarp * 1.2 * std::sin(lfoTheta))
                                + lfoWarp * 0.35 * std::sin(3.0 * lfoTheta + lfoWarp * 1.5 * std::sin(lfoTheta));
            lfoVal = warped / (1.0 + lfoWarp * 0.28);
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
                const double curOscLevel = oscLevelA[idx] + (oscLevelB[idx] - oscLevelA[idx]) * ramp;
                if (curOscLevel <= 0.0005)
                    continue;

                const double curOscDrive = oscDriveA[idx] + (oscDriveB[idx] - oscDriveA[idx]) * ramp;
                const double curOscBias = oscBiasA[idx] + (oscBiasB[idx] - oscBiasA[idx]) * ramp;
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

                    case 1: // Exact PolyBLAMP Band-Limited Triangle (uniform amplitude across all frequencies)
                    {
                        double tri = (p < 0.5) ? (4.0 * p - 1.0) : (3.0 - 4.0 * p);
                        tri += 8.0 * polyBlamp(p, dt);
                        tri -= 8.0 * polyBlamp(std::fmod(p + 0.5, 1.0), dt);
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
                        oscSampleL -= polyBlep(std::fmod(p + (1.0 - pw), 1.0), dt);
                        oscSampleR = oscSampleL;
                        break;
                    }

                    case 4: // 7-Voice Detuned Stereo SuperSaw (constant-power Spread, staggered phases)
                    default:
                    {
                        static constexpr std::array<double, 6> kDetuneRatio { 0.9890, 1.0110, 0.9942, 1.0058, 0.9978, 1.0022 };
                        static constexpr std::array<double, 6> kPanSign { -1.0, 1.0, -0.68, 0.68, -0.35, 0.35 };
                        const double sCenter = (2.0 * p - 1.0) - polyBlep(p, dt);
                        double superL = 0.55 * sCenter;
                        double superR = 0.55 * sCenter;
                        double normSqL = 0.55 * 0.55;

                        for (size_t v = 0; v < 6; ++v)
                        {
                            const double dtV = std::clamp(dt * kDetuneRatio[v], 0.0, 0.45);
                            double& pv = voice.superPhases[idx][v];
                            pv += dtV;
                            if (pv >= 1.0)
                                pv -= 1.0;
                            const double sv = (2.0 * pv - 1.0) - polyBlep(pv, dtV);
                            const double theta = (kPanSign[v] * spread + 1.0) * (kPi * 0.25);
                            const double gL = std::cos(theta) * 0.52;
                            const double gR = std::sin(theta) * 0.52;
                            superL += sv * gL;
                            superR += sv * gR;
                            normSqL += gL * gL;
                        }
                        const double norm = 1.0 / std::sqrt(normSqL);
                        oscSampleL = superL * norm * 0.72;
                        oscSampleR = superR * norm * 0.72;
                        isStereoOsc = (spread > 0.0005);
                        break;
                    }
                }

                // Per-Oscillator Distortion Stage (before Filter!)
                oscSampleL = voice.oscDist[idx].process(oscSampleL, oscDistType[idx], curOscDrive, curOscBias, currentSampleRate) * curOscLevel;
                if (isStereoOsc)
                    oscSampleR = voice.oscDistR[idx].process(oscSampleR, oscDistType[idx], curOscDrive, curOscBias, currentSampleRate) * curOscLevel;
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

            const double preFltL = voiceL * 0.35;
            const double preFltR = voiceR * 0.35;

            // Key tracking + Env + Warped LFO filter modulation + stereo L/R filter Spread
            const double keyFactor = std::pow(voice.currentFreqHz / 261.63, keyTrk);
            const double envOct = voice.envLevel * envAmt * 5.0;
            const double modCutoff = cutoffBase * keyFactor * std::pow(2.0, envOct + lfoCutOctaves);
            const double cutSpreadFactor = (spread > 0.0005) ? std::pow(2.0, 0.14 * spread) : 1.0;
            const double maxFc = 0.44 * currentSampleRate;
            const double clampedCenter = std::clamp(modCutoff, 20.0, maxFc / cutSpreadFactor);
            const double modCutoffL = clampedCenter / cutSpreadFactor;
            const double modCutoffR = clampedCenter * cutSpreadFactor;

            double lp1L = 0.0, bp1L = 0.0, hp1L = 0.0;
            double lp1R = 0.0, bp1R = 0.0, hp1R = 0.0;
            voice.svf1L.process(preFltL, modCutoffL, reso, fltDrive, currentSampleRate, lp1L, bp1L, hp1L);
            voice.svf1R.process(preFltR, modCutoffR, reso, fltDrive, currentSampleRate, lp1R, bp1R, hp1R);

            double filteredL = lp1L;
            double filteredR = lp1R;
            if (fltMode == 0) // LP24: dual cascaded resonant stages
            {
                double lp2L = 0.0, bp2L = 0.0, hp2L = 0.0;
                double lp2R = 0.0, bp2R = 0.0, hp2R = 0.0;
                voice.svf2L.process(lp1L, modCutoffL, reso * 0.85, 0.0, currentSampleRate, lp2L, bp2L, hp2L);
                voice.svf2R.process(lp1R, modCutoffR, reso * 0.85, 0.0, currentSampleRate, lp2R, bp2R, hp2R);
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

            // Constant-power polyphonic Diverge voice panning scaled by Spread (no comb-filter allpass notches)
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

            const double texL = busDist[0].process(eqL, busFlavor, busDrive, 0.08 * busDrive, currentSampleRate);
            const double texR = busDist[1].process(eqR, busFlavor, busDrive, -0.08 * busDrive, currentSampleRate);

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

        // THE ONLY LIMITER: Stereo-linked transparent brickwall peak limiter after NY mix, before Vol
        // At 0.0 dB (gainRed < 0.05), the limiter is completely OFF/bypassed so the synth can clip freely.
        // Turning Gain Red below 0.0 dB (-0.1 dB .. -24.0 dB) engages limiting at that ceiling (0 ms attack, 80 ms release).
        double targetGrDb = 0.0;
        if (gainRed >= 0.05)
        {
            const double outPeak = std::max(std::abs(outSampleL), std::abs(outSampleR));
            const double ceilingLin = std::pow(10.0, -gainRed / 20.0);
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
            outSampleL *= limGain;
            outSampleR *= limGain;
        }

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

    oscLevelA = oscLevelB;
    oscDriveA = oscDriveB;
    oscBiasA = oscBiasB;
    cutoffA = cutoffB;
    resoA = resoB;
    envAmtA = envAmtB;
    fltDriveA = fltDriveB;
    keyTrkA = keyTrkB;
    sustainA = sustainB;
    lfoRateA = lfoRateB;
    lfoWarpA = lfoWarpB;
    lfoToPitchA = lfoToPitchB;
    lfoToCutoffA = lfoToCutoffB;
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

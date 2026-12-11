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

} // namespace

double PluginProcessor::DistStage::process(double x, int type, double drive, double sat, double bias, double sampleRate) noexcept
{
    const double d = std::clamp(drive, 0.0, 1.0);
    const double s = std::clamp(sat, 0.0, 1.0);
    const double b = std::clamp(bias, -1.0, 1.0);

    // Effective circuit intensity: Drive is primary, Saturation pushes the circuit deeper.
    // Kept separate from the wet mix so the Sat knob keeps reshaping the tone even when
    // the mix itself is already fully open — neither knob ever degrades into a level control.
    const double dEff = std::clamp(d + 0.5 * s, 0.0, 1.0);
    const double fmAmpCoef = 1.0 - std::exp(-1.0 / (0.020 * std::max(1.0, sampleRate)));
    // Lag/level trackers for the PM model read the raw model input (see case 5) so the
    // measured output trim below can never feed back into the shaping.
    fmLag += 0.30 * (x - fmLag);
    fmAmp2 += fmAmpCoef * (x * x - fmAmp2);   // ~20 ms mean-square level tracker for the PM model

    // Drive = circuit intensity, Saturation = wet amount of the shaped signal.
    // Both at zero = fully clean bypass. While the stage is active the model ALWAYS shapes:
    // neither knob is ever a plain gain stage, and nothing here is allowed to tame the distortion —
    // the only limiter in the plugin is Gain Red at the end of the chain.
    if (d <= 0.0005 && s <= 0.0005)
    {
        drivePk = 0.0;        // re-seed on the next active block
        driveInit = false;
        prevIn = x;
        jaHPrev = 0.0;
        return x;
    }

    // Drive the circuit at a usable level no matter where the oscillator Level knob is set.
    // Previously every model's saturation threshold was absolute, so a low oscillator Level
    // (or a quiet note) turned "Tube"/"Amp" into a linear boost and "Tape" into a filter:
    // the knobs were really level-dependent EQ, not distortion. The distortion now sees a
    // normalised signal and the exact gain is given back at the output, so the *texture*
    // changes while the oscillator Level still controls how loud the result is.
    // Peak follower with a long release: the circuit is always driven from a healthy level, so
    // a quiet oscillator Level still produces distortion instead of a linear boost. Release is
    // slow (~350 ms) so the gain does not pump with the waveform; the exact gain is undone at
    // the output, so the oscillator Level still sets the loudness.
    const double pkAbs = std::abs(x);
    if (! driveInit && pkAbs > 1.0e-9)
    {
        drivePk = pkAbs;
        driveInit = true;
    }
    const double pkAtt = 1.0 - std::exp(-1.0 / (0.004 * std::max(1.0, sampleRate)));
    const double pkRel = 1.0 - std::exp(-1.0 / (0.350 * std::max(1.0, sampleRate)));
    drivePk += ((pkAbs > drivePk) ? pkAtt : pkRel) * (pkAbs - drivePk);
    const double normIn = 0.40 / std::max(drivePk, 1.0e-6);
    const double preIn = std::clamp(x * normIn, -8.0, 8.0);

    // Input coupling capacitor HPF (~280 Hz) + supply sag envelope
    const double preR = 1.0 - std::exp(-kTwoPi * std::min(280.0, 0.35 * sampleRate) / sampleRate);
    const double preHp = preIn - preHpX1 + (1.0 - preR) * preHpY1;
    preHpX1 = preIn;
    preHpY1 = preHp;

    const double sagAtt = 1.0 - std::exp(-1.0 / (0.012 * sampleRate));
    const double sagRel = 1.0 - std::exp(-1.0 / (0.090 * sampleRate));
    const double absX = std::abs(preIn);
    envSag += ((absX > envSag) ? sagAtt : sagRel) * (absX - envSag);

    // Every model below is written against preIn (normalised); the rest of the chain gets
    // the level back through unNorm before the wet/dry blend.
    double shaped = preIn;

    switch (type)
    {
        case 0: // Tube: Two-stage Class-A 12AX7 triode with Miller RC + grid conduction bias excursion
        {
            // Real tube saturation depends on how hard the stage is *driven*, so Drive scales the
            // input into the triode. Before this the model only worked when the oscillator was
            // already hot: at a low oscillator level an "amp" turned into a linear boost
            // (measured: 2 % THD and +18 dB of gain at -40 dBFS input), which reads as "Tube
            // does nothing but change dB". Drive still raises the operating point, it is just no
            // longer the only thing that does.
            const double inDrive = preIn * (1.0 + dEff * 6.0);
            const double preHpD = preHp;   // preHp is the input HPF (~280 Hz), already scaled with preIn

            const double millerFc = std::min(1250.0 - dEff * 450.0, 0.42 * sampleRate);
            const double millerC = 1.0 - std::exp(-kTwoPi * millerFc / sampleRate);
            lpState += millerC * ((0.40 * inDrive + 0.60 * preHpD) - lpState);
            const double gridIn1 = (1.0 - 0.80 * dEff) * inDrive + (0.80 * dEff) * lpState;

            // Grid current charges coupling cap negative -> dynamic duty-cycle shift & even harmonics
            const double g1 = 1.2 + dEff * 2.8;
            const double v1Raw = gridIn1 * g1 + b * 0.90 - gridCapBias;
            if (v1Raw > 0.05)
            {
                const double ig = (v1Raw - 0.05) * (0.55 + 0.95 * dEff);
                const double chg = 1.0 - std::exp(-1.0 / (0.002 * sampleRate));
                gridCapBias += chg * (ig * 0.65 - gridCapBias);
            }
            else
            {
                const double rel = 1.0 - std::exp(-1.0 / (0.025 * sampleRate));
                gridCapBias *= (1.0 - rel);
            }
            gridCapBias = std::clamp(gridCapBias, -1.5, 2.0);

            const double vg1 = v1Raw - 0.42 * dEff;
            const double s1 = (vg1 >= 0.0)
                ? (vg1 / (1.0 + 0.40 * vg1))
                : (-0.48 * (1.0 - std::exp(std::max(-12.0, vg1 * (1.3 + 0.8 * dEff) / 0.48))));

            // Interstage coupling cap (~190 Hz) into Stage 2 inverting triode
            const double c2R = 1.0 - std::exp(-kTwoPi * std::min(190.0, 0.35 * sampleRate) / sampleRate);
            const double s1Ac = s1 - c2X1 + (1.0 - c2R) * c2Y1;
            c2X1 = s1;
            c2Y1 = s1Ac;

            const double vg2 = -s1Ac * (1.45 + dEff * 2.4) - 0.25 * dEff + b * 0.35;
            const double s2 = (vg2 >= 0.0)
                ? (vg2 / (1.0 + 0.25 * vg2) + 0.15 * vg2)
                : (-0.65 * (1.0 - std::exp(std::max(-12.0, vg2 * 1.40 / 0.65))) + 0.12 * vg2);

            shaped = -s2 * (2.10 + 0.75 * dEff) / (1.0 + dEff * 6.0);
            break;
        }

        case 1: // Tape: record drive -> magnetic memory (compression) -> head bump -> HF loss
        {
            // The previous version was not tape at all: its Jiles-Atherton "hysteresis" reset H to
            // the input every sample (so M followed H with no memory), and the slew limiter that
            // did the shaping was a hard 360 Hz filter at 44.1 kHz. Net sound: a muffled volume
            // trim (measured 12-19 % THD at every setting, and -12 dB at a normal oscillator
            // level). A tape machine's character comes from its *memory* compressing the signal
            // while the record head drives the tape, plus the replay head bump; there is no
            // brickwall filter in a good machine.
            const double driven = preIn * (1.0 + dEff * 14.0);

            // Magnetic memory: fast-attack / slow-release envelope, asymmetric like a real
            // machine, riding the gain down while the tape is charged.
            const double absD = std::abs(driven);
            const double att = 1.0 - std::exp(-1.0 / (0.002 * sampleRate));
            const double rel = 1.0 - std::exp(-1.0 / (0.120 * sampleRate));
            envSag += ((absD > envSag) ? att : rel) * (absD - envSag);
            // compress against the *unpushed* reference, so the makeup is level-independent
            const double rider = (1.0 + envSag * 3.0 * dEff) / (1.0 + envSag * (1.5 + 2.5 * dEff));

            // Soft magnetic saturation (tanh), with the tape's own lag keeping the loop alive.
            jaM += 0.35 * (std::tanh(driven * (1.0 + dEff * 1.2)) - jaM);
            const double body = jaM * rider;

            // Replay head: 110 Hz bump (the classic tape bump) + gentle HF loss, back to unity.
            const double lpC = 1.0 - std::exp(-kTwoPi * std::min(9500.0, 0.42 * sampleRate) / sampleRate);
            cabLp += lpC * (body - cabLp);
            const double g = std::tan(kPi * std::min(110.0, 0.35 * sampleRate) / sampleRate);
            constexpr double kBump = 0.70;
            const double a1 = 1.0 / (1.0 + g * (g + kBump));
            const double a2 = g * a1;
            const double a3 = g * a2;
            const double v3 = cabLp - svfIc2;
            const double bumpBp = a1 * svfIc1 + a2 * v3;
            const double bumpLp = svfIc2 + a2 * svfIc1 + a3 * v3;
            svfIc1 = 2.0 * bumpBp - svfIc1;
            svfIc2 = 2.0 * bumpLp - svfIc2;

            // input normalisation is removed at the end of the stage, so tape only undoes its
            // own record push: Drive raises the level into the tape, the replay level stays unity
            // Unity replay level: Drive changes how hard the tape is hit, not how loud it plays.
            shaped = (cabLp + 0.45 * bumpBp) * 1.15;
            break;
        }

        case 2: // Mech: gear/spring rattle -> crossover deadzone -> edge-triggered chatter
        {
            // The deadzone used to be absolute (0.10..0.92), so below that level "Mech" passed
            // the signal untouched (measured: 0.2 % THD, +14..+18 dB of nothing) — the exact
            // "does nothing" complaint. A real mechanical stage still rattles quietly: the floor
            // is now relative to the (normalised) drive, and the edge detector sees preIn.
            const double sloped = 0.25 * preIn + 0.75 * preHp;
            const double edge = std::min(3.5, std::abs(preIn - prevIn));

            // Damped physical spring/gear resonator struck by waveform transitions
            const double omega = kTwoPi * std::min(360.0 + dEff * 880.0, 0.35 * sampleRate) / sampleRate;
            springVel += edge * omega * (0.45 + 0.90 * dEff) * (preIn >= prevIn ? 1.0 : -1.0);
            springVel -= omega * omega * springPos;
            springVel *= std::clamp(1.0 - (45.0 + (1.0 - dEff) * 140.0) / sampleRate, 0.75, 0.9995);
            springPos = std::clamp(springPos + springVel, -3.5, 3.5);

            rattlePhase += (35.0 + dEff * 125.0) / sampleRate;
            if (rattlePhase >= 1.0)
                rattlePhase -= 1.0;
            const double am = 0.65 + 0.35 * std::sin(kTwoPi * rattlePhase);

            // Relative deadzone, capped: it must always bite into the waveform, but a deadzone
            // wider than the signal leaves nothing to distort (measured: Mech fell to 1.4 % THD
            // at full Drive, quieter and cleaner the harder it was pushed).
            const double thresh = 0.03 + dEff * 0.17;
            const double biased = sloped + b * 0.55;
            double dz = 0.0;
            if (biased > thresh)
                dz = biased - thresh;
            else if (biased < -thresh)
                dz = biased + thresh;

            // The struck spring keeps ringing: excite it harder with Drive so the chattern does
            // not die out while the deadzone is widest.
            const double gain = 1.0 + dEff * 2.2;
            shaped = (dz * gain * am) + springPos * (0.55 + 1.30 * dEff);
            break;
        }

        case 3: // Amp: Cascaded 12AX7 Triodes + Interstage FMV Tone Stack + 900 Hz Mid-Push + 4x12 Cab
        {
            const double ampHpR = 1.0 - std::exp(-kTwoPi * std::min(150.0, 0.35 * sampleRate) / sampleRate);
            const double ampIn = preIn - c2X1 + (1.0 - ampHpR) * c2Y1;
            c2X1 = preIn;
            c2Y1 = ampIn;

            const double g1 = 1.4 + dEff * 5.5;
            const double v1 = ampIn * g1 + b * 0.70 - envSag * 0.28 * dEff;
            const double s1 = (v1 >= 0.0) ? (v1 / (1.0 + 0.55 * v1) + 0.12 * v1) : (std::tanh(v1 * 1.1) + 0.10 * v1);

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
                                 + (1.30 + 0.90 * dEff) * highBand
                                 + (0.85 + 1.15 * dEff) * svfBp;

            const double g2 = 1.5 + dEff * 5.0;
            const double v2 = toneOut * g2 - b * 0.35;
            const double s2 = (v2 >= 0.0) ? (std::tanh(v2) + 0.15 * v2) : (v2 / (1.0 - 0.65 * v2));

            const double cabC = 1.0 - std::exp(-kTwoPi * std::min(3500.0, 0.42 * sampleRate) / sampleRate);
            const double cabMidC = 1.0 - std::exp(-kTwoPi * std::min(1250.0, 0.42 * sampleRate) / sampleRate);
            cabLp += cabC * (s2 - cabLp);
            cabMid += cabMidC * (cabLp - cabMid);
            shaped = (0.78 * cabLp + (0.50 + 0.50 * dEff) * (cabLp - cabMid)) * (1.35 + 0.40 * dEff);
            break;
        }

        case 4: // Fold: multi-stage West-Coast wavefolder (pre-tilted so Pulse folds across full cycle)
        {
            // RMS-normalised fold: sin() wavefolder output is ~constant whatever the input, so
            // the model used to be +10 dB on quiet signals and -9 dB on a full-level chord.
            // Scaling the input into it (and its output) keeps the fold texture while the level
            // tracks the player. Fold count still rises with Drive.
            const double sloped = 0.65 * preIn + 0.35 * preHp;
            const double foldGain = 1.0 + dEff * 24.0;
            const double norm = 1.0 / (1.0 + 1.6 * std::abs(sloped));
            const double v = (sloped * foldGain * norm) + b * 2.2;
            shaped = std::sin(v * 1.55) * std::max(0.80, std::min(3.2, 2.6 * std::abs(sloped) + 0.35));
            break;
        }

        case 5: // FM: level-tracked phase modulation (self PM of the operator)
        {
            // Two things used to go wrong here: feeding sin() back into its own phase argument
            // locks the operator onto a DC rail, and a PM index that multiplies the *input
            // amplitude* makes quiet notes ~20 dB quieter the harder you drive it.
            // This form normalises the signal by its own ~20 ms level, modulates the phase of a
            // full-swing operator and re-applies the tracked level, so the growl tracks the
            // performance: unity at Drive 0, denser as Drive rises, never a hole.
            const double depthRamp = std::min(1.0, dEff * 10.0);
            // preIn is already at the circuit's working level (the top of this function normalises
            // it), so the PM index works directly off it: no second normalisation, otherwise the
            // model's level swings 29 dB between a loud and a quiet note.
            const double pmIndex = 0.318 + dEff * 5.7;   // 0.318 = unity small-signal slope (1/pi)
            const double mod = std::sin(kPi * pmIndex * (preIn + 0.55 * dEff * fmLag));
            const double swing = std::min(4.0, 1.0 / std::max(std::abs(preIn), 1.0e-3));
            shaped = preIn + depthRamp * (mod * std::min(swing, 1.0 + dEff * 3.0) - preIn);
            break;
        }

        case 6: // Bit: sample-rate decimation + bit steps (never collapses to silence)
        default:
        {
            const double stepSamples = 1.0 + dEff * dEff * 48.0 * (sampleRate / 44100.0);
            holdCounter += 1.0;
            if (holdCounter >= stepSamples)
            {
                holdCounter -= stepSamples;
                // 1.25 levels is the coarse floor: at full drive the held value is still the
                // signal's sign/sub-step, not a rounded-down zero (it used to fade to silence).
                // A bit crusher that mutes quiet material at full crush is correct; it must not
                // mute a normal-level note, which 1.5 levels did below -14 dBFS input.
                // The crusher works on the (normalised) signal, so the step count is chosen to
                // stay below full scale at every Drive: it used to round quiet input straight to
                // zero at mid Drive, which read as "Bit sometimes does nothing".
                const double levels = 2.0 + (1.0 - dEff) * 30.0;
                const double biased = preIn + b * 0.65;
                const double rect = biased + std::abs(b) * 0.55 * (std::abs(biased) - biased);
                holdSample = std::round(rect * levels) / levels;
            }
            shaped = holdSample;
            break;
        }
    }

    prevIn = preIn;   // normalised, so the models' edge detectors compare like with like

    // Every circuit model above is deliberately asymmetric (grid conduction, hysteresis, diode
    // rectification, wavefold offset), so each one carries its own DC/bias. DC is not level:
    // remove it from the shaped signal before calibrating level, otherwise a mode's static
    // offset leaks into the fader as a fake "gain" and the speaker center shifts with Drive.
    const double shapeR = 1.0 - std::exp(-kTwoPi * 9.0 / sampleRate);
    const double shapedAc = shaped - shapeDcX1 + (1.0 - shapeR) * shapeDcY1;
    shapeDcX1 = shaped;
    shapeDcY1 = shapedAc;

    // Undo the input normalisation so the oscillator Level knob still sets how loud this
    // oscillator is. The distortion already happened at the normalised level above.
    const double unNorm = 1.0 / normIn;

    // Output calibration: seven different circuits will always have different gain for the same
    // knobs (Amp at +30 dB, Tape at -13 dB before this), which turns Drive into a mode-dependent
    // volume knob and makes patches vanish or clip depending on the model. These are static
    // trims measured from the models below, interpolated over Drive. They are level-only:
    // the harmonic character of every model is untouched, and there is no clamp, compression
    // or limiting here. Gain Red remains the single limiter at the end of the chain.
    static constexpr double kTrimDb[7][5] = {
        { -2.38,  -5.33,  -5.23,  -4.69,  -4.55 }, // Tube
        { -0.96,  -4.85,  -7.81,  -9.27, -10.21 }, // Tape
        { +2.03,  +4.12,  +8.70, +10.36,  +7.98 }, // Mech
        { +2.24,  -6.31, -11.91, -14.75, -17.30 }, // Amp
        { -3.87,  -7.98,  -8.18,  -5.57,  -8.81 }, // Fold
        { -4.79, -12.44, -15.73, -17.01, -18.36 }, // FM
        { -0.01,  +0.07,  -0.07,  -0.40,  -0.72 }, // Bit
    };
    const int mode = (type >= 0 && type <= 6) ? type : 6;
    const double trimPos = std::clamp(dEff, 0.0, 1.0) * 4.0;
    const int trimIdx = std::min(3, static_cast<int>(trimPos));
    const double trimFrac = trimPos - trimIdx;
    const double trimDb = kTrimDb[mode][trimIdx] + trimFrac * (kTrimDb[mode][trimIdx + 1] - kTrimDb[mode][trimIdx]);
    const double shapedCal = shapedAc * unNorm * std::pow(10.0, trimDb / 20.0);

    // Wet mix: Drive opens the mix (as it always did), Saturation adds its own wet amount.
    const double blend = std::clamp(d * 3.5 + s * 1.5, 0.0, 1.0);
    const double blended = x + blend * (shapedCal - x);

    // DC blocker (~9 Hz), ALWAYS active while the stage is, and applied to the FINAL signal:
    // asymmetric triode curves and Pulse waves shift the speaker center otherwise, and the dry
    // part of the mix carries that DC too. This removes 0 Hz only — it never touches the
    // distortion itself (it is a DC blocker, not a limiter).
    const double r = 1.0 - std::exp(-kTwoPi * 9.0 / sampleRate);
    const double dcOut = blended - dcX1 + (1.0 - r) * dcY1;
    dcX1 = blended;
    dcY1 = dcOut;
    return dcOut;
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

    // Flt Drive: real saturation into the ZDF SVF. The pre-gain pushes the signal into a
    // soft clipper and the post-gain restores unity small-signal slope, so the knob adds
    // harmonics and level-dependent squash instead of being a +17.6 dB volume boost
    // (that is what it measured before). At 0% the filter is completely clean.
    const double preGain = 1.0 + drive * 6.0;
    const double postGain = 0.55 + 0.45 * (1.0 / preGain);
    // The clipper's saturation gain cancels its own level loss: same drive into the nonlinearity
    // (real harmonics), unity level out (measured +5..+6 dB at full Flt Drive before).
    const double push = 1.0 + drive * 2.0;
    const double drivenIn = (drive > 0.001)
        ? (postGain / push) * ((v0 * preGain * push) / (1.0 + 0.40 * std::abs(v0 * preGain * push)))
        : v0;

    const double a1 = 1.0 / (1.0 + g * (g + k));
    const double a2 = g * a1;
    const double a3 = g * a2;

    const double v3 = drivenIn - ic2eq;
    const double v1 = a1 * ic1eq + a2 * v3;
    const double v2 = ic2eq + a2 * ic1eq + a3 * v3;

    // Drive-dependent state squash: the harder the filter is driven, the more the resonance
    // self-limits like an analog stage — this is part of the drive sound, not an output limiter.
    if (drive > 0.001)
    {
        const double rawIc1 = 2.0 * v1 - ic1eq;
        ic1eq = rawIc1 / (1.0 + 0.18 * drive * std::abs(rawIc1));
    }
    else
    {
        ic1eq = std::clamp(2.0 * v1 - ic1eq, -100.0, 100.0);
    }
    ic2eq = std::clamp(2.0 * v2 - ic2eq, -100.0, 100.0);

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
        // Gain Red is the plugin's only limiter and it is ON by default: new patches should not
        // be able to blow the DAW's input. 0.0 dB = bypass (for people who limit in the mixer);
        // the default -1.0 dB is the safety catch. There is no hidden clamp anywhere else.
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
    nyPressure.reset();
    nyHpX1.fill(0.0);
    nyHpY1.fill(0.0);
    nyLowState.fill(0.0);
    nyMidState.fill(0.0);
    nyHighState.fill(0.0);
    limiterGrDb = 0.0;
    outDcX1.fill(0.0);
    outDcY1.fill(0.0);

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

    // Per-voice summing trim (see the amp comment in the voice loop).
    constexpr double kVoiceSumTrim = 0.36;
    constexpr double kVoiceFltTrim = 0.21;   // pre-filter voice level (was 0.35)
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
        const double lfoRate = lfoRateA + (lfoRateB - lfoRateA) * ramp;
        // LFO Rate 0 = fully off: hold a static neutral value so the note is a plain ADSR note.
        const double lfoInc = (lfoRate > 0.0005) ? lfoRate / currentSampleRate : 0.0;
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
        // LFO off = 0 (not a static 0.05 Hz sine swinging the filter/pitch forever).
        lfoVal = (lfoRate > 0.0005) ? lfoVal : 0.0;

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
                const double curOscSat = oscSatA[idx] + (oscSatB[idx] - oscSatA[idx]) * ramp;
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

                // Per-Oscillator Drive & Saturation Stage (before Filter!)
                oscSampleL = voice.oscDist[idx].process(oscSampleL, oscDistType[idx], curOscDrive, curOscSat, curOscBias, currentSampleRate) * curOscLevel;
                if (isStereoOsc)
                    oscSampleR = voice.oscDistR[idx].process(oscSampleR, oscDistType[idx], curOscDrive, curOscSat, curOscBias, currentSampleRate) * curOscLevel;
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

            const double preFltL = voiceL * kVoiceFltTrim;
            const double preFltR = voiceR * kVoiceFltTrim;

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

            // 8-voice summing headroom. Each of the three distortion strips is unity-calibrated
            // now, so at the old voice level a 4-note chord already ran into the 0 dBFS rail and
            // an 8-note chord was a square wave. One voice peaks around -6 dBFS, a full
            // polyphonic chord stays inside 0 dBFS, and the user's Vol (up to +12 dB) is how
            // you push the output hot — Gain Red is still the only limiter.
            const double amp = voice.envLevel * (0.45 + 0.55 * voice.velocity) * kVoiceSumTrim;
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
            // Interpolate the bound-free Airwindows Pressure5 in its actual operating range.
            // muMakeupGain is 1/0.3825 = +8.3 dB of built-in makeup, so Pressure5 used to hand
            // back >8 dB louder than it was fed whenever it was audible at all.
            double nyL = sumL * 0.40;
            double nyR = sumR * 0.40;
            nyPressure.process(nyL, nyR, currentSampleRate);

            // Classic NY "Smile" EQ on the parallel bus (55 Hz HPF + 140 Hz body + 750 Hz mid dip + 6.5 kHz air).
            // Trimmed so the EQ alone is roughly unity: it feeds an audible parallel return now,
            // so an always-on +4..+6 dB tilt would just be unlabelled makeup gain.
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
                return 0.68 * (hp + 0.55 * nyLowState[ch] - 0.25 * boxBand + 0.65 * airBand);
            };

            const double eqL = applySmile(nyL, 0);
            const double eqR = applySmile(nyR, 1);

            const double texL = busDist[0].process(eqL, busFlavor, busDrive, busDrive, 0.08 * busDrive, currentSampleRate);
            const double texR = busDist[1].process(eqR, busFlavor, busDrive, busDrive, -0.08 * busDrive, currentSampleRate);

            // True New York Parallel: dry stays untouched, the NY return sits underneath it.
            // The return is scaled 0 -> 0.55 under the dry signal (it used to be a full 0 -> 1.0
            // *added on top*, which made the compressor itself the loudest thing in the patch);
            // above 50% the dry fades out so 100% = soloed NY return.
            const double dryWeight = (nyParallel <= 0.5) ? 1.0 : (1.0 - (nyParallel - 0.5) * 2.0);
            const double nyWeight = (nyParallel <= 0.5) ? (nyParallel * 1.1) : 1.0;
            outSampleL = sumL * dryWeight + nyWeight * texL;
            outSampleR = sumR * dryWeight + nyWeight * texR;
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

        // Final DC blocker (~5 Hz, stereo): the osc stack itself is asymmetric (a saw plus its
        // own octave starts phase-locked on every note), and no speaker should ever see offset.
        // 5 Hz is far below anything this synth produces, so it is an offset killer, not a filter.
        const double outDcR = 1.0 - std::exp(-kTwoPi * 5.0 / currentSampleRate);
        const double dcL = outSampleL - outDcX1[0] + (1.0 - outDcR) * outDcY1[0];
        outDcX1[0] = outSampleL;
        outDcY1[0] = dcL;
        const double dcR = outSampleR - outDcX1[1] + (1.0 - outDcR) * outDcY1[1];
        outDcX1[1] = outSampleR;
        outDcY1[1] = dcR;

        // Output Gain (Vol) then Gain Red, which is the LAST stage before the DAW (NaN/Inf safety only)
        double finalL = std::isfinite(dcL) ? (dcL * masterVol) : 0.0;
        double finalR = std::isfinite(dcR) ? (dcR * masterVol) : 0.0;

        // Gain Red runs after Vol on purpose: before this it protected the *internal* level and a
        // positive Vol could still slam the DAW input. At 0.0 dB it is a true bypass (no clamp);
        // above 0 dB it limits at -gainRed dBFS with an instant attack and 80 ms release.
        double targetGrDb = 0.0;
        if (gainRed >= 0.05)
        {
            const double outPeak = std::max(std::abs(finalL), std::abs(finalR));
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
            finalL *= limGain;
            finalR *= limGain;
        }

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

#include "PluginProcessor.h"
#include "BasePluginEditor.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <memory>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kButterworthQ = 0.70710678118654752440; // 1 / sqrt(2)
constexpr double kAlphaPerT60 = 6.90775527898213705205;  // 3 * ln(10): amplitude -60 dB
constexpr double kRampSeconds = 0.02;
constexpr int kControlInterval = 16;

constexpr double kBridgeDelayMsL = 13.7;
constexpr double kBridgeDelayMsR = 17.3;
constexpr double kMaxBridgeDelayMs = 30.0;
constexpr double kMaxBridgeFeedback = 0.45;
constexpr double kBridgeLoopAtten = 0.55; // total round-trip loop gain <= 0.2475 << 1.0
constexpr double kBridgeSoftCeiling = 0.8;
constexpr double kBridgeLpHz = 2500.0;
constexpr double kDcBlockHz = 15.0;

constexpr double kBankScale = 0.25;      // 1 / sqrt(16 modes)
constexpr double kMaxModeOut = 0.14;     // per-mode radial ceiling in physical output units
constexpr double kHalfModeOut = 0.5 * kMaxModeOut;
constexpr double kInputHardLimit = 8.0;  // hostile finite input guard (+18 dBFS)

// Free-free Euler-Bernoulli beam (beta_n / beta_1)^2, roots of cos(b)*cosh(b) = 1
constexpr std::array<double, 16> kBarRatios {
    1.000000, 2.756539, 5.403918, 8.932950,
    13.344287, 18.637888, 24.813756, 31.871891,
    39.812293, 48.634962, 58.339898, 68.927100,
    80.396570, 92.748306, 105.982309, 120.098579
};

// Measured true-harmonic church bell / carillon partials (Rossing & Perrin 1987, Lehr 1986)
constexpr std::array<double, 16> kBellRatios {
    0.500, 1.000, 1.200, 1.500, 2.000, 2.500, 2.998, 3.300,
    4.000, 4.200, 5.400, 6.200, 6.800, 8.000, 9.200, 10.400
};

// Tibetan singing bowl upper shell ratios (morph target for Bell via Structure)
constexpr std::array<double, 16> kBowlRatios {
    0.500, 1.000, 2.700, 2.712, 5.400, 5.424, 8.900, 8.935,
    13.200, 13.260, 18.400, 18.490, 24.500, 24.620, 31.500, 31.650
};

// Clamped circular membrane: sorted zeros j(m,n) / j(0,1) of Bessel J_m(x)
constexpr std::array<double, 16> kDrumRatios {
    1.000000, 1.593341, 2.135549, 2.295417,
    2.653066, 2.917295, 3.155465, 3.500147,
    3.598485, 3.647451, 4.058932, 4.131738,
    4.230439, 4.601045, 4.610052, 4.831885
};

// Simply-supported rectangular Kirchhoff plate indices (m, n)
constexpr std::array<int, 16> kPlateM { 1, 1, 2, 2, 1, 3, 2, 3, 1, 4, 3, 2, 4, 4, 3, 5 };
constexpr std::array<int, 16> kPlateN { 1, 2, 1, 2, 3, 1, 3, 2, 4, 1, 3, 4, 2, 3, 4, 1 };

// Just-intonation chord voicings (open fifths/octaves -> extended maj9 / min9 choir)
constexpr std::array<double, 16> kChordOpen {
    0.500, 0.750, 1.000, 1.500, 2.000, 2.500, 3.000, 4.000,
    4.500, 5.000, 6.000, 7.500, 8.000, 9.000, 10.000, 12.000
};
constexpr std::array<double, 16> kChordMinor9 {
    0.500, 0.750, 1.000, 1.200, 1.500, 1.800, 2.000, 2.250,
    2.400, 3.000, 3.600, 4.000, 4.500, 4.800, 6.000, 7.200
};

const juce::StringArray kBodyChoices { "String", "Bar", "Bell", "Drum", "Plate", "Chord" };
const char* const kNoteNames[12] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

// Bitwise exponent check (safe under /fp:fast): rejects NaN and Inf only (safe for Hz/sampleRate)
inline bool isFiniteFast(double x) noexcept
{
    return (std::bit_cast<std::uint64_t>(x) & std::uint64_t { 0x7ff0000000000000 })
         < std::uint64_t { 0x7ff0000000000000 };
}

// Bitwise exponent check (safe under /fp:fast): rejects NaN, Inf, and |x| >= 128 (for audio state)
inline bool isSane(double x) noexcept
{
    return (std::bit_cast<std::uint64_t>(x) & std::uint64_t { 0x7ff0000000000000 })
         < std::uint64_t { 0x4060000000000000 };
}

inline double sanitizeInput(double x) noexcept
{
    if (! isSane(x))
        return 0.0;
    return juce::jlimit(-kInputHardLimit, kInputHardLimit, x);
}

inline double softClipBridge(double x) noexcept
{
    if (! isSane(x))
        return 0.0;
    return kBridgeSoftCeiling * std::tanh(x / kBridgeSoftCeiling);
}

inline double safetyGuard(double x) noexcept
{
    if (! isSane(x))
        return 0.0;
    return juce::jlimit(-2.0, 2.0, x);
}

inline double midiToHz(double midiNote) noexcept
{
    return 440.0 * std::exp2((midiNote - 69.0) / 12.0);
}

inline double dbToLinearExact(double db) noexcept
{
    if (std::abs(db) < 1.0e-6)
        return 1.0;
    return juce::Decibels::decibelsToGain(db);
}

inline double computeModeRatio(int bodyIndex, int modeIndex, double structure) noexcept
{
    const auto idx = static_cast<size_t>(modeIndex);
    const double n = static_cast<double>(modeIndex + 1);
    const double s = juce::jlimit(0.0, 1.0, structure);

    switch (bodyIndex)
    {
        case 0: // String -> pinned-pinned stiff Euler-Bernoulli beam
        {
            const double b = s * s * 0.25;
            return n * std::sqrt((1.0 - b) + b * n * n);
        }
        case 1: // Free-free bar (marimba undercut <-> stiff metallic beam)
            return std::pow(kBarRatios[idx], 0.85 + 0.25 * s);
        case 2: // Church bell <-> singing bowl shell
            return kBellRatios[idx] + s * (kBowlRatios[idx] - kBellRatios[idx]);
        case 3: // Clamped circular membrane (Bessel zeros), slight tension bend
            return std::pow(kDrumRatios[idx], 1.0 + 0.18 * (s - 0.15));
        case 4: // Simply-supported rectangular Kirchhoff plate, aspect ratio a in [1.0, 2.4]
        {
            const double aspect = 1.0 + 1.4 * s;
            const double invA2 = 1.0 / (aspect * aspect);
            const double m = static_cast<double>(kPlateM[idx]);
            const double p = static_cast<double>(kPlateN[idx]);
            return (m * m + p * p * invA2) / (1.0 + invA2);
        }
        case 5: // Sympathetic just-intonation chord choir
        default:
            return kChordOpen[idx] + s * (kChordMinor9[idx] - kChordOpen[idx]);
    }
}

inline double computeModeWeight(int bodyIndex, int modeIndex, double position) noexcept
{
    const double pos = 0.04 + 0.92 * juce::jlimit(0.0, 1.0, position);
    const double n = static_cast<double>(modeIndex + 1);
    // Physical node-line spatial coupling |sin(n * pi * x_s)|
    const double spatial = 0.25 + 0.75 * std::abs(std::sin(n * kPi * pos));
    double tilt = 1.0 / std::pow(n, 0.45);
    if (bodyIndex == 2) // Bell: emphasize Hum/Prime/Tierce/Quint/Nominal
        tilt = (modeIndex < 5) ? 1.0 : 0.72 / std::pow(n - 3.0, 0.55);
    else if (bodyIndex == 5) // Chord: gentler harmonic balance across voices
        tilt = 1.0 / std::pow(n, 0.30);
    return spatial * tilt;
}

inline juce::String formatFreq(float hz)
{
    if (hz >= 1000.0f)
        return juce::String(hz / 1000.0f, 1) + " kHz";
    return juce::String(juce::roundToInt(hz)) + " Hz";
}
} // namespace

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    const auto pctAttrs = juce::AudioParameterFloatAttributes()
        .withLabel(" %")
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(juce::roundToInt(v * 100.0f)) + "%";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto t = text.trim();
            return t.endsWithChar('%') ? t.dropLastCharacters(1).trim().getFloatValue() / 100.0f
                                       : t.getFloatValue();
        });

    const auto widthAttrs = juce::AudioParameterFloatAttributes()
        .withLabel(" %")
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(juce::roundToInt(v * 100.0f)) + "%";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto t = text.trim();
            return t.endsWithChar('%') ? t.dropLastCharacters(1).trim().getFloatValue() / 100.0f
                                       : t.getFloatValue();
        });

    const auto dbAttrs = juce::AudioParameterFloatAttributes()
        .withLabel(" dB")
        .withStringFromValueFunction([](float v, int)
        {
            return (v > 0.05f ? "+" : "") + juce::String(v, 1) + " dB";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });

    const auto freqAttrs = juce::AudioParameterFloatAttributes()
        .withLabel(" Hz")
        .withStringFromValueFunction([](float v, int) { return formatFreq(v); })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto t = text.trim();
            return t.endsWithIgnoreCase("kHz") ? t.dropLastCharacters(3).trim().getFloatValue() * 1000.0f
                                               : t.getFloatValue();
        });

    const auto decayAttrs = juce::AudioParameterFloatAttributes()
        .withLabel(" s")
        .withStringFromValueFunction([](float v, int)
        {
            if (v < 1.0f)
                return juce::String(juce::roundToInt(v * 1000.0f)) + " ms";
            return juce::String(v, 2) + " s";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto t = text.trim();
            return t.endsWithIgnoreCase("ms") ? t.dropLastCharacters(2).trim().getFloatValue() / 1000.0f
                                              : t.getFloatValue();
        });

    const auto centsAttrs = juce::AudioParameterFloatAttributes()
        .withLabel(" ct")
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(v, 1) + " ct";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });

    const auto rateAttrs = juce::AudioParameterFloatAttributes()
        .withLabel(" Hz")
        .withStringFromValueFunction([](float v, int)
        {
            return juce::String(v, 2) + " Hz";
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            return text.trim().getFloatValue();
        });

    const auto pitchAttrs = juce::AudioParameterFloatAttributes()
        .withLabel(" Hz")
        .withStringFromValueFunction([](float v, int)
        {
            const int note = juce::roundToInt(v);
            const int nameIdx = ((note % 12) + 12) % 12;
            const int octave = (note / 12) - 1;
            return juce::String(kNoteNames[nameIdx]) + juce::String(octave)
                 + " " + formatFreq(static_cast<float>(midiToHz(static_cast<double>(v))));
        })
        .withValueFromStringFunction([](const juce::String& text)
        {
            const auto t = text.trim();
            const auto s = t.toStdString();

            // If the text starts with a note name (e.g. "D#2", "C3", "F#4"),
            // parse it as a MIDI note number.
            if (! s.empty() && std::isalpha(static_cast<unsigned char>(s[0])))
            {
                // Order: accidentals before naturals so we match "D#" before "D"
                const char* noteNames[] { "C#", "D#", "F#", "G#", "A#", "C", "D", "E", "F", "G", "A", "B" };
                const int noteIdxMap[] { 1, 3, 6, 8, 10, 0, 2, 4, 5, 7, 9, 11 };
                int noteIdx = -1;
                int octave = 0;
                size_t i = 0;

                // Find note name (longest match first)
                for (int n = 0; n < 12; ++n)
                {
                    const std::string& name = noteNames[n];
                    if (s.compare(0, name.size(), name) == 0)
                    {
                        noteIdx = noteIdxMap[n];
                        i = name.size();
                        break;
                    }
                }

                if (noteIdx >= 0 && i < s.size())
                {
                    // Parse octave - only grab the leading digits (octave number),
                    // stopping at the first non-digit (e.g. space before "78 Hz")
                    if (std::isdigit(static_cast<unsigned char>(s[i])))
                    {
                        size_t j = i;
                        while (j < s.size() && std::isdigit(static_cast<unsigned char>(s[j])))
                            ++j;
                        octave = std::stoi(s.substr(i, j - i));
                        return static_cast<float>((octave + 1) * 12 + noteIdx);
                    }
                }
            }

            // Fallback: parse as plain float
            return t.getFloatValue();
        });

    // Skewed power-law ranges (strictly interior centres verified per parameter-rules.md §3)
    juce::NormalisableRange<float> decayRange(0.05f, 12.0f, 0.0f);
    decayRange.setSkewForCentre(1.2f);

    juce::NormalisableRange<float> brightRange(200.0f, 18000.0f, 0.0f);
    brightRange.setSkewForCentre(2200.0f);

    juce::NormalisableRange<float> lowCutRange(20.0f, 1000.0f, 0.0f);
    lowCutRange.setSkewForCentre(160.0f);

    juce::NormalisableRange<float> detuneRange(0.0f, 50.0f, 0.0f);
    detuneRange.setSkewForCentre(10.0f);

    juce::NormalisableRange<float> rateRange(0.05f, 5.0f, 0.0f);
    rateRange.setSkewForCentre(0.6f);

    // Group 1: Resonator
    {
        auto g = std::make_unique<juce::AudioProcessorParameterGroup>("resonator", "Resonator", "|");
        auto body = std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID("body", 1), "Body", kBodyChoices, 0);
        auto pitch = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("pitch", 1), "Pitch",
            juce::NormalisableRange<float>(24.0f, 84.0f, 0.01f), 48.0f, pitchAttrs);
        auto structure = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("structure", 1), "Structure",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.15f, pctAttrs);
        auto position = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("position", 1), "Position",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.23f, pctAttrs);

        bodyParam = body.get();
        pitchParam = pitch.get();
        structureParam = structure.get();
        positionParam = position.get();

        g->addChild(std::move(body));
        g->addChild(std::move(pitch));
        g->addChild(std::move(structure));
        g->addChild(std::move(position));
        addParameterGroup(std::move(g));
    }

    // Group 2: Damping
    {
        auto g = std::make_unique<juce::AudioProcessorParameterGroup>("damping_grp", "Damping", "|");
        auto decay = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("decay", 1), "Decay", decayRange, 1.80f, decayAttrs);
        auto damping = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("damping", 1), "Damping",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.45f, pctAttrs);
        auto brightness = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("brightness", 1), "Brightness", brightRange, 6500.0f, freqAttrs);
        auto lowCut = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("low_cut", 1), "Low Cut", lowCutRange, 60.0f, freqAttrs);

        decayParam = decay.get();
        dampingParam = damping.get();
        brightnessParam = brightness.get();
        lowCutParam = lowCut.get();

        g->addChild(std::move(decay));
        g->addChild(std::move(damping));
        g->addChild(std::move(brightness));
        g->addChild(std::move(lowCut));
        addParameterGroup(std::move(g));
    }

    // Group 3: Exciter
    {
        auto g = std::make_unique<juce::AudioProcessorParameterGroup>("exciter", "Exciter", "|");
        auto drive = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("drive", 1), "Drive",
            juce::NormalisableRange<float>(-24.0f, 24.0f, 0.1f), 0.0f, dbAttrs);
        auto mallet = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("mallet", 1), "Mallet",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.40f, pctAttrs);
        auto sympathy = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("sympathy", 1), "Sympathy",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.20f, pctAttrs);
        auto strike = std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID("strike", 1), "Strike", false);

        driveParam = drive.get();
        malletParam = mallet.get();
        sympathyParam = sympathy.get();
        strikeParam = strike.get();

        g->addChild(std::move(drive));
        g->addChild(std::move(mallet));
        g->addChild(std::move(sympathy));
        g->addChild(std::move(strike));
        addParameterGroup(std::move(g));
    }

    // Group 4: Stereo
    {
        auto g = std::make_unique<juce::AudioProcessorParameterGroup>("stereo", "Stereo", "|");
        auto detune = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("detune", 1), "Detune", detuneRange, 4.0f, centsAttrs);
        auto modRate = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("mod_rate", 1), "Drift Rate", rateRange, 0.35f, rateAttrs);
        auto modDepth = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("mod_depth", 1), "Drift Depth",
            juce::NormalisableRange<float>(0.0f, 30.0f, 0.0f), 3.0f, centsAttrs);
        auto width = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("width", 1), "Width",
            juce::NormalisableRange<float>(0.0f, 2.0f, 0.0f), 1.00f, widthAttrs);

        detuneParam = detune.get();
        modRateParam = modRate.get();
        modDepthParam = modDepth.get();
        widthParam = width.get();

        g->addChild(std::move(detune));
        g->addChild(std::move(modRate));
        g->addChild(std::move(modDepth));
        g->addChild(std::move(width));
        addParameterGroup(std::move(g));
    }

    // Group 5: Output
    {
        auto g = std::make_unique<juce::AudioProcessorParameterGroup>("output_grp", "Output", "|");
        auto dry = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("dry", 1), "Dry",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 0.35f, pctAttrs);
        auto wet = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("wet", 1), "Wet",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.0f), 1.00f, pctAttrs);
        auto output = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID("output", 1), "Output",
            juce::NormalisableRange<float>(-24.0f, 12.0f, 0.1f), 0.0f, dbAttrs);

        dryParam = dry.get();
        wetParam = wet.get();
        outputParam = output.get();

        g->addChild(std::move(dry));
        g->addChild(std::move(wet));
        g->addChild(std::move(output));
        addParameterGroup(std::move(g));
    }

    resetDspState();
}

PluginProcessor::~PluginProcessor() = default;

const juce::String PluginProcessor::getName() const
{
    return JucePlugin_Name;
}

bool PluginProcessor::acceptsMidi() const
{
    return false;
}

bool PluginProcessor::producesMidi() const
{
    return false;
}

bool PluginProcessor::isMidiEffect() const
{
    return false;
}

double PluginProcessor::getTailLengthSeconds() const
{
    return 12.0;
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
    return "Default";
}

void PluginProcessor::changeProgramName(int index, const juce::String& newName)
{
    juce::ignoreUnused(index, newName);
}

void PluginProcessor::resetDspState() noexcept
{
    for (int ch = 0; ch < maxChannels; ++ch)
    {
        const auto c = static_cast<size_t>(ch);
        modeRe[c].fill(0.0);
        modeIm[c].fill(0.0);
        modeCos[c].fill(1.0);
        modeSin[c].fill(0.0);
        modeInGain[c].fill(0.0);
        modeMalletGain[c].fill(0.0);
        modeActive[c].fill(false);
        inDcPrevX[c] = 0.0;
        inDcPrevY[c] = 0.0;
        bridgeDcPrevX[c] = 0.0;
        bridgeDcPrevY[c] = 0.0;
        bridgeLpState[c] = 0.0;
    }

    envFast = 0.0;
    envSlow = 0.0;
    malletPhase = 0.0;
    malletPhaseInc = 0.0;
    malletAmp = 0.0;
    malletRemaining = 0;
    malletCooldown = 0;
    prevStrikeState = false;
    lfoPhase = 0.0;
    controlTick = 0;
}

void PluginProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    currentSampleRate = (isFiniteFast(sampleRate) && sampleRate > 1000.0) ? sampleRate : 44100.0;

    const juce::uint32 safeBlock = static_cast<juce::uint32>(std::max(1, samplesPerBlock));
    juce::dsp::ProcessSpec spec { currentSampleRate, safeBlock, static_cast<juce::uint32>(maxChannels) };

    exciterLowCut.prepare(spec);
    exciterLowCut.setType(juce::dsp::StateVariableTPTFilterType::highpass);
    exciterLowCut.setResonance(kButterworthQ);
    exciterLowCut.reset();

    exciterHighCut.prepare(spec);
    exciterHighCut.setType(juce::dsp::StateVariableTPTFilterType::lowpass);
    exciterHighCut.setResonance(kButterworthQ);
    exciterHighCut.reset();

    const int maxBridgeSamples = static_cast<int>(std::ceil(kMaxBridgeDelayMs * 0.001 * currentSampleRate)) + 16;
    bridgeDelay.setMaximumDelayInSamples(maxBridgeSamples);
    bridgeDelay.prepare(spec);
    bridgeDelay.reset();

    bridgeTapSamples[0] = std::clamp(kBridgeDelayMsL * 0.001 * currentSampleRate, 1.0,
                                     static_cast<double>(maxBridgeSamples - 4));
    bridgeTapSamples[1] = std::clamp(kBridgeDelayMsR * 0.001 * currentSampleRate, 1.0,
                                     static_cast<double>(maxBridgeSamples - 4));

    dcCoeff = std::exp(-kTwoPi * kDcBlockHz / currentSampleRate);
    bridgeLpCoeff = 1.0 - std::exp(-kTwoPi * std::min(kBridgeLpHz, 0.45 * currentSampleRate) / currentSampleRate);
    envFastCoeff = std::exp(-1.0 / (0.002 * currentSampleRate));
    envSlowCoeff = std::exp(-1.0 / (0.040 * currentSampleRate));

    resetDspState();

    const auto initSmoother = [this](Smoothed& s, double value)
    {
        s.reset(currentSampleRate, kRampSeconds);
        s.setCurrentAndTargetValue(value);
    };

    currentBody = bodyParam->getIndex();
    initSmoother(pitchSmooth, static_cast<double>(pitchParam->get()));
    initSmoother(structureSmooth, static_cast<double>(structureParam->get()));
    initSmoother(positionSmooth, static_cast<double>(positionParam->get()));
    initSmoother(decaySmooth, static_cast<double>(decayParam->get()));
    initSmoother(dampingSmooth, static_cast<double>(dampingParam->get()));
    initSmoother(brightnessSmooth, static_cast<double>(brightnessParam->get()));
    initSmoother(lowCutSmooth, static_cast<double>(lowCutParam->get()));
    initSmoother(driveGainSmooth, dbToLinearExact(static_cast<double>(driveParam->get())));
    initSmoother(malletSmooth, static_cast<double>(malletParam->get()));
    initSmoother(sympathySmooth, static_cast<double>(sympathyParam->get()));
    initSmoother(detuneSmooth, static_cast<double>(detuneParam->get()));
    initSmoother(modRateSmooth, static_cast<double>(modRateParam->get()));
    initSmoother(modDepthSmooth, static_cast<double>(modDepthParam->get()));
    initSmoother(widthSmooth, static_cast<double>(widthParam->get()));
    initSmoother(drySmooth, static_cast<double>(dryParam->get()));
    initSmoother(wetSmooth, static_cast<double>(wetParam->get()));
    initSmoother(outputGainSmooth, dbToLinearExact(static_cast<double>(outputParam->get())));
    prevStrikeState = strikeParam->get();

    const double maxCutoff = currentSampleRate * 0.45;
    exciterLowCut.setCutoffFrequency(std::clamp(lowCutSmooth.getCurrentValue(), 20.0, maxCutoff));
    exciterHighCut.setCutoffFrequency(std::clamp(brightnessSmooth.getCurrentValue(), 20.0, maxCutoff));

    refreshModeCoefficients(0.0);
    prepared = true;
}

void PluginProcessor::releaseResources()
{
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto outSet = layouts.getMainOutputChannelSet();
    if (outSet != juce::AudioChannelSet::mono() && outSet != juce::AudioChannelSet::stereo())
        return false;

    return outSet == layouts.getMainInputChannelSet();
}

bool PluginProcessor::supportsDoublePrecisionProcessing() const
{
    return true;
}

void PluginProcessor::updateParameterTargets() noexcept
{
    currentBody = juce::jlimit(0, kBodyChoices.size() - 1, bodyParam->getIndex());

    pitchSmooth.setTargetValue(static_cast<double>(pitchParam->get()));
    structureSmooth.setTargetValue(static_cast<double>(structureParam->get()));
    positionSmooth.setTargetValue(static_cast<double>(positionParam->get()));
    decaySmooth.setTargetValue(static_cast<double>(decayParam->get()));
    dampingSmooth.setTargetValue(static_cast<double>(dampingParam->get()));
    brightnessSmooth.setTargetValue(static_cast<double>(brightnessParam->get()));
    lowCutSmooth.setTargetValue(static_cast<double>(lowCutParam->get()));
    driveGainSmooth.setTargetValue(dbToLinearExact(static_cast<double>(driveParam->get())));
    malletSmooth.setTargetValue(static_cast<double>(malletParam->get()));
    sympathySmooth.setTargetValue(static_cast<double>(sympathyParam->get()));
    detuneSmooth.setTargetValue(static_cast<double>(detuneParam->get()));
    modRateSmooth.setTargetValue(static_cast<double>(modRateParam->get()));
    modDepthSmooth.setTargetValue(static_cast<double>(modDepthParam->get()));
    widthSmooth.setTargetValue(static_cast<double>(widthParam->get()));
    drySmooth.setTargetValue(static_cast<double>(dryParam->get()));
    wetSmooth.setTargetValue(static_cast<double>(wetParam->get()));
    outputGainSmooth.setTargetValue(dbToLinearExact(static_cast<double>(outputParam->get())));
}

void PluginProcessor::refreshModeCoefficients(double lfoCents) noexcept
{
    const double baseMidi = juce::jlimit(24.0, 84.0, pitchSmooth.getCurrentValue());
    const double f0 = midiToHz(baseMidi);
    const double structure = juce::jlimit(0.0, 1.0, structureSmooth.getCurrentValue());
    const double position = juce::jlimit(0.0, 1.0, positionSmooth.getCurrentValue());
    const double baseT60 = juce::jlimit(0.05, 12.0, decaySmooth.getCurrentValue());
    const double damp = juce::jlimit(0.0, 1.0, dampingSmooth.getCurrentValue());
    const double brightCutoff = std::clamp(brightnessSmooth.getCurrentValue(), 200.0, currentSampleRate * 0.45);
    const double detuneCents = juce::jlimit(0.0, 50.0, detuneSmooth.getCurrentValue());
    const double nyquistLimit = currentSampleRate * 0.45;
    const double dampSlope = 0.05 + 3.8 * damp * damp;

    for (int ch = 0; ch < maxChannels; ++ch)
    {
        const auto c = static_cast<size_t>(ch);
        const double chSign = (ch == 0) ? -1.0 : 1.0;

        for (int k = 0; k < numModes; ++k)
        {
            const auto idx = static_cast<size_t>(k);
            const double ratio = computeModeRatio(currentBody, k, structure);
            // Slight per-mode stereo detune spread keeps fundamental tight while upper modes bloom
            const double spreadScale = 0.25 + 0.75 * (static_cast<double>(k) / static_cast<double>(numModes - 1));
            const double centsOffset = chSign * 0.5 * detuneCents * spreadScale + lfoCents;
            const double freq = f0 * ratio * std::exp2(centsOffset / 1200.0);

            if (! isFiniteFast(freq) || freq < 20.0 || freq >= nyquistLimit)
            {
                modeActive[c][idx] = false;
                modeInGain[c][idx] = 0.0;
                modeMalletGain[c][idx] = 0.0;
                modeCos[c][idx] = 0.0;
                modeSin[c][idx] = 0.0;
                modeRe[c][idx] = 0.0;
                modeIm[c][idx] = 0.0;
                continue;
            }

            // Rayleigh-style frequency-dependent damping: upper modes decay faster in wood/strings
            const double relFreq = std::max(0.0, (freq / f0) - 1.0);
            const double modeT60 = std::max(0.02, baseT60 / (1.0 + dampSlope * relFreq));
            const double alpha = kAlphaPerT60 / modeT60;
            const double radius = std::clamp(std::exp(-alpha / currentSampleRate), 0.0, 0.999999);
            const double omega = kTwoPi * freq / currentSampleRate;

            // Gentle brightness spectral rolloff complements SVF excitation filter
            const double brightAtten = 1.0 / std::sqrt(1.0 + std::pow(freq / brightCutoff, 2.0));
            const double weight = computeModeWeight(currentBody, k, position) * brightAtten;
            const double rmsGain = std::sqrt(std::max(0.0, 1.0 - radius * radius));

            modeActive[c][idx] = true;
            modeCos[c][idx] = radius * std::cos(omega);
            modeSin[c][idx] = radius * std::sin(omega);
            // Store modal phasors directly in physical output units so Decay changes never jump level
            modeInGain[c][idx] = rmsGain * weight * kBankScale;
            modeMalletGain[c][idx] = 0.45 * weight * kBankScale;
        }
    }

    const double maxCutoff = currentSampleRate * 0.45;
    exciterLowCut.setCutoffFrequency(std::clamp(lowCutSmooth.getCurrentValue(), 20.0, maxCutoff));
    exciterHighCut.setCutoffFrequency(std::clamp(brightnessSmooth.getCurrentValue(), 20.0, maxCutoff));
}

template <typename SampleType>
void PluginProcessor::processAudio(juce::AudioBuffer<SampleType>& buffer) noexcept
{
    juce::ScopedNoDenormals noDenormals;

    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();
    const auto numSamples = buffer.getNumSamples();

    for (auto i = totalNumInputChannels; i < totalNumOutputChannels; ++i)
        buffer.clear(i, 0, numSamples);

    if (numSamples <= 0 || ! prepared)
        return;

    if (!(getBus(false, 0)->isEnabled() && getBus(true, 0)->isEnabled()))
        return;

    auto mainOutput = getBusBuffer(buffer, false, 0);
    auto mainInput = getBusBuffer(buffer, true, 0);
    const int numChannels = juce::jmin(maxChannels, juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels()));
    if (numChannels <= 0)
        return;

    updateParameterTargets();

    const bool strikeNow = strikeParam->get();
    if (strikeNow && ! prevStrikeState)
    {
        // Raised-cosine mallet contact pulse (0.8 ms bright strike for manual audition)
        const double contactSec = 0.0008 + 0.0018 * (1.0 - brightnessSmooth.getTargetValue() / 18000.0);
        const int len = std::max(4, static_cast<int>(contactSec * currentSampleRate));
        malletRemaining = len;
        malletPhase = 0.0;
        malletPhaseInc = kTwoPi / static_cast<double>(len);
        // Unit integral over raised-cosine: sum(1 - cos) = len
        malletAmp = 1.0 / static_cast<double>(len);
    }
    prevStrikeState = strikeNow;

    const SampleType* inL = mainInput.getReadPointer(0);
    const SampleType* inR = (numChannels > 1) ? mainInput.getReadPointer(1) : inL;
    SampleType* outL = mainOutput.getWritePointer(0);
    SampleType* outR = (numChannels > 1) ? mainOutput.getWritePointer(1) : nullptr;

    for (int i = 0; i < numSamples; ++i)
    {
        // Advance every smoother strictly once per sample (never per channel)
        (void) pitchSmooth.getNextValue();
        (void) structureSmooth.getNextValue();
        (void) positionSmooth.getNextValue();
        (void) decaySmooth.getNextValue();
        (void) dampingSmooth.getNextValue();
        (void) brightnessSmooth.getNextValue();
        (void) lowCutSmooth.getNextValue();
        const double driveGain = driveGainSmooth.getNextValue();
        const double malletAmt = malletSmooth.getNextValue();
        const double sympathyAmt = sympathySmooth.getNextValue();
        (void) detuneSmooth.getNextValue();
        const double modRate = modRateSmooth.getNextValue();
        const double modDepth = modDepthSmooth.getNextValue();
        const double width = widthSmooth.getNextValue();
        const double dryMix = drySmooth.getNextValue();
        const double wetMix = wetSmooth.getNextValue();
        const double outGain = outputGainSmooth.getNextValue();

        // Advance slow thermal drift LFO continuously across block boundaries
        lfoPhase += kTwoPi * modRate / currentSampleRate;
        if (lfoPhase >= kTwoPi)
            lfoPhase -= kTwoPi;

        const double lfoCents = (modDepth > 1.0e-5) ? (modDepth * std::sin(lfoPhase)) : 0.0;

        // Absolute-sample control tick preserves Bar B1 block-size partition invariance
        if (controlTick <= 0)
        {
            refreshModeCoefficients(lfoCents);
            controlTick = kControlInterval;
        }
        --controlTick;

        const double rawL = sanitizeInput(static_cast<double>(inL[i]));
        const double rawR = sanitizeInput(static_cast<double>(inR[i]));

        const double drivenL = sanitizeInput(rawL * driveGain);
        const double drivenR = sanitizeInput(rawR * driveGain);

        // Input DC blocker (15 Hz) before excitation filters
        const double dcL = drivenL - inDcPrevX[0] + dcCoeff * inDcPrevY[0];
        inDcPrevX[0] = drivenL;
        inDcPrevY[0] = isSane(dcL) ? dcL : 0.0;

        const double dcR = drivenR - inDcPrevX[1] + dcCoeff * inDcPrevY[1];
        inDcPrevX[1] = drivenR;
        inDcPrevY[1] = isSane(dcR) ? dcR : 0.0;

        // Native JUCE SVF HPF & LPF excitation shaping
        double excL = exciterHighCut.processSample(0, exciterLowCut.processSample(0, inDcPrevY[0]));
        double excR = exciterHighCut.processSample(1, exciterLowCut.processSample(1, inDcPrevY[1]));
        excL = isSane(excL) ? excL : 0.0;
        excR = isSane(excR) ? excR : 0.0;

        // Transient detector triggers velocity-scaled raised-cosine mallet strike
        const double peakAbs = std::max(std::abs(rawL), std::abs(rawR));
        envFast = envFastCoeff * envFast + (1.0 - envFastCoeff) * peakAbs;
        envSlow = envSlowCoeff * envSlow + (1.0 - envSlowCoeff) * peakAbs;
        if (malletCooldown > 0)
            --malletCooldown;

        if (malletAmt > 0.001 && malletCooldown == 0 && malletRemaining == 0
            && envFast > 0.04 && envFast > envSlow * 2.2 + 0.02)
        {
            const double vel = juce::jlimit(0.15, 1.0, envFast);
            // Hertzian-inspired contact time: harder hit = shorter pulse = brighter spectrum
            const double contactSec = 0.00025 + 0.0022 * std::pow(1.0 - vel, 1.5);
            const int len = std::max(4, static_cast<int>(contactSec * currentSampleRate));
            malletRemaining = len;
            malletPhase = 0.0;
            malletPhaseInc = kTwoPi / static_cast<double>(len);
            malletAmp = (0.85 * vel * malletAmt) / static_cast<double>(len);
            malletCooldown = std::max(1, static_cast<int>(0.035 * currentSampleRate));
        }

        double malletForce = 0.0;
        if (malletRemaining > 0)
        {
            malletForce = malletAmp * (1.0 - std::cos(malletPhase));
            malletPhase += malletPhaseInc;
            --malletRemaining;
        }

        // Canonical DSP_RULES bridge feedback loop (cross-channel sympathetic coupling)
        const double fbGain = sympathyAmt * kMaxBridgeFeedback;
        double bridgeL = 0.0;
        double bridgeR = 0.0;
        {
            const double rawTapL = bridgeDelay.popSample(0, bridgeTapSamples[0], true);
            const double rawTapR = bridgeDelay.popSample(1, bridgeTapSamples[1], true);

            const double bDcL = rawTapL - bridgeDcPrevX[0] + dcCoeff * bridgeDcPrevY[0];
            bridgeDcPrevX[0] = isSane(rawTapL) ? rawTapL : 0.0;
            bridgeDcPrevY[0] = isSane(bDcL) ? bDcL : 0.0;

            const double bDcR = rawTapR - bridgeDcPrevX[1] + dcCoeff * bridgeDcPrevY[1];
            bridgeDcPrevX[1] = isSane(rawTapR) ? rawTapR : 0.0;
            bridgeDcPrevY[1] = isSane(bDcR) ? bDcR : 0.0;

            bridgeLpState[0] += bridgeLpCoeff * (bridgeDcPrevY[0] - bridgeLpState[0]);
            bridgeLpState[1] += bridgeLpCoeff * (bridgeDcPrevY[1] - bridgeLpState[1]);
            bridgeLpState[0] = isSane(bridgeLpState[0]) ? bridgeLpState[0] : 0.0;
            bridgeLpState[1] = isSane(bridgeLpState[1]) ? bridgeLpState[1] : 0.0;

            bridgeL = softClipBridge(bridgeLpState[0] * fbGain);
            bridgeR = softClipBridge(bridgeLpState[1] * fbGain);
        }

        // 16-mode exact matrix-exponential complex phasor bank (physical output units)
        const double bankIn[2] { excL, excR };
        double modeSum[2] { 0.0, 0.0 };
        for (int ch = 0; ch < 2; ++ch)
        {
            const auto c = static_cast<size_t>(ch);
            const double u = bankIn[ch];
            double sum = 0.0;

            for (int k = 0; k < numModes; ++k)
            {
                const auto idx = static_cast<size_t>(k);
                if (! modeActive[c][idx])
                    continue;

                const double prevRe = modeRe[c][idx];
                const double prevIm = modeIm[c][idx];
                const double cw = modeCos[c][idx];
                const double sw = modeSin[c][idx];
                const double modeExc = modeInGain[c][idx] * u + modeMalletGain[c][idx] * malletForce;

                double nRe = cw * prevRe - sw * prevIm + modeExc;
                double nIm = sw * prevRe + cw * prevIm;

                if (! (isSane(nRe) && isSane(nIm)))
                {
                    nRe = 0.0;
                    nIm = 0.0;
                }
                else
                {
                    // Phase-preserving radial soft-bound keeps pure sine modes clean & strictly bounded
                    const double mag = std::hypot(nRe, nIm);
                    if (mag > kHalfModeOut)
                    {
                        const double excess = mag - kHalfModeOut;
                        const double capped = kHalfModeOut + kHalfModeOut * std::tanh(excess / kHalfModeOut);
                        const double scale = capped / mag;
                        nRe *= scale;
                        nIm *= scale;
                    }
                }

                modeRe[c][idx] = nRe;
                modeIm[c][idx] = nIm;
                sum += nIm;
            }

            modeSum[ch] = isSane(sum) ? sum : 0.0;
        }

        // Cross-body sympathetic soundboard reflections (strictly passive, round-trip gain <= 0.2475)
        bridgeDelay.pushSample(0, modeSum[0] + bridgeL * kBridgeLoopAtten);
        bridgeDelay.pushSample(1, modeSum[1] + bridgeR * kBridgeLoopAtten);

        const double wetOut[2] {
            modeSum[0] + bridgeR * 0.65,
            modeSum[1] + bridgeL * 0.65
        };

        // M/S stereo width (0% mono, 100% normal, 200% wide)
        const double mid = 0.5 * (wetOut[0] + wetOut[1]);
        const double side = 0.5 * (wetOut[0] - wetOut[1]) * width;
        const double wL = mid + side;
        const double wR = mid - side;

        // Exact-at-endpoints linear dry/wet mix before output trim
        const double dAmt = (dryMix <= 1.0e-6) ? 0.0 : (dryMix >= 1.0 - 1.0e-6 ? 1.0 : dryMix);
        const double wAmt = (wetMix <= 1.0e-6) ? 0.0 : (wetMix >= 1.0 - 1.0e-6 ? 1.0 : wetMix);

        const double mixedL = (rawL * dAmt + wL * wAmt) * outGain;
        const double mixedR = (rawR * dAmt + wR * wAmt) * outGain;

        if (numChannels > 1)
        {
            outL[i] = static_cast<SampleType>(safetyGuard(mixedL));
            outR[i] = static_cast<SampleType>(safetyGuard(mixedR));
        }
        else
        {
            outL[i] = static_cast<SampleType>(safetyGuard(0.5 * (mixedL + mixedR)));
        }
    }
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    processAudio(buffer);
}

void PluginProcessor::processBlock(juce::AudioBuffer<double>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    processAudio(buffer);
}

bool PluginProcessor::hasEditor() const
{
    return true;
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    const juce::StringArray verticalFaders { "dry", "wet" };
    const std::vector<BasePluginEditor::SwitchSpec> switches {
        { "strike", BasePluginEditor::Type::Latch, BasePluginEditor::Finish::Ochre }
    };
    const std::vector<BasePluginEditor::KnobSpec> knobs {
        { "pitch",     BasePluginEditor::Knob::FlutedSilver, 76 },
        { "structure", BasePluginEditor::Knob::SilverRed,    60 },
        { "position",  BasePluginEditor::Knob::PointerBrown, 60 },
        { "decay",     BasePluginEditor::Knob::PointerIvory, 76 },
        { "sympathy",  BasePluginEditor::Knob::PointerBlue,  60 },
        { "output",    BasePluginEditor::Knob::FlutedSilver, 60 }
    };

    return new BasePluginEditor(*this, verticalFaders, switches, nullptr, knobs);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto xml = std::make_unique<juce::XmlElement>("sympatha");
    for (auto* param : getParameters())
    {
        if (auto* paramWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            xml->setAttribute(paramWithId->paramID, static_cast<double>(param->getValue()));
    }
    copyXmlToBinary(*xml, destData);
}

void PluginProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0)
        return;

    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState != nullptr && xmlState->hasTagName("sympatha"))
    {
        for (auto* param : getParameters())
        {
            if (auto* paramWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param))
            {
                if (xmlState->hasAttribute(paramWithId->paramID))
                {
                    const double raw = xmlState->getDoubleAttribute(paramWithId->paramID);
                    if (isSane(raw))
                        param->setValueNotifyingHost(static_cast<float>(std::clamp(raw, 0.0, 1.0)));
                }
            }
        }
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}

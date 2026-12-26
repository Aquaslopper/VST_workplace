// Headless ASan+UBSan suite for YoinReverb (no APVTS).
// Gates G1-G10 are pre-registered in plugins/YoinReverb/DESIGN.md §5.
// Build/run (artifacts in the gitignored harness build dir, suite lives
// in the plugin folder):
//   TESTS=plugins/YoinReverb/tests/tests.cpp \
//     ./tools/headless-test/build.sh plugins/YoinReverb
//   tools/headless-test/build/harness 1
//
// Run with an explicit timeout, e.g. `timeout 600s .../harness 1`.

#include "PluginProcessor.h"

#include <atomic>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <new>
#include <random>
#include <string>
#include <vector>

// Allocation trap (realtime-safety-rules): count plain operator-new calls
// while armed; processBlock must perform none after prepare.
namespace
{
std::atomic<long long> g_allocCount { 0 };
std::atomic<bool> g_trapArmed { false };

void* countedAlloc(std::size_t n)
{
    if (g_trapArmed.load(std::memory_order_relaxed))
        g_allocCount.fetch_add(1, std::memory_order_relaxed);
    void* p = std::malloc(n != 0 ? n : 1);
    if (p == nullptr)
        throw std::bad_alloc();
    return p;
}
} // namespace

void* operator new(std::size_t n) { return countedAlloc(n); }
void* operator new[](std::size_t n) { return countedAlloc(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace
{
int failures = 0;
int checks = 0;
std::mt19937 rng { 0x59E3779Bu };

void check(bool ok, const std::string& msg)
{
    ++checks;
    if (! ok)
    {
        ++failures;
        std::printf("  [FAIL] %s\n", msg.c_str());
    }
    else
    {
        std::printf("  [ok] %s\n", msg.c_str());
    }
}

void note(const std::string& msg) { std::printf("  [note] %s\n", msg.c_str()); }

struct Proc
{
    PluginProcessor proc;
    std::map<std::string, juce::AudioProcessorParameter*> byId;
    juce::MidiBuffer midi;

    Proc()
    {
        for (auto* p : proc.getParameters())
            if (auto* id = dynamic_cast<juce::AudioProcessorParameterWithID*>(p))
                byId[id->paramID.toStdString()] = p;
    }

    juce::AudioProcessorParameter* param(const char* id)
    {
        auto it = byId.find(id);
        return it == byId.end() ? nullptr : it->second;
    }

    juce::AudioParameterFloat* fparam(const char* id)
    {
        return dynamic_cast<juce::AudioParameterFloat*>(param(id));
    }

    void setRaw(const char* id, double rawValue)
    {
        auto* f = fparam(id);
        if (f == nullptr)
        {
            check(false, std::string("missing float param ") + id);
            return;
        }
        const auto range = f->getNormalisableRange();
        f->setValueNotifyingHost(range.convertTo0to1(
            static_cast<float>(juce::jlimit(static_cast<double>(range.start),
                                            static_cast<double>(range.end), rawValue))));
    }

    double getRaw(const char* id)
    {
        auto* f = fparam(id);
        return f != nullptr ? static_cast<double>(f->get()) : -1.0e30;
    }

    void setChoice(const char* id, int index)
    {
        auto* p = param(id);
        auto* c = dynamic_cast<juce::AudioParameterChoice*>(p);
        if (c == nullptr)
        {
            check(false, std::string("missing choice param ") + id);
            return;
        }
        const int n = static_cast<int>(c->choices.size());
        c->setValueNotifyingHost(static_cast<float>(index) / static_cast<float>(n - 1));
    }

    int getChoice(const char* id)
    {
        auto* c = dynamic_cast<juce::AudioParameterChoice*>(param(id));
        return c != nullptr ? c->getIndex() : -1;
    }

    void setDefaults()
    {
        for (auto& kv : byId)
            kv.second->setValueNotifyingHost(kv.second->getDefaultValue());
    }

    void configure(double sampleRate, int channels = 2)
    {
        const auto set = channels == 1 ? juce::AudioChannelSet::mono()
                                       : juce::AudioChannelSet::stereo();
        auto layout = proc.getBusesLayout();
        layout.getChannelSet(true, 0) = set;
        layout.getChannelSet(false, 0) = set;
        check(proc.setBusesLayout(layout), "bus layout accepted");
        proc.setRateAndBufferSizeDetails(sampleRate, 16384);
        proc.prepareToPlay(sampleRate, 16384);
    }
};

using Signal = std::vector<std::vector<double>>; // per channel

Signal makeSignal(int channels, int numSamples, int kind, double freqHz = 440.0,
                  std::uint32_t seed = 1)
{
    Signal in(static_cast<size_t>(channels),
              std::vector<double>(static_cast<size_t>(numSamples), 0.0));
    std::mt19937 gen(seed);
    std::uniform_real_distribution<double> uni(-0.8660254037844386, 0.8660254037844386); // RMS 0.5
    for (int ch = 0; ch < channels; ++ch)
    {
        for (int i = 0; i < numSamples; ++i)
        {
            double v = 0.0;
            switch (kind)
            {
                case 0: v = (i == 0) ? 0.9 : 0.0; break; // impulse
                case 1: v = uni(gen); break;             // noise, RMS ~0.5
                case 2: v = 0.9 * std::sin(2.0 * 3.141592653589793 * freqHz * i / 44100.0); break;
                case 3: v = 0.9; break;                  // DC step
                default: break;
            }
            in[static_cast<size_t>(ch)][static_cast<size_t>(i)] = v;
        }
    }
    if (kind == 2)
    {
        // tone scaled by actual sample rate at render time is handled by
        // makeToneAtRate below; this placeholder is replaced there.
    }
    return in;
}

Signal makeToneAtRate(int channels, int numSamples, double freqHz, double sampleRate,
                      double burstSeconds, double amp = 0.9)
{
    Signal in(static_cast<size_t>(channels),
              std::vector<double>(static_cast<size_t>(numSamples), 0.0));
    const int burst = static_cast<int>(burstSeconds * sampleRate);
    for (int ch = 0; ch < channels; ++ch)
        for (int i = 0; i < numSamples && i < burst; ++i)
            in[static_cast<size_t>(ch)][static_cast<size_t>(i)] =
                amp * std::sin(2.0 * 3.141592653589793 * freqHz * i / sampleRate);
    return in;
}

template <typename T>
Signal renderSignal(Proc& host, const Signal& input, int blockSize, double sampleRate)
{
    juce::ignoreUnused(sampleRate);
    const int channels = static_cast<int>(input.size());
    const int numSamples = channels > 0 ? static_cast<int>(input[0].size()) : 0;
    Signal out(static_cast<size_t>(channels),
               std::vector<double>(static_cast<size_t>(numSamples), 0.0));
    juce::AudioBuffer<T> buf(channels, juce::jmax(1, blockSize));
    int pos = 0;
    while (pos < numSamples)
    {
        const int n = juce::jmin(blockSize, numSamples - pos);
        buf.setSize(channels, juce::jmax(1, n), false, false, true);
        for (int ch = 0; ch < channels; ++ch)
        {
            auto* w = buf.getWritePointer(ch);
            for (int i = 0; i < n; ++i)
                w[i] = static_cast<T>(input[static_cast<size_t>(ch)][static_cast<size_t>(pos + i)]);
        }
        host.proc.processBlock(buf, host.midi);
        for (int ch = 0; ch < channels; ++ch)
        {
            const auto* r = buf.getReadPointer(ch);
            for (int i = 0; i < n; ++i)
                out[static_cast<size_t>(ch)][static_cast<size_t>(pos + i)] =
                    static_cast<double>(r[i]);
        }
        pos += n;
    }
    return out;
}

double peakOf(const Signal& s)
{
    double p = 0.0;
    for (const auto& ch : s)
        for (double v : ch)
            p = juce::jmax(p, std::abs(v));
    return p;
}

bool allFinite(const Signal& s)
{
    for (const auto& ch : s)
        for (double v : ch)
            if (! std::isfinite(v))
                return false;
    return true;
}

double rmsBetween(const Signal& s, double t0s, double t1s, double sampleRate)
{
    double sum = 0.0;
    long long count = 0;
    const int a = juce::jlimit(0, static_cast<int>(s[0].size()),
                               static_cast<int>(t0s * sampleRate));
    const int b = juce::jlimit(a, static_cast<int>(s[0].size()),
                               static_cast<int>(t1s * sampleRate));
    for (const auto& ch : s)
        for (int i = a; i < b; ++i)
        {
            const double v = ch[static_cast<size_t>(i)];
            sum += v * v;
            ++count;
        }
    return count > 0 ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
}

double channelRmsBetween(const Signal& s, int channel, double t0s, double t1s,
                         double sampleRate)
{
    if (channel >= static_cast<int>(s.size()))
        return 0.0;
    double sum = 0.0;
    const int a = static_cast<int>(t0s * sampleRate);
    const int b = juce::jlimit(a, static_cast<int>(s[0].size()),
                               static_cast<int>(t1s * sampleRate));
    const auto& ch = s[static_cast<size_t>(channel)];
    for (int i = a; i < b; ++i)
        sum += ch[static_cast<size_t>(i)] * ch[static_cast<size_t>(i)];
    return b > a ? std::sqrt(sum / static_cast<double>(b - a)) : 0.0;
}

double toDb(double linear) { return 20.0 * std::log10(juce::jmax(1.0e-15, linear)); }

bool signalsBitEqual(const Signal& a, const Signal& b)
{
    if (a.size() != b.size())
        return false;
    for (size_t ch = 0; ch < a.size(); ++ch)
    {
        if (a[ch].size() != b[ch].size())
            return false;
        if (std::memcmp(a[ch].data(), b[ch].data(),
                        a[ch].size() * sizeof(double)) != 0)
            return false;
    }
    return true;
}

double relativeDiff(const Signal& a, const Signal& b)
{
    double num = 0.0, den = 0.0;
    for (size_t ch = 0; ch < a.size() && ch < b.size(); ++ch)
        for (size_t i = 0; i < a[ch].size() && i < b[ch].size(); ++i)
        {
            const double d = a[ch][i] - b[ch][i];
            num += d * d;
            den += b[ch][i] * b[ch][i];
        }
    return den > 0.0 ? std::sqrt(num / den) : std::sqrt(num);
}

void applyDefaultsWet(Proc& h)
{
    h.setDefaults();
    h.setRaw("dry", 0.0);
    h.setRaw("wet", 100.0);
}

// ---------- G8: prime table ----------

void testPrimeTable()
{
    std::printf("G8 prime FDN lengths\n");
    const auto& lengths = PluginProcessor::kFdnBaseLengths;
    check(lengths.size() == 16, "16 FDN base lengths");
    for (size_t i = 0; i < lengths.size(); ++i)
    {
        const int n = lengths[i];
        bool prime = n > 1;
        for (int d = 2; d * d <= n && prime; ++d)
            if (n % d == 0)
                prime = false;
        check(prime, "length " + std::to_string(n) + " is prime");
        for (size_t j = i + 1; j < lengths.size(); ++j)
        {
            int a = n, b = lengths[j];
            while (b != 0) { const int t = a % b; a = b; b = t; }
            check(a == 1, "gcd(" + std::to_string(n) + "," +
                  std::to_string(lengths[j]) + ") == 1");
        }
    }
}

// ---------- G9: damping cascade magnitude grid ----------

void testDampingGrid()
{
    std::printf("G9 damping cascade |H| <= 1 grid\n");
    const double sr = 44100.0;
    const auto lpCoef = [sr](double fc)
    {
        return 1.0 - std::exp(-2.0 * 3.141592653589793 * fc / sr);
    };
    const double aLow = lpCoef(220.0), aMid = lpCoef(1800.0), aHigh = lpCoef(6500.0);
    // State update y += alpha*(x-y) has transfer alpha / (1 - (1-alpha) z^-1).
    const auto lpH = [](double alpha, std::complex<double> zinv)
    {
        return std::complex<double>(alpha, 0.0)
             / (std::complex<double>(1.0, 0.0) - (1.0 - alpha) * zinv);
    };
    double worst = 0.0;
    for (double amount : { 0.0, 0.5, 1.0 })
    for (double f = 10.0; f <= 20000.0; f *= 1.05)
    {
        const auto zinv = std::exp(std::complex<double>(0.0, -2.0 * 3.141592653589793 * f / sr));
        const double mixLow = 0.90 * amount, mixMid = 0.85 * amount, mixHigh = 0.90 * amount;
        auto h = std::complex<double>(1.0, 0.0);
        h = (1.0 - mixLow) * h + mixLow * (h - lpH(aLow, zinv));
        h = (1.0 - mixMid) * h + mixMid * lpH(aMid, zinv);
        h = (1.0 - mixHigh) * h + mixHigh * lpH(aHigh, zinv);
        worst = juce::jmax(worst, std::abs(h));
    }
    char buf[128];
    std::snprintf(buf, sizeof(buf), "damping cascade worst |H| = %.6f <= 1.0", worst);
    check(worst <= 1.0 + 1.0e-9, buf);
}

// ---------- G1: parameter record ----------

struct ExpectedFloat
{
    const char* id;
    const char* name;
    double lo, hi, step, def;
    const char* unit;
    double skewCentre; // 0 = linear expected
};

void testParameterRecord()
{
    std::printf("G1 parameter record\n");
    Proc h;
    const ExpectedFloat expected[] = {
        { "predelay",   "Pre-Delay",    0.0, 250.0, 0.1,  12.0,  " ms", 25.0 },
        { "earlylevel", "Early Level", -60.0,   6.0, 0.1, -12.0,  " dB", 0.0 },
        { "earlysoft",  "Early Soft",   0.0, 100.0, 0.1,  30.0,  "%",  0.0 },
        { "wash",       "Wash",         0.0, 100.0, 0.1,  65.0,  "%",  0.0 },
        { "decay",      "Decay",        0.2,  12.0, 0.01,  2.8,  " s",  2.8 },
        { "size",       "Size",        50.0, 200.0, 0.1, 100.0,  "%", 100.0 },
        { "damphigh",   "Damp High",    0.0, 100.0, 0.1,  45.0,  "%",  0.0 },
        { "dampmid",    "Damp Mid",     0.0, 100.0, 0.1,  20.0,  "%",  0.0 },
        { "damplow",    "Damp Low",     0.0, 100.0, 0.1,  15.0,  "%",  0.0 },
        { "harmonics",  "Harmonics",    0.0, 100.0, 0.1,  15.0,  "%",  0.0 },
        { "moddepth",   "Mod Depth",    0.0, 100.0, 0.1,  25.0,  "%",  0.0 },
        { "modrate",    "Mod Rate",     0.05,  4.0, 0.01, 0.35,  " Hz", 0.35 },
        { "dry",        "Dry",          0.0, 100.0, 0.1, 100.0,  "%",  0.0 },
        { "wet",        "Wet",          0.0, 100.0, 0.1,  80.0,  "%",  0.0 },
        { "cardmorph",  "Morph",        0.0, 100.0, 0.1,   0.0,  "%",  0.0 },
    };
    check(h.proc.getParameters().size() == 17, "exactly 17 parameters");
    for (const auto& e : expected)
    {
        auto* f = h.fparam(e.id);
        check(f != nullptr, std::string("param exists: ") + e.id);
        if (f == nullptr)
            continue;
        check(f->getName(128) == juce::String(e.name),
              std::string("name of ") + e.id + " is '" + e.name + "'");
        const auto range = f->getNormalisableRange();
        check(std::abs(range.start - e.lo) < 1.0e-6
              && std::abs(range.end - e.hi) < 1.0e-6,
              std::string("range of ") + e.id);
        check(std::abs(range.interval - e.step) < 1.0e-6,
              std::string("step of ") + e.id);
        const double rawDef = range.convertFrom0to1(static_cast<juce::AudioProcessorParameter*>(f)->getDefaultValue());
        check(std::abs(rawDef - e.def) < 0.011,
              std::string("default of ") + e.id + " = " + std::to_string(rawDef));
        if (e.skewCentre > 0.0)
        {
            check(e.skewCentre > range.start && e.skewCentre < range.end,
                  std::string("skew centre interior for ") + e.id);
            check(std::abs(range.convertFrom0to1(0.5f) - e.skewCentre) < 0.011,
                  std::string("skew centre value for ") + e.id);
            check(std::abs(range.skew) > 1.0e-6 && std::abs(range.skew - 1.0) > 1.0e-6,
                  std::string("skew != 1 for ") + e.id);
        }
        else
        {
            check(std::abs(range.skew - 1.0) < 1.0e-9,
                  std::string("linear mapping for ") + e.id);
        }
        check(f->getCurrentValueAsText().endsWith(e.unit),
              std::string("unit text for ") + e.id + " ('" +
              f->getCurrentValueAsText().toStdString() + "')");
        check(range.convertFrom0to1(0.0f) == range.start
              && range.convertFrom0to1(1.0f) == range.end,
              std::string("endpoints for ") + e.id);
    }

    const juce::StringArray expectedCards {
        "Jan Matsu", "Feb Ume", "Mar Sakura", "Apr Fuji",
        "May Ayame", "Jun Botan", "Jul Hagio", "Aug Susuki",
        "Sep Kiku", "Oct Momiji", "Nov Yanagi", "Dec Kiri"
    };
    for (const char* id : { "card_a", "card_b" })
    {
        auto* c = dynamic_cast<juce::AudioParameterChoice*>(h.param(id));
        check(c != nullptr, std::string("choice exists: ") + id);
        if (c != nullptr)
            check(c->choices == expectedCards,
                  std::string("choice list order for ") + id);
    }
    check(h.getChoice("card_a") == 0, "Card A default is January Matsu");
    check(h.getChoice("card_b") == 10, "Card B default is November Yanagi");
    check(std::abs(h.proc.getTailLengthSeconds() - 18.0) < 1.0e-9,
          "tail length 18 s");
    check(h.proc.getProgramName(0) == "Default", "program name Default");
}

// ---------- G2: neutrals ----------

void testNeutrals()
{
    std::printf("G2 neutrals / exact endpoints\n");
    const double sr = 44100.0;
    const auto input = makeSignal(2, static_cast<int>(0.5 * sr), 1, 0.0, 7);

    {
        Proc h;
        applyDefaultsWet(h);
        h.setRaw("dry", 100.0);
        h.setRaw("wet", 0.0);
        h.configure(sr);
        const auto out = renderSignal<float>(h, input, 512, sr);
        Signal quantized = input;
        for (auto& ch : quantized)
            for (auto& v : ch)
                v = static_cast<double>(static_cast<float>(v));
        check(signalsBitEqual(out, quantized),
              "Dry 100 % / Wet 0 % is bit-exact dry (no hidden master limiter)");
    }
    {
        Proc h;
        h.setDefaults();
        h.setRaw("dry", 0.0);
        h.setRaw("wet", 0.0);
        h.configure(sr);
        const auto out = renderSignal<float>(h, input, 512, sr);
        check(peakOf(out) == 0.0, "Dry 0 % / Wet 0 % is exact silence");
    }
    {
        // Morph endpoints: 0 % ignores Card B, 100 % ignores Card A.
        const auto renderWith = [&](int cardA, int cardB, double morph)
        {
            Proc h;
            applyDefaultsWet(h);
            h.setChoice("card_a", cardA);
            h.setChoice("card_b", cardB);
            h.setRaw("cardmorph", morph);
            h.configure(sr);
            return renderSignal<float>(h, input, 512, sr);
        };
        const auto aOnly = renderWith(0, 10, 0.0);
        const auto morph0DiffB = renderWith(0, 7, 0.0);
        const auto morph100 = renderWith(0, 7, 100.0);
        const auto bOnly = renderWith(7, 10, 0.0);
        check(signalsBitEqual(aOnly, morph0DiffB), "Morph 0 % equals Card A exactly");
        check(signalsBitEqual(morph100, bOnly), "Morph 100 % equals Card B exactly");
        check(! signalsBitEqual(aOnly, bOnly), "Card A and Card B renders differ");
    }
    {
        // Early Level floor: -60 dB at least 50 dB below 0 dB, early window.
        const auto impulse = makeSignal(2, static_cast<int>(0.3 * sr), 0);
        const auto renderEarly = [&](double levelDb)
        {
            Proc h;
            applyDefaultsWet(h);
            h.setRaw("predelay", 0.0);
            h.setRaw("earlylevel", levelDb);
            h.setRaw("wash", 0.0);
            h.setRaw("size", 100.0);
            h.configure(sr);
            return renderSignal<float>(h, impulse, 512, sr);
        };
        const auto at0 = renderEarly(0.0);
        const auto atFloor = renderEarly(-60.0);
        const double r0 = rmsBetween(at0, 0.0, 0.020, sr);
        const double rF = rmsBetween(atFloor, 0.0, 0.020, sr);
        char buf[160];
        std::snprintf(buf, sizeof(buf),
                      "Early -60 dB is %.1f dB below 0 dB in first 20 ms (need >= 50)",
                      toDb(rF) - toDb(r0));
        check(r0 > 0.0 && toDb(r0) - toDb(rF) >= 50.0, buf);
    }
}

// ---------- G3: bounded corners + sustained noise + allocation trap ----------

void testBoundedCorners()
{
    std::printf("G3 bounded corners\n");
    const double sr = 44100.0;
    struct Corner { const char* name; };
    const std::vector<Corner> corners { { "defaults" }, { "all-min" }, { "all-max wet" } };

    for (const auto& corner : corners)
    {
        for (int kind = 0; kind <= 3; ++kind)
        {
            Proc h;
            if (std::strcmp(corner.name, "all-min") == 0)
            {
                h.setRaw("predelay", 0.0);
                h.setRaw("earlylevel", -60.0);
                h.setRaw("earlysoft", 0.0);
                h.setRaw("wash", 0.0);
                h.setRaw("decay", 0.2);
                h.setRaw("size", 50.0);
                h.setRaw("damphigh", 0.0); h.setRaw("dampmid", 0.0); h.setRaw("damplow", 0.0);
                h.setRaw("harmonics", 0.0);
                h.setRaw("moddepth", 0.0);
                h.setRaw("modrate", 0.05);
                h.setRaw("dry", 0.0);
                h.setRaw("wet", 0.0);
                h.setRaw("cardmorph", 0.0);
            }
            else if (std::strcmp(corner.name, "all-max wet") == 0)
            {
                h.setRaw("predelay", 250.0);
                h.setRaw("earlylevel", 6.0);
                h.setRaw("earlysoft", 100.0);
                h.setRaw("wash", 100.0);
                h.setRaw("decay", 12.0);
                h.setRaw("size", 200.0);
                h.setRaw("damphigh", 100.0); h.setRaw("dampmid", 100.0); h.setRaw("damplow", 100.0);
                h.setRaw("harmonics", 100.0);
                h.setRaw("moddepth", 100.0);
                h.setRaw("modrate", 4.0);
                h.setRaw("dry", 100.0);
                h.setRaw("wet", 100.0);
                h.setRaw("cardmorph", 100.0);
                h.setChoice("card_a", 7);
                h.setChoice("card_b", 10);
            }
            else
            {
                h.setDefaults();
            }
            h.configure(sr);
            Signal input;
            if (kind == 2)
                input = makeToneAtRate(2, static_cast<int>(1.0 * sr), 50.0, sr, 1.0);
            else if (kind == 3)
                input = makeSignal(2, static_cast<int>(1.0 * sr), 3);
            else
                input = makeSignal(2, static_cast<int>(1.0 * sr), kind, 0.0, 11);
            const auto out = renderSignal<float>(h, input, 512, sr);
            char buf[200];
            std::snprintf(buf, sizeof(buf), "%s excitation %d bounded (peak %.4f)",
                          corner.name, kind, peakOf(out));
            check(allFinite(out) && peakOf(out) <= 2.0, buf);
        }
    }

    // Sustained noise at the loudest wet corner.
    {
        Proc h;
        applyDefaultsWet(h);
        h.setRaw("decay", 12.0);
        h.setRaw("size", 200.0);
        h.setRaw("wash", 100.0);
        h.setRaw("harmonics", 100.0);
        h.setRaw("damphigh", 0.0); h.setRaw("dampmid", 0.0); h.setRaw("damplow", 0.0);
        h.setChoice("card_a", 7);
        h.setRaw("cardmorph", 0.0);
        h.configure(sr);
        const auto input = makeSignal(2, static_cast<int>(5.0 * sr), 1, 0.0, 23);
        const auto inRms = rmsBetween(input, 0.0, 5.0, sr);
        const auto out = renderSignal<float>(h, input, 512, sr);
        const double outRms = rmsBetween(out, 1.0, 5.0, sr);
        char buf[200];
        std::snprintf(buf, sizeof(buf),
                      "sustained worst-corner noise RMS %.4f (in %.3f) <= 0.80, peak %.4f",
                      outRms, inRms, peakOf(out));
        check(allFinite(out) && outRms <= 0.80 && peakOf(out) <= 2.0, buf);
    }

    // Allocation trap inside processBlock.
    {
        Proc h;
        h.setDefaults();
        h.configure(sr);
        juce::AudioBuffer<float> buf(2, 512);
        buf.clear();
        for (int i = 0; i < 512; ++i)
        {
            buf.setSample(0, i, 0.25f * std::sin(0.01f * static_cast<float>(i)));
            buf.setSample(1, i, 0.25f * std::cos(0.013f * static_cast<float>(i)));
        }
        g_allocCount.store(0, std::memory_order_relaxed);
        g_trapArmed.store(true, std::memory_order_relaxed);
        for (int b = 0; b < 10; ++b)
            h.proc.processBlock(buf, h.midi);
        g_trapArmed.store(false, std::memory_order_relaxed);
        char bufMsg[128];
        std::snprintf(bufMsg, sizeof(bufMsg), "zero allocations in processBlock (got %lld)",
                      static_cast<long long>(g_allocCount.load(std::memory_order_relaxed)));
        check(g_allocCount.load(std::memory_order_relaxed) == 0, bufMsg);
    }
}

// ---------- G4: decay gate ----------

void testDecayGate()
{
    std::printf("G4 decay gate (max-RT corner)\n");
    const double sr = 44100.0;
    Proc h;
    applyDefaultsWet(h);
    h.setRaw("decay", 12.0);
    h.setRaw("size", 50.0);
    h.setRaw("damphigh", 0.0); h.setRaw("dampmid", 0.0); h.setRaw("damplow", 0.0);
    h.setRaw("harmonics", 100.0);
    h.setChoice("card_a", 7); // Aug Susuki, decayMul 1.40
    h.setRaw("cardmorph", 0.0);
    h.configure(sr);
    const auto input = makeSignal(2, static_cast<int>(25.0 * sr), 0);
    const auto out = renderSignal<float>(h, input, 512, sr);
    const double firstTail = rmsBetween(out, 0.1, 1.1, sr);
    const double lastWindow = rmsBetween(out, 24.0, 25.0, sr);
    double dcSum = 0.0;
    for (const auto& ch : out)
        for (int i = static_cast<int>(24.0 * sr); i < static_cast<int>(25.0 * sr); ++i)
            dcSum += std::abs(ch[static_cast<size_t>(i)]);
    const double tailDc = dcSum / (2.0 * sr);
    check(allFinite(out) && peakOf(out) <= 2.0, "max-RT render finite and bounded");
    {
        char m1[128];
        std::snprintf(m1, sizeof(m1), "final window %.1f dBFS < -55 dBFS", toDb(lastWindow));
        check(toDb(lastWindow) < -55.0, m1);
        char m2[128];
        std::snprintf(m2, sizeof(m2), "tail decayed %.1f dB >= 40 dB",
                      toDb(firstTail) - toDb(lastWindow));
        check(toDb(firstTail) - toDb(lastWindow) >= 40.0, m2);
        char m3[128];
        std::snprintf(m3, sizeof(m3), "tail DC mean %.2e < 1e-3", tailDc);
        check(tailDc < 1.0e-3, m3);
    }
}

void testEffectiveDecay()
{
    // G4 (cont.): measured broadband T60 vs Decay x cardDecayMul (Jan = 0.80).
    const double sr = 44100.0;
    const auto impliedT60 = [&](double decaySetting, double nominal)
    {
        Proc h;
        applyDefaultsWet(h);
        h.setRaw("decay", decaySetting);
        h.setRaw("size", 100.0);
        h.setRaw("damphigh", 0.0); h.setRaw("dampmid", 0.0); h.setRaw("damplow", 0.0);
        h.setRaw("harmonics", 0.0);
        h.setRaw("moddepth", 0.0);
        h.setRaw("wash", 0.0);
        h.setRaw("earlylevel", -60.0);
        h.setRaw("predelay", 0.0);
        h.setChoice("card_a", 0);
        h.setRaw("cardmorph", 0.0);
        h.configure(sr);
        const int seconds = 7;
        const auto input = makeSignal(2, static_cast<int>(seconds * sr), 0);
        const auto out = renderSignal<float>(h, input, 512, sr);
        const double earlyDb = toDb(rmsBetween(out, 1.0, 2.0, sr));
        const double lateDb = toDb(rmsBetween(out, 5.0, 6.0, sr));
        const double drop = earlyDb - lateDb; // window centres 1.5 s and 5.5 s
        const double t60 = drop > 0.0 ? 60.0 * 4.0 / drop : 0.0;
        const double ratio = t60 / nominal;
        char msg[200];
        std::snprintf(msg, sizeof(msg),
                      "effective T60 for Decay %.1f: measured %.2f s vs nominal %.2f s (ratio %.2f, need 0.55..1.45)",
                      decaySetting, t60, nominal, ratio);
        check(ratio >= 0.55 && ratio <= 1.45, msg);
    };
    impliedT60(2.8, 2.8 * 0.80);
    impliedT60(6.0, 6.0 * 0.80);
}

void testFuzzDecay(unsigned seed)
{
    const double sr = 44100.0;
    Proc h;
    h.setDefaults();
    h.configure(sr);
    std::mt19937 gen(seed);
    std::uniform_real_distribution<double> uni01(0.0, 1.0);
    const std::vector<std::pair<const char*, std::pair<double, double>>> ranges {
        { "predelay", { 0, 250 } }, { "earlylevel", { -60, 6 } },
        { "earlysoft", { 0, 100 } }, { "wash", { 0, 100 } },
        { "decay", { 0.2, 12 } }, { "size", { 50, 200 } },
        { "damphigh", { 0, 100 } }, { "dampmid", { 0, 100 } }, { "damplow", { 0, 100 } },
        { "harmonics", { 0, 100 } }, { "moddepth", { 0, 100 } },
        { "modrate", { 0.05, 4 } }, { "dry", { 0, 100 } }, { "wet", { 0, 100 } },
        { "cardmorph", { 0, 100 } }
    };
    juce::AudioBuffer<float> buf(2, 512);
    for (int block = 0; block < 6 * 44100 / 512; ++block)
    {
        for (const auto& r : ranges)
            h.setRaw(r.first, r.second.first + uni01(gen) * (r.second.second - r.second.first));
        h.setChoice("card_a", static_cast<int>(uni01(gen) * 11.99));
        h.setChoice("card_b", static_cast<int>(uni01(gen) * 11.99));
        for (int ch = 0; ch < 2; ++ch)
        {
            auto* w = buf.getWritePointer(ch);
            for (int i = 0; i < 512; ++i)
                w[i] = static_cast<float>(uni01(gen) * 1.7 - 0.85);
        }
        h.proc.processBlock(buf, h.midi);
    }
    // Return Decay to minimum (user intent) and prove no autonomous sustain.
    h.setRaw("decay", 0.2);
    h.setChoice("card_a", 0);
    h.setRaw("cardmorph", 0.0);
    h.setRaw("dry", 0.0);
    buf.clear();
    Signal tail(2, std::vector<double>(static_cast<size_t>(6.0 * sr), 0.0));
    const auto out = renderSignal<float>(h, tail, 512, sr);
    const double lastRms = rmsBetween(out, 5.0, 6.0, sr);
    char msg[200];
    std::snprintf(msg, sizeof(msg), "fuzz seed %u: silence after fuzz < -60 dBFS (%.1f dB)",
                  seed, toDb(lastRms));
    check(allFinite(out) && toDb(lastRms) < -60.0, msg);
}

// ---------- G5: invariance ----------

int firstOnsetMs(const Signal& s, double sampleRate)
{
    double peak = peakOf(s);
    if (peak <= 0.0)
        return -1;
    const double threshold = juce::jmax(1.0e-4, 0.01 * peak);
    for (int ch = 0; ch < static_cast<int>(s.size()); ++ch)
        for (int i = 0; i < static_cast<int>(s[static_cast<size_t>(ch)].size()); ++i)
            if (std::abs(s[static_cast<size_t>(ch)][static_cast<size_t>(i)]) > threshold)
                return static_cast<int>(i * 1000.0 / sampleRate);
    return -1;
}

Signal renderPredelayProbe(double sampleRate, double predelayMs)
{
    Proc h;
    applyDefaultsWet(h);
    h.setRaw("predelay", predelayMs);
    h.setRaw("earlylevel", -60.0);
    h.setRaw("wash", 0.0);
    h.setRaw("decay", 0.2);
    h.setRaw("size", 100.0);
    h.setChoice("card_a", 0);
    h.setRaw("cardmorph", 0.0);
    h.configure(sampleRate);
    const auto input = makeSignal(2, static_cast<int>(0.35 * sampleRate), 0);
    return renderSignal<float>(h, input, 512, sampleRate);
}

void testInvariance()
{
    std::printf("G5 partition / rate invariance, reset-equals-fresh\n");
    const double sr = 44100.0;
    const auto input = makeSignal(2, static_cast<int>(1.0 * sr), 1, 0.0, 31);

    const auto renderP = [&](int blockSize)
    {
        Proc h;
        h.setDefaults();
        h.setRaw("decay", 3.5);
        h.setRaw("wash", 40.0);
        h.setChoice("card_a", 4);
        h.setChoice("card_b", 9);
        h.setRaw("cardmorph", 35.0);
        h.configure(sr);
        return renderSignal<float>(h, input, blockSize, sr);
    };

    const auto ref = renderP(512);
    for (int blockSize : { 1, 63, 64, 127, 1024, 16384 })
    {
        char msg[128];
        std::snprintf(msg, sizeof(msg), "block size %d bit-exact vs 512", blockSize);
        check(signalsBitEqual(ref, renderP(blockSize)), msg);
    }

    // Zero-length blocks interleaved must not advance state.
    {
        Proc h;
        h.setDefaults();
        h.configure(sr);
        Signal out(2, std::vector<double>(input[0].size(), 0.0));
        juce::AudioBuffer<float> buf(2, 128);
        juce::AudioBuffer<float> empty(2, 0);
        int pos = 0;
        while (pos < static_cast<int>(input[0].size()))
        {
            h.proc.processBlock(empty, h.midi); // zero-length
            const int n = juce::jmin(128, static_cast<int>(input[0].size()) - pos);
            buf.setSize(2, n, false, false, true);
            for (int ch = 0; ch < 2; ++ch)
            {
                auto* w = buf.getWritePointer(ch);
                for (int i = 0; i < n; ++i)
                    w[i] = static_cast<float>(input[static_cast<size_t>(ch)][static_cast<size_t>(pos + i)]);
            }
            h.proc.processBlock(buf, h.midi);
            for (int ch = 0; ch < 2; ++ch)
            {
                const auto* r = buf.getReadPointer(ch);
                for (int i = 0; i < n; ++i)
                    out[static_cast<size_t>(ch)][static_cast<size_t>(pos + i)] = r[i];
            }
            pos += n;
        }
        Proc fresh;
        fresh.setDefaults();
        fresh.configure(sr);
        const auto expected = renderSignal<float>(fresh, input, 128, sr);
        check(signalsBitEqual(out, expected), "zero-length blocks are inert");
    }

    // Reset-equals-fresh.
    {
        Proc h;
        h.setDefaults();
        h.configure(sr);
        (void) renderSignal<float>(h, input, 512, sr);
        h.configure(sr); // re-prepare resets engine state
        const auto rerun = renderSignal<float>(h, input, 512, sr);
        Proc fresh;
        fresh.setDefaults();
        fresh.configure(sr);
        const auto expected = renderSignal<float>(fresh, input, 512, sr);
        check(signalsBitEqual(rerun, expected), "reset-equals-fresh bit-exact");
    }

    // Pre-delay differential onset at three rates (B2/B3 physical time).
    for (double rate : { 44100.0, 96000.0, 192000.0 })
    {
        const auto at0 = renderPredelayProbe(rate, 0.0);
        const auto at100 = renderPredelayProbe(rate, 100.0);
        const int shift = firstOnsetMs(at100, rate) - firstOnsetMs(at0, rate);
        char msg[160];
        std::snprintf(msg, sizeof(msg),
                      "pre-delay onset shift at %.0f Hz = %d ms (need 100 +/- 3)", rate, shift);
        check(shift >= 97 && shift <= 103, msg);
    }
}

// ---------- G6: stereo balance ----------

void testStereoBalance()
{
    std::printf("G6 stereo balance\n");
    const double sr = 44100.0;
    for (int card : { 0, 7, 10 })
    {
        Proc h;
        applyDefaultsWet(h);
        h.setChoice("card_a", card);
        h.setRaw("cardmorph", 0.0);
        h.configure(sr);
        const auto input = makeSignal(2, static_cast<int>(2.0 * sr), 1, 0.0, 41);
        const auto out = renderSignal<float>(h, input, 512, sr);
        const double l = channelRmsBetween(out, 0, 0.2, 2.0, sr);
        const double r = channelRmsBetween(out, 1, 0.2, 2.0, sr);
        const double diffDb = std::abs(toDb(l) - toDb(r));
        char msg[160];
        std::snprintf(msg, sizeof(msg), "card %d uncorrelated L/R RMS diff %.2f dB (need < 1)", card, diffDb);
        check(l > 0.0 && r > 0.0 && diffDb < 1.0, msg);
    }
    {
        Proc h;
        applyDefaultsWet(h);
        h.configure(sr);
        auto input = makeSignal(2, static_cast<int>(2.0 * sr), 1, 0.0, 43);
        input[1] = input[0]; // dual mono
        const auto out = renderSignal<float>(h, input, 512, sr);
        const double l = channelRmsBetween(out, 0, 0.2, 2.0, sr);
        const double r = channelRmsBetween(out, 1, 0.2, 2.0, sr);
        const double diffDb = std::abs(toDb(l) - toDb(r));
        char msg[160];
        std::snprintf(msg, sizeof(msg), "dual-mono L/R RMS diff %.2f dB (need < 0.5)", diffDb);
        check(l > 0.0 && r > 0.0 && diffDb < 0.5, msg);
    }
}

// ---------- G7: every control audibly works ----------

double goertzelMagnitude(const Signal& s, int channel, double freqHz,
                         double t0s, double t1s, double sampleRate)
{
    const auto& ch = s[static_cast<size_t>(channel)];
    const int a = static_cast<int>(t0s * sampleRate);
    const int b = static_cast<int>(t1s * sampleRate);
    std::complex<double> sum(0.0, 0.0);
    for (int i = a; i < b; ++i)
    {
        const double angle = -2.0 * 3.141592653589793 * freqHz * i / sampleRate;
        sum += ch[static_cast<size_t>(i)] * std::exp(std::complex<double>(0.0, angle));
    }
    return std::abs(sum);
}

void testControlAudibility()
{
    std::printf("G7 control audibility\n");
    const double sr = 44100.0;

    // Damp High on an 8 kHz tail.
    {
        const auto renderDamp = [&](double dampHigh)
        {
            Proc h;
            applyDefaultsWet(h);
            h.setRaw("damphigh", dampHigh);
            h.setRaw("dampmid", 0.0);
            h.setRaw("damplow", 0.0);
            h.setRaw("earlylevel", -60.0);
            h.configure(sr);
            const auto input = makeToneAtRate(2, static_cast<int>(2.0 * sr), 8000.0, sr, 0.2);
            return renderSignal<float>(h, input, 512, sr);
        };
        const double off = rmsBetween(renderDamp(0.0), 1.0, 2.0, sr);
        const double on = rmsBetween(renderDamp(100.0), 1.0, 2.0, sr);
        char msg[160];
        std::snprintf(msg, sizeof(msg), "Damp High 100%% cuts 8 kHz tail by %.1f dB (need >= 6)",
                      toDb(off) - toDb(on));
        check(off > 0.0 && toDb(off) - toDb(on) >= 6.0, msg);
    }
    // Damp Low on a 60 Hz tail.
    {
        const auto renderDamp = [&](double dampLow)
        {
            Proc h;
            applyDefaultsWet(h);
            h.setRaw("damplow", dampLow);
            h.setRaw("dampmid", 0.0);
            h.setRaw("damphigh", 0.0);
            h.setRaw("earlylevel", -60.0);
            h.configure(sr);
            const auto input = makeToneAtRate(2, static_cast<int>(2.0 * sr), 60.0, sr, 0.2);
            return renderSignal<float>(h, input, 512, sr);
        };
        const double off = rmsBetween(renderDamp(0.0), 1.0, 2.0, sr);
        const double on = rmsBetween(renderDamp(100.0), 1.0, 2.0, sr);
        char msg[160];
        std::snprintf(msg, sizeof(msg), "Damp Low 100%% cuts 60 Hz tail by %.1f dB (need >= 6)",
                      toDb(off) - toDb(on));
        check(off > 0.0 && toDb(off) - toDb(on) >= 6.0, msg);
    }
    // Decay tail energy.
    {
        const auto renderDecay = [&](double decayS)
        {
            Proc h;
            applyDefaultsWet(h);
            h.setRaw("decay", decayS);
            h.configure(sr);
            const auto input = makeSignal(2, static_cast<int>(4.0 * sr), 0);
            return renderSignal<float>(h, input, 512, sr);
        };
        const double shortTail = rmsBetween(renderDecay(0.5), 3.0, 4.0, sr);
        const double longTail = rmsBetween(renderDecay(6.0), 3.0, 4.0, sr);
        char msg[160];
        std::snprintf(msg, sizeof(msg), "Decay 6 s vs 0.5 s tail at 3-4 s: %.1f dB (need >= 10)",
                      toDb(longTail) - toDb(shortTail));
        check(toDb(longTail) - toDb(shortTail) >= 10.0, msg);
    }
    // Wash crest over the first 200 ms of the wet build-up.
    {
        const auto renderWash = [&](double wash)
        {
            Proc h;
            applyDefaultsWet(h);
            h.setRaw("wash", wash);
            h.setRaw("earlylevel", -60.0);
            h.setRaw("predelay", 0.0);
            h.configure(sr);
            const auto input = makeSignal(2, static_cast<int>(0.3 * sr), 0);
            return renderSignal<float>(h, input, 512, sr);
        };
        const auto crest = [&](const Signal& s)
        {
            const int n = static_cast<int>(0.2 * sr);
            double peak = 0.0, sum = 0.0;
            long long count = 0;
            for (const auto& ch : s)
                for (int i = 0; i < n; ++i)
                {
                    peak = juce::jmax(peak, std::abs(ch[static_cast<size_t>(i)]));
                    sum += ch[static_cast<size_t>(i)] * ch[static_cast<size_t>(i)];
                    ++count;
                }
            const double rms = std::sqrt(sum / static_cast<double>(count));
            return rms > 0.0 ? peak / rms : 0.0;
        };
        const double c0 = crest(renderWash(0.0));
        const double c100 = crest(renderWash(100.0));
        char msg[200];
        std::snprintf(msg, sizeof(msg), "Wash crest 0%%=%.2f 100%%=%.2f ratio %.1f dB (need >= 3 lower)",
                      c0, c100, 20.0 * std::log10(juce::jmax(1.0e-9, c0 / juce::jmax(1.0e-9, c100))));
        check(c100 > 0.0 && 20.0 * std::log10(c0 / c100) >= 3.0, msg);
    }
    // Harmonics: 2nd harmonic of a loud 200 Hz tail tone.
    {
        const auto renderHarm = [&](double harm)
        {
            Proc h;
            applyDefaultsWet(h);
            h.setRaw("harmonics", harm);
            h.setRaw("moddepth", 0.0);
            h.setRaw("earlylevel", -60.0);
            h.setRaw("wash", 0.0);
            h.setRaw("decay", 6.0);
            h.configure(sr);
            const auto input = makeToneAtRate(2, static_cast<int>(2.0 * sr), 200.0, sr, 1.0, 0.95);
            return renderSignal<float>(h, input, 512, sr);
        };
        const auto ratioDb = [&](const Signal& s)
        {
            const double f1 = goertzelMagnitude(s, 0, 200.0, 1.0, 1.5, sr);
            const double f2 = goertzelMagnitude(s, 0, 400.0, 1.0, 1.5, sr);
            return f1 > 0.0 ? toDb(f2) - toDb(f1) : -300.0;
        };
        const double r0 = ratioDb(renderHarm(0.0));
        const double r100 = ratioDb(renderHarm(100.0));
        char msg[200];
        std::snprintf(msg, sizeof(msg), "Harmonics 2nd harmonic: 0%%=%.1f dB 100%%=%.1f dB (need >= 6 rise)",
                      r0, r100);
        check(r100 - r0 >= 6.0, msg);
    }
    // Mod Depth render difference.
    {
        const auto renderMod = [&](double depth)
        {
            Proc h;
            applyDefaultsWet(h);
            h.setRaw("moddepth", depth);
            h.configure(sr);
            const auto input = makeSignal(2, static_cast<int>(1.0 * sr), 1, 0.0, 53);
            return renderSignal<float>(h, input, 512, sr);
        };
        const auto off = renderMod(0.0);
        const auto on = renderMod(100.0);
        const double rel = relativeDiff(on, off);
        char msg[160];
        std::snprintf(msg, sizeof(msg), "Mod Depth 0 vs 100 %% relative diff %.3f (need >= 0.05)", rel);
        check(rel >= 0.05, msg);
    }
    // Every card changes the render.
    {
        const auto input = makeSignal(2, static_cast<int>(0.7 * sr), 1, 0.0, 61);
        const auto renderCard = [&](int card)
        {
            Proc h;
            applyDefaultsWet(h);
            h.setChoice("card_a", card);
            h.setRaw("cardmorph", 0.0);
            h.configure(sr);
            return renderSignal<float>(h, input, 512, sr);
        };
        const auto jan = renderCard(0);
        for (int card = 1; card < 12; ++card)
        {
            const double rel = relativeDiff(renderCard(card), jan);
            char msg[160];
            std::snprintf(msg, sizeof(msg), "card %d differs from January by %.3f (need > 0.01)", card, rel);
            check(rel > 0.01, msg);
        }
    }
}

// ---------- G10: hostile input recovery + double precision + mono ----------

void testHostileAndFormats()
{
    std::printf("G10 hostile recovery, double precision, mono\n");
    const double sr = 44100.0;
    const auto impulse = makeSignal(2, static_cast<int>(1.0 * sr), 0);

    const auto renderFreshImpulsePeak = [&]()
    {
        Proc h;
        applyDefaultsWet(h);
        h.configure(sr);
        const auto out = renderSignal<float>(h, impulse, 512, sr);
        return peakOf(out);
    };
    const double freshPeak = renderFreshImpulsePeak();

    {
        Proc h;
        applyDefaultsWet(h);
        h.configure(sr);
        // 0.2 s of hostile samples inside sanitised bounds.
        Signal hostile(2, std::vector<double>(static_cast<size_t>(0.2 * sr), 0.0));
        const double stimulation[] = {
            std::numeric_limits<double>::quiet_NaN(),
            std::numeric_limits<double>::infinity(),
            -std::numeric_limits<double>::infinity(),
            1000.0, -1000.0, 1.0e30, -1.0e30, 0.9
        };
        for (int ch = 0; ch < 2; ++ch)
            for (size_t i = 0; i < hostile[static_cast<size_t>(ch)].size(); ++i)
                hostile[static_cast<size_t>(ch)][i] = stimulation[i % 8];
        const auto hostileOut = renderSignal<float>(h, hostile, 512, sr);
        check(allFinite(hostileOut) && peakOf(hostileOut) <= 2.0,
              "hostile segment renders finite and bounded");

        Signal silence(2, std::vector<double>(static_cast<size_t>(6.0 * sr), 0.0));
        const auto silenceOut = renderSignal<float>(h, silence, 512, sr);
        const double tailRms = rmsBetween(silenceOut, 5.0, 6.0, sr);
        char msg[160];
        std::snprintf(msg, sizeof(msg), "after hostile + 6 s silence RMS %.2e (< -50 dBFS)", tailRms);
        check(allFinite(silenceOut) && toDb(tailRms) < -50.0, msg);

        const auto afterImpulse = renderSignal<float>(h, impulse, 512, sr);
        const double ratio = peakOf(afterImpulse) / juce::jmax(1.0e-12, freshPeak);
        char msg2[160];
        std::snprintf(msg2, sizeof(msg2), "post-hostile impulse peak ratio vs fresh %.3f (need 0.8..1.25)", ratio);
        check(ratio >= 0.8 && ratio <= 1.25, msg2);
    }

    // Double precision bounded and close to float.
    {
        Proc hf;
        hf.setDefaults();
        hf.configure(sr);
        const auto inF = makeSignal(2, static_cast<int>(1.0 * sr), 1, 0.0, 71);
        const auto outF = renderSignal<float>(hf, inF, 512, sr);

        Proc hd;
        hd.setDefaults();
        hd.configure(sr);
        const auto outD = renderSignal<double>(hd, inF, 512, sr);
        double maxDiff = 0.0;
        for (size_t ch = 0; ch < outF.size(); ++ch)
            for (size_t i = 0; i < outF[ch].size(); ++i)
                maxDiff = juce::jmax(maxDiff, std::abs(outF[ch][i] - outD[ch][i]));
        char msg[160];
        std::snprintf(msg, sizeof(msg), "double vs float max diff %.4f (need < 0.05), peak %.3f",
                      maxDiff, peakOf(outD));
        check(allFinite(outD) && peakOf(outD) <= 2.0 && maxDiff < 0.05, msg);
    }

    // Mono bus: bounded, wet audible, tail decays.
    {
        Proc h;
        applyDefaultsWet(h);
        h.configure(sr, 1);
        const auto input = makeSignal(1, static_cast<int>(3.0 * sr), 0);
        const auto out = renderSignal<float>(h, input, 512, sr);
        const double early = rmsBetween(out, 0.05, 0.5, sr);
        const double late = rmsBetween(out, 2.5, 3.0, sr);
        char msg[200];
        std::snprintf(msg, sizeof(msg), "mono wet early RMS %.4f, late %.2e, peak %.3f",
                      early, late, peakOf(out));
        check(allFinite(out) && peakOf(out) <= 2.0 && early > 0.001
              && toDb(early) - toDb(late) >= 20.0, msg);
    }
}

// ---------- G1 (cont.): state round-trip and corrupt state ----------

void testState()
{
    std::printf("G1 state round-trip and corrupt state\n");
    const double sr = 44100.0;
    const auto input = makeSignal(2, static_cast<int>(0.7 * sr), 1, 0.0, 83);

    Proc h;
    h.setRaw("predelay", 37.5);
    h.setRaw("earlylevel", -3.0);
    h.setRaw("decay", 5.25);
    h.setRaw("size", 140.0);
    h.setRaw("wash", 25.0);
    h.setRaw("cardmorph", 60.0);
    h.setChoice("card_a", 3);
    h.setChoice("card_b", 8);
    h.setRaw("dry", 40.0);
    h.setRaw("wet", 90.0);
    h.configure(sr);
    const auto outA = renderSignal<float>(h, input, 512, sr);

    juce::MemoryBlock block;
    h.proc.getStateInformation(block);

    Proc restored;
    restored.proc.setStateInformation(block.getData(), static_cast<int>(block.getSize()));
    bool valuesMatch = true;
    for (auto& kv : h.byId)
    {
        auto* other = restored.param(kv.first.c_str());
        if (other == nullptr
            || std::abs(other->getValue() - kv.second->getValue()) > 1.0e-6f)
            valuesMatch = false;
    }
    check(valuesMatch, "state round-trip preserves every parameter value");
    restored.configure(sr);
    const auto outB = renderSignal<float>(restored, input, 512, sr);
    check(signalsBitEqual(outA, outB), "state round-trip re-render bit-exact");

    // Garbage bytes and truncated state must be inert.
    {
        Proc g;
        g.setDefaults();
        const unsigned char garbage[] = { 0x00, 0xFF, 0x10, 0x42, 0x77, 0x01, 0x99 };
        g.proc.setStateInformation(garbage, sizeof(garbage));
        check(std::abs(g.getRaw("decay") - 2.8) < 0.011,
              "garbage state leaves defaults intact");
        const int half = juce::jmax(1, static_cast<int>(block.getSize()) / 2);
        g.proc.setStateInformation(block.getData(), half);
        g.configure(sr);
        const auto out = renderSignal<float>(g, input, 512, sr);
        check(allFinite(out) && peakOf(out) <= 2.0, "truncated state render safe");
    }
    // Crafted out-of-range XML clamps to legal ranges.
    {
        Proc g;
        g.setDefaults();
        auto xml = std::make_unique<juce::XmlElement>("yoinreverb");
        xml->setAttribute("predelay", 99999.0);
        xml->setAttribute("decay", -50.0);
        xml->setAttribute("earlylevel", 12345.0);
        xml->setAttribute("card_a", 99);
        xml->setAttribute("card_b", -3);
        xml->setAttribute("wash", 4321.0);
        juce::MemoryBlock crafted;
        g.proc.copyXmlToBinary(*xml, crafted);
        g.proc.setStateInformation(crafted.getData(), static_cast<int>(crafted.getSize()));
        check(std::abs(g.getRaw("predelay") - 250.0) < 0.011, "crafted predelay clamps to max");
        check(std::abs(g.getRaw("decay") - 0.2) < 0.011, "crafted decay clamps to min");
        check(std::abs(g.getRaw("earlylevel") - 6.0) < 0.011, "crafted early level clamps to max");
        check(g.getChoice("card_a") == 11, "crafted card_a clamps to last");
        check(g.getChoice("card_b") == 0, "crafted card_b clamps to first");
        g.configure(sr);
        const auto out = renderSignal<float>(g, input, 512, sr);
        check(allFinite(out) && peakOf(out) <= 2.0, "crafted state render safe");
    }
}

void testDefaultsSmoke()
{
    const double sr = 44100.0;
    Proc h;
    h.setDefaults();
    h.configure(sr);
    const auto input = makeSignal(2, static_cast<int>(1.0 * sr), 1, 0.0, 97);
    const auto out = renderSignal<float>(h, input, 512, sr);
    check(allFinite(out) && peakOf(out) <= 2.0 && rmsBetween(out, 0.1, 1.0, sr) > 0.01,
          "defaults render a live bounded wet+dry signal");
    check(h.proc.getFdnLineLevel(0) >= 0.0f, "FDN telemetry readable");
}
} // namespace

int main(int argc, char** argv)
{
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 1;
    std::printf("YoinReverb headless harness, rounds=%d\n", rounds);

    testPrimeTable();
    testDampingGrid();
    testParameterRecord();
    testDefaultsSmoke();
    testNeutrals();
    testBoundedCorners();
    testInvariance();
    testStereoBalance();
    testControlAudibility();
    testHostileAndFormats();
    testState();
    testDecayGate();
    testEffectiveDecay();
    for (int r = 0; r < rounds; ++r)
        testFuzzDecay(1000u + static_cast<unsigned>(r) * 7919u);

    std::printf("\nRESULT: checks=%d failures=%d\n", checks, failures);
    return failures == 0 ? 0 : 1;
}

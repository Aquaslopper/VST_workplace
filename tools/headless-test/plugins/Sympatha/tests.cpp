#include "PluginProcessor.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace
{
constexpr double kTwoPi = 6.28318530717958647692;

int failures = 0;
int passes = 0;
int skips = 0;
std::map<std::string, int> failuresByLaw;

std::string lawTag (const std::string& m)
{
    if (! m.empty() && m[0] == '[')
    {
        const auto close = m.find (']');

        if (close != std::string::npos)
            return m.substr (0, close + 1);
    }

    return "[other]";
}

void fail (const std::string& m)
{
    ++failures;
    ++failuresByLaw[lawTag (m)];
    std::printf ("  [FAIL] %s\n", m.c_str());
}

void ok (const std::string& m)
{
    ++passes;
    std::printf ("  [ok]   %s\n", m.c_str());
}

void skip (const std::string& m)
{
    ++skips;
    std::printf ("  [skip] %s\n", m.c_str());
}

void note (const std::string& m)
{
    std::printf ("  [note] %s\n", m.c_str());
}

std::string num (double v)
{
    char buf[64];
    std::snprintf (buf, sizeof buf, "%.6g", v);
    return buf;
}

std::string trim (std::string s)
{
    std::size_t b = 0;
    std::size_t e = s.size();

    while (b < e && std::isspace ((unsigned char) s[b]) != 0) ++b;
    while (e > b && std::isspace ((unsigned char) s[e - 1]) != 0) --e;

    return s.substr (b, e - b);
}

std::string lower (std::string s)
{
    for (auto& c : s)
        c = static_cast<char> (std::tolower ((unsigned char) c));

    return s;
}

bool containsAny (const std::string& haystack, const std::vector<std::string>& needles)
{
    const auto hay = lower (haystack);

    for (const auto& n : needles)
        if (hay.find (lower (n)) != std::string::npos)
            return true;

    return false;
}

struct NumTok
{
    bool found = false;
    double value = 0.0;
    int decimals = 0;
};

NumTok lastNumber (const juce::String& s)
{
    const auto t = s.toStdString();
    NumTok out;

    for (std::size_t i = 0; i < t.size();)
    {
        const bool minus = t[i] == '-' && i + 1 < t.size() && std::isdigit ((unsigned char) t[i + 1]) != 0;

        if (std::isdigit ((unsigned char) t[i]) == 0 && ! minus)
        {
            ++i;
            continue;
        }

        std::size_t j = minus ? i + 1 : i;
        int decimals = 0;
        bool dot = false;

        while (j < t.size() && (std::isdigit ((unsigned char) t[j]) != 0 || (t[j] == '.' && ! dot)))
        {
            if (t[j] == '.')
                dot = true;
            else if (dot)
                ++decimals;

            ++j;
        }

        out.found = true;
        out.value = std::atof (t.substr (i, j - i).c_str());
        out.decimals = decimals;
        i = j;
    }

    return out;
}

enum class Unit { None, Level, Percent, Hertz, Time, Cents, Ratio };

Unit unitOf (const juce::String& text)
{
    const auto t = lower (text.trim().toStdString());

    if (t.size() < 2)
        return Unit::None;

    if (t.compare (t.size() - 2, 2, "db") == 0)  return Unit::Level;
    if (t[t.size() - 1] == '%')                  return Unit::Percent;
    if (t.compare (t.size() - 3, 3, "khz") == 0) return Unit::Hertz;
    if (t.compare (t.size() - 2, 2, "hz") == 0)  return Unit::Hertz;
    if (t.compare (t.size() - 2, 2, "ms") == 0)  return Unit::Time;
    if (t.compare (t.size() - 2, 2, "ct") == 0)  return Unit::Cents;
    if (t.compare (t.size() - 2, 2, ":1") == 0)  return Unit::Ratio;
    if (t[t.size() - 1] == 's')                  return Unit::Time;

    return Unit::None;
}

std::vector<std::string> acceptedLabels (Unit u)
{
    switch (u)
    {
        case Unit::Level:   return { "dB" };
        case Unit::Percent: return { "%", "percent" };
        case Unit::Hertz:   return { "Hz", "kHz" };
        case Unit::Time:    return { "s", "ms", "sec", "seconds" };
        case Unit::Cents:   return { "ct", "cent", "cents" };
        case Unit::Ratio:   return { ":1", "x", "ratio" };
        case Unit::None:    break;
    }

    return {};
}

bool labelMatches (const std::string& label, const std::vector<std::string>& accepted)
{
    const auto candidate = lower (trim (label));

    for (const auto& token : accepted)
        if (candidate == lower (trim (token)))
            return true;

    return false;
}

std::vector<std::string> unitTokens (const std::string& cell)
{
    std::vector<std::string> out;
    const auto open = cell.find ('(');
    const auto close = cell.rfind (')');

    if (open == std::string::npos || close == std::string::npos || close <= open)
        return out;

    std::string cur;

    for (std::size_t i = open + 1; i < close; ++i)
    {
        if (cell[i] == '/')
        {
            out.push_back (trim (cur));
            cur.clear();
        }
        else
        {
            cur.push_back (cell[i]);
        }
    }

    if (! trim (cur).empty())
        out.push_back (trim (cur));

    return out;
}

struct Record
{
    bool loaded = false;
    std::string text;
    std::vector<std::string> lines;

    bool load()
    {
        const char* paths[] { "plugins/Sympatha/DESIGN.md",
                              "../plugins/Sympatha/DESIGN.md",
                              "../../plugins/Sympatha/DESIGN.md",
                              "../../../plugins/Sympatha/DESIGN.md" };

        for (const auto* path : paths)
        {
            if (auto* f = std::fopen (path, "rb"))
            {
                char chunk[4096];
                std::size_t n = 0;

                while ((n = std::fread (chunk, 1, sizeof chunk, f)) > 0)
                    text.append (chunk, n);

                std::fclose (f);
                loaded = true;
                split();
                return true;
            }
        }

        return false;
    }

    void split()
    {
        std::string cur;

        for (const char ch : text)
        {
            if (ch == '\n')
            {
                lines.push_back (trim (cur));
                cur.clear();
            }
            else if (ch != '\r')
            {
                cur.push_back (ch);
            }
        }

        if (! cur.empty())
            lines.push_back (trim (cur));
    }

    static std::vector<std::string> cells (const std::string& line)
    {
        std::vector<std::string> out;
        std::string cur;

        for (const char ch : line)
        {
            if (ch == '|')
            {
                out.push_back (trim (cur));
                cur.clear();
            }
            else
            {
                cur.push_back (ch);
            }
        }

        out.push_back (trim (cur));

        if (! out.empty() && out.front().empty())
            out.erase (out.begin());

        if (! out.empty() && out.back().empty())
            out.pop_back();

        return out;
    }

    std::vector<std::string> rowFor (const std::string& id) const
    {
        const auto needle = "`" + id + "`";

        for (const auto& line : lines)
        {
            const auto c = cells (line);

            if (! c.empty() && c.front() == needle)
                return c;
        }

        return {};
    }

    std::vector<std::string> recordedIds() const
    {
        std::vector<std::string> out;

        for (const auto& line : lines)
        {
            const auto c = cells (line);

            if (c.size() < 4 || c.front().size() < 3 || c.front().front() != '`')
                continue;

            const auto type = lower (c[3]);

            if (type != "float" && type != "int" && type != "choice" && type != "bool")
                continue;

            const auto id = c.front().substr (1, c.front().size() - 2);

            if (! id.empty())
                out.push_back (id);
        }

        return out;
    }

    bool says (const std::vector<std::string>& phrases) const
    {
        return containsAny (text, phrases);
    }
};

struct ParamView
{
    juce::AudioProcessorParameter* p = nullptr;
    juce::AudioProcessorParameterWithID* wid = nullptr;
    juce::RangedAudioParameter* rp = nullptr;
    juce::AudioParameterFloat* f = nullptr;
    juce::AudioParameterInt* ip = nullptr;
    juce::AudioParameterChoice* c = nullptr;
    juce::AudioParameterBool* b = nullptr;
    std::string id;
    std::string name;
    std::string typeName;
    Unit unit = Unit::None;
    juce::String unitText;
    double minDisplay = 0.0;
    double maxDisplay = 0.0;

    bool isContinuous() const { return f != nullptr; }
    float defaultNorm() const { return p->getDefaultValue(); }
    float rawAt (float n) const { return rp != nullptr ? rp->convertFrom0to1 (n) : 0.0f; }
    juce::NormalisableRange<float> range() const
    {
        return rp != nullptr ? rp->getNormalisableRange() : juce::NormalisableRange<float>();
    }
    bool nameSays (const std::vector<std::string>& words) const { return containsAny (id + " " + name, words); }
};

struct Host
{
    PluginProcessor proc;
    juce::MidiBuffer midi;
    double sr = 44100.0;
    int block = 512;
    int channels = 2;
    std::vector<ParamView> params;
    std::map<std::string, std::size_t> index;

    Host() { refresh(); }

    void refresh()
    {
        params.clear();
        index.clear();

        for (auto* p : proc.getParameters())
        {
            ParamView v;
            v.p = p;
            v.wid = dynamic_cast<juce::AudioProcessorParameterWithID*> (p);
            v.rp = dynamic_cast<juce::RangedAudioParameter*> (p);
            v.f = dynamic_cast<juce::AudioParameterFloat*> (p);
            v.ip = dynamic_cast<juce::AudioParameterInt*> (p);
            v.c = dynamic_cast<juce::AudioParameterChoice*> (p);
            v.b = dynamic_cast<juce::AudioParameterBool*> (p);
            v.id = v.wid != nullptr ? v.wid->paramID.toStdString() : std::string();
            v.name = p->getName (256).toStdString();
            v.typeName = v.f != nullptr ? "Float" : v.ip != nullptr ? "Int" : v.c != nullptr ? "Choice"
                     : v.b != nullptr ? "Bool" : "Unknown";
            v.unitText = p->getText (p->getDefaultValue(), 0);
            v.unit = unitOf (v.unitText);
            const auto lo = lastNumber (p->getText (0.0f, 0));
            const auto hi = lastNumber (p->getText (1.0f, 0));
            v.minDisplay = lo.found ? lo.value : 0.0;
            v.maxDisplay = hi.found ? hi.value : 0.0;
            index[v.id] = params.size();
            params.push_back (v);
        }
    }

    ParamView* find (const std::string& id)
    {
        const auto it = index.find (id);
        return it == index.end() ? nullptr : &params[it->second];
    }

    bool configure (double sampleRate, int blockSize, int numChannels = 2)
    {
        sr = sampleRate;
        block = blockSize;
        channels = numChannels;

        auto layout = proc.getBusesLayout();
        const auto set = numChannels == 1 ? juce::AudioChannelSet::mono()
                                          : juce::AudioChannelSet::stereo();
        layout.getChannelSet (true, 0) = set;
        layout.getChannelSet (false, 0) = set;

        const bool accepted = proc.setBusesLayout (layout);
        proc.setRateAndBufferSizeDetails (sr, blockSize);
        proc.prepareToPlay (sr, blockSize);
        return accepted;
    }

    void setNorm (const std::string& id, float v)
    {
        if (auto* view = find (id))
            view->p->setValueNotifyingHost (juce::jlimit (0.0f, 1.0f, v));
    }

    float getNorm (const std::string& id)
    {
        auto* view = find (id);
        return view != nullptr ? view->p->getValue() : -1.0f;
    }

    void setAllDefaults()
    {
        for (auto& v : params)
            v.p->setValueNotifyingHost (v.p->getDefaultValue());
    }

    void setAllNorm (float n)
    {
        for (auto& v : params)
            v.p->setValueNotifyingHost (juce::jlimit (0.0f, 1.0f, n));
    }
};

struct Render
{
    std::vector<float> l, r;

    double rms() const
    {
        if (l.empty())
            return 0.0;

        double sum = 0.0;

        for (std::size_t i = 0; i < l.size(); ++i)
            sum += (double) l[i] * (double) l[i] + (double) r[i] * (double) r[i];

        return std::sqrt (sum / (double) (l.size() * 2));
    }

    double peak() const
    {
        double p = 0.0;

        for (std::size_t i = 0; i < l.size(); ++i)
        {
            p = std::max (p, std::abs ((double) l[i]));
            p = std::max (p, std::abs ((double) r[i]));
        }

        return p;
    }

    bool allFinite() const
    {
        for (std::size_t i = 0; i < l.size(); ++i)
            for (const double v : { (double) l[i], (double) r[i] })
                if (! (v >= -1.0e6 && v <= 1.0e6))
                    return false;

        return true;
    }
};

using Feed = std::function<void (int, float&, float&)>;

struct Player
{
    Host& host;

    explicit Player (Host& h) : host (h) {}

    Render render (int numSamples, const Feed& feed)
    {
        Render out;
        out.l.assign ((std::size_t) numSamples, 0.0f);
        out.r.assign ((std::size_t) numSamples, 0.0f);

        juce::AudioBuffer<float> buf (host.channels, std::max (1, host.block));
        int done = 0;

        while (done < numSamples)
        {
            const int n = std::min (host.block, numSamples - done);
            buf.setSize (host.channels, n, false, true, true);
            buf.clear();

            auto* left = buf.getWritePointer (0);
            auto* right = host.channels > 1 ? buf.getWritePointer (1) : left;

            for (int i = 0; i < n; ++i)
                feed (done + i, left[i], right[i]);

            host.proc.processBlock (buf, host.midi);

            std::copy (left, left + n, out.l.begin() + done);
            std::copy (host.channels > 1 ? right : left, host.channels > 1 ? right + n : left + n,
                       out.r.begin() + done);
            done += n;
        }

        return out;
    }
};

void probeSignal (int i, double sr, float& l, float& r)
{
    const double t = (double) i / sr;
    const double notePhase = std::fmod (t, 0.14);
    const double gate = notePhase > 0.02 && notePhase < 0.09 ? 1.0 : 0.0;
    const double tone = 0.34 * std::sin (kTwoPi * 220.0 * t) + 0.16 * std::sin (kTwoPi * 331.0 * t);
    l = (float) (tone * gate);
    r = (float) (0.85 * tone * gate);
}

void hotSignal (int i, double sr, float& l, float& r)
{
    const double t = (double) i / sr;
    const double tone = 0.92 * std::sin (kTwoPi * 110.0 * t) + 0.35;
    const double spike = std::fmod (t, 0.023) < 0.00012 ? 0.95 : 0.0;
    l = (float) (tone + spike);
    r = (float) (-tone + spike);
}

Render freshRender (Host& host, int numSamples, const Feed& feed, double sr = 44100.0, int block = 512,
                    int channels = 2)
{
    host.configure (sr, block, channels);
    return Player (host).render (numSamples, feed);
}

Render renderWith (Host& host, const std::map<std::string, float>& overrides, int numSamples, const Feed& feed,
                   double sr = 44100.0, int block = 512, int channels = 2)
{
    host.setAllDefaults();

    for (const auto& kv : overrides)
        host.setNorm (kv.first, kv.second);

    return freshRender (host, numSamples, feed, sr, block, channels);
}

Render renderAutomated (Host& host, const std::map<std::string, float>& after, int numSamples, const Feed& feed,
                        double sr = 44100.0, int block = 512, int channels = 2)
{
    host.setAllDefaults();
    host.configure (sr, block, channels);

    for (const auto& kv : after)
        host.setNorm (kv.first, kv.second);

    return Player (host).render (numSamples, feed);
}

std::map<std::string, float> mixEnds (Host& host, float dry, float wet)
{
    std::map<std::string, float> o;

    for (auto& v : host.params)
    {
        if (v.nameSays ({ "wet", "mix" }))
            o[v.id] = wet;

        if (v.nameSays ({ "dry" }))
            o[v.id] = dry;
    }

    return o;
}

std::map<std::string, float> wetProbe (Host& host)
{
    return mixEnds (host, 0.0f, 1.0f);
}

std::map<std::string, float> hotProbe (Host& host)
{
    auto o = wetProbe (host);

    for (auto& v : host.params)
        if (v.isContinuous() && (v.unit == Unit::Level
                                 || v.nameSays ({ "decay", "sympathy", "mallet", "drive", "output" })))
            o[v.id] = 1.0f;

    return o;
}

double nullDepthDb (const Render& a, const Render& b)
{
    double diff = 0.0;
    double ref = 0.0;

    for (std::size_t i = 0; i < a.l.size() && i < b.l.size(); ++i)
    {
        const double dl = (double) a.l[i] - (double) b.l[i];
        const double dr = (double) a.r[i] - (double) b.r[i];
        diff += dl * dl + dr * dr;
        ref += (double) a.l[i] * (double) a.l[i] + (double) a.r[i] * (double) a.r[i];
    }

    if (ref <= 0.0)
        return diff <= 0.0 ? -200.0 : 0.0;

    if (diff <= 0.0)
        return -200.0;

    return 10.0 * std::log10 (diff / ref);
}

void checkIdentityAndUnits (Host& host, const Record& record)
{
    std::printf ("\n[1] identity, labels and units (parameter-rules.md 2.3, 2.5, 3.3, 7)\n");

    std::vector<std::string> seen;

    for (auto& v : host.params)
    {
        const auto tag = v.id.empty() ? std::string ("<no id>") : v.id;

        if (v.wid == nullptr)
            fail ("[3.3] parameter '" + tag + "' is not an AudioProcessorParameterWithID");
        else if (v.id.empty())
            fail ("[2.3] parameter '" + v.name + "' has an empty ParameterID string");
        else if (std::find (seen.begin(), seen.end(), v.id) != seen.end())
            fail ("[2.3] duplicate ParameterID '" + v.id + "'");
        else if (v.wid->getVersionHint() < 1)
            fail ("[2.3] '" + v.id + "': versionHint " + num (v.wid->getVersionHint()) + " < 1");
        else
            ok ("[2.3] id '" + v.id + "' is unique with versionHint " + num (v.wid->getVersionHint()));

        seen.push_back (v.id);

        if (v.name.empty())
            fail ("[2.5] '" + tag + "' has no display name");

        if (v.c == nullptr && v.b == nullptr)
        {
            const auto text = v.unitText.toStdString();
            const auto label = trim (v.p->getLabel().toStdString());

            if (label.empty())
                fail ("[2.5] '" + v.id + "' declares no display unit: getLabel() is empty while the value reads '"
                      + text + "' (docs require withLabel(displayUnit) so hosts show the unit the editor shows)");
            else if (! labelMatches (label, acceptedLabels (v.unit)))
                fail ("[2.5] '" + v.id + "' label '" + label + "' does not declare the displayed unit '" + text + "'");
            else
                ok ("[2.5] '" + v.id + "' label '" + label + "' declares the displayed unit");

            const auto words = lower (v.unitText.toStdString() + " " + v.p->getText (0.0f, 0).toStdString()
                                      + " " + v.p->getText (1.0f, 0).toStdString());

            for (const auto* forbidden : { "dbfs", "decibel", "linear gain" })
                if (words.find (forbidden) != std::string::npos)
                    fail ("[2.5] '" + v.id + "' displays '" + forbidden + "' (docs fix the unit spelling)");
        }

        if (! record.loaded)
            continue;

        const auto cells = record.rowFor (v.id);

        if (cells.empty())
        {
            fail ("[7] '" + v.id + "' has no parameter-record row in the plugin design note");
        }
        else if (cells.size() > 3 && lower (cells[3]) != lower (v.typeName))
        {
            fail ("[7] '" + v.id + "' record type '" + cells[3] + "' does not match the exposed " + v.typeName);
        }
        else if (cells.size() > 2 && v.unit != Unit::None)
        {
            const auto declared = unitTokens (cells[2]);
            bool matched = false;

            for (const auto& token : declared)
                matched = matched || labelMatches (token, acceptedLabels (v.unit));

            if (! matched)
                fail ("[7] '" + v.id + "' record unit '" + cells[2] + "' does not declare '"
                      + v.unitText.toStdString() + "'");
        }
    }

    if (! record.loaded)
        skip ("[7] parameter record not reachable from the working directory; record checks skipped");

    for (const auto& id : record.recordedIds())
        if (std::find (seen.begin(), seen.end(), id) == seen.end())
            fail ("[7] parameter record lists '" + id + "' but the plugin exposes no such parameter");
}

void checkChoiceLists (Host& host, const Record& record)
{
    std::printf ("\n[2] choice lists and their frozen order (parameter-rules.md 2.3, 3.3)\n");

    for (auto& v : host.params)
    {
        if (v.c == nullptr)
            continue;

        if (v.c->choices.isEmpty())
        {
            fail ("[3.3] choice '" + v.id + "' has an empty list");
            continue;
        }

        std::vector<std::string> names;

        for (const auto& s : v.c->choices)
            names.push_back (s.toStdString());

        auto unique = names;
        std::sort (unique.begin(), unique.end());
        unique.erase (std::unique (unique.begin(), unique.end()), unique.end());

        if (unique.size() != names.size())
            fail ("[2.3] choice '" + v.id + "' contains duplicate entries");
        else
            ok ("[2.3] choice '" + v.id + "' list is unique and ordered: " + names.front() + " ... "
                + names.back());

        if (v.p->getNumSteps() != (int) names.size())
            fail ("[3.3] choice '" + v.id + "' exposes " + num (v.p->getNumSteps()) + " steps for "
                  + num ((double) names.size()) + " choices");

        if (! record.loaded)
            continue;

        const auto cells = record.rowFor (v.id);
        std::vector<std::string> declared;

        if (cells.size() > 4)
        {
            std::string cur;

            for (const char ch : cells[4])
            {
                if (ch == ',')
                {
                    std::string cleaned;
                    for (const char c2 : cur)
                        if (c2 != '`')
                            cleaned.push_back (c2);
                    declared.push_back (trim (cleaned));
                    cur.clear();
                }
                else
                {
                    cur.push_back (ch);
                }
            }

            std::string cleaned;
            for (const char c2 : cur)
                if (c2 != '`')
                    cleaned.push_back (c2);

            if (! trim (cleaned).empty())
                declared.push_back (trim (cleaned));
        }

        if (declared.empty())
            continue;

        std::string joined;

        for (const auto& d : declared)
            joined += (joined.empty() ? "" : "/") + d;

        std::string actual;

        for (const auto& n : names)
            actual += (actual.empty() ? "" : "/") + n;

        if (declared != names)
            fail ("[2.3] choice '" + v.id + "' record order '" + joined + "' differs from exposed '" + actual
                  + "' (choice list order is saved state)");
        else
            ok ("[2.3] choice '" + v.id + "' order matches the record: " + actual);
    }
}

void checkRangesAndMapping (Host& host)
{
    std::printf ("\n[3] ranges, steps and skew mapping (parameter-rules.md 3.1, 3.2, 5)\n");

    for (auto& v : host.params)
    {
        if (v.rp == nullptr)
            continue;

        const auto range = v.range();
        const auto span = (double) range.end - (double) range.start;

        if (! (range.start < range.end))
        {
            fail ("[3.2] '" + v.id + "' has start " + num (range.start) + " >= end " + num (range.end));
            continue;
        }

        if (v.b == nullptr && (! (range.interval >= 0.0f) || (double) range.interval > 0.5 * span))
            fail ("[3.2] '" + v.id + "' has an illegal interval " + num (range.interval));

        if (! (range.skew > 0.0f))
            fail ("[3.1] '" + v.id + "' has an illegal skew " + num (range.skew));

        const auto at0 = (double) range.convertFrom0to1 (0.0f);
        const auto at1 = (double) range.convertFrom0to1 (1.0f);

        if (std::abs (at0 - range.start) > 1.0e-5 * (span + 1.0)
            || std::abs (at1 - range.end) > 1.0e-5 * (span + 1.0))
            fail ("[3.1] '" + v.id + "' mapping does not reach its endpoints: " + num (at0) + " .. " + num (at1));

        double prev = at0;
        bool monotone = true;
        std::string curve;

        for (int i = 0; i <= 100; ++i)
        {
            const auto raw = (double) range.convertFrom0to1 ((float) i / 100.0f);

            if (raw < prev - 1.0e-9)
                monotone = false;

            prev = raw;

            if (i % 25 == 0)
                curve += (curve.empty() ? "" : " ") + num (raw);
        }

        if (! monotone)
            fail ("[3.1] '" + v.id + "' mapping is not monotonically increasing");
        else
            note ("[5] '" + v.id + "' curve at 0/0.25/0.5/0.75/1: " + curve);

        if (std::abs ((double) range.skew - 1.0) > 1.0e-6)
        {
            const auto centre = (double) range.convertFrom0to1 (0.5f);
            const auto mid = 0.5 * ((double) range.start + (double) range.end);

            if (! (centre > (double) range.start && centre < (double) range.end))
                fail ("[3.2] '" + v.id + "' skew centre " + num (centre) + " is not strictly interior");
            else if (std::abs (centre - mid) <= 1.0e-4 * span)
                fail ("[3.1] '" + v.id + "' skew centre equals the arithmetic midpoint, which is a linear no-op");
            else
                ok ("[3.2] '" + v.id + "' power-skew centre " + num (centre) + " is strictly interior");
        }

        if (v.f == nullptr)
            continue;

        const auto def = (double) v.f->get();
        const auto snapped = (double) range.snapToLegalValue ((float) def);

        if (std::abs (def - snapped) > 1.0e-6 * (span + 1.0))
            fail ("[3.2] '" + v.id + "' default " + num (def) + " is off its " + num (range.interval)
                  + " step grid (snaps to " + num (snapped) + ")");

        if (range.interval > 0.0f)
            note ("[3.2] '" + v.id + "' step " + num (range.interval) + " -> "
                  + num (std::floor (span / (double) range.interval + 0.5) + 1.0) + " legal values");
    }
}

void checkTextConversion (Host& host)
{
    std::printf ("\n[4] value/text conversion (parameter-rules.md 2.5)\n");

    const float points[] { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f };

    for (auto& v : host.params)
    {
        if (v.c != nullptr || v.b != nullptr || v.rp == nullptr)
            continue;

        const auto range = v.range();

        const auto textAtMin = v.p->getText (0.0f, 0);
        const auto textAtMax = v.p->getText (1.0f, 0);

        if (textAtMin.isEmpty() || textAtMax.isEmpty())
        {
            fail ("[2.5] '" + v.id + "' produces empty value text");
            continue;
        }

        if (textAtMin == textAtMax)
            fail ("[2.5] '" + v.id + "' displays the same text at both ends ('" + textAtMin.toStdString()
                  + "'): the text function ignores the value");

        bool badRoundTrip = false;
        std::string detail;

        for (const float n : points)
        {
            const auto text = v.p->getText (n, 0);
            const auto travelled = v.p->getValueForText (text);
            const auto expectedRaw = (double) range.convertFrom0to1 (n);
            const auto actualRaw = (double) range.convertFrom0to1 (travelled);

            const auto tok = lastNumber (text);
            double shownStep = tok.found ? std::pow (10.0, -tok.decimals) : 0.0;
            const auto shown = lower (text.toStdString());

            if (shown.find ("khz") != std::string::npos)
                shownStep *= 1000.0;
            else if (shown.size() > 2 && shown.compare (shown.size() - 2, 2, "ms") == 0)
                shownStep *= 0.001;

            const auto tolerance = 0.5001 * shownStep + 1.0e-6 * (std::abs (expectedRaw) + 1.0);

            if (std::abs (actualRaw - expectedRaw) > tolerance)
            {
                if (! badRoundTrip)
                    detail = "'" + text.toStdString() + "' parses back to " + num (actualRaw) + " instead of "
                           + num (expectedRaw);

                badRoundTrip = true;
            }
        }

        if (badRoundTrip)
            fail ("[2.5] '" + v.id + "' cannot be typed or pasted in its own displayed format: " + detail
                  + " (docs require withValueFromStringFunction to parse what withStringFromValueFunction shows)");
        else
            ok ("[2.5] '" + v.id + "' text round-trips at 0/0.25/0.5/0.75/1");

        if (v.unit == Unit::Hertz)
        {
            std::string wrong;

            for (int i = 0; i <= 20; ++i)
            {
                const auto n = (float) i / 20.0f;
                const auto shown = v.p->getText (n, 0).toStdString();
                const auto text = lower (shown);
                const auto tok = lastNumber (v.p->getText (n, 0));
                const bool isKHz = text.find ("khz") != std::string::npos;
                const bool isHz = ! isKHz && text.find ("hz") != std::string::npos;
                const auto hertz = tok.value * (isKHz ? 1000.0 : 1.0);

                if ((! isHz && ! isKHz) || (hertz > 1000.0 && ! isKHz) || (hertz < 1000.0 && isKHz))
                    if (wrong.empty())
                        wrong = "the value shown as '" + shown + "' is " + num (hertz) + " Hz";
            }

            if (! wrong.empty())
                fail ("[2.5] '" + v.id + "' does not switch between Hz and kHz at 1000 Hz: " + wrong);
            else
                ok ("[2.5] '" + v.id + "' switches to kHz above 1000 Hz");
        }

        if (v.unit == Unit::Time)
        {
            bool wrong = false;

            for (int i = 0; i <= 20; ++i)
            {
                const auto n = (float) i / 20.0f;
                const auto ms = 1000.0 * (double) range.convertFrom0to1 (n);
                const auto text = lower (v.p->getText (n, 0).toStdString());
                const bool isMs = text.size() > 2 && text.compare (text.size() - 2, 2, "ms") == 0;
                const bool isSec = ! isMs && ! text.empty() && text.back() == 's';

                if (ms < 1000.0 && ! isMs)
                    wrong = true;
                else if (ms > 1000.0 && ! isSec)
                    wrong = true;
            }

            if (wrong)
                fail ("[2.5] '" + v.id + "' does not display ms below 1000 ms and s above");
            else
                ok ("[2.5] '" + v.id + "' displays ms below 1000 ms and s above");
        }

        if (v.unit == Unit::Percent)
        {
            const bool zero = std::abs (v.minDisplay) < 1.0e-6;
            const bool top = std::abs (v.maxDisplay - 100.0) < 1.0e-6
                          || std::abs (v.maxDisplay - 200.0) < 1.0e-6;

            if (! zero || ! top)
                fail ("[2.5] '" + v.id + "' percent display spans " + num (v.minDisplay) + " .. "
                      + num (v.maxDisplay) + "% instead of 0 .. 100/200 %");
            else
                ok ("[2.5] '" + v.id + "' percent display spans " + num (v.minDisplay) + " .. "
                    + num (v.maxDisplay) + "%");
        }
    }
}

void checkDocumentedDefaults (Host& host, const Record& record)
{
    std::printf ("\n[5] defaults fixed by the standard (parameter-rules.md 4, AGENTS.md 6)\n");

    const bool parallelByDesign = record.loaded
                               && record.says ({ "parallel by design", "send/return", "wet-only",
                                                 "send topology", "parallel topology" });

    for (auto& v : host.params)
    {
        if (v.unit == Unit::Level && v.nameSays ({ "gain", "trim", "level", "output", "input", "volume",
                                                   "makeup" }))
        {
            const auto db = (double) v.f->get();
            const auto shown = lastNumber (v.unitText);

            if (std::abs (db) > 1.0e-6 || (shown.found && std::abs (shown.value) > 1.0e-6))
                fail ("[4] '" + v.id + "' defaults to " + v.unitText.toStdString()
                      + "; a gain/trim control is 0 dB = unity");
            else
                ok ("[4] '" + v.id + "' defaults to 0 dB (unity)");
        }

        if (v.unit == Unit::Percent && std::abs (v.maxDisplay - 200.0) < 1.0e-6)
        {
            const auto shown = lastNumber (v.unitText);

            if (! shown.found || std::abs (shown.value - 100.0) > 1.0e-6)
                fail ("[4] width control '" + v.id + "' defaults to " + v.unitText.toStdString()
                      + "; the standard fixes 0 % = mono, 100 % = normal, 200 % = wide, default 100 %");
            else
                ok ("[4] width control '" + v.id + "' defaults to the 100 % normal anchor");
        }

        if (v.unit == Unit::Percent && v.nameSays ({ "wet", "mix" }))
        {
            const auto shown = lastNumber (v.unitText);

            if (shown.found && std::abs (shown.value - 100.0) < 1.0e-6)
                ok ("[4] mix control '" + v.id + "' defaults to 100 % wet");
            else if (parallelByDesign)
                note ("[4] mix control '" + v.id + "' defaults to " + v.unitText.toStdString()
                      + " with a recorded non-insert topology");
            else
                fail ("[4] mix control '" + v.id + "' defaults to " + v.unitText.toStdString()
                      + "; an insert effect mixes 100 % wet unless the record states a parallel/send topology");
        }

        if (v.unit == Unit::Level && v.nameSays ({ "ceiling", "clip", "limit" }))
        {
            if ((double) v.f->get() > 1.0e-6)
                fail ("[4] ceiling '" + v.id + "' defaults above 0 dBFS");
            else
                ok ("[4] ceiling '" + v.id + "' defaults at or below 0 dBFS");
        }

        if (v.unit == Unit::Percent && v.nameSays ({ "pan" }))
        {
            const auto shown = lastNumber (v.unitText);

            if ((shown.found && std::abs (shown.value) > 1.0e-6) || ! shown.found)
                fail ("[4] pan '" + v.id + "' does not default to centre");
            else
                ok ("[4] pan '" + v.id + "' defaults to centre");
        }

        if (v.nameSays ({ "ratio" }) && v.unit != Unit::Ratio)
            fail ("[4] ratio '" + v.id + "' is not displayed as X:1 (reads '" + v.unitText.toStdString() + "')");
    }
}

void checkNeutralPoints (Host& host)
{
    std::printf ("\n[6] exact neutral points (parameter-rules.md 2.1, 2.2, 2.3, 4)\n");

    const Feed feed = [] (int i, float& l, float& r) { probeSignal (i, 44100.0, l, r); };
    const int samples = 4410;

    const auto silent = renderWith (host, mixEnds (host, 0.0f, 0.0f), samples, feed);
    bool anySignal = false;

    for (std::size_t i = 0; i < silent.l.size(); ++i)
        anySignal = anySignal || silent.l[i] != 0.0f || silent.r[i] != 0.0f;

    if (anySignal)
        fail ("[2.1] dry 0 % and wet 0 % are not exact digital silence (mix ends must be exact)");
    else
        ok ("[2.1] dry 0 % + wet 0 % renders bit-exact silence");

    auto dryOverrides = mixEnds (host, 1.0f, 0.0f);

    for (auto& v : host.params)
        if (v.unit == Unit::Level && v.nameSays ({ "gain", "trim", "level", "output", "input", "volume" }))
            for (auto& kv : dryOverrides)
                if (kv.first == v.id)
                    kv.second = (float) v.rp->convertTo0to1 (0.0f);

    const auto dryOnly = renderWith (host, dryOverrides, samples, feed);
    double worst = 0.0;

    for (std::size_t i = 0; i < dryOnly.l.size(); ++i)
    {
        float il = 0.0f;
        float ir = 0.0f;
        probeSignal ((int) i, 44100.0, il, ir);
        worst = std::max (worst, std::abs ((double) dryOnly.l[i] - (double) il));
        worst = std::max (worst, std::abs ((double) dryOnly.r[i] - (double) ir));
    }

    if (worst > 0.0)
        fail ("[2.2] a fully dry render is not bit-exact against the input (worst error " + num (worst) + ")");
    else
        ok ("[2.2] a fully dry render is bit-exact against the input");

    auto monoOverrides = wetProbe (host);

    for (auto& v : host.params)
        if (v.unit == Unit::Percent && std::abs (v.maxDisplay - 200.0) < 1.0e-6)
            monoOverrides[v.id] = 0.0f;

    const auto mono = renderWith (host, monoOverrides, samples, feed);
    double sideEnergy = 0.0;
    double midEnergy = 0.0;

    for (std::size_t i = 0; i < mono.l.size(); ++i)
    {
        const double d = (double) mono.l[i] - (double) mono.r[i];
        sideEnergy += d * d;
        midEnergy += 0.5 * ((double) mono.l[i] * mono.l[i] + (double) mono.r[i] * mono.r[i]);
    }

    if (sideEnergy > 0.0 || midEnergy <= 0.0)
        fail ("[4] width 0 % does not collapse to exact mono (side energy " + num (sideEnergy) + ")");
    else
        ok ("[4] width 0 % collapses to exact mono");

    int rateControls = 0;

    for (auto& v : host.params)
    {
        if (! v.nameSays ({ "rate" }) || ! v.isContinuous())
            continue;

        auto depthZero = wetProbe (host);

        for (auto& w : host.params)
            if (w.nameSays ({ "depth" }) && w.isContinuous())
                depthZero[w.id] = 0.0f;

        auto a = depthZero;
        auto b = depthZero;
        a[v.id] = 0.0f;
        b[v.id] = 1.0f;

        const auto ra = renderWith (host, a, samples, feed);
        const auto rb = renderWith (host, b, samples, feed);

        if (nullDepthDb (ra, rb) > -200.0)
            fail ("[4] '" + v.id + "' is still audibly modulating at a recorded depth of 0 "
                  "(0 = no modulation, exact by branch)");
        else
            ok ("[4] '" + v.id + "' is inert at depth 0");

        ++rateControls;
    }

    if (rateControls == 0)
        skip ("[4] no modulation-rate control exposed; depth-zero invariance not applicable");
}

void checkEveryParameterActs (Host& host)
{
    std::printf ("\n[7] every parameter does something (parameter-rules.md 2.2, 9)\n");

    const Feed feed = [] (int i, float& l, float& r) { probeSignal (i, 44100.0, l, r); };
    const int samples = 8820;
    const auto base = wetProbe (host);

    for (auto& v : host.params)
    {
        const auto def = v.defaultNorm();
        const auto lo = def * 0.5f;
        const auto hi = def + 0.5f * (1.0f - def);

        if (std::abs (hi - lo) < 1.0e-4f)
        {
            skip ("[9] '" + v.id + "' has no two distinct test values");
            continue;
        }

        auto a = base;
        auto b = base;
        a[v.id] = lo;
        b[v.id] = hi;

        const auto ra = renderAutomated (host, a, samples, feed);
        const auto rb = renderAutomated (host, b, samples, feed);
        const auto depth = nullDepthDb (ra, rb);

        if (depth < -60.0)
            fail ("[9] '" + v.id + "' is a dead control: moving it from " + num (lo) + " to " + num (hi)
                  + " changes the render by only " + num (depth) + " dB");
        else
            ok ("[9] '" + v.id + "' changes the render by " + num (depth) + " dB");
    }
}

void checkSmoothing (Host& host)
{
    std::printf ("\n[8] host changes are ramped, not jumped (parameter-rules.md 2.2)\n");

    const Feed feed = [] (int i, float& l, float& r)
    {
        const double t = (double) i / 44100.0;
        l = (float) (0.4 * std::sin (kTwoPi * 220.0 * t));
        r = (float) (0.3 * std::sin (kTwoPi * 331.0 * t));
    };
    const int warm = 2048;
    const int window = 128;
    int measured = 0;

    for (auto& v : host.params)
    {
        if (v.unit != Unit::Level)
            continue;

        auto steady = [&] (float value)
        {
            auto o = wetProbe (host);
            o[v.id] = value;
            return renderWith (host, o, warm, feed);
        };

        const auto atMin = steady (0.0f);
        const auto atMax = steady (1.0f);
        const auto swing = std::abs (atMax.rms() - atMin.rms());

        if (std::max (atMin.rms(), atMax.rms()) <= 1.0e-9 || swing < 0.1 * std::max (atMin.rms(), atMax.rms()))
        {
            note ("[2.2] '" + v.id + "' has no usable level response; ramp test not applicable");
            continue;
        }

        auto o = wetProbe (host);
        o[v.id] = 0.0f;
        host.setAllDefaults();

        for (const auto& kv : o)
            host.setNorm (kv.first, kv.second);

        host.setNorm (v.id, 0.0f);
        host.configure (44100.0, 512, 2);

        Player player (host);
        player.render (warm, feed);
        host.setNorm (v.id, 1.0f);

        const auto early = player.render (window, feed).rms();
        const auto progress = std::abs (early - atMin.rms()) / std::max (1.0e-12, swing);

        if (progress > 0.5)
            fail ("[2.2] '" + v.id + "' completed " + num (100.0 * progress)
                  + " % of its range within 2.9 ms of a host change: the declared smoother is not in the path");
        else
            ok ("[2.2] '" + v.id + "' moved " + num (100.0 * progress) + " % in 2.9 ms (ramped, not jumped)");

        ++measured;
    }

    if (measured == 0)
        skip ("[2.2] no level-type continuous parameter to measure ramping on");
}

void checkEndpointSafety (Host& host, int rounds)
{
    std::printf ("\n[9] endpoint and automation safety (parameter-rules.md 2.4, AGENTS.md 7)\n");

    const int samples = 8820;
    const auto base = hotProbe (host);

    const auto audit = [] (const std::string& label, const Render& r)
    {
        if (! r.allFinite())
        {
            fail ("[7] non-finite output at " + label);
            return;
        }

        if (r.peak() > 2.0 + 1.0e-6)
            fail ("[7] output peak " + num (r.peak()) + " breaks the mandatory [-2.0, 2.0] guard at " + label);
    };

    for (auto& v : host.params)
    {
        for (const float nrm : { 0.0f, 0.5f, 1.0f })
        {
            auto o = base;
            o[v.id] = nrm;
            audit ("'" + v.id + "' at " + num (nrm),
                   renderWith (host, o, samples, [] (int i, float& l, float& r) { hotSignal (i, 44100.0, l, r); }));
        }
    }

    ok ("[2.4] every parameter at min/centre/max stays finite and inside [-2.0, 2.0]");

    const Feed hot = [] (int i, float& l, float& r) { hotSignal (i, 44100.0, l, r); };
    audit ("defaults", renderWith (host, {}, samples, hot));

    std::map<std::string, float> allMin;
    std::map<std::string, float> allMax;

    for (auto& v : host.params)
    {
        allMin[v.id] = 0.0f;
        allMax[v.id] = 1.0f;
    }

    audit ("all parameters at minimum", renderWith (host, allMin, samples, hot));
    audit ("all parameters at maximum", renderWith (host, allMax, samples, hot));

    const auto dc = renderWith (host, wetProbe (host), 22050, [] (int, float& l, float& r)
    {
        l = 0.5f;
        r = -0.5f;
    });

    double mean = 0.0;

    for (std::size_t i = 11025; i < dc.l.size(); ++i)
        mean += (double) dc.l[i] + (double) dc.r[i];

    mean = std::abs (mean / (double) (dc.l.size() - 11025));

    if (mean > 0.005)
        fail ("[DSP_RULES 3] a DC input leaves a mean offset of " + num (mean) + "; DC blocking is mandatory");
    else
        ok ("[DSP_RULES 3] a DC input leaves a mean offset of " + num (mean));

    std::mt19937 rng (0x5EEDu);
    std::uniform_real_distribution<float> unit (0.0f, 1.0f);
    const double rates[] { 44100.0, 48000.0, 96000.0, 192000.0 };
    const int blocks[] { 1, 64, 512, 2048 };

    for (int round = 0; round < rounds; ++round)
    {
        for (const double rate : rates)
        {
            const int block = blocks[(std::size_t) round % 4];

            host.setAllDefaults();
            host.configure (rate, block, round % 2 == 0 ? 2 : 1);
            Player player (host);

            for (int i = 0; i < 4; ++i)
            {
                for (auto& v : host.params)
                    v.p->setValueNotifyingHost (unit (rng));

                const auto r = player.render (block * 4, [] (int j, float& l, float& r2)
                {
                    const double t = (double) j / 44100.0;
                    l = (float) (0.7 * std::sin (kTwoPi * 55.0 * t));
                    r2 = (float) (1.3 * std::sin (kTwoPi * 91.0 * t));
                });

                if (! r.allFinite() || r.peak() > 2.0 + 1.0e-6)
                {
                    fail ("[2.4] automation round " + num (round) + " at " + num (rate) + " Hz / block "
                          + num (block) + " left the guaranteed range");
                    break;
                }
            }
        }
    }

    ok ("[2.4] random host automation at 44.1-192 kHz stays finite and bounded");
}

void checkBlockPartition (Host& host)
{
    std::printf ("\n[10] block-size partition invariance (realtime-safety-rules.md bar B1)\n");

    const Feed feed = [] (int i, float& l, float& r) { probeSignal (i, 44100.0, l, r); };
    const int samples = 6144;
    const auto reference = renderWith (host, wetProbe (host), samples, feed, 44100.0, 512, 2);

    for (const int block : { 1, 7, 37, 64, 128, 1024 })
    {
        const auto other = renderWith (host, wetProbe (host), samples, feed, 44100.0, block, 2);
        const auto depth = nullDepthDb (reference, other);

        if (depth > -80.0)
            fail ("[B1] block size " + num (block) + " nulls against the 512 render only to " + num (depth)
                  + " dB (control-rate phase must not restart at block boundaries)");
        else
            ok ("[B1] block size " + num (block) + " nulls against 512 to " + num (depth) + " dB");
    }
}

void checkStateAndLifecycle (Host& host)
{
    std::printf ("\n[11] saved state and lifecycle (parameter-rules.md 2.3, 9; realtime-safety-rules.md B4)\n");

    host.setAllDefaults();

    std::vector<float> targets;
    std::size_t k = 0;

    for (auto& v : host.params)
    {
        const auto target = juce::jlimit (0.0f, 1.0f, 0.08f + 0.84f * (float) (k % 7) / 7.0f);
        v.p->setValueNotifyingHost (target);
        targets.push_back (v.p->getValue());
        ++k;
    }

    juce::MemoryBlock saved;
    host.proc.getStateInformation (saved);

    if (saved.getSize() == 0)
    {
        fail ("[2.3] getStateInformation produced no data");
    }
    else
    {
        std::unique_ptr<juce::XmlElement> xml (juce::AudioProcessor::getXmlFromBinary (saved.getData(),
                                                                                     (int) saved.getSize()));

        if (xml == nullptr)
        {
            fail ("[2.3] saved state is not readable XML");
        }
        else
        {
            if (xml->getTagName().isEmpty())
                fail ("[2.3] state XML has no root tag");

            for (auto& v : host.params)
                if (! v.id.empty() && ! xml->hasAttribute (v.id))
                    fail ("[2.3] state XML does not store '" + v.id + "'");

            ok ("[2.3] state XML root '" + xml->getTagName().toStdString() + "' stores every parameter");
        }
    }

    host.setAllDefaults();
    host.proc.setStateInformation (saved.getData(), (int) saved.getSize());

    std::size_t i = 0;
    bool restored = true;

    for (auto& v : host.params)
    {
        const auto expect = targets[i++];
        const auto actual = v.p->getValue();

        if (std::abs (actual - expect) > 1.0e-5f)
        {
            restored = false;
            fail ("[2.3] '" + v.id + "' restored as " + num (actual) + " instead of " + num (expect));
        }
    }

    if (restored)
        ok ("[2.3] state round-trips every parameter value");

    const Feed feed = [] (int j, float& l, float& r) { probeSignal (j, 44100.0, l, r); };

    Host used;
    used.setAllDefaults();
    const auto expected = freshRender (used, 4096, feed);
    Player (used).render (2048, feed);
    used.configure (44100.0, 512, 2);
    const auto afterReprepare = Player (used).render (4096, feed);

    if (nullDepthDb (expected, afterReprepare) > -200.0)
        fail ("[B4] prepare() does not return a used object to the never-used state (reset-equals-fresh)");
    else
        ok ("[B4] prepare() returns a used object to the never-used state");
}

void checkBlockRobustness (Host& host)
{
    std::printf ("\n[12] layout, rate and block robustness (realtime-safety-rules.md B2, B4)\n");

    const Feed feed = [] (int i, float& l, float& r) { probeSignal (i, 44100.0, l, r); };

    for (const double rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        for (const int channels : { 1, 2 })
        {
            const auto r = renderWith (host, wetProbe (host), 4096, feed, rate, 512, channels);

            if (! r.allFinite() || r.peak() > 2.0 + 1.0e-6)
                fail ("[B4] " + num (rate) + " Hz / " + num (channels) + " ch leaves the guaranteed range");
            else if (r.rms() <= 1.0e-9)
                fail ("[B4] " + num (rate) + " Hz / " + num (channels) + " ch produces exact silence");
            else
                ok ("[B4] " + num (rate) + " Hz / " + num (channels) + " ch renders rms " + num (r.rms()));
        }
    }

    host.setAllDefaults();
    host.configure (44100.0, 512, 2);

    juce::AudioBuffer<float> empty (2, 0);
    host.proc.processBlock (empty, host.midi);
    ok ("[B4] a zero-length block is handled without a crash");

    juce::AudioBuffer<float> oversized (2, 4096);
    oversized.clear();

    for (int i = 0; i < oversized.getNumSamples(); ++i)
        for (int ch = 0; ch < 2; ++ch)
            oversized.setSample (ch, i, 0.5f);

    host.proc.processBlock (oversized, host.midi);

    bool bounded = true;

    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < oversized.getNumSamples(); ++i)
            bounded = bounded && std::abs (oversized.getSample (ch, i)) <= 2.0f;

    if (! bounded)
        fail ("[B4] an oversized block breaks the output guard");
    else
        ok ("[B4] an oversized block (8x the prepared size) is handled and stays bounded");

    Host mono;
    mono.setAllDefaults();
    mono.configure (48000.0, 512, 1);

    if (! Player (mono).render (2048, feed).allFinite())
        fail ("[B4] the mono layout produces non-finite output");
    else
        ok ("[B4] the mono layout renders finite output");
}

void summarise()
{
    std::printf ("\n----------------------------------------------\n");

    if (! failuresByLaw.empty())
    {
        std::printf ("failures by law:\n");

        for (const auto& kv : failuresByLaw)
            std::printf ("  %-12s %d\n", kv.first.c_str(), kv.second);
    }

    std::printf ("law checks passed: %d   skipped: %d   failures: %d\n", passes, skips, failures);
    std::printf ("spec: docs/parameter-rules.md, docs/realtime-safety-rules.md, docs/DSP_RULES.md, AGENTS.md 6/7\n");

    if (failures != 0)
        std::printf ("VERDICT: the exposed parameters do NOT comply with the written standard\n");
    else
        std::printf ("VERDICT: the exposed parameters comply with the written standard\n");
}
} // namespace

int main (int argc, char** argv)
{
    const juce::ScopedNoDenormals noDenormals;
    const int rounds = argc > 1 ? std::max (1, std::atoi (argv[1])) : 1;

    std::printf ("=== Sympatha parameter-standard conformance suite, fuzz rounds=%d ===\n", rounds);

    Record record;

    if (! record.load())
        std::printf ("  [warn] design note not readable from here; parameter-record checks are skipped\n");

    Host host;

    std::printf ("plugin '%s' exposes %d parameters\n", host.proc.getName().toRawUTF8(),
                 (int) host.params.size());

    checkIdentityAndUnits (host, record);
    checkChoiceLists (host, record);
    checkRangesAndMapping (host);
    checkTextConversion (host);
    checkDocumentedDefaults (host, record);
    checkNeutralPoints (host);
    checkEveryParameterActs (host);
    checkSmoothing (host);
    checkEndpointSafety (host, rounds);
    checkBlockPartition (host);
    checkStateAndLifecycle (host);
    checkBlockRobustness (host);

    summarise();
    return failures == 0 ? 0 : 1;
}

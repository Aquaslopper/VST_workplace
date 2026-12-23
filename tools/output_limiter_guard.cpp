#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace
{
constexpr const char* sectionMarker = "\xC2\xA7" "7";

struct Source
{
    std::string code;
    std::vector<std::string> comments;
    std::vector<std::string> lines;
};

struct Finding
{
    std::size_t line;
    std::string operation;
};

std::string trim(const std::string& text)
{
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

std::string lower(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::vector<std::string> splitLines(const std::string& text)
{
    std::vector<std::string> result(1);
    for (const char c : text)
    {
        if (c == '\n') result.emplace_back();
        else result.back() += c;
    }
    return result;
}

Source maskSource(const std::string& input)
{
    Source result;
    result.code = input;
    result.comments.resize(1);
    std::size_t line = 0;
    auto blank = [&](std::size_t i)
    {
        if (result.code[i] == '\n')
        {
            ++line;
            if (line == result.comments.size()) result.comments.emplace_back();
        }
        else if (result.code[i] != '\r') result.code[i] = ' ';
    };

    for (std::size_t i = 0; i < input.size();)
    {
        if (input[i] == '/' && i + 1 < input.size() && input[i + 1] == '/')
        {
            blank(i++); blank(i++);
            while (i < input.size() && input[i] != '\n')
            {
                result.comments[line] += input[i];
                blank(i++);
            }
        }
        else if (input[i] == '/' && i + 1 < input.size() && input[i + 1] == '*')
        {
            blank(i++); blank(i++);
            while (i < input.size() && !(input[i] == '*' && i + 1 < input.size() && input[i + 1] == '/'))
            {
                if (input[i] != '\n') result.comments[line] += input[i];
                blank(i++);
            }
            if (i < input.size()) { blank(i++); blank(i++); }
        }
        else if (input[i] == 'R' && i + 1 < input.size() && input[i + 1] == '"')
        {
            const auto open = input.find('(', i + 2);
            const auto delimiter = open == std::string::npos ? std::string{} : input.substr(i + 2, open - i - 2);
            const bool valid = open != std::string::npos && delimiter.size() <= 16
                && delimiter.find_first_of(" \\()\t\r\n") == std::string::npos;
            if (valid)
            {
                const auto close = input.find(")" + delimiter + "\"", open + 1);
                const auto end = close == std::string::npos ? input.size() : close + delimiter.size() + 2;
                while (i < end) blank(i++);
            }
            else blank(i++);
        }
        else if (input[i] == '"' || input[i] == '\'')
        {
            const char quote = input[i];
            blank(i++);
            while (i < input.size())
            {
                if (input[i] == '\\' && i + 1 < input.size()) { blank(i++); blank(i++); }
                else if (input[i] == quote) { blank(i++); break; }
                else if (input[i] == '\n') { blank(i++); break; }
                else blank(i++);
            }
        }
        else if (input[i] == '\n') blank(i++);
        else ++i;
    }

    result.lines = splitLines(result.code);
    for (auto& codeLine : result.lines)
    {
        auto stripped = trim(codeLine);
        if (!stripped.empty() && stripped[0] == '#')
        {
            stripped = trim(stripped.substr(1));
            if (stripped.rfind("include", 0) == 0) std::fill(codeLine.begin(), codeLine.end(), ' ');
        }
    }
    result.code.clear();
    for (std::size_t i = 0; i < result.lines.size(); ++i)
    {
        if (i > 0) result.code += '\n';
        result.code += result.lines[i];
    }
    return result;
}

bool hasRationale(const std::string& text)
{
    const auto marker = text.find(sectionMarker);
    if (marker == std::string::npos) return false;
    auto reason = trim(text.substr(marker + std::string(sectionMarker).size()));
    while (!reason.empty() && (reason.front() == ':' || reason.front() == '-' || reason.front() == '*'))
        reason = trim(reason.substr(1));
    return std::any_of(reason.begin(), reason.end(), [](unsigned char c) { return std::isalnum(c); });
}

bool annotated(const Source& source, std::size_t line)
{
    if (line >= source.lines.size()) return false;
    if (hasRationale(source.comments[line])) return true;
    std::string preceding;
    for (std::size_t offset = 1; offset <= 3 && offset <= line; ++offset)
    {
        const auto previous = line - offset;
        if (!trim(source.lines[previous]).empty() || source.comments[previous].empty()) break;
        preceding = source.comments[previous] + "\n" + preceding;
        if (hasRationale(preceding)) return true;
    }
    return false;
}

std::size_t lineAt(const std::string& code, std::size_t position)
{
    return static_cast<std::size_t>(std::count(code.begin(), code.begin() + static_cast<std::ptrdiff_t>(position), '\n'));
}

bool isUiFunction(const std::string& name)
{
    const auto n = lower(name);
    return n.find("paint") != std::string::npos || n.find("resized") != std::string::npos
        || n.find("mouse") != std::string::npos || n.find("draw") != std::string::npos
        || n.find("timer") != std::string::npos || n.find("layout") != std::string::npos
        || n.find("meter") != std::string::npos;
}

std::string enclosingFunction(const std::string& code, std::size_t position)
{
    static const std::regex functions(R"(\b([A-Za-z_]\w*)\s*\([^;{}]*\)\s*(?:const\s*)?(?:noexcept\s*)?(?:override\s*)?\s*\{)");
    const auto start = position > 2500 ? position - 2500 : 0;
    const auto prefix = code.substr(start, position - start);
    std::string result;
    for (std::sregex_iterator it(prefix.begin(), prefix.end(), functions), end; it != end; ++it)
    {
        const auto name = (*it)[1].str();
        if (name != "if" && name != "for" && name != "while" && name != "switch" && name != "catch") result = name;
    }
    return result;
}

bool audioFunction(const std::string& name)
{
    const auto n = lower(name);
    return n.find("process") != std::string::npos || n.find("render") != std::string::npos
        || n.find("output") != std::string::npos || n.find("sample") != std::string::npos
        || n.find("clip") != std::string::npos || n.find("limit") != std::string::npos
        || n.find("saturat") != std::string::npos || n.find("safetyguard") != std::string::npos;
}

bool controlFunction(const std::string& name)
{
    const auto n = lower(name);
    return isUiFunction(n) || n.find("aftertouch") != std::string::npos || n.find("pitchwheel") != std::string::npos
        || n.find("modwheel") != std::string::npos || n.find("parameter") != std::string::npos
        || n.find("gain") != std::string::npos || n.find("frequency") != std::string::npos
        || n.find("cutoff") != std::string::npos || n.find("resonance") != std::string::npos;
}

bool audioIdentifier(const std::string& identifier)
{
    const auto n = lower(identifier);
    if (n == "sample" || n == "signal" || n == "audio" || n == "buffer" || n == "input" || n == "output"
        || n == "out" || n == "left" || n == "right" || n == "in" || n == "outl" || n == "outr"
        || n == "inl" || n == "inr") return true;
    if (n.find("samplerate") != std::string::npos || n.find("numsamples") != std::string::npos
        || n.find("samplesperblock") != std::string::npos || n.find("sampleposition") != std::string::npos
        || n.find("sampleindex") != std::string::npos || n.find("samplecount") != std::string::npos
        || n.find("sampleoffset") != std::string::npos || n.find("eventsample") != std::string::npos
        || n.find("samplepos") != std::string::npos || n.find("samplestart") != std::string::npos
        || n.find("sampleend") != std::string::npos || n.find("samplelength") != std::string::npos || n.find("delaysamples") != std::string::npos
        || n.find("sampletype") != std::string::npos || n.find("midibuffer") != std::string::npos
        || n.find("parameter") != std::string::npos) return false;
    if (n.find("sample") != std::string::npos || n.find("signal") != std::string::npos
        || n.find("buffer") != std::string::npos) return true;
    if (n.find("output") != std::string::npos || n.find("input") != std::string::npos)
        return n.find("channel") == std::string::npos && n.find("gain") == std::string::npos
            && n.find("drive") == std::string::npos && n.find("level") == std::string::npos
            && n.find("peak") == std::string::npos && n.find("meter") == std::string::npos
            && n.find("bus") == std::string::npos;
    return false;
}

bool audioExpression(const std::string& expression)
{
    static const std::regex identifiers(R"(\b[A-Za-z_]\w*\b)");
    const auto lowered = lower(expression);
    if (lowered.find("getnumchannels") != std::string::npos || lowered.find("getnumsamples") != std::string::npos
        || lowered.find("gettotalnum") != std::string::npos || lowered.find(".size()") != std::string::npos
        || lowered.find("->size()") != std::string::npos || lowered.find("getsize") != std::string::npos) return false;
    for (std::sregex_iterator it(expression.begin(), expression.end(), identifiers), end; it != end; ++it)
    {
        const auto token = (*it)[0].str();
        const auto name = lower(token);
        auto after = static_cast<std::size_t>((*it).position() + (*it).length());
        while (after < expression.size() && std::isspace(static_cast<unsigned char>(expression[after]))) ++after;
        if (token == "Sample" && after < expression.size() && (expression[after] == '(' || expression[after] == '<')) continue;
        if (name == "in" && after < expression.size() && (expression[after] == '.' || (expression[after] == '-' && after + 1 < expression.size() && expression[after + 1] == '>')))
        {
            const auto member = expression.substr(after + (expression[after] == '.' ? 1 : 2));
            if (member.find("sample") == std::string::npos && member.find("signal") == std::string::npos && member.find("audio") == std::string::npos) continue;
        }
        if (name == "getwritepointer" || name == "getreadpointer" || name == "getsample" || name == "setsample") return true;
        if (audioIdentifier(name)) return true;
    }
    return false;
}

std::string assignmentTarget(const std::string& code, std::size_t position)
{
    const auto boundary = code.find_last_of(";{}", position == 0 ? 0 : position - 1);
    const auto start = boundary == std::string::npos ? (position > 400 ? position - 400 : 0) : boundary + 1;
    const auto prefix = code.substr(start, position - start);
    static const std::regex assignment(R"(\b([A-Za-z_]\w*(?:\s*(?:\.|->)\s*[A-Za-z_]\w*)*(?:\s*\[[^\]]+\])?)\s*=)");
    std::string result;
    for (std::sregex_iterator it(prefix.begin(), prefix.end(), assignment), end; it != end; ++it)
    {
        const auto after = static_cast<std::size_t>((*it).position() + (*it).length());
        if (after < prefix.size() && prefix[after] == '=') continue;
        result = (*it)[1].str();
    }
    return result;
}

std::size_t callOpen(const std::string& code, std::size_t position)
{
    auto i = position;
    while (i < code.size() && std::isspace(static_cast<unsigned char>(code[i]))) ++i;
    if (i < code.size() && code[i] == '<')
    {
        int depth = 0;
        do
        {
            if (code[i] == '<') ++depth;
            if (code[i] == '>') --depth;
            ++i;
        } while (i < code.size() && depth > 0);
        while (i < code.size() && std::isspace(static_cast<unsigned char>(code[i]))) ++i;
    }
    return i < code.size() && code[i] == '(' ? i : std::string::npos;
}

std::size_t callClose(const std::string& code, std::size_t open)
{
    int depth = 0;
    for (auto i = open; i < code.size(); ++i)
    {
        if (code[i] == '(') ++depth;
        else if (code[i] == ')' && --depth == 0) return i;
    }
    return std::string::npos;
}

std::vector<std::string> arguments(const std::string& code, std::size_t open, std::size_t close)
{
    std::vector<std::string> result;
    int parens = 0, brackets = 0, braces = 0;
    auto start = open + 1;
    for (auto i = start; i < close; ++i)
    {
        switch (code[i])
        {
            case '(': ++parens; break;
            case ')': --parens; break;
            case '[': ++brackets; break;
            case ']': --brackets; break;
            case '{': ++braces; break;
            case '}': --braces; break;
            case ',':
                if (parens == 0 && brackets == 0 && braces == 0)
                {
                    result.push_back(trim(code.substr(start, i - start)));
                    start = i + 1;
                }
                break;
            default: break;
        }
    }
    auto last = trim(code.substr(start, close - start));
    if (!last.empty()) result.push_back(last);
    return result;
}

bool genericValue(const std::string& expression)
{
    const auto n = lower(trim(expression));
    return n == "x" || n == "y" || n == "v" || n == "value";
}

bool safetyBounds(const std::vector<std::string>& args, bool jlimit)
{
    if (args.size() < 3) return false;
    const auto& low = args[jlimit ? 0 : 1];
    const auto& high = args[jlimit ? 1 : 2];
    static const std::regex number(R"((-?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?)[fFlL]?)");
    std::smatch a, b;
    if (!std::regex_search(low, a, number) || !std::regex_search(high, b, number)) return false;
    const double l = std::stod(a[1].str()), h = std::stod(b[1].str());
    return (l == -1.0 && h == 1.0) || (l == -2.0 && h == 2.0) || (l == 0.0 && h == 1.0);
}

bool isDefinition(const std::string& code, std::size_t position, std::size_t close)
{
    auto before = position;
    while (before > 0 && std::isspace(static_cast<unsigned char>(code[before - 1]))) --before;
    if (before == 0) return false;
    auto tokenEnd = before;
    while (before > 0 && (std::isalnum(static_cast<unsigned char>(code[before - 1])) || code[before - 1] == '_')) --before;
    const auto token = code.substr(before, tokenEnd - before);
    if (token.empty() || token == "return" || token == "throw" || token == "co_return") return false;
    auto after = close + 1;
    while (after < code.size())
    {
        while (after < code.size() && std::isspace(static_cast<unsigned char>(code[after]))) ++after;
        if (after == code.size()) break;
        if (code[after] == '{' || code[after] == ';') return true;
        auto end = after;
        while (end < code.size() && (std::isalnum(static_cast<unsigned char>(code[end])) || code[end] == '_')) ++end;
        const auto qualifier = code.substr(after, end - after);
        if (qualifier != "const" && qualifier != "noexcept" && qualifier != "override" && qualifier != "final") break;
        after = end;
    }
    return false;
}

#include "output_safety_checks.h"

bool explicitMasterUse(const Source& source, std::size_t line)
{
    std::string comments = source.comments[line];
    for (std::size_t offset = 1; offset <= 3 && offset <= line; ++offset)
    {
        const auto previous = line - offset;
        if (!trim(source.lines[previous]).empty() || source.comments[previous].empty()) break;
        comments += " " + source.comments[previous];
    }
    const auto text = lower(comments);
    return text.find(sectionMarker) != std::string::npos
        && (text.find("user-requested") != std::string::npos || text.find("explicitly requested") != std::string::npos
            || text.find("requested by user") != std::string::npos
            || (text.find("explicit") != std::string::npos && text.find("control") != std::string::npos));
}

bool stereoAverage(const std::string& expression, double factor)
{
    if (factor != 0.5) return false;
    static const std::regex sum(R"(\(\s*[A-Za-z_]\w*(?:\s*\[[^\]]+\])?\s*\+\s*[A-Za-z_]\w*(?:\s*\[[^\]]+\])?\s*\))");
    return std::regex_search(expression, sum);
}

bool masterTarget(const std::string& target, const std::set<std::string>& outputs, const std::string& function)
{
    const auto name = lower(leaf(target));
    if (outputs.count(name) != 0) return true;
    if (name == "output" || name == "outputbuffer" || name == "mainoutput" || name == "buffer" || name == "audio" || name == "block" || name == "outl" || name == "outr") return true;
    return (name == "out" || name == "left" || name == "right" || name == "l" || name == "r" || name == "data" || name == "channeldata")
        && (function.empty() || audioFunction(function));
}

std::optional<double> fixedGain(const std::string& expression, const Document& doc, std::size_t position)
{
    const auto direct = literal(expression);
    if (direct) return direct;
    const auto target = simpleTarget(expression);
    if (target.empty()) return {};
    const auto function = functionAt(doc.functions, position);
    bool local = false;
    for (const auto& binding : doc.bindings)
        if (binding.function == function && (compact(binding.target) == target || lower(leaf(binding.target)) == lower(leaf(target))))
        {
            local = true;
            if (const auto value = literal(binding.value)) return value;
        }
    if (local) return {};
    for (const auto& binding : doc.bindings)
        if (binding.function < 0 && (compact(binding.target) == target || lower(leaf(binding.target)) == lower(leaf(target))))
        {
            const auto start = binding.position > 80 ? binding.position - 80 : 0;
            const auto prefix = doc.source.code.substr(start, binding.position - start);
            const auto delimiter = prefix.find_last_of(";{}");
            const auto declaration = delimiter == std::string::npos ? prefix : prefix.substr(delimiter + 1);
            if (declaration.find("constexpr") != std::string::npos || declaration.find("const ") != std::string::npos) if (const auto value = literal(binding.value)) return value;
        }
    return {};
}

std::vector<Finding> scan(const std::string& input)
{
    const auto source = maskSource(input);
    const auto& code = source.code;
    std::vector<Finding> findings;
    std::set<std::size_t> reported;
    auto add = [&](std::size_t position, const std::string& operation)
    {
        const auto line = lineAt(code, position);
        if (reported.insert(line).second && !annotated(source, line)) findings.push_back({ line + 1, operation });
    };
    auto masterFinding = [&](std::size_t position, const std::string& operation)
    {
        const auto line = lineAt(code, position);
        if (std::none_of(findings.begin(), findings.end(), [&](const Finding& finding) { return finding.line == line + 1; }))
            findings.push_back({ line + 1, operation });
    };
    Document doc;
    doc.source = source;
    doc.functions = findFunctions(code);
    doc.bindings = findBindings(code, doc.functions);
    const auto outputs = outputVariables(doc);

    static const std::regex saturation(R"(\b(tanhf?|fastTanh|softClip(?:per)?|hardClip(?:per)?|clipSample|limitOutput|applyLimiter|saturate)\b)", std::regex::icase);
    for (std::sregex_iterator it(code.begin(), code.end(), saturation), end; it != end; ++it)
    {
        const auto position = static_cast<std::size_t>((*it).position());
        const auto open = callOpen(code, position + (*it).length());
        if (open == std::string::npos) continue;
        const auto close = callClose(code, open);
        if (close == std::string::npos || isDefinition(code, position, close) || isUiFunction(enclosingFunction(code, position))) continue;
        const auto target = assignmentTarget(code, position);
        const auto index = functionAt(doc.functions, position);
        const auto function = index >= 0 ? doc.functions[static_cast<std::size_t>(index)].name : std::string{};
        if (masterTarget(target, outputs, function) && !explicitMasterUse(source, lineAt(code, position)))
            masterFinding(position, annotated(source, lineAt(code, position)) ? "master-bus saturation (annotation is not an explicit user request)" : "master-bus saturation (unrequested or unannotated)");
        else add(position, (*it)[1].str());
    }

    static const std::regex limiterType(R"(\b(?:juce\s*::\s*dsp\s*::\s*(?:Limiter|WaveShaper)|(?:Limiter|PeakLimiter|OutputLimiter|SoftClipper|HardClipper)\s+[A-Za-z_]\w*)\b)");
    for (std::sregex_iterator it(code.begin(), code.end(), limiterType), end; it != end; ++it)
    {
        const auto position = static_cast<std::size_t>((*it).position());
        const auto prefix = code.substr(position > 20 ? position - 20 : 0, position > 20 ? 20 : position);
        if (std::regex_search(prefix, std::regex(R"(\b(?:struct|class|enum)\s*$)"))) continue;
        if (!isUiFunction(enclosingFunction(code, position))) add(position, (*it)[0].str());
    }

    static const std::regex limiterCall(R"(\b(?:limiter|outputLimiter|peakLimiter|softClipper|hardClipper)\s*(?:\.|->)\s*(?:process|processSample|apply)\s*\()", std::regex::icase);
    for (std::sregex_iterator it(code.begin(), code.end(), limiterCall), end; it != end; ++it)
    {
        const auto position = static_cast<std::size_t>((*it).position());
        if (!isUiFunction(enclosingFunction(code, position))) add(position, "limiter.process");
    }

    static const std::regex boundsCall(R"(\b(clamp|jlimit|jmin|jmax|min|max|atanf?)\b)", std::regex::icase);
    for (std::sregex_iterator it(code.begin(), code.end(), boundsCall), end; it != end; ++it)
    {
        const auto position = static_cast<std::size_t>((*it).position());
        const auto open = callOpen(code, position + (*it).length());
        if (open == std::string::npos) continue;
        const auto close = callClose(code, open);
        if (close == std::string::npos || isDefinition(code, position, close)) continue;
        const auto args = arguments(code, open, close);
        const auto name = lower((*it)[1].str());
        const auto function = enclosingFunction(code, position);
        if (isUiFunction(function) || args.empty()) continue;
        const auto target = assignmentTarget(code, position);
        const auto targetName = lower(target);
        if ((name == "min" || name == "max" || name == "jmin" || name == "jmax")
            && (targetName.find("peak") != std::string::npos || targetName.find("meter") != std::string::npos || targetName.find("vu") != std::string::npos)) continue;
        const bool targetAudio = audioExpression(target);
        if (name == "atan" || name == "atanf")
        {
            if (targetAudio || audioExpression(args[0])) add(position, (*it)[1].str());
            continue;
        }
        if (name == "clamp" || name == "jlimit")
        {
            if (args.size() < 3) continue;
            const bool jlimit = name == "jlimit";
            const auto& value = args[jlimit ? 2 : 0];
            if (targetAudio || audioExpression(value)
                || (genericValue(value) && !controlFunction(function)
                    && (audioFunction(function) || safetyBounds(args, jlimit)))) add(position, (*it)[1].str());
        }
        else if (args.size() >= 2 && (targetAudio || std::any_of(args.begin(), args.end(), audioExpression)))
            add(position, (*it)[1].str());
    }

    static const std::regex manualIf(R"(\bif\s*\(\s*([A-Za-z_]\w*(?:\s*\[[^\]]+\])?)\s*(?:>=|<=|>|<)\s*([-+]?(?:\d+(?:\.\d*)?|\.\d+)[fFlL]?)\s*\)\s*\{?\s*([A-Za-z_]\w*(?:\s*\[[^\]]+\])?)\s*=\s*([-+]?(?:\d+(?:\.\d*)?|\.\d+)[fFlL]?)\s*;)");
    for (std::sregex_iterator it(code.begin(), code.end(), manualIf), end; it != end; ++it)
    {
        if (trim((*it)[1].str()) == trim((*it)[3].str()) && (*it)[2].str() == (*it)[4].str())
        {
            const auto position = static_cast<std::size_t>((*it).position());
            if (audioExpression((*it)[1].str()) || (genericValue((*it)[1].str()) && audioFunction(enclosingFunction(code, position)))) add(position, "manual clamp");
        }
    }

    static const std::regex manualTernary(R"(\b([A-Za-z_]\w*(?:\s*\[[^\]]+\])?)\s*(?:>=|<=|>|<)\s*([-+]?(?:\d+(?:\.\d*)?|\.\d+)[fFlL]?)\s*\?\s*([-+]?(?:\d+(?:\.\d*)?|\.\d+)[fFlL]?)\s*:\s*([A-Za-z_]\w*(?:\s*\[[^\]]+\])?))");
    for (std::sregex_iterator it(code.begin(), code.end(), manualTernary), end; it != end; ++it)
    {
        if (trim((*it)[1].str()) == trim((*it)[4].str()) && (*it)[2].str() == (*it)[3].str())
        {
            const auto position = static_cast<std::size_t>((*it).position());
            if (audioExpression((*it)[1].str()) || audioExpression(assignmentTarget(code, position))
                || (genericValue((*it)[1].str()) && audioFunction(enclosingFunction(code, position)))) add(position, "manual clamp");
        }
    }

    static const std::regex gainMultiply(R"((?:\*\s*([-+]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][-+]?\d+)?[fFlL]?)|([-+]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][-+]?\d+)?[fFlL]?)\s*\*))");
    static const std::regex gainDivide(R"(/\s*([-+]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][-+]?\d+)?[fFlL]?))");
    for (const auto& binding : doc.bindings)
    {
        const auto function = binding.function >= 0 ? doc.functions[static_cast<std::size_t>(binding.function)].name : std::string{};
        if (!masterTarget(binding.target, outputs, function)) continue;
        if (isUiFunction(function)) continue;
        const auto line = lineAt(code, binding.position);
        if (annotated(source, line) && explicitMasterUse(source, line)) continue;
        std::smatch match;
        bool cut = false;
        if (std::regex_search(binding.value, match, gainMultiply))
        {
            const auto value = literal(match[1].matched ? match[1].str() : match[2].str());
            cut = value && *value > 0.0 && *value < 1.0 && !stereoAverage(binding.value, *value);
        }
        if (!cut && std::regex_search(binding.value, match, gainDivide))
        {
            const auto value = literal(match[1].str());
            cut = value && *value > 1.0 && !stereoAverage(binding.value, 1.0 / *value);
        }
        if (!cut)
        {
            static const std::regex identifier(R"(\b[A-Za-z_]\w*\b)");
            for (std::sregex_iterator it(binding.value.begin(), binding.value.end(), identifier), end; it != end; ++it)
            {
                const auto token = (*it)[0].str();
                if (lower(token).find("gain") == std::string::npos && lower(token).find("volume") == std::string::npos) continue;
                const auto value = fixedGain(token, doc, binding.position);
                if (value && *value > 0.0 && *value < 1.0) { cut = true; break; }
            }
        }
        if (cut) masterFinding(binding.position, "arbitrary master-bus gain cut (fixed gain below unity)");
    }
    static const std::regex compound(R"(\b([A-Za-z_]\w*(?:\s*(?:\.|->)\s*[A-Za-z_]\w*)*(?:\s*\[[^\]]+\])*)\s*([*/])=\s*([^;]+))");
    for (std::sregex_iterator it(code.begin(), code.end(), compound), end; it != end; ++it)
    {
        const auto target = (*it)[1].str();
        const auto position = static_cast<std::size_t>((*it).position());
        const auto index = functionAt(doc.functions, position);
        const auto function = index >= 0 ? doc.functions[static_cast<std::size_t>(index)].name : std::string{};
        if (!masterTarget(target, outputs, function)) continue;
        const auto line = lineAt(code, position);
        if (annotated(source, line) && explicitMasterUse(source, line)) continue;
        const auto value = fixedGain((*it)[3].str(), doc, position);
        if (value && (((*it)[2].str() == "*" && *value > 0.0 && *value < 1.0) || ((*it)[2].str() == "/" && *value > 1.0)))
            masterFinding(position, "arbitrary master-bus gain cut (fixed gain below unity)");
    }
    for (const auto& call : findCalls(code))
    {
        const auto name = lower(call.name);
        if (name != "applygain" && name != "applygainramp" && name != "multiply") continue;
        if (!masterTarget(call.receiver, outputs, {}) || call.args.empty()) continue;
        const auto line = lineAt(code, call.position);
        if (annotated(source, line) && explicitMasterUse(source, line)) continue;
        const auto index = call.args.size() == 1 ? 0 : call.args.size() == 4 ? 3 : std::string::npos;
        if (index != std::string::npos)
        {
            const auto value = fixedGain(call.args[index], doc, call.position);
            if (value && *value > 0.0 && *value < 1.0) masterFinding(call.position, "arbitrary master-bus gain cut (fixed gain below unity)");
        }
    }

    std::sort(findings.begin(), findings.end(), [](const Finding& a, const Finding& b) { return a.line < b.line; });
    return findings;
}

bool uiPath(const fs::path& path)
{
    const auto name = lower(path.filename().string());
    if (name.find("editor") != std::string::npos || name.find("lookandfeel") != std::string::npos
        || name.find("look_and_feel") != std::string::npos) return true;
    for (const auto& part : path.parent_path())
    {
        const auto p = lower(part.string());
        if (p == "ui" || p == "gui") return true;
    }
    return false;
}

std::vector<fs::path> sourceFiles(const std::vector<fs::path>& roots)
{
    static const std::set<std::string> extensions { ".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inl" };
    std::set<fs::path> files;
    for (const auto& root : roots)
    {
        if (!fs::exists(root)) throw std::runtime_error("path does not exist: " + root.string());
        if (fs::is_regular_file(root))
        {
            if (extensions.count(lower(root.extension().string())) && !uiPath(root)) files.insert(root);
            continue;
        }
        for (const auto& entry : fs::recursive_directory_iterator(root))
        {
            if (!entry.is_regular_file() || uiPath(entry.path()) || !extensions.count(lower(entry.path().extension().string()))) continue;
            bool ignored = false;
            for (const auto& part : entry.path().parent_path())
            {
                const auto name = lower(part.string());
                if (name == "build" || name == "cmakefiles" || name == "test" || name == "tests"
                    || name == "fixtures" || name == "jucelibrarycode") { ignored = true; break; }
            }
            if (!ignored) files.insert(entry.path());
        }
    }
    return { files.begin(), files.end() };
}

std::string displayPath(const fs::path& path)
{
    std::error_code error;
    const auto relative = fs::relative(path, fs::current_path(), error);
    if (!error && !relative.empty() && relative.generic_string().find("..") != 0) return relative.generic_string();
    return path.generic_string();
}

std::string groupKey(const fs::path& path)
{
    const auto absolute = fs::absolute(path).lexically_normal();
    std::vector<std::string> parts;
    for (const auto& part : absolute) parts.push_back(part.string());
    for (std::size_t i = 0; i + 1 < parts.size(); ++i)
        if (lower(parts[i]) == "plugins" || lower(parts[i]) == "archive")
        {
            fs::path group = absolute.root_path();
            for (std::size_t j = 1; j <= i + 1; ++j) group /= parts[j];
            return group.generic_string();
        }
    if (lower(absolute.filename().string()) == "pluginprocessor.cpp" && lower(absolute.parent_path().filename().string()) == "source")
        return absolute.parent_path().parent_path().generic_string();
    if (std::find_if(parts.begin(), parts.end(), [](const std::string& part) { return lower(part) == "shared"; }) != parts.end())
        return (absolute.root_path() / "shared-source").generic_string();
    return absolute.parent_path().generic_string();
}

int selfTest()
{
    int failures = 0;
    auto expect = [&](const std::string& label, const std::string& code, std::size_t expected)
    {
        const auto actual = scan(code).size();
        if (actual != expected)
        {
            std::cerr << "FAIL: " << label << " (expected " << expected << ", got " << actual << ")\n";
            ++failures;
        }
    };
    const std::string marker = std::string(sectionMarker) + ": intentional output safety guard";
    expect("unannotated clamp", "output[i] = std::clamp(sample, -1.0f, 1.0f);", 1);
    expect("annotated clamp", "// " + marker + "\noutput[i] = std::clamp(sample, -2.0f, 2.0f);", 0);
    expect("inline annotation", "output[i] = juce::jlimit(-2.0f, 2.0f, sample); // " + marker, 0);
    expect("block annotation", "/* " + marker + " */\noutput[i] = std::clamp(sample, -2.0f, 2.0f);", 0);
    expect("marker without reason", "// " + std::string(sectionMarker) + "\noutput[i] = std::clamp(sample, -2.0f, 2.0f);", 1);
    expect("marker in string", "const char* s = \"// " + marker + "\";\noutput[i] = std::clamp(sample, -1.0f, 1.0f);", 1);
    expect("commented-out limiter", "// output[i] = std::tanh(sample);", 0);
    expect("raw string", "auto s = R\"tag(std::tanh(sample))tag\";", 0);
    expect("parameter clamp", "const auto gain = std::clamp(gainDb, -24.0f, 24.0f);", 0);
    expect("drive parameter", "const auto drive = std::clamp(p.inputDrive, 0.0f, 1.0f);", 0);
    expect("channel count", "const auto n = juce::jmin(mainInput.getNumChannels(), mainOutput.getNumChannels());", 0);
    expect("delay time", "const auto n = std::clamp(delaySamples, 1, maximumDelay);", 0);
    expect("delay time with sample type", "const auto d = std::max(SampleType(4), currentDelaySamples + delayMod);", 0);
    expect("templated parameter clamp", "const auto d = juce::jlimit(Sample(0), Sample(1), (drive - Sample(1)) * Sample(2));", 0);
    expect("generic value assigned to output", "output[i] = std::clamp(x, -1.0f, 1.0f);", 1);
    expect("multiline clamp", "output[i] = std::clamp(\n    sample,\n    -1.0f,\n    1.0f);", 1);
    expect("explicit limiter", "juce::dsp::Limiter<float> limiter;", 1);
    expect("custom limiter type", "Limiter limiter;", 1);
    expect("buffer size", "const auto n = std::min(buffer.size(), maximum);", 0);
    expect("explicit saturation", "output[i] = std::tanh(sample);", 1);
    expect("custom limiter call", "outputLimiter.process(context);", 1);
    expect("function declaration", "void softClip(float sample) noexcept;", 0);
    expect("manual if clamp", "if (sample > 1.0f) sample = 1.0f;", 1);
    expect("manual ternary clamp", "sample = sample > 1.0f ? 1.0f : sample;", 1);
    expect("generic value in audio helper", "float applyOutputSafetyGuard(float value) { return std::clamp(value, -2.0f, 2.0f); }", 1);
    expect("generic value in control setter", "void setAftertouch(float value) { value = juce::jlimit(-1.0f, 1.0f, value); }", 0);
    expect("UI function", "void paint() { auto x = std::tanh(value); }", 0);
    expect("master fixed gain", "output[i] *= 0.5f;", 1);
    expect("master buffer gain", "buffer.applyGain(0.5f);", 1);
    expect("annotated arbitrary master gain", "// §7: prevent clipping\noutput[i] *= 0.5f;", 1);
    expect("explicitly requested master gain", "// §7: user-requested master gain\noutput[i] *= 0.5f;", 0);
    expect("master named fixed gain", "const float masterGain = 0.5f; output[i] *= masterGain;", 1);
    expect("global master fixed gain", "const float masterGain = 0.5f; void process() { output[i] *= masterGain; }", 1);
    expect("stereo averaging", "output[i] = (left[i] + right[i]) * 0.5f;", 0);
    expect("parameter gain", "const auto gain = p.masterVolume; output[i] *= gain;", 0);
    expect("meter bound", "blockPeakLeft = juce::jmax(blockPeakLeft, std::abs(left[i]));", 0);
    expect("event sample bound", "const int eventSample = juce::jlimit(0, numSamples, metadata.samplePosition);", 0);
    expect("parameter struct named in", "s.lfoWave = std::clamp(in.lfoWave, 0, 2);", 0);
    expect("envelope level bound", "void process() { if (level >= 1.0) level = 1.0; }", 0);
    expect("annotated master saturation is not authorization", "// " + marker + "\noutput[i] = std::tanh(sample);", 1);
    expect("explicitly requested master control", "// §7: user-requested saturation control\noutput[i] = std::tanh(sample);", 0);

    auto safety = [&](const std::string& label, const std::string& code, const std::set<std::string>& expected, const std::string& path = "fixture.cpp")
    {
        std::set<std::string> actual;
        for (const auto& finding : scanSafety({ { path, code } })) actual.insert(finding.code);
        if (actual != expected)
        {
            std::cerr << "FAIL: " << label << " (expected";
            for (const auto& codeName : expected) std::cerr << ' ' << codeName;
            std::cerr << ", got";
            for (const auto& codeName : actual) std::cerr << ' ' << codeName;
            std::cerr << ")\n";
            ++failures;
        }
    };
    const std::string safeState = R"(void sanitize() { if (!(state >= -100.0 && state <= 100.0)) state = 0.0; })";
    safety("missing final guard", "void PluginProcessor::processBlock(Buffer& buffer) { engine.process(buffer); }", { "output-guard" });
    safety("wrong final range", "void PluginProcessor::processBlock(Buffer& buffer) { output[i] = std::clamp(sample, -1.0f, 1.0f); }", { "output-guard" });
    safety("misplaced guard", "void PluginProcessor::processBlock(Buffer& buffer) { output[i] = std::clamp(sample, -2.0f, 2.0f); engine.process(buffer); }", { "output-guard" });
    safety("clamp before local gain", "void PluginProcessor::processBlock(Buffer& buffer) { sample = std::clamp(sample, -2.0f, 2.0f); sample *= gain; output[i] = sample; }", { "output-guard" });
    safety("clear after guard", "void PluginProcessor::processBlock(Buffer& buffer) { output[i] = std::clamp(sample, -2.0f, 2.0f); buffer.clear(); }", { "output-guard" });
    safety("final inline guard", "void PluginProcessor::processBlock(Buffer& buffer) { engine.process(buffer); output[i] = std::clamp(sample, -2.0f, 2.0f); }", {});
    safety("final helper guard", "float applyOutputSafetyGuard(float sample) { return std::clamp(sample, -2.0f, 2.0f); } void PluginProcessor::processBlock(Buffer& buffer) { engine.process(buffer); output[i] = applyOutputSafetyGuard(sample); }", {});
    safety("manual final guard", "void PluginProcessor::processBlock(Buffer& buffer) { const auto safetyGuard = [](float sample) { if (sample > 2.0f) return 2.0f; if (sample < -2.0f) return -2.0f; return sample; }; output[i] = safetyGuard(sample); }", {});
    safety("setSample final guard", "void PluginProcessor::processBlock(Buffer& buffer) { engine.process(buffer); buffer.setSample(0, i, std::clamp(sample, -2.0f, 2.0f)); }", {});
    safety("pointer final guard", "void PluginProcessor::processBlock(Buffer& buffer) { engine.process(buffer); buffer.getWritePointer(0)[i] = std::clamp(sample, -2.0f, 2.0f); }", {});
    safety("named final bound", "constexpr float kSafetyLimit = 2.0f; void PluginProcessor::processBlock(Buffer& buffer) { output[i] = std::clamp(sample, -kSafetyLimit, kSafetyLimit); }", {});
    safety("nested min max final bound", "void PluginProcessor::processBlock(Buffer& buffer) { output[i] = std::min(2.0f, std::max(sample, -2.0f)); }", {});
    safety("transparent routing", "// §7: transparent plugin — routing only\nvoid PluginProcessor::processBlock(Buffer& buffer) { processAudio(buffer); }", {});
    safety("transparent marker cannot hide DSP", "// §7: transparent plugin — routing only\nvoid PluginProcessor::processBlock(Buffer& buffer) { filter.setCutoffFrequency(std::min(cutoff, sampleRate * 0.45)); }", { "transparent", "state", "output-guard" });
    safety("transparent marker cannot hide saturation", "// §7: transparent plugin — routing only\nvoid PluginProcessor::processBlock(Buffer& buffer) { output[i] = std::tanh(sample); }", { "transparent", "output-guard" });
    safety("safe cutoff", "void run() { filter.setCutoffFrequency(std::min(cutoff, sampleRate * 0.45)); }" + safeState, {});
    safety("Nyquist equality", "void run() { filter.setCutoffFrequency(sampleRate * 0.5); }" + safeState, { "cutoff" });
    safety("unbounded cutoff", "void run() { filter.setCutoffFrequency(cutoff); }" + safeState, { "cutoff" });
    safety("cutoff variable data flow", "void run() { const auto maxCutoff = sampleRate * 0.45; const auto cutoff = std::clamp(requested, 20.0, maxCutoff); filter.setCutoffFrequency(cutoff); }" + safeState, {});
    safety("safe ladder resonance", "juce::dsp::LadderFilter<float> filter; void run() { filter.setResonance(0.95f); }" + safeState, {});
    safety("unsafe ladder resonance", "juce::dsp::LadderFilter<float> filter; void run() { filter.setResonance(1.0f); }" + safeState, { "resonance" });
    safety("safe TPT Q", "juce::dsp::StateVariableTPTFilter<float> filter; void run() { filter.setResonance(8.0f); }" + safeState, {});
    safety("unsafe TPT Q", "juce::dsp::StateVariableTPTFilter<float> filter; void run() { filter.setResonance(12.0f); }" + safeState, { "resonance" });
    safety("explicit gain-compensated self oscillation", "juce::dsp::LadderFilter<float> filter; void run() { const auto compensation = 0.5f; // §7: self-oscillation explicitly requested and gain-compensated\n filter.setResonance(1.0f); output[i] *= compensation; }" + safeState, {});
    safety("self oscillation comment without compensation", "juce::dsp::LadderFilter<float> filter; void run() { // §7: self-oscillation explicitly requested and gain-compensated\n filter.setResonance(1.0f); }" + safeState, { "resonance" });
    safety("Keks Q mapping (4af80c2)", "juce::dsp::StateVariableTPTFilter<double> filter; static constexpr double kMinResonance = 0.7071067811865476; static constexpr double kMaxResonance = 8.0; void run() { const auto normalized = std::clamp(resonance, 0.0, 1.0); const auto q = kMinResonance * std::pow(kMaxResonance / kMinResonance, normalized); filter.setResonance(q); }" + safeState, {});
    safety("feedback without saturation", "void run() { delay.pushSample(0, input + delayed * feedback); }" + safeState, { "feedback" });
    safety("feedback with saturation", "void run() { delay.pushSample(0, std::tanh(input + delayed * feedback)); }" + safeState, {});
    safety("feedback with JUCE waveshaper", "void run() { delay.pushSample(0, waveShaper.processSample(input + delayed * feedback)); }" + safeState, {});
    safety("state recurrence without saturation", "void run() { state = input + state * feedback; }" + safeState, { "feedback" });
    safety("state recurrence with saturation", "void run() { state = std::tanh(input + state * feedback); }" + safeState, {});
    safety("Cytomic ic1eq recurrence without saturation", "void run() { ic1eq = input + ic1eq * gain; }" + safeState, { "feedback" });
    safety("Cytomic ic2eq cross-state recurrence", "void run() { ic1eq = input + ic2eq * gain; }" + safeState, { "feedback" });
    safety("Cytomic ic1 and ic2 states with saturation", "void run() { ic1 = std::tanh(input + ic2 * gain); ic2 = std::tanh(input + ic1 * gain); }" + safeState, {});
    safety("ring buffer indexed feedback without saturation", "void run() { ringBuf[idx] = input + ringBuf[(idx + 1) % size] * gain; }" + safeState, { "feedback" });
    safety("ring buffer indexed feedback with saturation", "void run() { ringBuf[idx] = std::tanh(input + ringBuf[(idx + 1) % size] * gain); }" + safeState, {});
    safety("circular buffer and delay line feedback", "void run() { circularBuffer[idx] = input + delayLine[idx] * gain; }" + safeState, { "feedback" });
    safety("previous sample and last output feedback", "void run() { prevSample = input + lastOut * gain; }" + safeState, { "feedback" });
    safety("line and ring indices are not audio state", "void run() { lineCount = idx; ringIndex = idx; circularIndex = idx; delayTime = input; cutoff = input; sampleIndex = idx; prev = idx; last = lastIndex; }", {});
    safety("feedback configuration is not state", "void run() { feedbackGain = input; filterMode = idx; prevIndex = idx; lastPosition = idx; }", {});
    safety("ring state without sanitizer", "void run() { ringBuf[idx] = input; }", { "state" });
    safety("Cytomic state without sanitizer", "void run() { ic1eq = input; }", { "state" });
    safety("Cytomic state sanitizer", "void run() { if (!(ic1eq >= -100.0 && ic1eq <= 100.0)) ic1eq = 0.0; }", {});
    safety("ring state sanitizer", "void run() { if (!(std::abs(ringBuf[idx]) <= 100)) ringBuf[idx] = 0.0; }", {});
    safety("allpass recurrence through locals", "void run() { const auto bufVal = apBuf[i][idx]; const auto v = input - gain * bufVal; apBuf[i][idx] = v; }" + safeState, { "feedback" });
    safety("missing state sanitizer", "void run() { filter.process(context); }", { "state" });
    safety("isfinite alone is insufficient", "void run() { if (!std::isfinite(state)) state = 0.0; filter.process(context); }", { "state" });
    safety("abs alone does not catch NaN", "void run() { if (std::abs(state) > 100.0) state = 0.0; filter.process(context); }", { "state" });
    safety("bitwise state sanitizer", "bool finiteValue(float value) { return (std::bit_cast<uint32_t>(value) & 0x7f800000u) != 0x7f800000u; } void run() { if (!finiteValue(state)) state = 0.0; filter.process(context); }", {});
    safety("magnitude state sanitizer", "void run() { if (!(state >= -100.0 && state <= 100.0)) state = 0.0; filter.process(context); }", {});
    safety("uninitialized raw delay buffer", "class DSP { float delayBuffer[1024]; };", { "init" }, "fixture.h");
    safety("brace-initialized raw delay buffer", "class DSP { float delayBuffer[1024] {}; };", {}, "fixture.h");
    safety("equals-brace-initialized raw delay buffer", "class DSP { float delayBuffer[1024] = {}; };", {}, "fixture.h");
    safety("header-scope raw delay buffer", "float delayBuffer[1024];", { "init" }, "fixture.h");
    safety("raw delay buffer in source class", "class DSP { float delayBuffer[1024]; };", { "init" });
    safety("local raw delay buffer is not a member", "void run() { float delayBuffer[1024]; }", {});
    safety("raw configuration arrays are not DSP history", "class DSP { float cutoff[8]; float lineCount[8]; float ringIndex[8]; float delayTimes[8]; };", {}, "fixture.h");
    safety("raw integer history is not floating point", "class DSP { int delayBuffer[1024]; };", {}, "fixture.h");
    safety("raw double and Sample arrays", "class DSP { double circularBuffer[8]; Sample ringBuf[8]; SampleType prevSample[8]; };", { "init" }, "fixture.h");
    safety("raw array after another declarator", "class DSP { float value, delayBuffer[1024]; };", { "init" }, "fixture.h");
    safety("std::fill in constructor", "class DSP { float delayBuffer[1024]; DSP() { std::fill(std::begin(delayBuffer), std::end(delayBuffer), 0.0f); } };", {}, "fixture.h");
    safety("std::fill with array end pointer", "class DSP { float delayBuffer[1024]; DSP() { std::fill(delayBuffer, delayBuffer + 1024, 0.0f); } };", {}, "fixture.h");
    safety("std::fill_n in prepareToPlay", "class DSP { float delayBuffer[1024]; void prepareToPlay() { std::fill_n(delayBuffer, 1024, 0.0f); } };", {}, "fixture.h");
    safety("std::fill_n with sizeof count", "class DSP { float delayBuffer[1024]; void prepareToPlay() { std::fill_n(delayBuffer, sizeof(delayBuffer) / sizeof(float), 0.0f); } };", {}, "fixture.h");
    safety("std::fill with named extent", "class DSP { float delayBuffer[1024]; DSP() { std::fill(delayBuffer, delayBuffer + kDelayBufferSize, 0.0f); } };", {}, "fixture.h");
    safety("std::memset in prepareToPlay", "class DSP { float delayBuffer[1024]; void prepareToPlay() { std::memset(delayBuffer, 0, sizeof(delayBuffer)); } };", {}, "fixture.h");
    safety("std::memset without sizeof parentheses", "class DSP { float delayBuffer[1024]; void prepareToPlay() { std::memset(delayBuffer, 0, sizeof delayBuffer); } };", {}, "fixture.h");
    safety("clear in constructor", "class DSP { float delayBuffer[1024]; DSP() { clear(); } };", {}, "fixture.h");
    safety("clear receiver in prepareToPlay", "class DSP { float delayBuffer[1024]; void prepareToPlay() { delayBuffer.clear(); } };", {}, "fixture.h");
    safety("brace initializer list in constructor", "class DSP { float delayBuffer[1024]; DSP() : delayBuffer{} {} };", {}, "fixture.h");
    safety("constructor initializer list before body", "class DSP { int value; float delayBuffer[1024]; DSP() : value{1}, delayBuffer{} { value = 2; } };", {}, "fixture.h");
    safety("out-of-class constructor initializer", "class DSP { float delayBuffer[1024]; DSP(); }; DSP::DSP() : delayBuffer{} {}", {}, "fixture.h");
    safety("wrong class cannot initialize array", "class DSP { float delayBuffer[1024]; }; class Other { Other() { std::memset(delayBuffer, 0, sizeof(delayBuffer)); } };", { "init" }, "fixture.h");
    safety("destructor cannot initialize array", "class DSP { float delayBuffer[1024]; ~DSP() { std::memset(delayBuffer, 0, sizeof(delayBuffer)); } };", { "init" }, "fixture.h");
    safety("ordinary function cannot initialize array", "class DSP { float delayBuffer[1024]; void reset() { std::memset(delayBuffer, 0, sizeof(delayBuffer)); } };", { "init" }, "fixture.h");
    safety("nonzero fill cannot initialize array", "class DSP { float delayBuffer[1024]; DSP() { std::fill(delayBuffer, delayBuffer + 1024, 1.0f); } };", { "init" }, "fixture.h");
    safety("partial fill cannot initialize array", "class DSP { float delayBuffer[1024]; DSP() { std::fill(delayBuffer, delayBuffer + 1, 0.0f); } };", { "init" }, "fixture.h");
    safety("partial memset cannot initialize array", "class DSP { float delayBuffer[1024]; DSP() { std::memset(delayBuffer, 0, 1); } };", { "init" }, "fixture.h");
    safety("unrelated array cannot initialize buffer", "class DSP { float delayBuffer[1024]; float other[1024]; DSP() { std::memset(other, 0, sizeof(other)); } };", { "init" }, "fixture.h");
    const std::vector<SafetyInput> splitInitialization { { "fixture.h", "class DSP { float delayBuffer[1024]; void prepareToPlay(); };" }, { "fixture.cpp", "void DSP::prepareToPlay() { std::memset(delayBuffer, 0, sizeof(delayBuffer)); }" } };
    if (!scanSafety(splitInitialization).empty()) { std::cerr << "FAIL: header array initialized in source prepareToPlay\n"; ++failures; }
    const auto multiple = scanSafety({ { "fixture.h", "class DSP { double circularBuffer[8]; Sample ringBuf[8]; SampleType prevSample[8]; };" } });
    if (multiple.size() != 3) { std::cerr << "FAIL: each raw DSP array reports init (expected 3, got " << multiple.size() << ")\n"; ++failures; }
    safety("R6 final helper placement (6c230dc)", "void applyOutputSafetyGuard(float* left, float* right, int count) { for (int i=0;i<count;++i) left[i] = juce::jlimit(Sample(-2), Sample(2), left[i]); } void process(Buffer& buffer) { engine.render(buffer); applyOutputSafetyGuard(left, right, count); } void PluginProcessor::processBlock(Buffer& buffer) { process(buffer); }", {});
    safety("Prophet5 feedback-only saturation (5a662b6)", "void run() { feedbackState = std::tanh(input + feedbackState * feedback); }" + safeState, {});
    const std::string historicalFailure = R"(juce::dsp::LadderFilter<float> filter;
void PluginProcessor::processBlock(Buffer& buffer) {
    filter.setCutoffFrequency(sampleRate * 0.5);
    filter.setResonance(1.0f);
    feedbackState = input + feedbackState * feedback;
    output[i] = std::tanh(sample);
})";
    expect("historical misplaced master limiter (6c230dc / 57ba292)", historicalFailure, 1);
    safety("historical runaway resonance with misplaced limiter (6c230dc / 57ba292)", historicalFailure, { "cutoff", "resonance", "feedback", "state", "output-guard" });
    return failures == 0 ? 0 : 1;
}
}

int main(int argc, char** argv)
{
    if (argc == 2 && std::string(argv[1]) == "--self-test") return selfTest();
    if (argc < 3 || std::string(argv[1]) != "--check")
    {
        std::cerr << "Usage: OutputLimiterGuard --check <plugin/source-or-directory>... | --self-test\n";
        return 2;
    }
    try
    {
        std::vector<fs::path> roots;
        for (int i = 2; i < argc; ++i) roots.emplace_back(argv[i]);
        const auto files = sourceFiles(roots);
        std::map<std::string, std::vector<SafetyInput>> groups;
        std::size_t candidates = 0;
        for (const auto& file : files)
        {
            std::ifstream stream(file, std::ios::binary);
            if (!stream) throw std::runtime_error("cannot read: " + file.string());
            const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
            groups[groupKey(file)].push_back({ displayPath(file), text });
            for (const auto& finding : scan(text))
            {
                std::cerr << displayPath(file) << ':' << finding.line << ": " << sectionMarker << " [limiter] " << finding.operation << ". ";
                if (finding.operation.find("master-bus") != std::string::npos)
                    std::cerr << "Remove it unless explicitly requested; a generic annotation does not authorize a master limiter or gain cut.\n";
                else
                    std::cerr << "Add a nearby // " << sectionMarker << ": <reason> comment for intentional use.\n";
                ++candidates;
            }
        }
        std::size_t safety = 0;
        for (const auto& group : groups)
            for (const auto& finding : scanSafety(group.second))
            {
                std::cerr << group.second[finding.file].path << ':' << finding.line << ": " << sectionMarker << " [" << finding.code << "] " << finding.message << '\n';
                ++safety;
            }
        if (candidates != 0 || safety != 0)
        {
            std::cerr << "Output limiter guard: " << candidates << " limiter/saturation/gain candidate(s), " << safety
                      << " missing or unsafe protection(s) in " << files.size() << " source file(s).\n";
            return 1;
        }
        std::cout << "Output limiter guard: checked " << files.size() << " source file(s); no unannotated candidates or missing §7 protections detected.\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "Output limiter guard: " << error.what() << '\n';
        return 2;
    }
}

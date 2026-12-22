#pragma once

// The checks in this file are deliberately lexical/data-flow heuristics, not a
// C++ parser or a DSP proof. Keep them small and make every diagnostic actionable.
struct SafetyFinding
{
    std::size_t file;
    std::size_t line;
    std::string code;
    std::string message;
};

struct SafetyInput
{
    std::string path;
    std::string text;
};

struct Function
{
    std::string name;
    std::size_t position = 0;
    std::size_t open = 0;
    std::size_t close = 0;
};

struct Binding
{
    std::string target;
    std::string value;
    std::size_t position = 0;
    int function = -1;
};

struct Document
{
    std::string path;
    Source source;
    std::vector<Function> functions;
    std::vector<Binding> bindings;
};

bool identifierChar(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

std::string compact(std::string text)
{
    text.erase(std::remove_if(text.begin(), text.end(), [](unsigned char c) { return std::isspace(c); }), text.end());
    return text;
}

std::string leaf(const std::string& text)
{
    static const std::regex identifier(R"([A-Za-z_]\w*)");
    const auto bracket = text.find('[');
    const auto end = bracket == std::string::npos ? text.size() : bracket;
    const auto prefix = text.substr(0, end);
    std::string last;
    for (std::sregex_iterator it(prefix.begin(), prefix.end(), identifier), finish; it != finish; ++it) last = (*it)[0].str();
    return last;
}

std::string receiverBefore(const std::string& code, std::size_t position)
{
    auto i = position;
    while (i > 0 && std::isspace(static_cast<unsigned char>(code[i - 1]))) --i;
    if (i == 0) return {};
    if (code[i - 1] == '.') --i;
    else if (i >= 2 && code[i - 2] == '-' && code[i - 1] == '>') i -= 2;
    else return {};
    while (i > 0 && std::isspace(static_cast<unsigned char>(code[i - 1]))) --i;
    if (i == 0) return {};
    auto end = i;
    while (i > 0)
    {
        if (identifierChar(code[i - 1])) { --i; continue; }
        auto j = i;
        while (j > 0 && std::isspace(static_cast<unsigned char>(code[j - 1]))) --j;
        if (j > 0 && code[j - 1] == '.') { i = j - 1; continue; }
        if (j >= 2 && code[j - 2] == '-' && code[j - 1] == '>') { i = j - 2; continue; }
        if (j > 0 && code[j - 1] == ']')
        {
            int depth = 1; --j;
            while (j > 0 && depth > 0) { if (code[j - 1] == ']') ++depth; else if (code[j - 1] == '[') --depth; --j; }
            i = j; continue;
        }
        break;
    }
    return code.substr(i, end - i);
}

std::size_t blockClose(const std::string& code, std::size_t open)
{
    int depth = 0;
    for (auto i = open; i < code.size(); ++i)
    {
        if (code[i] == '{') ++depth;
        else if (code[i] == '}' && --depth == 0) return i;
    }
    return std::string::npos;
}

bool controlKeyword(const std::string& name)
{
    static const std::set<std::string> names { "if", "for", "while", "switch", "catch", "return", "sizeof", "alignof", "decltype", "noexcept", "static_assert" };
    return names.count(name) != 0;
}

std::size_t definitionOpen(const std::string& code, std::size_t position, std::size_t close)
{
    auto before = position;
    while (before > 0 && std::isspace(static_cast<unsigned char>(code[before - 1]))) --before;
    if (before == 0) return std::string::npos;
    auto tokenEnd = before;
    while (before > 0 && identifierChar(code[before - 1])) --before;
    auto token = code.substr(before, tokenEnd - before);
    if (token.empty() && before >= 2 && code[before - 2] == ':' && code[before - 1] == ':')
    {
        before -= 2;
        tokenEnd = before;
        while (before > 0 && identifierChar(code[before - 1])) --before;
        token = code.substr(before, tokenEnd - before);
    }
    if (token.empty() || token == "return" || token == "throw" || token == "co_return" || token == "new") return std::string::npos;
    auto after = close + 1;
    while (after < code.size())
    {
        while (after < code.size() && std::isspace(static_cast<unsigned char>(code[after]))) ++after;
        if (after == code.size()) break;
        if (code[after] == '{') return after;
        if (code[after] == ';' || code[after] == ':' || code[after] == '=') return std::string::npos;
        auto end = after;
        while (end < code.size() && identifierChar(code[end])) ++end;
        const auto qualifier = code.substr(after, end - after);
        if (qualifier == "const" || qualifier == "volatile" || qualifier == "override" || qualifier == "final") { after = end; continue; }
        if (qualifier == "noexcept")
        {
            after = end;
            while (after < code.size() && std::isspace(static_cast<unsigned char>(code[after]))) ++after;
            if (after < code.size() && code[after] == '(') { const auto endNoexcept = callClose(code, after); if (endNoexcept == std::string::npos) return std::string::npos; after = endNoexcept + 1; }
            continue;
        }
        if (code.compare(after, 2, "->") == 0)
        {
            after += 2;
            while (after < code.size() && code[after] != '{' && code[after] != ';') ++after;
            if (after < code.size() && code[after] == '{') return after;
        }
        break;
    }
    return std::string::npos;
}

std::vector<Function> findFunctions(const std::string& code)
{
    static const std::regex names(R"(\b([A-Za-z_]\w*)\s*\()");
    std::vector<Function> result;
    for (std::sregex_iterator it(code.begin(), code.end(), names), end; it != end; ++it)
    {
        const auto name = (*it)[1].str();
        if (controlKeyword(name)) continue;
        const auto position = static_cast<std::size_t>((*it).position());
        const auto open = static_cast<std::size_t>(code.find('(', position));
        const auto paren = callClose(code, open);
        if (paren == std::string::npos) continue;
        const auto brace = definitionOpen(code, position, paren);
        if (brace == std::string::npos) continue;
        const auto close = blockClose(code, brace);
        if (close != std::string::npos) result.push_back({ name, position, brace, close });
    }
    return result;
}

int functionAt(const std::vector<Function>& functions, std::size_t position)
{
    int best = -1;
    for (std::size_t i = 0; i < functions.size(); ++i)
        if (position >= functions[i].open && position <= functions[i].close
            && (best < 0 || functions[i].close - functions[i].open < functions[static_cast<std::size_t>(best)].close - functions[static_cast<std::size_t>(best)].open)) best = static_cast<int>(i);
    return best;
}

std::size_t expressionEnd(const std::string& code, std::size_t start)
{
    int parens = 0, brackets = 0, braces = 0;
    for (auto i = start; i < code.size(); ++i)
    {
        const char c = code[i];
        if (c == '(') ++parens; else if (c == ')') { if (parens == 0) return i; --parens; }
        else if (c == '[') ++brackets; else if (c == ']') { if (brackets == 0) return i; --brackets; }
        else if (c == '{') ++braces; else if (c == '}') { if (braces == 0) return i; --braces; }
        else if (parens == 0 && brackets == 0 && braces == 0 && (c == ';' || c == ',')) return i;
    }
    return code.size();
}

std::vector<Binding> findBindings(const std::string& code, const std::vector<Function>& functions)
{
    static const std::regex assignment(R"(\b([A-Za-z_]\w*(?:\s*(?:\.|->)\s*[A-Za-z_]\w*)*(?:\s*\[[^\]]+\])*)\s*=)");
    std::vector<Binding> result;
    for (std::sregex_iterator it(code.begin(), code.end(), assignment), end; it != end; ++it)
    {
        const auto position = static_cast<std::size_t>((*it).position());
        auto valueStart = position + static_cast<std::size_t>((*it).length());
        if (valueStart < code.size() && code[valueStart] == '=') continue;
        const auto eq = code.find('=', position);
        if (eq != std::string::npos && eq > 0 && std::string("!<>=+-*/%&|^").find(code[eq - 1]) != std::string::npos) continue;
        while (valueStart < code.size() && std::isspace(static_cast<unsigned char>(code[valueStart]))) ++valueStart;
        if (valueStart >= code.size() || code[valueStart] == '=') continue;
        const auto stop = expressionEnd(code, valueStart);
        if (stop > valueStart) result.push_back({ compact((*it)[1].str()), trim(code.substr(valueStart, stop - valueStart)), position, functionAt(functions, position) });
    }
    static const std::regex compound(R"(\b([A-Za-z_]\w*(?:\s*(?:\.|->)\s*[A-Za-z_]\w*)*(?:\s*\[[^\]]+\])*)\s*([+*/-])=\s*)");
    for (std::sregex_iterator it(code.begin(), code.end(), compound), end; it != end; ++it)
    {
        const auto position = static_cast<std::size_t>((*it).position());
        auto valueStart = position + static_cast<std::size_t>((*it).length());
        while (valueStart < code.size() && std::isspace(static_cast<unsigned char>(code[valueStart]))) ++valueStart;
        const auto stop = expressionEnd(code, valueStart);
        if (stop > valueStart)
        {
            const auto target = compact((*it)[1].str());
            result.push_back({ target, target + " " + (*it)[2].str() + " " + trim(code.substr(valueStart, stop - valueStart)), position, functionAt(functions, position) });
        }
    }
    static const std::regex smoother(R"(\b(setTargetValue|setCurrentAndTargetValue|setCurrentValue)\s*\()");
    for (std::sregex_iterator it(code.begin(), code.end(), smoother), end; it != end; ++it)
    {
        const auto position = static_cast<std::size_t>((*it).position());
        const auto receiver = compact(receiverBefore(code, position));
        if (receiver.empty()) continue;
        const auto open = code.find('(', position);
        const auto close = callClose(code, open);
        if (close == std::string::npos) continue;
        const auto args = arguments(code, open, close);
        if (!args.empty()) result.push_back({ receiver, args[0], position, functionAt(functions, position) });
    }
    return result;
}

Document document(const SafetyInput& input)
{
    Document result;
    result.path = input.path;
    result.source = maskSource(input.text);
    result.functions = findFunctions(result.source.code);
    result.bindings = findBindings(result.source.code, result.functions);
    return result;
}

std::string stripCasts(std::string expression)
{
    expression = trim(expression);
    for (int pass = 0; pass < 8; ++pass)
    {
        const auto previous = expression;
        while (expression.size() >= 2 && expression.front() == '(' && callClose(expression, 0) == expression.size() - 1)
            expression = trim(expression.substr(1, expression.size() - 2));
        static const std::regex cast(R"(^(?:(?:static_cast|reinterpret_cast|const_cast)\s*<[^>]+>\s*|(?:Sample|SampleType|T|FloatType|float|double|int)\s*)(\(|\{)([\s\S]*)[)\}])");
        std::smatch match;
        if (std::regex_match(expression, match, cast))
        {
            const auto open = expression.find(match[1].str());
            const auto close = expression.back() == '}' ? expression.find_last_of('}') : callClose(expression, open);
            if (close != std::string::npos && close == expression.size() - 1) expression = trim(expression.substr(open + 1, close - open - 1));
        }
        if (previous == expression) break;
    }
    return expression;
}

std::optional<double> literal(const std::string& expression)
{
    const auto value = stripCasts(expression);
    static const std::regex number(R"(^[-+]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][-+]?\d+)?[fFlLuU]*$)");
    if (!std::regex_match(value, number)) return {};
    try { return std::stod(value); } catch (...) { return {}; }
}

struct Call
{
    std::string name;
    std::string receiver;
    std::vector<std::string> args;
    std::size_t position;
};

std::vector<Call> findCalls(const std::string& code)
{
    static const std::regex names(R"(\b([A-Za-z_]\w*)\s*(?:<[^;{}()]*>)?\s*\()");
    std::vector<Call> result;
    for (std::sregex_iterator it(code.begin(), code.end(), names), end; it != end; ++it)
    {
        const auto position = static_cast<std::size_t>((*it).position());
        const auto name = (*it)[1].str();
        if (controlKeyword(name)) continue;
        const auto open = callOpen(code, position + name.size());
        if (open == std::string::npos) continue;
        const auto close = callClose(code, open);
        if (close == std::string::npos) continue;
        result.push_back({ name, compact(receiverBefore(code, position)), arguments(code, open, close), position });
    }
    return result;
}

bool containsIdentifier(const std::string& expression, const std::string& identifier);

std::vector<std::pair<const Document*, const Binding*>> lookup(const std::vector<Document>& docs, std::size_t file, int function, const std::string& target, std::size_t position)
{
    std::vector<std::pair<const Document*, const Binding*>> result;
    const auto key = compact(target);
    if (key.empty()) return result;
    const auto last = lower(leaf(key));
    const auto& doc = docs[file];
    for (const auto& binding : doc.bindings)
        if (binding.function == function && (compact(binding.target) == key || lower(leaf(binding.target)) == last) && binding.position < position)
            result.push_back({ &doc, &binding });
    if (result.empty())
        for (const auto& binding : doc.bindings)
            if (binding.function < 0 && (compact(binding.target) == key || lower(leaf(binding.target)) == last)) result.push_back({ &doc, &binding });
    if (result.empty() && function >= 0 && key.find('.') == std::string::npos && key.find("->") == std::string::npos)
    {
        const auto& f = doc.functions[static_cast<std::size_t>(function)];
        const auto signature = doc.source.code.substr(f.position, f.open - f.position);
        if (containsIdentifier(signature, leaf(key))) return result;
    }
    if (result.empty())
        for (const auto& other : docs)
            for (const auto& binding : other.bindings)
                if (compact(binding.target) == key || (key.find('.') == std::string::npos && key.find("->") == std::string::npos && lower(leaf(binding.target)) == last)) result.push_back({ &other, &binding });
    return result;
}

std::vector<std::string> bindingsFor(const std::vector<Document>& docs, std::size_t file, int function, const std::string& target, std::size_t position)
{
    std::vector<std::string> values;
    const auto matches = lookup(docs, file, function, target, position);
    const bool simple = target.find('.') == std::string::npos && target.find("->") == std::string::npos;
    const Binding* latest = nullptr;
    if (simple)
        for (const auto& item : matches)
            if (item.first == &docs[file] && item.second->function == function && item.second->position < position
                && (latest == nullptr || item.second->position > latest->position)) latest = item.second;
    for (const auto& item : matches)
    {
        if (latest != nullptr && item.second != latest) continue;
        if (item.second->value == target || item.second->value.find(target + ".get") != std::string::npos) continue;
        if (std::find(values.begin(), values.end(), item.second->value) == values.end()) values.push_back(item.second->value);
    }
    return values;
}

std::string simpleTarget(std::string expression)
{
    expression = stripCasts(expression);
    static const std::regex smoother(R"(^([A-Za-z_]\w*(?:\s*(?:\.|->)\s*[A-Za-z_]\w*)*)\s*\.\s*(?:getNextValue|getCurrentValue|getTargetValue)\s*\(\s*\)$)");
    std::smatch match;
    if (std::regex_match(expression, match, smoother)) return compact(match[1].str());
    static const std::regex identifier(R"(^[A-Za-z_]\w*(?:\s*(?:\.|->)\s*[A-Za-z_]\w*)*$)");
    return std::regex_match(expression, identifier) ? compact(expression) : std::string{};
}

std::string unwrapCall(std::string expression)
{
    expression = stripCasts(expression);
    if (expression.size() > 2 && expression[0] == ':' && expression[1] == ':') expression.erase(0, 2);
    static const std::regex prefix(R"(^(?:std|juce)\s*::\s*)");
    return std::regex_replace(expression, prefix, "");
}

std::optional<double> numericUpper(const std::string& input, const std::vector<Document>& docs, std::size_t file, int function, std::size_t position, int depth = 0);

std::optional<double> numericUpper(const std::string& input, const std::vector<Document>& docs, std::size_t file, int function, std::size_t position, int depth)
{
    if (depth > 10) return {};
    const auto expression = stripCasts(input);
    if (const auto value = literal(expression)) return value;
    if (!expression.empty() && expression.front() == '-')
        if (const auto value = numericUpper(expression.substr(1), docs, file, function, position, depth + 1)) return -*value;
    const auto target = simpleTarget(expression);
    if (!target.empty())
    {
        std::optional<double> result;
        for (const auto& value : bindingsFor(docs, file, function, target, position))
            if (const auto upper = numericUpper(value, docs, file, function, position, depth + 1)) result = result ? std::max(*result, *upper) : *upper;
        if (result) return result;
    }
    const auto clean = unwrapCall(expression);
    static const std::regex call(R"(^([A-Za-z_]\w*)\s*(?:<[^>]*>)?\s*\()");
    std::smatch match;
    if (std::regex_search(clean, match, call))
    {
        const auto name = lower(match[1].str());
        const auto open = callOpen(clean, static_cast<std::size_t>(match.position() + match[1].length()));
        if (open == std::string::npos) return {};
        const auto close = callClose(clean, open);
        if (close == std::string::npos) return {};
        const auto args = arguments(clean, open, close);
        if (name == "clamp" && args.size() >= 3) return numericUpper(args[2], docs, file, function, position, depth + 1);
        if (name == "jlimit" && args.size() >= 3) return numericUpper(args[1], docs, file, function, position, depth + 1);
        if ((name == "min" || name == "jmin") && args.size() >= 2)
        {
            std::optional<double> result;
            for (const auto& arg : args) if (const auto upper = numericUpper(arg, docs, file, function, position, depth + 1)) result = result ? std::min(*result, *upper) : *upper;
            return result;
        }
        if ((name == "max" || name == "jmax") && args.size() >= 2)
        {
            std::optional<double> result;
            for (const auto& arg : args) if (const auto upper = numericUpper(arg, docs, file, function, position, depth + 1)) result = result ? std::max(*result, *upper) : *upper;
            return result;
        }
        if (name == "pow" && args.size() == 2)
        {
            const auto base = numericUpper(args[0], docs, file, function, position, depth + 1);
            const auto exponent = numericUpper(args[1], docs, file, function, position, depth + 1);
            if (base && exponent && *base >= 0 && *exponent >= 0) return std::pow(*base, *exponent);
        }
        if (name != "clamp" && name != "jlimit" && name != "min" && name != "jmin" && name != "max" && name != "jmax" && name != "pow")
        {
            for (const auto& doc : docs)
                for (const auto& functionDef : doc.functions)
                    if (functionDef.name == match[1].str())
                    {
                        static const std::regex ret(R"(\breturn\s+([^;]+);)");
                        const auto body = doc.source.code.substr(functionDef.open + 1, functionDef.close - functionDef.open - 1);
                        std::smatch returned;
                        if (std::regex_search(body, returned, ret))
                        {
                            const auto index = static_cast<std::size_t>(&doc - docs.data());
                            const auto functionIndex = static_cast<int>(&functionDef - doc.functions.data());
                            const auto value = numericUpper(returned[1].str(), docs, index, functionIndex, functionDef.close, depth + 1);
                            if (value) return value;
                        }
                    }
        }
        return {};
    }
    int parens = 0;
    for (std::size_t i = 0; i < expression.size(); ++i)
    {
        if (expression[i] == '(') ++parens; else if (expression[i] == ')') --parens;
        else if (parens == 0 && (expression[i] == '*' || expression[i] == '/'))
        {
            const auto a = numericUpper(expression.substr(0, i), docs, file, function, position, depth + 1);
            const auto b = numericUpper(expression.substr(i + 1), docs, file, function, position, depth + 1);
            if (a && b && (expression[i] != '/' || *b != 0)) return expression[i] == '*' ? *a * *b : *a / *b;
        }
    }
    return {};
}

int cutoffBound(const std::string& input, const std::vector<Document>& docs, std::size_t file, int function, std::size_t position, int depth = 0)
{
    if (depth > 10) return 0;
    const auto expression = stripCasts(input);
    const auto clean = unwrapCall(expression);
    const auto normalized = compact(lower(clean));
    const bool rate = normalized.find("samplerate") != std::string::npos || normalized.find("nyquist") != std::string::npos
        || std::regex_search(clean, std::regex(R"(\b(?:sr|rate)\b)", std::regex::icase));
    if (rate)
    {
        static const std::regex factor(R"((?:sample_?rate|getSampleRate\s*\(\s*\)|\bsr\b|\brate\b|nyquist)\s*\*\s*([-+]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][-+]?\d+)?))", std::regex::icase);
        static const std::regex reverse(R"(([-+]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][-+]?\d+)?)\s*\*\s*(?:sample_?rate|getSampleRate\s*\(\s*\)|\bsr\b|\brate\b|nyquist))", std::regex::icase);
        std::smatch match;
        if (std::regex_search(clean, match, factor) || std::regex_search(clean, match, reverse))
        {
            const double value = std::stod(match[1].str());
            const bool nyquist = normalized.find("nyquist") != std::string::npos;
            if (value < (nyquist ? 1.0 : 0.5)) return 1;
            if (value >= (nyquist ? 1.0 : 0.5)) return -1;
        }
        if (std::regex_search(clean, std::regex(R"((?:sample_?rate|getSampleRate\s*\(\s*\)|\bsr\b|\brate\b)\s*/\s*2(?:\.0*)?[fFlL]?)", std::regex::icase)))
            return std::regex_search(clean, std::regex(R"(-\s*(?:\d|[A-Za-z_]\w*))")) ? 1 : -1;
        if (std::regex_search(clean, std::regex(R"(\bnyquist\b\s*-\s*(?:\d|[A-Za-z_]\w*))", std::regex::icase))) return 1;
        if (std::regex_match(clean, std::regex(R"((?:[A-Za-z_]\w*\s*(?:\.|->)\s*)?nyquist)", std::regex::icase))) return -1;
    }
    static const std::regex call(R"(^([A-Za-z_]\w*)\s*(?:<[^>]*>)?\s*\()");
    std::smatch match;
    if (std::regex_search(clean, match, call))
    {
        const auto name = lower(match[1].str());
        const auto open = callOpen(clean, static_cast<std::size_t>(match.position() + match[1].length()));
        if (open == std::string::npos) return 0;
        const auto close = callClose(clean, open);
        if (close == std::string::npos) return 0;
        const auto args = arguments(clean, open, close);
        if (name == "clamp" && args.size() >= 3) return cutoffBound(args[2], docs, file, function, position, depth + 1);
        if (name == "jlimit" && args.size() >= 3) return cutoffBound(args[1], docs, file, function, position, depth + 1);
        if ((name == "min" || name == "jmin") && args.size() >= 2)
        {
            int result = 0;
            for (const auto& arg : args) { const int value = cutoffBound(arg, docs, file, function, position, depth + 1); if (value == 1) return 1; if (value == -1) result = -1; }
            return result;
        }
        if ((name == "max" || name == "jmax") && args.size() >= 2)
        {
            for (const auto& arg : args) if (cutoffBound(arg, docs, file, function, position, depth + 1) == -1) return -1;
        }
        if (name != "clamp" && name != "jlimit" && name != "min" && name != "jmin" && name != "max" && name != "jmax")
        {
            for (const auto& doc : docs)
                for (const auto& functionDef : doc.functions)
                    if (functionDef.name == match[1].str())
                    {
                        static const std::regex ret(R"(\breturn\s+([^;]+);)");
                        const auto body = doc.source.code.substr(functionDef.open + 1, functionDef.close - functionDef.open - 1);
                        std::smatch returned;
                        if (std::regex_search(body, returned, ret))
                        {
                            const auto index = static_cast<std::size_t>(&doc - docs.data());
                            const auto functionIndex = static_cast<int>(&functionDef - doc.functions.data());
                            const int value = cutoffBound(returned[1].str(), docs, index, functionIndex, functionDef.close, depth + 1);
                            if (value == 1) return 1;
                        }
                    }
        }
    }
    const auto target = simpleTarget(expression);
    if (!target.empty())
    {
        int result = 0;
        for (const auto& value : bindingsFor(docs, file, function, target, position))
        {
            const int bound = cutoffBound(value, docs, file, function, position, depth + 1);
            if (bound == -1) return -1;
            if (bound == 1) result = 1;
        }
        return result;
    }
    return 0;
}

bool filterReceiver(const std::string& receiver, const std::string& name)
{
    const auto r = lower(receiver);
    const auto n = lower(name);
    if (n == "setcutoff") return !r.empty();
    if (n.find("cutoff") != std::string::npos || n == "setq" || n == "setquality" || n == "setqualityfactor") return true;
    if (n == "setresonance") return r.find("oscillator") == std::string::npos && r.find("lfo") == std::string::npos;
    return n == "setfrequency" && (r.find("filter") != std::string::npos || r.find("svf") != std::string::npos || r.find("ladder") != std::string::npos || r.find("lowpass") != std::string::npos || r.find("highpass") != std::string::npos || r.find("bandpass") != std::string::npos || r.find("notch") != std::string::npos);
}

std::string receiverType(const std::vector<Document>& docs, const std::string& receiver)
{
    const auto variable = leaf(receiver);
    if (variable.empty()) return {};
    for (const auto& doc : docs)
    {
        static const std::regex declaration(R"(\b(LadderFilter|StateVariableTPTFilter|StateVariableFilter|IIR)\s*(?:<[^;{}]*>)?\s*(?:::)?\s*([A-Za-z_]\w*)\s*[;{])");
        for (std::sregex_iterator it(doc.source.code.begin(), doc.source.code.end(), declaration), end; it != end; ++it)
            if (lower((*it)[2].str()) == lower(variable)) return lower((*it)[1].str());
    }
    return {};
}

bool nativeLadder(const std::vector<Document>& docs, const std::string& receiver)
{
    const auto type = receiverType(docs, receiver);
    if (!type.empty()) return type == "ladderfilter";
    if (lower(receiver).find("ladder") != std::string::npos) return true;
    for (const auto& doc : docs)
        if (std::regex_search(doc.source.code, std::regex(R"(\bLadderFilter\s*<)")) && (receiver.empty() || lower(receiver).find("filter") != std::string::npos)) return true;
    return false;
}

bool nativeQ(const std::vector<Document>& docs, const std::string& receiver, const std::string& name)
{
    const auto r = lower(receiver);
    const auto n = lower(name);
    const auto type = receiverType(docs, receiver);
    if (!type.empty()) return type != "ladderfilter";
    if (n == "setq" || n == "setquality" || n == "setqualityfactor" || r.find("svf") != std::string::npos || r.find("tpt") != std::string::npos) return true;
    for (const auto& doc : docs)
        if (std::regex_search(doc.source.code, std::regex(R"(\b(?:StateVariableTPTFilter|StateVariableFilter|IIR)\b)")) && (receiver.empty() || r.find("filter") != std::string::npos)) return true;
    return false;
}

bool explicitSelfOscillation(const Document& doc, std::size_t line, int function)
{
    const auto start = line > 3 ? line - 3 : 0;
    const auto end = std::min(doc.source.comments.size(), line + 4);
    std::string comments;
    for (auto i = start; i < end; ++i) comments += " " + doc.source.comments[i];
    const auto text = lower(comments);
    if (text.find(sectionMarker) == std::string::npos || text.find("self-oscill") == std::string::npos
        || (text.find("requested") == std::string::npos && text.find("explicit") == std::string::npos)
        || text.find("gain") == std::string::npos || text.find("compensat") == std::string::npos) return false;
    if (function < 0) return false;
    const auto& f = doc.functions[static_cast<std::size_t>(function)];
    const auto body = doc.source.code.substr(f.open, f.close - f.open + 1);
    return std::regex_search(body, std::regex(R"((?:\b\w*compensat\w*\s*\*|\*\s*\w*compensat\w*|\*=\s*\w*compensat\w*))", std::regex::icase));
}

bool saturationCall(const std::string& name)
{
    const auto n = lower(name);
    return n == "tanh" || n == "tanhf" || n == "fasttanh" || n.find("softclip") != std::string::npos
        || n.find("saturat") != std::string::npos || n == "atan" || n == "atanf" || n == "soft_knee_limit";
}

bool saturationExpression(const std::string& expression, const std::vector<Document>& docs, std::size_t file, int function, std::size_t position, int depth = 0)
{
    if (depth > 8) return false;
    for (const auto& call : findCalls(expression))
        if (saturationCall(call.name) || ((lower(call.name) == "process" || lower(call.name) == "processsample")
            && (lower(call.receiver).find("clip") != std::string::npos || lower(call.receiver).find("saturat") != std::string::npos || lower(call.receiver).find("waveshaper") != std::string::npos))) return true;
    const auto target = simpleTarget(expression);
    if (!target.empty())
        for (const auto& value : bindingsFor(docs, file, function, target, position))
            if (saturationExpression(value, docs, file, function, position, depth + 1)) return true;
    static const std::regex identifier(R"(\b[A-Za-z_]\w*\b)");
    for (std::sregex_iterator it(expression.begin(), expression.end(), identifier), end; it != end; ++it)
    {
        const auto token = (*it)[0].str();
        if (token == "std" || token == "juce" || token == "Sample" || token == "SampleType") continue;
        for (const auto& value : bindingsFor(docs, file, function, token, position))
            if (saturationExpression(value, docs, file, function, position, depth + 1)) return true;
    }
    return false;
}

bool stateName(const std::string& target)
{
    const auto n = lower(leaf(target));
    return n.find("state") != std::string::npos || n.find("memory") != std::string::npos || n.find("delay") != std::string::npos
        || n.find("feedback") != std::string::npos || n.find("history") != std::string::npos || n.find("comb") != std::string::npos
        || n.find("allpass") != std::string::npos || n.find("apbuf") != std::string::npos || n.find("tankbuf") != std::string::npos
        || n.find("tap") != std::string::npos || n.find("envelope") != std::string::npos || n.find("filter") != std::string::npos
        || n == "z1" || n == "z2" || n == "s1" || n == "s2" || n == "z" || n == "s";
}

bool stateTarget(const std::string& target)
{
    const auto n = lower(leaf(target));
    if (n == "feedback" || n == "feedbackgain" || n == "feedbackamount" || n == "feedbackcoefficient" || n == "delaytime" || n == "delaysamples" || n == "delayms"
        || n == "delay" || n == "s" || n.find("mode") != std::string::npos || n.find("bypass") != std::string::npos
        || n.find("envamt") != std::string::npos || n.find("keytrack") != std::string::npos || n.find("hold") != std::string::npos
        || n.find("attack") != std::string::npos || n.find("decay") != std::string::npos || n.find("sustain") != std::string::npos || n.find("release") != std::string::npos) return false;
    return n == "state" || n == "memory" || n == "history" || n == "z1" || n == "z2" || n == "s1" || n == "s2"
        || n.find("state") != std::string::npos || n.find("memory") != std::string::npos || n.find("buffer") != std::string::npos
        || n.find("feedbacksample") != std::string::npos || n.find("comb") != std::string::npos || n.find("allpass") != std::string::npos
        || n.find("apbuf") != std::string::npos || n.find("tankbuf") != std::string::npos || n.find("tap") != std::string::npos;
}

bool feedbackReference(const std::string& expression)
{
    const auto n = lower(expression);
    return n.find("feedback") != std::string::npos || n.find("popsample") != std::string::npos || n.find("readtape") != std::string::npos
        || n.find("delaybuffer") != std::string::npos || n.find("comb") != std::string::npos || n.find("allpass") != std::string::npos
        || n.find("tankbuf") != std::string::npos || n.find("apbuf") != std::string::npos;
}

bool resetValue(const std::string& value)
{
    const auto v = compact(value);
    if (v.empty() || v == "{}" || v == "0" || v == "0.0" || v == "0.0f") return true;
    return std::regex_match(v, std::regex(R"(\{(?:[A-Za-z_]\w*\s*\(\s*0(?:\.0*)?[fFlL]?\s*\)\s*,?\s*)+\})"));
}

bool containsIdentifier(const std::string& expression, const std::string& identifier)
{
    if (identifier.empty()) return false;
    static const std::regex names(R"(\b[A-Za-z_]\w*\b)");
    const auto key = lower(identifier);
    for (std::sregex_iterator it(expression.begin(), expression.end(), names), end; it != end; ++it)
        if (lower((*it)[0].str()) == key) return true;
    return false;
}

bool feedbackWrite(const std::string& target, const std::string& value)
{
    if (!stateTarget(target) || resetValue(value)) return false;
    const auto name = lower(leaf(target));
    const auto rhs = lower(value);
    if (containsIdentifier(value, leaf(target))) return true;
    if (name.find("feedback") != std::string::npos && name != "feedbackgain") return true;
    if (feedbackReference(value)) return true;
    if ((name.find("tankbuf") != std::string::npos || name.find("apbuf") != std::string::npos) && rhs.find("next") != std::string::npos) return true;
    return false;
}

bool recurrence(const std::string& expression, const std::string& target, const std::vector<Document>& docs, std::size_t file, int function, std::size_t position, int depth = 0)
{
    if (depth > 8) return false;
    if (containsIdentifier(expression, leaf(target))) return true;
    static const std::regex names(R"(\b[A-Za-z_]\w*\b)");
    for (std::sregex_iterator it(expression.begin(), expression.end(), names), end; it != end; ++it)
    {
        const auto token = (*it)[0].str();
        if (token == "std" || token == "juce" || token == "Sample" || token == "SampleType") continue;
        for (const auto& value : bindingsFor(docs, file, function, token, position))
            if (recurrence(value, target, docs, file, function, position, depth + 1)) return true;
    }
    return false;
}

bool outputName(const std::string& target)
{
    const auto n = lower(leaf(target));
    return n == "out" || n == "output" || n == "left" || n == "right" || n == "l" || n == "r" || n == "audio" || n == "buffer" || n == "block"
        || n == "outl" || n == "outr" || n == "data" || n == "channeldata" || n == "mainoutput" || n == "outputbuffer"
        || n.find("outputsample") != std::string::npos || n.find("writepointer") != std::string::npos || n.find("channelpointer") != std::string::npos;
}

std::set<std::string> outputVariables(const Document& doc)
{
    std::set<std::string> result;
    for (const auto& binding : doc.bindings)
        if (binding.value.find("getWritePointer") != std::string::npos || binding.value.find("getChannelPointer") != std::string::npos
            || binding.value.find("getArrayOfWritePointers") != std::string::npos) result.insert(lower(leaf(binding.target)));
    return result;
}

bool outputTarget(const std::string& target, const std::set<std::string>& variables)
{
    return outputName(target) || variables.count(lower(leaf(target))) != 0;
}

bool exactHardGuard(const std::string& expression)
{
    for (const auto& call : findCalls(expression))
    {
        const auto name = lower(call.name);
        if ((name == "clamp" || name == "jlimit") && call.args.size() >= 3)
        {
            const auto low = literal(call.args[name == "jlimit" ? 0 : 1]);
            const auto high = literal(call.args[name == "jlimit" ? 1 : 2]);
            if (low && high && *low == -2.0 && *high == 2.0) return true;
        }
    }
    static const std::regex manual(R"(\bif\s*\(\s*([A-Za-z_]\w*)\s*(>|<)\s*([-+]?(?:\d+(?:\.\d*)?|\.\d+)[fFlL]?)\s*\)\s*(?:\{\s*)?(?:return\s+|[A-Za-z_]\w*\s*=\s*)?([-+]?(?:\d+(?:\.\d*)?|\.\d+)[fFlL]?)\s*;)");
    std::set<std::string> high, low;
    for (std::sregex_iterator it(expression.begin(), expression.end(), manual), end; it != end; ++it)
    {
        const auto value = literal((*it)[3].str());
        const auto assigned = literal((*it)[4].str());
        if (!value || !assigned || *value != *assigned) continue;
        if ((*it)[2].str() == ">" && *value == 2.0) high.insert((*it)[1].str());
        if ((*it)[2].str() == "<" && *value == -2.0) low.insert((*it)[1].str());
    }
    for (const auto& name : high) if (low.count(name)) return true;
    // Also recognise the common T(2) / Sample(-2) spelling in manual guards.
    static const std::regex typedManual(R"(\bif\s*\(\s*([A-Za-z_]\w*)\s*(>|<)\s*(?:T|Sample|SampleType)\s*\(\s*([-+]?(?:\d+(?:\.\d*)?|\.\d+))\s*\)\s*\)\s*(?:\{\s*)?(?:return\s+|[A-Za-z_]\w*\s*=\s*)?(?:T|Sample|SampleType)\s*\(\s*([-+]?(?:\d+(?:\.\d*)?|\.\d+))\s*\)\s*;)");
    for (std::sregex_iterator it(expression.begin(), expression.end(), typedManual), end; it != end; ++it)
    {
        const auto value = literal((*it)[3].str());
        const auto assigned = literal((*it)[4].str());
        if (!value || !assigned || *value != *assigned) continue;
        if ((*it)[2].str() == ">" && *value == 2.0) high.insert((*it)[1].str());
        if ((*it)[2].str() == "<" && *value == -2.0) low.insert((*it)[1].str());
    }
    for (const auto& name : high) if (low.count(name)) return true;
    return false;
}

bool exactHardGuardIn(const std::string& expression, const std::vector<Document>& docs, std::size_t file, int function, std::size_t position)
{
    if (exactHardGuard(expression)) return true;
    bool minBound = false, maxBound = false, sawMin = false, sawMax = false;
    for (const auto& call : findCalls(expression))
    {
        const auto name = lower(call.name);
        if (name == "min" || name == "jmin") sawMin = true;
        if (name == "max" || name == "jmax") sawMax = true;
        for (const auto& arg : call.args)
        {
            const auto value = numericUpper(arg, docs, file, function, position);
            if (value && *value == -2.0) minBound = true;
            if (value && *value == 2.0) maxBound = true;
        }
    }
    if (sawMin && sawMax && minBound && maxBound) return true;
    for (const auto& call : findCalls(expression))
    {
        const auto name = lower(call.name);
        if ((name == "clamp" || name == "jlimit") && call.args.size() >= 3)
        {
            const auto low = numericUpper(call.args[name == "jlimit" ? 0 : 1], docs, file, function, position);
            const auto high = numericUpper(call.args[name == "jlimit" ? 1 : 2], docs, file, function, position);
            if (low && high && *low == -2.0 && *high == 2.0) return true;
        }
        if (name == "min" || name == "jmin" || name == "max" || name == "jmax")
        {
            const auto low = numericUpper(call.args.size() >= 2 ? call.args[0] : std::string{}, docs, file, function, position);
            const auto high = numericUpper(call.args.size() >= 2 ? call.args[1] : std::string{}, docs, file, function, position);
            if (low && high && *low == -2.0 && *high == 2.0) return true;
        }
    }
    return false;
}

bool helperGuard(const std::string& name, const std::vector<Document>& docs, std::set<std::string>& seen)
{
    const auto n = lower(name);
    if (n.find("guard") == std::string::npos && n.find("safety") == std::string::npos && n.find("clamp") == std::string::npos
        && n.find("output") == std::string::npos && n.find("sample") == std::string::npos && n.find("limit") == std::string::npos) return false;
    if (!seen.insert(n).second) return false;
    for (std::size_t file = 0; file < docs.size(); ++file)
        for (std::size_t index = 0; index < docs[file].functions.size(); ++index)
        {
            const auto& function = docs[file].functions[index];
            if (lower(function.name) == n)
            {
                const auto body = docs[file].source.code.substr(function.open + 1, function.close - function.open - 1);
                if (exactHardGuardIn(body, docs, file, static_cast<int>(index), function.close)) return true;
            }
        }
    return false;
}

bool guardExpression(const std::string& expression, const std::vector<Document>& docs, std::size_t file, int function, std::size_t position, int depth = 0)
{
    if (depth > 8) return false;
    if (exactHardGuardIn(expression, docs, file, function, position)) return true;
    for (const auto& call : findCalls(expression))
    {
        std::set<std::string> seen;
        if (helperGuard(call.name, docs, seen)) return true;
        if (lower(call.name).find("guard") != std::string::npos || lower(call.name).find("safety") != std::string::npos)
        {
            const auto& doc = docs[file];
            if (function >= 0)
            {
                const auto& f = doc.functions[static_cast<std::size_t>(function)];
                const auto body = doc.source.code.substr(f.open + 1, f.close - f.open - 1);
                if (exactHardGuardIn(body, docs, file, function, f.close)) return true;
            }
        }
    }
    const auto target = simpleTarget(expression);
    if (!target.empty())
        for (const auto& value : bindingsFor(docs, file, function, target, position))
            if (guardExpression(value, docs, file, function, position, depth + 1)) return true;
    return false;
}

struct OutputWrite
{
    std::size_t position;
    std::string value;
};

std::vector<OutputWrite> outputWrites(const Document& doc, const Function& function, const std::set<std::string>& outputs)
{
    std::vector<OutputWrite> result;
    for (const auto& binding : doc.bindings)
        if (binding.position >= function.open && binding.position <= function.close && outputTarget(binding.target, outputs))
            result.push_back({ binding.position, binding.value });
    const auto& code = doc.source.code;
    for (const auto& call : findCalls(code))
    {
        if (call.position < function.open || call.position > function.close) continue;
        const auto name = lower(call.name);
        if (name == "setsample" && call.args.size() >= 3 && outputTarget(call.receiver, outputs))
            result.push_back({ call.position, call.args.back() });
    }
    static const std::regex pointer(R"(\b(getWritePointer|getChannelPointer)\s*\([^;{}]*\)\s*\[[^\]]+\]\s*([+*/-]?=)\s*)");
    for (std::sregex_iterator it(code.begin() + static_cast<std::ptrdiff_t>(function.open), code.begin() + static_cast<std::ptrdiff_t>(function.close), pointer), end; it != end; ++it)
    {
        const auto position = function.open + static_cast<std::size_t>((*it).position());
        const auto start = position + static_cast<std::size_t>((*it).length());
        const auto stop = expressionEnd(code, start);
        if (stop > start) result.push_back({ position, trim(code.substr(start, stop - start)) });
    }
    static const std::regex compound(R"(\b([A-Za-z_]\w*(?:\s*(?:\.|->)\s*[A-Za-z_]\w*)*(?:\s*\[[^\]]+\])*)\s*([+*/-])=\s*([^;]+))");
    for (std::sregex_iterator it(code.begin() + static_cast<std::ptrdiff_t>(function.open), code.begin() + static_cast<std::ptrdiff_t>(function.close), compound), end; it != end; ++it)
    {
        const auto target = (*it)[1].str();
        if (!outputTarget(target, outputs)) continue;
        result.push_back({ function.open + static_cast<std::size_t>((*it).position()), trim((*it)[3].str()) });
    }
    std::sort(result.begin(), result.end(), [](const OutputWrite& a, const OutputWrite& b) { return a.position < b.position; });
    return result;
}

bool audioMutation(const std::string& name)
{
    const auto n = lower(name);
    return n == "render" || n == "renderaudio" || n == "renderblock" || n == "renderdsp" || n == "process" || n == "processsample" || n == "processsamples"
        || n == "processaudio" || n == "processdsp" || n == "processinternal" || n == "processblockinternal"
        || n == "applygain" || n == "applygainramp" || n == "multiply" || n == "copyfrom" || n == "addfrom" || n == "clear";
}

bool outputMutation(const Call& call)
{
    const auto name = lower(call.name);
    if (!audioMutation(name)) return false;
    if (name != "clear") return true;
    if (call.args.empty()) return true;
    const auto channel = literal(call.args[0]);
    return channel && *channel == 0.0;
}

bool transparentMarker(const Document& doc)
{
    const auto filename = lower(fs::path(doc.path).filename().string());
    if (filename != "pluginprocessor.cpp" && doc.source.code.find("processBlock") == std::string::npos) return false;
    for (const auto& comment : doc.source.comments)
    {
        const auto marker = comment.find(sectionMarker);
        if (marker == std::string::npos) continue;
        const auto text = lower(comment.substr(marker + std::string(sectionMarker).size()));
        if (text.find("transparent plugin") != std::string::npos && hasRationale(comment)) return true;
    }
    return false;
}

bool stateSanitizer(const std::string& code)
{
    const auto compactCode = compact(code);
    if (std::regex_search(compactCode, std::regex(R"(0x(?:7f800000|7ff0000000000000))", std::regex::icase)) && compactCode.find("bit_cast") != std::string::npos) return true;
    if (std::regex_search(compactCode, std::regex(R"(0x(?:7f800000|7ff0000000000000))", std::regex::icase)) && (compactCode.find("memcpy") != std::string::npos || compactCode.find("&") != std::string::npos)) return true;
    return std::regex_search(compactCode, std::regex(R"(!\s*\([^;{}]*(?:>=|>)\s*-?\d+(?:\.\d*)?[^;{}]*(?:<=|<)\s*\d+(?:\.\d*)?\))"));
}

bool sanitizerFunction(const std::string& name, const std::vector<Document>& docs, std::set<std::string>& seen)
{
    const auto key = lower(name);
    if (!seen.insert(key).second) return false;
    for (const auto& other : docs)
        for (const auto& function : other.functions)
            if (lower(function.name) == key)
            {
                const auto body = other.source.code.substr(function.open + 1, function.close - function.open - 1);
                if (stateSanitizer(body)) return true;
                for (const auto& call : findCalls(body))
                {
                    const auto n = lower(call.name);
                    if ((n.find("finite") != std::string::npos || n.find("saniti") != std::string::npos || n.find("safe") != std::string::npos)
                        && sanitizerFunction(call.name, docs, seen)) return true;
                }
            }
    return false;
}

bool stateSanitizerUse(const Document& doc, const std::vector<Document>& docs)
{
    static const std::regex directRange(R"(!\s*\(\s*([A-Za-z_]\w*)[^;{}]*(?:>=|>)\s*-\d+(?:\.\d*)?[^;{}]*(?:<=|<)\s*\d+(?:\.\d*)?\s*\))");
    std::smatch range;
    if (std::regex_search(doc.source.code, range, directRange) && stateName(range[1].str())) return true;
    if (stateSanitizer(doc.source.code) && std::regex_search(doc.source.code, std::regex(R"(\b(?:state|memory|output|sample|filtered|delay|envelope|z1|z2)\b)", std::regex::icase))
        && (doc.source.code.find("reset") != std::string::npos || doc.source.code.find("= 0") != std::string::npos || doc.source.code.find("= {}") != std::string::npos)) return true;
    for (const auto& call : findCalls(doc.source.code))
    {
        if (call.args.empty()) continue;
        const auto n = lower(call.name);
        if (n.find("finite") != std::string::npos || n.find("saniti") != std::string::npos || n.find("safe") != std::string::npos)
        {
            const auto arg = lower(call.args[0]);
            if (arg.find("state") != std::string::npos || arg.find("memory") != std::string::npos || arg.find("output") != std::string::npos
                || arg.find("sample") != std::string::npos || arg.find("filtered") != std::string::npos || arg.find("delay") != std::string::npos
                || arg.find("envelope") != std::string::npos || arg.find("z1") != std::string::npos || arg.find("z2") != std::string::npos)
            {
                std::set<std::string> seen;
                if (sanitizerFunction(call.name, docs, seen)) return true;
            }
        }
    }
    static const std::regex magnitude(R"(!\s*\(\s*(?:std\s*::\s*)?abs\s*\(\s*([A-Za-z_]\w*(?:\s*\[[^\]]+\])?)\s*\)\s*(?:<=|<)\s*\d+\s*\))");
    for (std::sregex_iterator it(doc.source.code.begin(), doc.source.code.end(), magnitude), end; it != end; ++it)
    {
        if (stateName((*it)[1].str()) || lower((*it)[1].str()).find("output") != std::string::npos || lower((*it)[1].str()).find("sample") != std::string::npos)
        {
            const auto position = static_cast<std::size_t>((*it).position());
            const auto line = lineAt(doc.source.code, position);
            const auto start = line > 2 ? line - 2 : 0;
            const auto endLine = std::min(doc.source.lines.size(), line + 3);
            std::string window;
            for (auto i = start; i < endLine; ++i) window += doc.source.lines[i] + "\n";
            if (window.find("reset") != std::string::npos || window.find("= 0") != std::string::npos || window.find("= {}") != std::string::npos
                || window.find("return 0") != std::string::npos) return true;
        }
    }
    return false;
}

bool explicitFeedback(const Document& doc)
{
    const auto code = lower(doc.source.code);
    return code.find("feedback") != std::string::npos || code.find("comb") != std::string::npos || code.find("allpass") != std::string::npos
        || code.find("apbuf") != std::string::npos || code.find("tankbuf") != std::string::npos || code.find("delaybuffer") != std::string::npos
        || code.find("tapebuffer") != std::string::npos;
}

bool nontransparentDsp(const Document& doc)
{
    return std::regex_search(doc.source.code, std::regex(R"(\b(?:tanh|tanhf|fastTanh|softClip|saturate|Limiter|WaveShaper|LadderFilter|StateVariableTPTFilter|IIR|Reverb|DelayLine)\b)", std::regex::icase));
}

bool statefulDsp(const Document& doc)
{
    return explicitFeedback(doc) || std::regex_search(doc.source.code, std::regex(R"(\b(?:filter|biquad|envelope|delay|reverb|state|Filter|Envelope|DelayLine|Reverb|LadderFilter|StateVariableTPTFilter)\b)", std::regex::icase))
        || std::regex_search(doc.source.code, std::regex(R"(\b(?:filterState|delayState|feedbackState|lpMemory|filterMemory|envelopeState|biquadState)\b)", std::regex::icase))
        || std::regex_search(doc.source.code, std::regex(R"(\b(?:setCutoffFrequency(?:Hz)?|setResonance|setQ|setQuality)\b)"));
}

std::size_t firstDspPosition(const Document& doc)
{
    static const std::regex dsp(R"(\b(?:setCutoffFrequency(?:Hz)?|setResonance|setQ|setQuality|feedback|delayBuffer|tapeBuffer|comb|allpass|apBuf|tankBuf|filter|biquad|envelope|tanh|tanhf|fastTanh|softClip|saturate|Limiter|WaveShaper)\b)", std::regex::icase);
    std::smatch match;
    return std::regex_search(doc.source.code, match, dsp) ? static_cast<std::size_t>(match.position()) : 0;
}

std::vector<SafetyFinding> scanSafety(const std::vector<SafetyInput>& inputs)
{
    std::vector<Document> docs;
    for (const auto& input : inputs) docs.push_back(document(input));
    std::vector<SafetyFinding> findings;
    std::set<std::string> reported;
    auto add = [&](std::size_t file, std::size_t position, const std::string& code, const std::string& message)
    {
        const auto line = lineAt(docs[file].source.code, position) + 1;
        const auto key = std::to_string(file) + ":" + std::to_string(line) + ":" + code;
        if (reported.insert(key).second) findings.push_back({ file, line, code, message });
    };

    bool transparent = false;
    for (const auto& doc : docs) transparent = transparent || transparentMarker(doc);
    bool hasDsp = false;
    bool hasStatefulDsp = false;
    bool hasProcess = false;
    for (const auto& doc : docs)
    {
        hasStatefulDsp = hasStatefulDsp || statefulDsp(doc);
        hasDsp = hasDsp || hasStatefulDsp || nontransparentDsp(doc);
        for (const auto& function : doc.functions) if (function.name == "processBlock") hasProcess = true;
    }
    if (transparent && hasDsp)
    {
        for (std::size_t file = 0; file < docs.size(); ++file)
            if (transparentMarker(docs[file])) add(file, firstDspPosition(docs[file]), "transparent", "transparent-plugin exemption conflicts with DSP (filters, feedback, delay, envelopes, saturation or limiting); remove the marker or implement §7 protections.");
    }
    if (transparent && !hasDsp) return findings;

    for (std::size_t file = 0; file < docs.size(); ++file)
    {
        const auto& doc = docs[file];
        const auto calls = findCalls(doc.source.code);
        for (const auto& call : calls)
        {
            if (call.args.empty()) continue;
            const auto name = lower(call.name);
            const auto function = functionAt(doc.functions, call.position);
            if (function >= 0 && isUiFunction(doc.functions[static_cast<std::size_t>(function)].name)) continue;
            if (std::any_of(doc.functions.begin(), doc.functions.end(), [&](const Function& f) { return f.position == call.position; })) continue;
            if (filterReceiver(call.receiver, call.name) && (name.find("cutoff") != std::string::npos || name == "setfrequency"))
            {
                const int bound = cutoffBound(call.args[0], docs, file, function, call.position);
                if (bound != 1) add(file, call.position, "cutoff", bound == -1
                    ? "filter cutoff reaches or exceeds Nyquist; clamp strictly below it (for example sampleRate * 0.45)."
                    : "filter cutoff has no verifiable sample-rate-relative upper bound; clamp strictly below Nyquist (for example sampleRate * 0.45).");
            }
            if (name == "setresonance" || name == "setq" || name == "setquality" || name == "setqualityfactor")
            {
                const auto upper = numericUpper(call.args[0], docs, file, function, call.position);
                const bool ladder = nativeLadder(docs, call.receiver);
                const bool q = nativeQ(docs, call.receiver, call.name);
                const double limit = ladder ? 0.95 : (q ? 8.0 : 0.95);
                if ((!upper || *upper > limit) && !explicitSelfOscillation(doc, lineAt(doc.source.code, call.position), function))
                    add(file, call.position, "resonance", ladder
                        ? "ladder resonance is unbounded or exceeds 0.95; cap it below self-oscillation unless explicitly requested and gain-compensated."
                        : q ? "filter Q is unbounded or exceeds the repository-safe 8.0 cap; bound it unless explicitly requested and gain-compensated."
                            : "filter resonance is unbounded or reaches self-oscillation; cap normalized feedback (for example 0.95) or identify a bounded Q type.");
            }
        }

        for (const auto& binding : doc.bindings)
        {
            if (binding.function < 0) continue;
            const auto& function = doc.functions[static_cast<std::size_t>(binding.function)];
            if (isUiFunction(function.name)) continue;
            const auto start = binding.position > 80 ? binding.position - 80 : 0;
            const auto prefix = doc.source.code.substr(start, binding.position - start);
            const auto statement = prefix.find_last_of(";{}");
            const auto declaration = statement == std::string::npos ? prefix : prefix.substr(statement + 1);
            if (declaration.find("const ") != std::string::npos && feedbackReference(binding.value)) continue;
            if (!feedbackWrite(binding.target, binding.value) && !(stateTarget(binding.target) && recurrence(binding.value, binding.target, docs, file, binding.function, binding.position))) continue;
            const auto name = lower(leaf(binding.target));
            if (name.find("delay") != std::string::npos && (name.find("time") != std::string::npos || name.find("sample") != std::string::npos)) continue;
            if (!saturationExpression(binding.value, docs, file, binding.function, binding.position))
            {
                const auto body = doc.source.code.substr(function.open + 1, function.close - function.open - 1);
                if (body.find("tanh") != std::string::npos || body.find("softClip") != std::string::npos || body.find("saturat") != std::string::npos)
                {
                    // A saturation in another branch is not evidence for this feedback write.
                    if (std::regex_search(binding.value, std::regex(R"(\b(?:tanh|softClip|saturat)\b)", std::regex::icase))) continue;
                }
                add(file, binding.position, "feedback", "feedback state is updated without a soft-clipper/saturator in that path; saturate the signal fed back into the delay/reverb/comb or resonant loop.");
            }
        }
        for (const auto& call : calls)
        {
            const auto name = lower(call.name);
            if (name != "pushsample" && name != "push" && name != "write") continue;
            if (call.args.empty() || !feedbackReference(call.args.back())) continue;
            if (saturationExpression(call.args.back(), docs, file, functionAt(doc.functions, call.position), call.position)) continue;
            add(file, call.position, "feedback", "delay/feedback write has no soft-clipper/saturator in the signal fed back; add one inside the loop.");
        }
    }

    bool sanitizer = false;
    for (const auto& doc : docs) sanitizer = sanitizer || stateSanitizerUse(doc, docs);
    if (hasStatefulDsp && !sanitizer)
    {
        for (std::size_t file = 0; file < docs.size(); ++file)
        {
            if (!statefulDsp(docs[file])) continue;
            const auto position = firstDspPosition(docs[file]);
            add(file, position, "state", "stateful DSP has no verifiable NaN/Inf/blowup sanitization; use a bitwise finite check or explicit magnitude reset (for example !(state >= -100 && state <= 100)), not std::isnan/isinf alone.");
            if (hasProcess) break;
        }
    }

    if (!hasProcess)
    {
        for (std::size_t file = 0; file < docs.size(); ++file)
            if (lower(fs::path(docs[file].path).filename().string()) == "pluginprocessor.cpp")
                add(file, 0, "output-guard", "non-transparent plugin processor has no processBlock() implementation with a final per-sample [-2.0, 2.0] guard.");
    }
    if (hasProcess)
    {
        for (std::size_t file = 0; file < docs.size(); ++file)
        {
            const auto& doc = docs[file];
            const auto outputs = outputVariables(doc);
            for (const auto& process : doc.functions)
            {
                if (process.name != "processBlock") continue;
                const auto body = doc.source.code.substr(process.open + 1, process.close - process.open - 1);
                const auto calls = findCalls(body);
                bool guarded = false;
                std::size_t lastGuard = 0;
                std::size_t lastMutation = 0;
                std::size_t lastOutputWrite = 0;
                for (const auto& call : calls)
                {
                    const auto pos = process.open + 1 + call.position;
                    const auto name = lower(call.name);
                    if (outputMutation(call)) lastMutation = pos;
                    if (name.find("guard") != std::string::npos || name.find("safety") != std::string::npos)
                    {
                        std::set<std::string> seen;
                        if (helperGuard(call.name, docs, seen) || (name.find("guard") != std::string::npos && exactHardGuardIn(body, docs, file, functionAt(doc.functions, pos), pos)))
                        {
                            guarded = true; lastGuard = pos;
                        }
                    }
                }
                for (const auto& write : outputWrites(doc, process, outputs))
                {
                    lastOutputWrite = write.position;
                    if (guardExpression(write.value, docs, file, functionAt(doc.functions, write.position), write.position)) { guarded = true; lastGuard = std::max(lastGuard, write.position); }
                }
                // Follow simple processBlock wrappers (float/double) into the actual
                // processing helper. A helper is only accepted if its final audio
                // operation is a verified +/-2 guard, not a clamp somewhere earlier.
                for (const auto& call : calls)
                {
                    const auto name = lower(call.name);
                    if (!audioMutation(name) || name == "clear" || name == "applygain" || name == "applygainramp" || name == "multiply") continue;
                    for (std::size_t helperFile = 0; helperFile < docs.size(); ++helperFile)
                    {
                        const auto& helperDoc = docs[helperFile];
                        const auto helperOutputs = outputVariables(helperDoc);
                        for (const auto& helper : helperDoc.functions)
                        {
                            if (lower(helper.name) != name) continue;
                            const auto helperBody = helperDoc.source.code.substr(helper.open + 1, helper.close - helper.open - 1);
                            const auto helperCalls = findCalls(helperBody);
                            std::size_t helperGuardPosition = 0, helperMutation = 0, helperWrite = 0;
                            for (const auto& c : helperCalls)
                            {
                                const auto p = helper.open + 1 + c.position;
                                const auto n = lower(c.name);
                                if (outputMutation(c)) helperMutation = p;
                                if (n.find("guard") != std::string::npos || n.find("safety") != std::string::npos)
                                {
                                    std::set<std::string> seen;
                                    if (helperGuard(c.name, docs, seen) || (n.find("guard") != std::string::npos && exactHardGuardIn(helperBody, docs, helperFile, static_cast<int>(&helper - helperDoc.functions.data()), p))) helperGuardPosition = p;
                                }
                            }
                            for (const auto& write : outputWrites(helperDoc, helper, helperOutputs))
                            {
                                helperWrite = write.position;
                                if (guardExpression(write.value, docs, helperFile, functionAt(helperDoc.functions, write.position), write.position)) helperGuardPosition = std::max(helperGuardPosition, write.position);
                            }
                            if (helperGuardPosition != 0 && helperGuardPosition >= helperMutation && helperGuardPosition >= helperWrite)
                            {
                                guarded = true; lastGuard = std::max(lastGuard, process.open + 1 + call.position);
                            }
                        }
                    }
                }
                if (!guarded) add(file, process.position, "output-guard", "non-transparent processBlock() has no verifiable final per-sample hard clamp at [-2.0, 2.0]; apply it to every output after all DSP and before return.");
                else if (lastGuard < lastMutation || lastGuard < lastOutputWrite)
                    add(file, process.position, "output-guard", "the +/-2 safety guard is before a later audio mutation/output write; move it to the very end of processBlock() after all DSP.");
            }
        }
    }
    std::sort(findings.begin(), findings.end(), [](const SafetyFinding& a, const SafetyFinding& b) { return a.file != b.file ? a.file < b.file : a.line != b.line ? a.line < b.line : a.code < b.code; });
    return findings;
}

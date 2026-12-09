#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// What a theme may contain, with no ImGui, RmlUi or Windows in it (tests/theme_rules_smoke.cpp). Themes come from
// strangers: every check here runs on a file's text before RmlUi or the SVG code sees it. A check returns the reason
// it refuses, in plain words with the file name (and line where there is one), or an empty string.
namespace ThemeRules
{
constexpr size_t kMaxRcss = 256u << 10;
constexpr size_t kMaxSvg = 256u << 10;
constexpr size_t kMaxFont = 1u << 20;
constexpr size_t kMaxIni = 16u << 10;
constexpr size_t kMaxTotal = 16u << 20; // read per theme load
constexpr int kMaxFiles = 64;
constexpr int kMaxFonts = 4;
constexpr int kMaxCustomProperties = 128;
constexpr int kMaxVarDepth = 8;
constexpr size_t kMaxExpanded = 4096;
constexpr double kMaxNumber = 8192.0;
constexpr int kMaxSvgDepth = 16;
constexpr int kMaxParens = 8;               // RCSS brackets inside each other
constexpr double kMaxSvgScale = 1.0e6;      // all the scale factors of a branch of the SVG together
constexpr size_t kMaxKeptFonts = 24u << 20; // font bytes kept for the whole run, over all theme loads
constexpr float kMostEffectLength = 16.0f;  // px: a font effect's width or offset
constexpr int kMaxSvgElements = 5000;
constexpr double kMaxSvgSize = 4096.0;
constexpr size_t kMaxNameLength = 40;
constexpr int kApi = 1;                    // the theme format this OptiScaler reads
constexpr float kLeastControlSize = 16.0f; // px at scale 1

inline std::string Where(const std::string& file, int line, const std::string& what)
{
    return file + (line > 0 ? " line " + std::to_string(line) : std::string()) + ": " + what;
}

inline std::string Lower(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

inline std::string Trim(std::string_view text)
{
    const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };

    while (!text.empty() && space(text.front()))
        text.remove_prefix(1);

    while (!text.empty() && space(text.back()))
        text.remove_suffix(1);

    return std::string(text);
}

// The reason as one sentence for "<name>: <reason>. Showing Tech."
inline std::string Problem(const std::string& name, std::string reason, const std::string& tail)
{
    for (char& c : reason)
        if (c == '\r' || c == '\n' || c == '\t')
            c = ' ';

    while (!reason.empty() && (reason.back() == '.' || reason.back() == ' '))
        reason.pop_back();

    return name + ": " + reason + ". " + tail;
}

// A folder name from the ini or the picker: a single plain name, never a path
inline bool ValidFolderName(std::string_view name)
{
    if (name.empty() || name.size() > 64 || name.front() == ' ' || name.front() == '.' || name.back() == ' ' ||
        name.back() == '.' || name.find("..") != std::string_view::npos)
        return false;

    return std::none_of(name.begin(), name.end(),
                        [](unsigned char c)
                        {
                            return c < 0x20 || c == 0x7f ||
                                   std::string_view("/\\:*?\"<>|").find(static_cast<char>(c)) != std::string_view::npos;
                        });
}

// Names shown in the picker and in messages: no control characters, cut to 40 characters
inline std::string CleanName(std::string_view name, const std::string& fallback)
{
    std::string out;

    for (const char c : name)
        if (static_cast<unsigned char>(c) >= 0x20 && c != 0x7f)
            out += c;

    out = Trim(out);

    if (out.empty() && !fallback.empty())
        return CleanName(fallback, std::string());

    size_t characters = 0, end = out.size();

    for (size_t i = 0; i < out.size(); i++)
    {
        if ((static_cast<unsigned char>(out[i]) & 0xc0) == 0x80)
            continue; // the rest of a multi-byte character

        if (++characters > kMaxNameLength)
        {
            end = i;
            break;
        }
    }

    out.resize(end);
    return out.empty() ? "Theme" : out;
}

struct Info
{
    std::string name, author, version, licence;
    int api = 0;
    bool followAccent = false;
};

// theme.ini. info.name is always set, so that a message can use it; the result is empty when the theme may be read.
inline std::string ReadIni(std::string_view text, const std::string& folder, Info& info)
{
    info = {};

    if (text.size() > kMaxIni)
    {
        info.name = CleanName("", folder);
        return "theme.ini: larger than 16 KB";
    }

    if (text.starts_with("\xEF\xBB\xBF"))
        text.remove_prefix(3);

    std::string section, name, api;
    bool hasApi = false;
    int line = 0;

    while (!text.empty())
    {
        const size_t end = text.find('\n');
        const std::string raw = Trim(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        line++;

        if (raw.empty() || raw[0] == ';' || raw[0] == '#')
            continue;

        if (raw[0] == '[')
        {
            section =
                Lower(Trim(raw.substr(1, raw.find(']') == std::string::npos ? std::string::npos : raw.find(']') - 1)));
            continue;
        }

        const size_t equals = raw.find('=');

        if (section != "theme" || equals == std::string::npos)
            continue;

        const std::string key = Lower(Trim(raw.substr(0, equals)));
        const std::string value = Trim(raw.substr(equals + 1));

        if (key == "name")
            name = value;
        else if (key == "author")
            info.author = value;
        else if (key == "version")
            info.version = value;
        else if (key == "licence" || key == "license")
            info.licence = value;
        else if (key == "api")
        {
            hasApi = true;
            api = value;
        }
        else if (key == "follow_accent")
        {
            const std::string v = Lower(value);
            info.followAccent = v == "true" || v == "1" || v == "yes";
        }
    }

    info.name = CleanName(name, folder);

    if (!hasApi || api.empty())
        return "theme.ini: api is missing";

    if (api.size() > 9 || !std::all_of(api.begin(), api.end(), [](unsigned char c) { return std::isdigit(c) != 0; }))
        return "theme.ini: api is not a number";

    info.api = std::stoi(api);

    if (info.api > kApi)
        return "theme.ini: api " + api + " is newer than this OptiScaler reads (api " + std::to_string(kApi) + ")";

    if (info.api < 1)
        return "theme.ini: api must be 1";

    return {};
}

// A number in RCSS or SVG text starting at text[i] (a digit, or a dot and a digit). Sets end, returns the value.
inline double ReadNumber(std::string_view text, size_t i, size_t& end)
{
    double value = 0.0, scale = 0.1;
    bool fraction = false;
    size_t at = i;

    for (; at < text.size(); at++)
    {
        const char c = text[at];

        if (c >= '0' && c <= '9')
        {
            if (!fraction)
                value = value * 10.0 + (c - '0');
            else
            {
                value += (c - '0') * scale;
                scale *= 0.1;
            }
        }
        else if (c == '.' && !fraction)
            fraction = true;
        else
            break;
    }

    // An exponent, but not the unit "em"
    if (at < text.size() && (text[at] == 'e' || text[at] == 'E'))
    {
        size_t digits = at + 1;
        const bool negative = digits < text.size() && text[digits] == '-';

        if (digits < text.size() && (text[digits] == '-' || text[digits] == '+'))
            digits++;

        if (digits < text.size() && text[digits] >= '0' && text[digits] <= '9')
        {
            int exponent = 0;

            for (; digits < text.size() && text[digits] >= '0' && text[digits] <= '9'; digits++)
                exponent = std::min(exponent * 10 + (text[digits] - '0'), 400);

            for (int k = 0; k < exponent; k++)
                value = negative ? value * 0.1 : value * 10.0;

            at = digits;
        }
    }

    end = at;
    return value;
}

struct Decl
{
    std::string name, value;
    int line = 0;
};

inline bool IdentChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '-'; }

// Comments and strings removed from the way: the declarations (name, value) in every block, and the numbers checked.
// `clean` (when given) is the text without its comments, line breaks kept so that line numbers stay: that is what
// RmlUi must be handed, so that it reads exactly what was checked. Returns the reason when the text is refused.
inline std::string ScanRcss(std::string_view t, const std::string& file, std::vector<Decl>& decls,
                            std::string* clean = nullptr)
{
    int line = 1, depth = 0, firstLine = 0, customs = 0, parens = 0;
    std::string current;
    size_t i = 0;

    if (clean != nullptr)
    {
        clean->clear();
        clean->reserve(t.size());
    }

    const auto append = [&](char c)
    {
        if (firstLine == 0 && !std::isspace(static_cast<unsigned char>(c)))
            firstLine = line;

        current += c;
    };

    const auto flush = [&]() -> std::string
    {
        const std::string text = Trim(current);
        const int at = firstLine;
        current.clear();
        firstLine = 0;

        if (text.empty())
            return {};

        if (depth == 0)
        {
            if (Lower(text).starts_with("@import"))
                return Where(file, at, "@import is not allowed");

            return {};
        }

        const size_t colon = text.find(':');

        if (colon == std::string::npos)
            return {};

        Decl d { Trim(text.substr(0, colon)), Trim(text.substr(colon + 1)), at };

        if (d.name.starts_with("--"))
        {
            if (++customs > kMaxCustomProperties)
                return Where(file, at, "more than " + std::to_string(kMaxCustomProperties) + " custom properties");
        }
        else
            d.name = Lower(d.name);

        decls.push_back(std::move(d));
        return {};
    };

    while (i < t.size())
    {
        const char c = t[i];
        const size_t from = i;
        bool comment = false;

        if (c == '\n')
        {
            line++;
            append(' ');
            i++;
        }
        else if (c == '/' && i + 1 < t.size() && t[i + 1] == '*')
        {
            comment = true;
            i += 2;

            // Every comment becomes one space, and keeps its line breaks
            if (clean != nullptr)
                clean->push_back(' ');

            while (i < t.size() && !(t[i] == '*' && i + 1 < t.size() && t[i + 1] == '/'))
            {
                if (t[i] == '\n')
                {
                    line++;

                    if (clean != nullptr)
                        clean->push_back('\n');
                }

                i++;
            }

            i = std::min(i + 2, t.size());
            append(' ');
        }
        else if (c == '\\')
        {
            return Where(file, line, "a backslash is not allowed");
        }
        else if (c == '\'')
        {
            // RmlUi and this check might not agree where such a string ends
            return Where(file, line, "a single quote ' is not allowed, use \"");
        }
        else if (c == '"')
        {
            const int startLine = line;
            append(c);
            i++;

            // Ends at the same quote; a line break or a comment's start inside it would be read differently by RmlUi
            while (i < t.size() && t[i] != c)
            {
                if (t[i] == '\n' || t[i] == '\r')
                    return Where(file, startLine, "a line break inside quotes");

                if (t[i] == '\'')
                    return Where(file, line, "a single quote ' is not allowed, use \"");

                if (t[i] == '/' && i + 1 < t.size() && t[i + 1] == '*')
                    return Where(file, line, "a /* inside quotes is not allowed");

                // RmlUi's escape rule looks at one character back only, and selectors do not know quotes at all:
                // brackets, braces and semicolons in a string are read differently there, so a string holds none
                if (t[i] == '\\')
                    return Where(file, line, "a backslash is not allowed");

                if (t[i] == '(' || t[i] == ')' || t[i] == '{' || t[i] == '}' || t[i] == ';')
                    return Where(file, line, std::string("a ") + t[i] + " inside quotes is not allowed");

                append(t[i++]);
            }

            if (i >= t.size())
                return Where(file, startLine, "a quote is not closed");

            append(t[i++]);
        }
        else if (std::isalpha(static_cast<unsigned char>(c)) || c == '_' || c == '#' ||
                 (c == '-' && i + 1 < t.size() &&
                  (std::isalpha(static_cast<unsigned char>(t[i + 1])) || t[i + 1] == '_' || t[i + 1] == '-')))
        {
            append(c);
            i++;

            while (i < t.size() && IdentChar(t[i]))
                append(t[i++]);
        }
        else if ((c >= '0' && c <= '9') || (c == '.' && i + 1 < t.size() && t[i + 1] >= '0' && t[i + 1] <= '9'))
        {
            size_t end = i;
            const double value = ReadNumber(t, i, end);

            if (value > kMaxNumber)
                return Where(file, line,
                             "the number " + std::string(t.substr(i, std::min<size_t>(end - i, 20))) + " is over 8192");

            for (; i < end; i++)
                append(t[i]);
        }
        else
        {
            i++;

            if (c == '(')
            {
                if (++parens > kMaxParens)
                    return Where(file, line, "brackets nested more than 8 deep");

                append(c);
            }
            else if (c == ')')
            {
                parens = std::max(parens - 1, 0);
                append(c);
            }
            else if (c == '{')
            {
                depth++;
                parens = 0;
                current.clear();
                firstLine = 0;
            }
            else if (c == '}' || c == ';')
            {
                // Outside a block RmlUi is still reading one selector: the count goes on there
                if (depth > 0)
                    parens = 0;

                if (const std::string reason = flush(); !reason.empty())
                    return reason;

                if (c == '}' && depth > 0)
                    depth--;
            }
            else
                append(c);
        }

        if (clean != nullptr && !comment)
            clean->append(t.substr(from, i - from));
    }

    return flush();
}

// How long var() makes a value, and how deep the variables lead into each other
class VarLengths
{
  public:
    VarLengths(const std::vector<Decl>& decls, std::string file) : _file(std::move(file))
    {
        for (const Decl& d : decls)
            if (d.name.starts_with("--"))
                _defs[d.name].push_back(&d);
    }

    // Empty when the value is acceptable
    std::string Check(const Decl& d)
    {
        _error.clear();
        Length(d.value, 0, d.line);
        return _error;
    }

  private:
    struct Result
    {
        size_t length = 0;
        int height = 0;
    };

    // `text` sits inside `level` var() expansions. RmlUi looks for "var(" anywhere in the text, quotes included, ends
    // the name at the first , or ) and reads a fallback up to the matching bracket: this reads the same way.
    Result Length(const std::string& text, int level, int line)
    {
        Result total;
        size_t last = 0, i = 0;

        while (i < text.size() && _error.empty())
        {
            const size_t begin = text.find("var(", i);

            if (begin == std::string::npos)
                break;

            const size_t endName = text.find_first_of(",)", begin);

            if (endName == std::string::npos)
                break; // not closed: plain text

            size_t close = endName;

            if (text[endName] == ',')
            {
                int brackets = 1;

                for (close = endName + 1; close < text.size(); close++)
                {
                    brackets += text[close] == '(' ? 1 : text[close] == ')' ? -1 : 0;

                    if (brackets == 0)
                        break;
                }
            }

            if (close >= text.size())
                break;

            // var() stands as a token of its own: a neighbour that continues a number or a name would make RmlUi build
            // a value (var(--a)var(--b), 1var(--a)) the check never saw
            const auto joins = [](char c) { return IdentChar(c) || c == '.' || c == '%' || c == '#'; };

            if ((begin > 0 && joins(text[begin - 1])) || (close + 1 < text.size() && joins(text[close + 1])))
            {
                Fail(line, "var() must have a space, a comma or a bracket on both sides");
                break;
            }

            const std::string body = text.substr(begin + 4, close - begin - 4);
            const size_t comma = body.find(',');
            const std::string name = Trim(body.substr(0, comma));
            const Result used = Use(name, comma == std::string::npos ? nullptr : &body, comma, level, line);

            total.length += begin - last + used.length;
            total.height = std::max(total.height, used.height);
            last = close + 1;
            i = close + 1;

            if (total.length > kMaxExpanded)
                Fail(line, "a value grows past 4096 characters once var() is filled in");
        }

        total.length += text.size() - std::min(last, text.size());

        if (total.length > kMaxExpanded)
            Fail(line, "a value grows past 4096 characters once var() is filled in");

        return total;
    }

    Result Use(const std::string& name, const std::string* fallbackBody, size_t comma, int level, int line)
    {
        if (level + 1 > kMaxVarDepth)
        {
            Fail(line, "var() is nested more than 8 deep");
            return {};
        }

        Result r;

        // The name may be defined for one element and not for another: the longer of the two ways counts
        if (_defs.count(name) != 0)
            r = Of(name, level + 1, line);

        if (fallbackBody != nullptr)
        {
            Result f = Length(Trim(fallbackBody->substr(comma + 1)), level + 1, line);
            f.height += 1;
            r.length = std::max(r.length, f.length);
            r.height = std::max(r.height, f.height);
        }
        else if (_defs.count(name) == 0)
            r.height = 1;

        if (_error.empty() && level + r.height > kMaxVarDepth)
            Fail(line, "var() is nested more than 8 deep");

        return r;
    }

    Result Of(const std::string& name, int level, int line)
    {
        if (const auto done = _done.find(name); done != _done.end())
            return done->second;

        if (!_visiting.insert(name).second)
        {
            Fail(line, "custom property " + name + " uses itself, directly or through others");
            return {};
        }

        Result worst;

        for (const Decl* d : _defs[name])
        {
            const Result r = Length(d->value, level, d->line);
            worst.length = std::max(worst.length, r.length);
            worst.height = std::max(worst.height, r.height);

            if (!_error.empty())
                break;
        }

        worst.height += 1;
        _visiting.erase(name);

        if (_error.empty())
            _done[name] = worst;

        return worst;
    }

    void Fail(int line, const std::string& what)
    {
        if (_error.empty())
            _error = Where(_file, line, what);
    }

    std::string _file, _error;
    std::map<std::string, std::vector<const Decl*>> _defs;
    std::map<std::string, Result> _done;
    std::set<std::string> _visiting;
};

// `clean`, when given, receives the text to hand to RmlUi: the checked text without its comments
inline std::string CheckRcss(std::string_view text, const std::string& file = "theme.rcss",
                             std::string* clean = nullptr)
{
    if (text.size() > kMaxRcss)
        return file + ": larger than 256 KB";

    std::vector<Decl> decls;

    if (const std::string reason = ScanRcss(text, file, decls, clean); !reason.empty())
        return reason;

    VarLengths vars(decls, file);

    for (const Decl& d : decls)
    {
        // Custom properties are measured always; others only when they use var()
        if (!d.name.starts_with("--") && d.value.find("var(") == std::string::npos)
            continue;

        if (const std::string reason = vars.Check(d); !reason.empty())
            return reason;
    }

    return {};
}

inline int LineAt(std::string_view text, size_t position)
{
    return 1 + static_cast<int>(std::count(
                   text.begin(), text.begin() + static_cast<std::ptrdiff_t>(std::min(position, text.size())), '\n'));
}

// Every number in an attribute value (a viewBox has four, a path hundreds); false when one is over the limit. A letter
// run is a unit or a path command, a # starts a colour or a link: neither is a number, but the digits after a command
// letter (M5000) are.
inline bool NumbersFit(std::string_view value, double most = kMaxSvgSize)
{
    for (size_t i = 0; i < value.size();)
    {
        if ((value[i] >= '0' && value[i] <= '9') ||
            (value[i] == '.' && i + 1 < value.size() && value[i + 1] >= '0' && value[i + 1] <= '9'))
        {
            size_t end = i;

            if (!(ReadNumber(value, i, end) <= most))
                return false;

            i = std::max(end, i + 1);
        }
        else if (value[i] == '#')
        {
            i++;

            while (i < value.size() && std::isalnum(static_cast<unsigned char>(value[i])))
                i++;
        }
        else if (std::isalpha(static_cast<unsigned char>(value[i])))
        {
            while (i < value.size() && std::isalpha(static_cast<unsigned char>(value[i])))
                i++;
        }
        else
            i++;
    }

    return true;
}

// How much a transform can stretch: the largest scale or matrix factor, the tangent of a skew. Negative: it cannot be
// told or it is absurd (a skew of 90 degrees).
inline double TransformStretch(std::string_view value)
{
    double stretch = 1.0;

    for (size_t i = 0; i < value.size();)
    {
        if (!std::isalpha(static_cast<unsigned char>(value[i])))
        {
            i++;
            continue;
        }

        size_t nameEnd = i;

        while (nameEnd < value.size() && std::isalpha(static_cast<unsigned char>(value[nameEnd])))
            nameEnd++;

        const std::string name = Lower(std::string(value.substr(i, nameEnd - i)));
        const size_t open = value.find('(', nameEnd);
        const size_t close = open == std::string_view::npos ? open : value.find(')', open);
        i = nameEnd;

        if (open == std::string_view::npos || close == std::string_view::npos)
            continue;

        std::vector<double> numbers;

        for (size_t k = open + 1; k < close;)
        {
            if ((value[k] >= '0' && value[k] <= '9') ||
                (value[k] == '.' && k + 1 < close && value[k + 1] >= '0' && value[k + 1] <= '9'))
            {
                size_t end = k;
                numbers.push_back(ReadNumber(value.substr(0, close), k, end));
                k = std::max(end, k + 1);
            }
            else
                k++;
        }

        const auto most = [&](size_t count)
        {
            double m = 0.0;

            for (size_t n = 0; n < std::min(count, numbers.size()); n++)
                m = std::max(m, numbers[n]);

            return m;
        };

        if (name == "scale" || name == "matrix")
            stretch *= std::max(1.0, most(name == "scale" ? 2 : 4));
        else if ((name == "skewx" || name == "skewy") && !numbers.empty())
        {
            if (numbers[0] >= 89.0)
                return -1.0;

            stretch *= std::max(1.0, std::tan(numbers[0] * 3.14159265358979 / 180.0));
        }

        i = close + 1;
    }

    return stretch;
}

// What a theme's SVG may hold: the shapes and gradients of a flat picture, nothing that reads another file, runs a
// style sheet, repeats itself or draws text. Everything else is refused, named by what it is.
inline bool SvgElementAllowed(const std::string& name)
{
    for (const char* ok : { "svg", "g", "path", "rect", "circle", "ellipse", "line", "polyline", "polygon", "defs",
                            "linearGradient", "radialGradient", "stop", "title", "desc" })
        if (name == ok)
            return true;

    return false;
}

inline std::string CheckSvg(std::string_view text, const std::string& file)
{
    if (text.size() > kMaxSvg)
        return file + ": larger than 256 KB";

    const std::string low = Lower(std::string(text));

    for (const char* banned : { "<!doctype", "<!entity" })
        if (const size_t at = low.find(banned); at != std::string::npos)
            return Where(file, LineAt(text, at), std::string(banned + 1) + " is not allowed in a theme's SVG");

    int elements = 0;
    std::vector<double> stretch; // one per open element: all the scale factors from the root down to it
    bool root = false;

    for (size_t i = 0; i < text.size();)
    {
        const size_t open = text.find('<', i);

        if (open == std::string_view::npos)
            break;

        // lunasvg looks for the end of a comment after its "<!--": so does this
        const auto skipTo = [&](std::string_view end, size_t after)
        {
            const size_t at = text.find(end, open + after);
            return at == std::string_view::npos ? text.size() : at + end.size();
        };

        if (text.substr(open).starts_with("<!--"))
        {
            i = skipTo("-->", 4);
            continue;
        }

        if (text.substr(open).starts_with("<?"))
        {
            i = skipTo("?>", 2);
            continue;
        }

        // Anything else that starts with "<!" (CDATA, a doctype) is read in ways this check does not follow
        if (text.substr(open).starts_with("<!"))
            return Where(file, LineAt(text, open), "<! is not allowed in a theme's SVG, except a comment");

        // The tag, up to the bracket that is not inside a quoted value
        size_t close = open + 1;
        char quote = 0;

        for (; close < text.size(); close++)
        {
            if (quote != 0)
                quote = text[close] == quote ? 0 : quote;
            else if (text[close] == '"' || text[close] == '\'')
                quote = text[close];
            else if (text[close] == '>')
                break;
        }

        if (close >= text.size())
            return Where(file, LineAt(text, open), "the SVG ends inside a tag");

        const std::string_view tag = text.substr(open + 1, close - open - 1);
        const int line = LineAt(text, open);
        i = close + 1;

        // lunasvg decodes &#..; in attribute values after this check has looked at the numbers, and the dashes of a
        // stroke (a 0.001 dash on a long path) make millions of segments, in an attribute or in style=""
        if (tag.find('&') != std::string_view::npos)
            return Where(file, line, "a & inside a tag is not allowed in a theme's SVG");

        if (Lower(std::string(tag)).find("stroke-dasharray") != std::string::npos)
            return Where(file, line, "stroke-dasharray is not allowed in a theme's SVG");

        if (tag.starts_with("/"))
        {
            if (!stretch.empty())
                stretch.pop_back();

            continue;
        }

        size_t nameEnd = 0;

        while (nameEnd < tag.size() && !std::isspace(static_cast<unsigned char>(tag[nameEnd])) && tag[nameEnd] != '/')
            nameEnd++;

        // Case counts: lunasvg only knows these exact names. A prefix (svg:use) is refused with the rest.
        const std::string name(tag.substr(0, nameEnd));

        if (!SvgElementAllowed(name))
        {
            const std::string shown = Lower(name.substr(name.find(':') == std::string::npos ? 0 : name.find(':') + 1));
            return Where(file, line, "<" + shown + "> is not allowed in a theme's SVG");
        }

        if (name == "svg" && root)
            return Where(file, line, "a second <svg> inside the SVG is not allowed");

        if (!root && name != "svg")
            return Where(file, line, "the SVG must start with <svg>");

        root = true;
        const bool selfClosing = !tag.empty() && tag.back() == '/';

        if (++elements > kMaxSvgElements)
            return Where(file, line, "more than 5000 elements");

        if (static_cast<int>(stretch.size()) + 1 > kMaxSvgDepth)
            return Where(file, line, "elements nested more than 16 deep");

        double factor = stretch.empty() ? 1.0 : stretch.back();

        // Every attribute: the numbers of every kind (size, path, gradient, transform) stay in bounds
        for (size_t a = nameEnd; a < tag.size();)
        {
            while (a < tag.size() && (std::isspace(static_cast<unsigned char>(tag[a])) || tag[a] == '/'))
                a++;

            size_t keyEnd = a;

            while (keyEnd < tag.size() && tag[keyEnd] != '=' && !std::isspace(static_cast<unsigned char>(tag[keyEnd])))
                keyEnd++;

            const std::string key = Lower(std::string(tag.substr(a, keyEnd - a)));
            a = keyEnd;

            while (a < tag.size() && std::isspace(static_cast<unsigned char>(tag[a])))
                a++;

            if (a >= tag.size() || tag[a] != '=')
                continue;

            a++;

            while (a < tag.size() && std::isspace(static_cast<unsigned char>(tag[a])))
                a++;

            size_t valueEnd = a;

            if (a < tag.size() && (tag[a] == '"' || tag[a] == '\''))
            {
                valueEnd = tag.find(tag[a], a + 1);
                valueEnd = valueEnd == std::string_view::npos ? tag.size() : valueEnd;
                a++;
            }
            else
                while (valueEnd < tag.size() && !std::isspace(static_cast<unsigned char>(tag[valueEnd])))
                    valueEnd++;

            const std::string_view value = tag.substr(a, valueEnd - a);
            const std::string shownKey = key == "viewbox" ? std::string("viewBox") : key;

            if (key != "id" && key != "class" && !NumbersFit(value))
                return Where(file, line, "the " + shownKey + " has a number over 4096");

            if (key == "transform" || key == "gradienttransform")
            {
                const double more = TransformStretch(value);

                if (more < 0.0)
                    return Where(file, line, "the " + shownKey + " is not usable");

                factor *= more;

                if (factor > kMaxSvgScale)
                    return Where(file, line, "the transforms scale a picture by over a million");
            }

            // A viewBox of nothing blows the picture up to the size of the element
            if (key == "viewbox" && name == "svg")
            {
                std::vector<double> box;

                for (size_t k = 0; k < value.size() && box.size() < 4;)
                {
                    if ((value[k] >= '0' && value[k] <= '9') ||
                        (value[k] == '.' && k + 1 < value.size() && value[k + 1] >= '0' && value[k + 1] <= '9'))
                    {
                        size_t end = k;
                        box.push_back(ReadNumber(value, k, end));
                        k = std::max(end, k + 1);
                    }
                    else
                        k++;
                }

                if (box.size() == 4 && (box[2] < 0.01 || box[3] < 0.01))
                    return Where(file, line, "the viewBox is smaller than 0.01");
            }

            a = std::min(valueEnd + 1, tag.size());
        }

        if (!selfClosing)
            stretch.push_back(factor);
    }

    return {};
}

inline std::string CheckFont(std::string_view bytes, const std::string& file)
{
    if (bytes.size() > kMaxFont)
        return file + ": larger than 1 MB";

    const bool truetype = bytes.starts_with(std::string_view("\0\1\0\0", 4)) || bytes.starts_with("true");

    if (!truetype && !bytes.starts_with("OTTO"))
        return file + ": not a TrueType or OpenType font";

    return {};
}

enum class Kind
{
    Ini,
    Rcss,
    Svg,
    Png,
    Font,
    Other
};

inline Kind KindOf(const std::string& path)
{
    const size_t dot = path.rfind('.');
    const std::string ext = dot == std::string::npos ? std::string() : Lower(path.substr(dot));

    return ext == ".ini"                    ? Kind::Ini
           : ext == ".rcss"                 ? Kind::Rcss
           : ext == ".svg"                  ? Kind::Svg
           : ext == ".png"                  ? Kind::Png
           : ext == ".ttf" || ext == ".otf" ? Kind::Font
                                            : Kind::Other;
}

// What one theme load has read: at most 64 files, 4 of them fonts, 16 MB. Reading a file again costs nothing.
class Budget
{
  public:
    std::string Add(const std::string& path, size_t size)
    {
        if (_seen.count(path) != 0)
            return {};

        if (static_cast<int>(_seen.size()) >= kMaxFiles)
            return path + ": the theme reads more than 64 files";

        if (_bytes + size > kMaxTotal)
            return path + ": the theme reads more than 16 MB";

        if (KindOf(path) == Kind::Font && _fonts >= kMaxFonts)
            return path + ": the theme has more than 4 fonts";

        _seen.insert(path);
        _bytes += size;
        _fonts += KindOf(path) == Kind::Font ? 1 : 0;
        return {};
    }

  private:
    std::set<std::string> _seen;
    size_t _bytes = 0;
    int _fonts = 0;
};

struct Rect
{
    float x = 0, y = 0, w = 0, h = 0;
};

// A control the player needs: shown, at least 16 px at scale 1 each way, inside the panel (a pixel of slack)
inline std::string ControlFault(const std::string& what, bool shown, Rect control, Rect panel, float scale)
{
    if (!shown || control.w <= 0.0f || control.h <= 0.0f)
        return what + " is hidden";

    if (control.w < kLeastControlSize * scale - 0.5f || control.h < kLeastControlSize * scale - 0.5f)
        return what + " is smaller than 16 px";

    if (control.x < panel.x - 1.0f || control.y < panel.y - 1.0f || control.x + control.w > panel.x + panel.w + 1.0f ||
        control.y + control.h > panel.y + panel.h + 1.0f)
        return what + " is outside the panel";

    return {};
}

// An element drawn with an SVG is rendered to a picture of its size; this keeps that picture small. The area only
// matters for such an element: the window's body and the panes get the size we give them (up to 4096 on a side).
inline bool TooLarge(float w, float h, bool drawnWithSvg = true)
{
    return !(w <= 4096.0f && h <= 4096.0f) || (drawnWithSvg && w * h > 6.0e6f);
}

// A font effect's width or offset in px, as far as RmlUi may be told: its kernel is the square of it
inline float EffectLength(float value)
{
    return std::isfinite(value) ? std::clamp(value, -kMostEffectLength, kMostEffectLength) : 0.0f;
}
} // namespace ThemeRules

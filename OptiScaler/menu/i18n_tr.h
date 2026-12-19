#pragma once

#include <cstdint>
#include <cstring>
#include <string_view>

// Translate a string that is about to be passed as a printf argument.
//
// ImGui translates the format string of ImGui::Text, and the joined result is looked up again when
// it is drawn, but a value that is built in C++ and handed in as a %s stays exactly as it was
// written. Where a status line mixes a translated template with English values
// (Text("Status: [%s]: %s", StatusLabel(...), ReasonText(...))), the values go through this first.
//
// It is the same lookup the overlay uses for everything else, so a value that has no translation
// comes back unchanged. The returned pointer is valid until the next ImGuiI18n_BeginFrame(): a
// table hit is static storage, but a rule hit lives in the per-frame arena.
const char* Tr(const char* text);

// The same lookup without the missing-text log. For a caller that probes a composed text as a
// whole and then looks its lines up one by one: a failed whole probe is not a missing line when
// the lines translate.
const char* TrQuiet(const char* text);

// Tr() for a string that is used as a printf format afterwards (snprintf, std::format is not affected:
// it takes braces). The translation is only returned when it takes the same conversions in the same
// order; see ImGuiI18n_TranslateFormat.
const char* TrFormat(const char* fmt);

// Menu -> Language: zh turns the Chinese UI on; auto and en (and anything unknown) stay English.
inline bool LanguageIsChinese(std::string_view language)
{
    return language == "zh" || language == "zh-cn" || language == "zh_cn";
}

// Translation is on only when the language is Chinese AND the Chinese font was loaded at start
// (MenuCommon::Init). Without the font every translated line would draw as empty boxes. Config may
// turn translation off at any time, but it can only turn it on once the font is there.
inline bool EffectiveOn(bool languageIsZh, bool fontReady) { return languageIsZh && fontReady; }

// One printf conversion of `p`, read the way the MSVC runtime reads it: %[flags][width][.precision]
// [length]type, where flags are any of "-+ #0" (so the space in "about 90% of" is a flag and "% o" is an
// unsigned octal conversion), width and precision are digits or '*', and "%%" is a literal percent. The
// result packs what decides which argument the conversion consumes: the type, the length modifier and
// the number of '*'. Flags, width and precision numbers do not change the argument and are ignored. A
// '%' that does not start a valid conversion packs as an "invalid" token that remembers the character
// after it, so two strings that share the same stray '%' still compare equal.
// Returns false at the end of the string.
inline bool NextPrintfConversion(const char*& p, std::uint32_t& token)
{
    while (*p != '\0')
    {
        if (*p != '%')
        {
            ++p;
            continue;
        }

        ++p; // past the '%'
        if (*p == '%')
        {
            ++p; // "%%" is a literal percent, not a conversion
            continue;
        }

        const char* q = p;
        while (*q == '-' || *q == '+' || *q == ' ' || *q == '#' || *q == '0')
            ++q;

        std::uint32_t stars = 0;
        if (*q == '*')
        {
            ++stars;
            ++q;
        }
        else
        {
            while (*q >= '0' && *q <= '9')
                ++q;
        }

        if (*q == '.')
        {
            ++q;
            if (*q == '*')
            {
                ++stars;
                ++q;
            }
            else
            {
                while (*q >= '0' && *q <= '9')
                    ++q;
            }
        }

        // Length modifiers the CRT knows, longest first.
        static const struct
        {
            const char* text;
            std::uint32_t code;
        } lengths[] = { { "I32", 1 }, { "I64", 2 }, { "hh", 3 }, { "ll", 4 }, { "h", 5 },  { "l", 6 },
                        { "L", 7 },   { "w", 8 },   { "z", 9 },  { "j", 10 }, { "t", 11 }, { "I", 12 } };
        std::uint32_t lengthCode = 0;
        for (const auto& length : lengths)
        {
            const size_t n = std::strlen(length.text);
            if (std::strncmp(q, length.text, n) == 0)
            {
                lengthCode = length.code;
                q += n;
                break;
            }
        }

        const char type = *q;
        if (type != '\0' && std::strchr("cCdiouxXeEfFgGaAnpsSZ", type) != nullptr)
        {
            token = (static_cast<std::uint32_t>(static_cast<unsigned char>(type)) << 16) | (lengthCode << 8) | stars;
            p = q + 1;
            return true;
        }

        // Not a conversion: the stray '%' is its own token, keyed by the character that follows it.
        token = 0x80000000u | static_cast<std::uint32_t>(static_cast<unsigned char>(*p));
        if (*p != '\0')
            ++p;
        return true;
    }

    return false;
}

// True when `translated` takes exactly the conversions `english` takes, in the same order. The
// translation of a format string may only replace the text around the conversions; one that asks for
// another type (%s where the caller passes an int) would read the caller's arguments wrongly.
inline bool SameConversions(const char* english, const char* translated)
{
    if (english == nullptr || translated == nullptr)
        return false;

    for (;;)
    {
        std::uint32_t a = 0;
        std::uint32_t b = 0;
        const bool hasA = NextPrintfConversion(english, a);
        const bool hasB = NextPrintfConversion(translated, b);
        if (hasA != hasB)
            return false;
        if (!hasA)
            return true;
        if (a != b)
            return false;
    }
}

// The translation of a format string, or the English format when the translation takes other
// conversions (see SameConversions). `translated` is what the lookup returned for `fmt`.
inline const char* FormatOrEnglish(const char* fmt, const char* translated)
{
    return translated == fmt || SameConversions(fmt, translated) ? translated : fmt;
}

// True when `text` holds a Chinese ideograph (U+4E00..U+9FFF). Multi-byte UTF-8 that is not an
// ideograph (arrows U+2190.., ellipsis U+2026, bullets, full-width punctuation) does not count:
// English text with a single arrow or ellipsis in it is still English. Invalid or truncated
// sequences are skipped, not treated as ideographs.
inline bool HasCjkIdeograph(std::string_view text)
{
    for (size_t i = 0; i < text.size(); ++i)
    {
        const unsigned char lead = static_cast<unsigned char>(text[i]);
        if (lead < 0xE0)
            continue;

        if (i + 2 >= text.size())
            return false; // nothing after a truncated 3-byte lead can be a complete ideograph

        const unsigned char b1 = static_cast<unsigned char>(text[i + 1]);
        const unsigned char b2 = static_cast<unsigned char>(text[i + 2]);
        if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80)
            continue; // not a valid 3-byte sequence; try the next byte

        if (lead >= 0xE4 && lead <= 0xE9)
        {
            const std::uint32_t code = (static_cast<std::uint32_t>(lead & 0x0F) << 12) |
                                       (static_cast<std::uint32_t>(b1 & 0x3F) << 6) |
                                       static_cast<std::uint32_t>(b2 & 0x3F);
            if (code >= 0x4E00 && code <= 0x9FFF)
                return true;
        }

        i += 2; // skip the continuation bytes of the sequence just checked
    }

    return false;
}

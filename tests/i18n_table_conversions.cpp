// Walks the generated Chinese table (OptiScaler/menu/i18n_strings.inc) and checks every row the way
// the runtime does for a format string: for a format row (see IsFormatRow) the Chinese must take the
// identical conversions in the same order (SameConversions). tools/make_i18n_table.py runs the
// same rule.
#include "menu/i18n_tr.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

struct Row
{
    const char* en;
    const char8_t* zh;
};

static const Row kRows[] = {
#include "menu/i18n_strings.inc"
};

// A row is a format row when it has at least one printf conversion and none is invalid or prose.
// A conversion is prose when its flag run is non-empty and only spaces, and a letter follows the type
// letter: "100% and", "about 90% of" are words, not conversions. Same rule as
// tools/make_i18n_table.py.
static bool IsFormatRow(const char* text)
{
    std::uint32_t token = 0;
    bool any = false;
    for (;;)
    {
        const char* start = text;
        if (!NextPrintfConversion(text, token))
            break;

        any = true;
        if (token & 0x80000000u)
            return false;

        // The conversion starts at the last '%' of what was just consumed
        const char* percent = text;
        while (percent > start && *(percent - 1) != '%')
            --percent;
        --percent;
        const char* f = percent + 1;
        bool onlySpace = false;
        bool anyFlag = false;
        while (*f == '-' || *f == '+' || *f == ' ' || *f == '#' || *f == '0')
        {
            onlySpace = (anyFlag ? onlySpace : true) && *f == ' ';
            anyFlag = true;
            ++f;
        }

        const unsigned char next = static_cast<unsigned char>(*text);
        if (anyFlag && onlySpace && ((next >= 'A' && next <= 'Z') || (next >= 'a' && next <= 'z')))
            return false;
    }

    return any;
}

int main()
{
    int failures = 0;
    int checked = 0;

    for (const Row& row : kRows)
    {
        if (!IsFormatRow(row.en))
            continue;

        ++checked;
        if (!SameConversions(row.en, reinterpret_cast<const char*>(row.zh)))
        {
            std::printf("FAIL: conversions differ: %.70s -> %.70s\n", row.en, reinterpret_cast<const char*>(row.zh));
            ++failures;
        }
    }

    // The rule itself
    const bool ruleOk = IsFormatRow("Pass %d: %s") && IsFormatRow("%3.1f%% done %s") &&
                        IsFormatRow("%ux%u") && IsFormatRow("%dX") && IsFormatRow("%s: generating %dX") &&
                        !IsFormatRow("100% and above") && !IsFormatRow("about 90% of it") &&
                        !IsFormatRow("no percent") && !IsFormatRow("50%");
    if (!ruleOk)
    {
        std::printf("FAIL: IsFormatRow rule\n");
        ++failures;
    }

    // Translation needs the language AND the font
    if (EffectiveOn(true, false) || EffectiveOn(false, true) || EffectiveOn(false, false) || !EffectiveOn(true, true) ||
        !LanguageIsChinese("zh") || LanguageIsChinese("auto") || LanguageIsChinese("en"))
    {
        std::printf("FAIL: EffectiveOn / LanguageIsChinese\n");
        ++failures;
    }

    std::printf("%zu rows, %d format rows checked, %d failures\n", sizeof(kRows) / sizeof(kRows[0]), checked,
                failures);
    return failures == 0 ? 0 : 1;
}

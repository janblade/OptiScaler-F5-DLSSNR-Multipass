// The Chinese lookup rules (OptiScaler/menu/i18n_lookup.inc): exact rows, templates, fragments,
// structural rules, budgets, depth limit and the arena lifetime. No GPU, no Windows.
#include "menu/i18n_tr.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct Pair
{
    const char* en;
    const char8_t* zh;
};

constexpr Pair kPairs[] = {
    { "Exact row", u8"精确行" },
    { "Pass %s uses Preset %s: %s", u8"通道 %s 使用预设 %s：%s" },
    { "Pass %d uses Preset A", u8"第 %d 通道使用预设 A" },
    { "reading %s (%d)", u8"正在读取 %s（%d）" },
    { "No pass runs Preset A: ", u8"没有通道运行预设 A：" },
    { " is not used", u8"未被使用" },
    { "Standing aside", u8"让位" },
    { "Latency", u8"延迟" },
    { "Reflex", u8"Reflex" },
    { "Use the Vulkan upscaler", u8"使用 Vulkan 超分器" },
    { "FSR", u8"FSR" },
    { "Base", u8"底" },
    // Format safety: the first two ask for another conversion than English does, the third has a
    // bare '%' that parses as a conversion in English ("% o") and not in Chinese.
    { "Pass %d", u8"第 %s 通道" },
    { "Half resolution", u8"50% 分辨率" },
    { "about 90% of the pixels", u8"约 90% 的像素" },
    { "Quality level %d", u8"质量级别 %d" },
    { "Used 100%% of it", u8"用了 100%% " },
    // Kept last so the array stays valid; the lookup skips it.
    { "", u8"" },
};

constexpr size_t kPairCount = sizeof(kPairs) / sizeof(kPairs[0]);

const char* LookupExact(std::string_view text)
{
    for (size_t i = 0; i < kPairCount; i++)
        if (kPairs[i].en[0] != '\0' && text == kPairs[i].en)
            return reinterpret_cast<const char*>(kPairs[i].zh);
    return nullptr;
}

struct PrefixRule
{
    const char* en;
    const char8_t* zh;
};

static const PrefixRule kPrefixes[] = {
    { "Active: ", u8"生效：" },
    { "", u8"" },
};

#include "menu/i18n_lookup.inc"

static int failures = 0;

static void expect(bool ok, const std::string& what)
{
    if (!ok)
    {
        std::printf("FAIL: %s\n", what.c_str());
        failures++;
    }
}

static std::string Translate(std::string_view text, const char* wantRule = nullptr, bool expectHit = true)
{
    int length = 0;
    const char* out = LookupWithRules(text, &length, 0);
    if (!expectHit)
    {
        expect(out == nullptr, "no translation expected for: " + std::string(text));
        return {};
    }

    if (out == nullptr)
    {
        expect(false, "translation expected for: " + std::string(text));
        return {};
    }

    std::string result(out, static_cast<size_t>(length));
    if (wantRule != nullptr)
        expect(std::string(gLastRule) == wantRule,
               std::string("rule for '") + std::string(text) + "' is '" + gLastRule + "', wanted '" + wantRule + "'");
    return result;
}

static void ExpectTranslation(std::string_view text, const char8_t* expected, const char* rule = nullptr)
{
    const std::string got = Translate(text, rule);
    if (!got.empty())
        expect(got == reinterpret_cast<const char*>(expected),
               std::string("'") + std::string(text) + "' -> '" + got + "', wanted '" +
                   reinterpret_cast<const char*>(expected) + "'");
}

int main()
{
    // The shared CJK check: ideographs only, not arrows, ellipsis, bullets or full-width punctuation.
    expect(!HasCjkIdeograph(reinterpret_cast<const char*>(u8"→…•±：，")), "arrows and punctuation are not ideographs");
    expect(!HasCjkIdeograph("Hello, world"), "ASCII is not an ideograph");
    expect(HasCjkIdeograph(reinterpret_cast<const char*>(u8"中文")), "Han characters are ideographs");
    expect(HasCjkIdeograph(reinterpret_cast<const char*>(u8"一")), "U+4E00 counts");
    expect(!HasCjkIdeograph("\xE4\xB8"), "a truncated 3-byte sequence is not an ideograph");
    expect(!ContainsCjk(reinterpret_cast<const char*>(u8"→：")), "ContainsCjk rejects non-ideograph UTF-8");
    expect(ContainsCjk(reinterpret_cast<const char*>(u8"标签")), "ContainsCjk accepts ideographs");

    // Exact rows and the table's rule shapes.
    ExpectTranslation("Exact row", u8"精确行", "exact");
    ExpectTranslation("Pass A uses Preset B: C", u8"通道 A 使用预设 B：C", "template");
    ExpectTranslation("Pass 3 uses Preset A", u8"第 3 通道使用预设 A", "template");
    ExpectTranslation("reading Model B (7)", u8"正在读取 Model B（7）", "template");
    ExpectTranslation("Active: Exact row", u8"生效：精确行");
    ExpectTranslation("No pass runs Preset A: Exact row", u8"没有通道运行预设 A：精确行");
    ExpectTranslation("Exact row is not used", u8"精确行未被使用");
    ExpectTranslation("[Standing aside]", u8"让位");
    ExpectTranslation("Latency: Reflex", u8"延迟：Reflex");
    ExpectTranslation("Use the Vulkan upscaler (FSR)", u8"使用 Vulkan 超分器（FSR）");
    ExpectTranslation("Latency, Reflex", u8"延迟，Reflex");

    // A translated head only runs when the part before the full-width colon is Chinese; an arrow is
    // not Chinese, so "→：Exact row" goes through the ordinary head/tail rule instead.
    {
        gLookupBudget = kLookupBudget;
        gMatchBudget = kMatchBudget;
        std::string out;
        expect(!TryTranslatedHead(std::string_view(reinterpret_cast<const char*>(u8"→：Exact row")), out, 0),
               "an arrow before the full-width colon does not trigger the translated-head rule");
        expect(TryTranslatedHead(std::string_view(reinterpret_cast<const char*>(u8"标签：Exact row")), out, 0) &&
                   out == reinterpret_cast<const char*>(u8"标签：精确行"),
               "Chinese before the full-width colon translates the tail");
    }
    ExpectTranslation("标签：Exact row", u8"标签：精确行");

    // Depth limit: three bracket layers resolve, a fourth runs past kMaxDepth and fails.
    ExpectTranslation("[[[Base]]]", u8"底");
    Translate("[[[[Base]]]]", nullptr, false);

    // Lookup budget: a long list of unknown parts must stop spending and return no translation.
    {
        std::string many = "unknown";
        for (int i = 0; i < 600; i++)
            many += ", unknown";
        const auto start = std::chrono::steady_clock::now();
        Translate(many, nullptr, false);
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
        expect(gLookupBudget < 0, "the list exhausted the lookup budget");
        expect(elapsed.count() < 2000, "an exhausted lookup returns promptly");
    }

    // Match budget: a template with many possible separator positions stops at kMatchBudget.
    {
        std::string many = "Pass X";
        for (int i = 0; i < 12000; i++)
            many += " uses Preset X";
        const auto start = std::chrono::steady_clock::now();
        Translate(many, nullptr, false);
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
        expect(gMatchBudget < 0, "the template search exhausted the match budget");
        expect(elapsed.count() < 2000, "an exhausted template search returns promptly");
    }

    // The arena keeps every one of this frame's rule hits intact while many more are made, and the
    // next frame starts from the first slot again without freeing the storage.
    {
        ResetArena();
        struct Held
        {
            const char* pointer;
            std::string expected;
        };
        std::vector<Held> held;
        std::set<const char*> addresses;
        for (int i = 0; i < 600; i++)
        {
            const std::string input = "No pass runs Preset A: item " + std::to_string(i);
            const std::string expected = reinterpret_cast<const char*>(u8"没有通道运行预设 A：") + std::string("item ") +
                                         std::to_string(i);
            int length = 0;
            const char* out = LookupWithRules(input, &length, 0);
            expect(out != nullptr, "arena lookup " + std::to_string(i));
            if (out == nullptr)
                continue;
            expect(std::string(out, static_cast<size_t>(length)) == expected, "arena lookup content " + std::to_string(i));
            held.push_back({ out, expected });
            addresses.insert(out);
        }
        expect(held.size() == 600, "all 600 arena lookups returned");
        expect(addresses.size() == held.size(), "each lookup gave its own arena slot");
        for (const Held& entry : held)
            expect(entry.pointer != nullptr && std::strcmp(entry.pointer, entry.expected.c_str()) == 0,
                   "an earlier pointer is unchanged after later translations");

        ResetArena();
        ExpectTranslation("[Standing aside]", u8"让位");
    }

    // Format safety: a translation of a printf format is used only when it takes the same conversions.
    {
        expect(SameConversions("Pass %d", "Pass %d"), "same conversions");
        expect(SameConversions("a %5.2f b %-3d", "x %.1f y %d"), "flags, width and precision do not matter");
        expect(!SameConversions("Pass %d", "Pass %s"), "%d vs %s differ");
        expect(!SameConversions("%d", "%ld"), "int vs long differ");
        expect(!SameConversions("%*d", "%d"), "a star width takes an extra argument");
        expect(SameConversions("100%% of %d", "100%% x %d"), "%% is a literal, not a conversion");
        expect(!SameConversions("%d", "%d %d"), "an extra conversion differs");
        expect(!SameConversions("%d", "no conversion"), "a missing conversion differs");
        // The space after '%' is a flag, so English "90% of" parses the conversion "% o".
        expect(!SameConversions("about 90% of the pixels", reinterpret_cast<const char*>(u8"约 90% 的像素")),
               "'% o' in English is a conversion, '% 的' in Chinese is not");
        expect(SameConversions("about 90% of", "about 90% of"), "a stray sequence equals itself");

        const auto format = [](const char* key)
        {
            int length = 0;
            const char* out = LookupWithRules(key, &length, 0);
            return std::string(FormatOrEnglish(key, out == nullptr ? key : out));
        };
        expect(format("Pass %d") == "Pass %d", "Pass %d -> %s stays English as a format");
        expect(format("Half resolution") == "Half resolution", "a bare % in the Chinese side stays English as a format");
        expect(format("about 90% of the pixels") == "about 90% of the pixels", "'% o' mismatch stays English");
        expect(format("Quality level %d") == reinterpret_cast<const char*>(u8"质量级别 %d"), "a matching row translates");
        // The plain lookup (drawn text, never formatted again) still gives the translation.
        ExpectTranslation("Pass %d", u8"第 %s 通道");
        ExpectTranslation("Half resolution", u8"50% 分辨率");
    }

    // Typed text is not translated while suppressed; scopes nest.
    {
        SetSuppressed(true);
        SetSuppressed(true);
        Translate("Exact row", nullptr, false);
        SetSuppressed(false);
        Translate("Exact row", nullptr, false);
        SetSuppressed(false);
        ExpectTranslation("Exact row", u8"精确行");
        SetSuppressed(false); // an unbalanced call must not go below zero
        ExpectTranslation("Exact row", u8"精确行");
    }

    // The answer cache: lines with a number change every frame and must not grow it.
    {
        ExpectTranslation("Exact row is not used", u8"精确行未被使用"); // no digit: cached
        const size_t before = AnswerCacheSize();
        for (int i = 0; i < 10000; i++)
            Translate("Quality level " + std::to_string(i + 100000), nullptr, true);
        expect(AnswerCacheSize() == before, "10,000 distinct numbered lines left the main cache unchanged");
        ExpectTranslation("Exact row is not used", u8"精确行未被使用");
        expect(AnswerCacheSize() == before, "a fixed line stays cached");
        expect(before > 0, "the fixed line was cached");

        // Lines with a number: both generations stay bounded, and a line drawn every frame is not
        // rerun after the generations swap (each swap needs 1,024 new lines).
        ExpectTranslation("Quality level 7", u8"质量级别 7");
        const size_t runsBefore = gDigitRuns;
        for (int i = 0; i < 10000; i++)
        {
            Translate("Quality level " + std::to_string(i + 200000), nullptr, true);
            Translate("Quality level 7", nullptr, true); // drawn every iteration
            expect(DigitCurrentSize() <= 1024 && DigitPreviousSize() <= 1024, "digit generations bounded");
        }
        // 10,000 new lines plus the fixed one: the fixed line may run once per swap-free stretch only if
        // it were dropped; it must not run at all.
        expect(gDigitRuns - runsBefore == 10000, "the fixed digit line stayed cached across the swaps");
        expect(DigitCurrentSize() <= 1024 && DigitPreviousSize() <= 1024, "digit generations bounded at the end");

        // A line found in the previous generation while the current one is exactly full: the swap must not
        // lose its answer (it used to read it from the moved-from map and return no translation).
        ExpectTranslation("Quality level 424242", u8"质量级别 424242");
        int serial = 300000;
        const size_t swapStart = DigitCurrentSize();
        while (DigitCurrentSize() >= swapStart || DigitCurrentSize() == 0)
        {
            Translate("Quality level " + std::to_string(serial++), nullptr, true);
            if (DigitCurrentSize() < swapStart && DigitCurrentSize() != 0)
                break;
        }
        while (DigitCurrentSize() < 1024)
            Translate("Quality level " + std::to_string(serial++), nullptr, true);
        expect(DigitCurrentSize() == 1024, "the current digit generation is exactly full");
        ExpectTranslation("Quality level 424242", u8"质量级别 424242");
        ExpectTranslation("Quality level 424242", u8"质量级别 424242");
        expect(DigitCurrentSize() <= 1024 && DigitPreviousSize() <= 1024, "digit generations bounded after the promote");
    }

    if (failures != 0)
    {
        std::printf("FAILED: %d\n", failures);
        return 1;
    }
    std::printf("OK\n");
    return 0;
}

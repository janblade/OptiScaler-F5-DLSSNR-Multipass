// The MFG unlock's status lines in the Chinese menu: what FormatStatus produces, looked
// up through the real Chinese table (OptiScaler/menu/i18n_strings.inc) and the real lookup rules. No GPU.
#include "framegen/mfgunlock/Status.h"
#include "menu/i18n_tr.h"

#include <algorithm>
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
#include "menu/i18n_strings.inc"
    { "", u8"" },
};

constexpr size_t kPairCount = sizeof(kPairs) / sizeof(kPairs[0]);

const char* LookupExact(std::string_view text)
{
    static const std::unordered_map<std::string_view, const char8_t*> table = []
    {
        std::unordered_map<std::string_view, const char8_t*> rows;
        for (const Pair& pair : kPairs)
            if (pair.en[0] != '\0')
                rows.emplace(pair.en, pair.zh);
        return rows;
    }();
    const auto found = table.find(text);
    return found == table.end() ? nullptr : reinterpret_cast<const char*>(found->second);
}

#include "menu/i18n_prefixes.inc"
#include "menu/i18n_lookup.inc"

namespace
{
int failures = 0;

void Check(bool passed, const std::string& message)
{
    if (!passed)
    {
        std::printf("FAIL: %s\n", message.c_str());
        ++failures;
    }
}

std::string Status(size_t found, size_t total, const std::string& pacing)
{
    MfgUnlock::FamilyStatus status;
    status.state = MfgUnlock::FamilyState::Active;
    status.patches.assign(total, { "p", "found" });
    for (size_t index = found; index < total; ++index)
        status.patches[index].result = "missing";
    status.flipPin = pacing;
    return MfgUnlock::FormatStatus(status);
}

std::string Utf8(const char8_t* text) { return reinterpret_cast<const char*>(text); }
} // namespace

int main()
{
    const std::pair<const char*, const char8_t*> pacings[] = { { "software pacing", u8"软件调速" },
                                                              { "plugin's own pacing", u8"插件自带调速" } };
    const std::pair<const char*, const char8_t*> prefixes[] = { { "", u8"" },
                                                               { "RTX 40: ", u8"RTX 40：" },
                                                               { "RTX 20/30: ", u8"RTX 20/30：" } };

    // The number of patches follows the number of flip metering stores in the plugin, so every count has to translate.
    for (size_t count = 1; count <= 40; ++count)
        for (const auto& [pacing, pacingZh] : pacings)
            for (const auto& [prefix, prefixZh] : prefixes)
            {
                const std::string line = prefix + Status(count, count, pacing);
                const std::string number = std::to_string(count);
                const std::string wanted =
                    Utf8(prefixZh) + Utf8(u8"生效：") + number + "/" + number + Utf8(u8" 个补丁，") + Utf8(pacingZh);
                gLookupBudget = kLookupBudget;
                gMatchBudget = kMatchBudget;
                int length = 0;
                const char* out = LookupWithRules(line, &length, 0);
                const std::string got = out != nullptr ? std::string(out, static_cast<size_t>(length)) : std::string();
                Check(got == wanted, "'" + line + "' -> '" + got + "'");
                ResetArena();
            }

    // No dead rows: an "active: ... pacing" key in the table is one FormatStatus really produces.
    size_t rows = 0;
    for (const Pair& pair : kPairs)
    {
        std::string key = pair.en;
        for (const auto& [prefix, prefixZh] : prefixes)
            if (prefix[0] != '\0' && key.starts_with(prefix))
                key.erase(0, std::strlen(prefix));
        if (!key.starts_with("active: ") || key.find("pacing") == std::string::npos)
            continue;
        ++rows;
        unsigned found = 0, total = 0;
        bool produced = false;
        if (sscanf_s(key.c_str(), "active: %u of %u", &found, &total) == 2 && found <= total && total <= 1000)
            for (const auto& [pacing, pacingZh] : pacings)
                produced = produced || key == Status(found, total, pacing);
        Check(produced, std::string("the table has a status line that is never produced: ") + pair.en);
    }
    Check(rows >= 2, "the table has rows for both pacings");

    std::printf(failures == 0 ? "passed\n" : "%d failures\n", failures);
    return failures == 0 ? 0 : 1;
}

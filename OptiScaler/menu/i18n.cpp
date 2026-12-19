// Chinese UI table for the overlay. i18n_strings.inc is generated from translations/zh-strings.json
// by tools/make_i18n_table.py (a list of { English, Chinese } pairs) and is never edited by hand.

#include "pch.h"

#include "imgui/imgui_i18n.h"
#include "i18n_tr.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <atomic>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{
// The project builds with /std:c++latest, so u8"" literals are char8_t. The table keeps them as
// char8_t (which also makes MSVC decode this UTF-8 file correctly) and the lookup hands ImGui a
// plain char view of the same bytes: ImGui expects UTF-8 in char form.
struct Pair
{
    const char* en;
    const char8_t* zh;
};

constexpr Pair kPairs[] = {
#include "i18n_strings.inc"
    // Kept last so the array stays valid while the table has no rows yet; the lookups skip it.
    { "", u8"" },
};

constexpr size_t kPairCount = sizeof(kPairs) / sizeof(kPairs[0]);

using Table = std::unordered_map<std::string_view, std::string_view>;

// Built once on first use; the keys and values point at string literals, so the map never
// owns memory that could move.
const Table& GetTable()
{
    static const Table table = []
    {
        Table t;
        t.reserve(kPairCount * 2);
        for (size_t i = 0; i < kPairCount; i++)
            if (kPairs[i].en[0] != '\0')
                t.emplace(std::string_view(kPairs[i].en),
                          std::string_view(reinterpret_cast<const char*>(kPairs[i].zh)));
        return t;
    }();
    return table;
}

// Appends untranslated menu text to OptiScaler.missing.txt (next to the OptiScaler.ini that was loaded)
// so a translator can cover exactly what the running build draws. Off unless Menu -> LogMissingText=true.
// The file starts empty each session; the hook is called from the render thread but a Tr() caller can
// be anywhere, so the state and the write sit behind one lock.
//
// `rule` names the lookup rule that produced a line which is still half English: the line was
// translated, so it would not be reported otherwise, and a screenshot was the only way to find
// these before.
void LogMissing(std::string_view text, const char* rule = nullptr)
{
    if (!Config::Instance()->LogMissingText.value_or_default() || text.size() < 3 || text.size() > 400)
        return;
    if (text.find("{}") != std::string_view::npos || text.find("{:") != std::string_view::npos)
        return;
    // Skip only what cannot be translated as one string: printf templates (a format string
    // reaches the table before formatting, never here) and real paths. A plain '/' is menu text
    // more often than not ("D3D12 / Vulkan only"), so only a backslash or a drive prefix counts
    // as a path.
    if (text.find('%') != std::string_view::npos || text.find('\\') != std::string_view::npos)
        return;
    if (text.size() > 1 && text[1] == ':')
        return;

    // A string that is not valid UTF-8 cannot be a menu label, and a line of broken bytes tells a
    // translator nothing.
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0) == 0)
        return;

    // Text that is already Chinese has either been translated by the table or composed from a
    // translated template; logging it fills the file with noise (a real session produced 5,000
    // numeric lines and every translated label). Frame-time readouts ("3.34 ms / 299.0 fps")
    // pass a "three letters in a row" test on the unit alone, so the share of letters decides:
    // a menu label or a sentence is mostly letters, a reading is mostly digits and spaces.
    int run = 0;
    int longestRun = 0;
    int letters = 0;
    for (const char c : text)
    {
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        run = letter ? run + 1 : 0;
        letters += letter ? 1 : 0;
        if (run > longestRun)
            longestRun = run;
    }
    if (longestRun < 3 || letters * 3 < static_cast<int>(text.size()))
        return;

    // A reading with units is never menu text, whatever its letter share ("3.34 ms / 299.0 fps").
    if (text.find(" ms") != std::string_view::npos || text.find(" fps") != std::string_view::npos)
        return;

    // A line that is already Chinese is normally translated already, but a half-translated one
    // ("生效：Game -> NVIDIA Reflex (...)") is exactly what has to be reported: it keeps a
    // run of English letters. Chinese text with no word of four letters or more is skipped.
    if (HasCjkIdeograph(text) && longestRun < 4)
        return;

    static std::mutex lock;
    static std::unordered_set<std::string> seen;
    static FILE* out = nullptr;
    static bool opened = false;

    std::lock_guard<std::mutex> guard(lock);

    if (!opened)
    {
        opened = true;
        // "wb": a fresh file every session, so it cannot grow across runs.
        const std::filesystem::path path = Config::Instance()->IniDirectory() / L"OptiScaler.missing.txt";
        if (_wfopen_s(&out, path.c_str(), L"wb") != 0)
            out = nullptr;
    }
    if (out == nullptr || seen.size() >= 8000)
        return;

    if (!seen.emplace(std::string(text)).second)
        return;

    fwrite(text.data(), 1, text.size(), out);
    if (rule != nullptr && rule[0] != '\0')
    {
        fputs("\t[", out);
        fputs(rule, out);
        fputc(']', out);
    }
    fputc('\n', out);
    fflush(out);
}
} // namespace

namespace
{
// Status lines this fork builds in C++ ("Active: " + name + " on " + gpu), never as a literal,
// so no table entry can cover them. A known prefix is replaced and the rest is looked up again;
// anything unrecognised stays as it is.
#include "i18n_prefixes.inc"

// The stored translation for `text`, or nullptr.
const char* LookupExact(std::string_view text)
{
    const Table& table = GetTable();
    const auto it = table.find(text);
    return it == table.end() ? nullptr : it->second.data();
}

#include "i18n_lookup.inc"
} // namespace

namespace
{
// Translations handed out this frame. Looking a translated span up again (CalcTextSizeA and then
// RenderText on the same text; a caller that passes a translated label or a slice of it back in)
// returns it unchanged instead of translating Chinese a second time. Keyed by the span's first
// byte and keeping its longest length: repeated calls on the same text are one entry, there is no
// cap that can forget a live span, and a span that starts inside another one is still covered.
std::map<std::uintptr_t, size_t>& TranslatedSpans()
{
    static thread_local std::map<std::uintptr_t, size_t> spans;
    return spans;
}

bool IsTranslated(const char* begin, size_t length)
{
    if (begin == nullptr || length == 0)
        return false;

    const auto at = reinterpret_cast<std::uintptr_t>(begin);
    const std::map<std::uintptr_t, size_t>& spans = TranslatedSpans();
    auto it = spans.upper_bound(at);
    if (it == spans.begin())
        return false;

    --it;
    const size_t offset = static_cast<size_t>(at - it->first);
    return offset <= it->second && length <= it->second - offset;
}

void RememberTranslated(const char* begin, size_t length)
{
    if (begin == nullptr || length == 0)
        return;

    std::map<std::uintptr_t, size_t>& spans = TranslatedSpans();
    const auto at = reinterpret_cast<std::uintptr_t>(begin);
    const auto [it, inserted] = spans.emplace(at, length);
    if (!inserted && it->second < length)
        it->second = length;
}

// `log` is false for a whole-text probe whose caller goes on to look the text up line by line:
// the whole text is not a miss when its lines translate (CompactView::TrText, a help text with
// "Toggle key: X" on the second line).
const char* TranslateText(const char* text, bool log)
{
    // Suppressed text is what the player typed: not translated and not reported as missing either.
    if (text == nullptr || text[0] == '\0' || !ImGuiI18n_On() || gSuppressDepth > 0)
        return text;

    if (IsTranslated(text, strlen(text)))
        return text;

    int length = 0;
    if (const char* translated = LookupWithRules(std::string_view(text), &length, 0))
    {
        RememberTranslated(translated, static_cast<size_t>(length));
        // A rule translated part of the line but left English in it. It counts as translated, so the
        // missing-text log would never see it; without this the only way to find one was a
        // screenshot from a game. LogMissing drops pure Chinese by itself.
        if (log)
            LogMissing(std::string_view(translated, static_cast<size_t>(length)), gLastRule);
        return translated;
    }

    if (log)
        LogMissing(std::string_view(text));
    return text;
}
} // namespace

std::atomic<bool> g_ImGuiI18nOn { false };

bool ImGuiI18n_Enabled() { return ImGuiI18n_On(); }

// Menu -> Language=auto|en|zh (Config.h). auto and en are English, so nothing changes for existing
// players; zh turns the Simplified Chinese UI on. Config calls this when it reads or saves the ini.
static std::atomic<bool> g_ImGuiI18nFontReady { false };

void ImGuiI18n_SetFontReady(bool ready) { g_ImGuiI18nFontReady.store(ready, std::memory_order_relaxed); }

void ImGuiI18n_SetEnabled(bool on)
{
    g_ImGuiI18nOn.store(EffectiveOn(on, g_ImGuiI18nFontReady.load(std::memory_order_relaxed)),
                        std::memory_order_relaxed);
}

void ImGuiI18n_Suppress(bool on) { SetSuppressed(on); }

void ImGuiI18n_BeginFrame()
{
    ResetArena();
    TranslatedSpans().clear();
}

const char* ImGuiI18n_Translate(const char* text) { return TranslateText(text, true); }

// The lookup without the missing-text log (see i18n_tr.h).
const char* TrQuiet(const char* text) { return TranslateText(text, false); }

const char* ImGuiI18n_TranslateRange(const char* begin, const char* end, int* out_len)
{
    if (begin == nullptr || begin[0] == '\0' || !ImGuiI18n_On() || gSuppressDepth > 0)
        return begin;

    const size_t length = (end == nullptr || end < begin) ? strlen(begin) : static_cast<size_t>(end - begin);
    if (length == 0 || IsTranslated(begin, length))
        return begin;

    int translatedLength = 0;
    const char* translated = LookupWithRules(std::string_view(begin, length), &translatedLength, 0);
    if (translated == nullptr)
    {
        LogMissing(std::string_view(begin, length));
        return begin;
    }

    RememberTranslated(translated, static_cast<size_t>(translatedLength));
    if (out_len != nullptr)
        *out_len = translatedLength;

    LogMissing(std::string_view(translated, static_cast<size_t>(translatedLength)), gLastRule);
    return translated;
}

const char* ImGuiI18n_TranslateFormat(const char* fmt)
{
    const char* translated = TranslateText(fmt, true);
    return FormatOrEnglish(fmt, translated);
}

const char* Tr(const char* text) { return ImGuiI18n_Translate(text); }

const char* TrFormat(const char* fmt) { return ImGuiI18n_TranslateFormat(fmt); }

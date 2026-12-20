#pragma once
// Chinese localization hooks for the OptiScaler overlay.
//
// The overlay draws through Dear ImGui, whose sources are compiled into this DLL. Rather than
// rewriting several thousand call sites, the text API of ImGui asks these two functions for a
// display translation and falls back to the original English when there is none. Implemented in
// OptiScaler/menu/i18n.cpp; the table itself is generated into i18n_strings.inc.
//
// Both functions are read-only after first use and safe to call from the render thread. A returned
// pointer stays valid until the next ImGuiI18n_BeginFrame(): an exact table hit points into static
// storage, while a rule hit lives in the per-frame arena, whose slots are reused at the next frame
// start. Do not hold a translated pointer across ImGui::NewFrame(); copy it if it must outlive the
// frame.

#ifdef __cplusplus
#include <atomic>

// True while the Chinese UI is on. Every hook site in ImGui tests this inline before calling out, so
// the default (English) costs one relaxed load and nothing else. Set from the ini by
// ImGuiI18n_SetEnabled().
extern std::atomic<bool> g_ImGuiI18nOn;
inline bool ImGuiI18n_On() { return g_ImGuiI18nOn.load(std::memory_order_relaxed); }
#endif

#ifdef __cplusplus
extern "C"
{
#endif

    // Translation for a NUL-terminated string, or `text` itself when the table has no entry.
    const char* ImGuiI18n_Translate(const char* text);

    // Translation for a [begin, end) span (end may be NULL, meaning "to the NUL"), or `begin`
    // itself when the table has no entry. On a hit, *out_len receives the translated length.
    const char* ImGuiI18n_TranslateRange(const char* begin, const char* end, int* out_len);

    // The same lookup for a string that is about to be used as a printf format. The translation is only
    // returned when it takes exactly the same conversions as `fmt` ("%d" stays "%d"); otherwise the
    // English format comes back, because a translation that asks for another argument type would read
    // the caller's arguments wrongly.
    const char* ImGuiI18n_TranslateFormat(const char* fmt);

    // True only when the ini asks for the Chinese UI (Menu -> Language=zh; the default, auto,
    // is English so nothing changes for existing players).
    bool ImGuiI18n_Enabled();

    // Called from Config when the ini is read or saved. `on` is true for Language=zh. The lookup only
    // turns on when the Chinese font is ready (ImGuiI18n_SetFontReady); turning it off always works.
    void ImGuiI18n_SetEnabled(bool on);

    // MenuCommon::Init says whether the Chinese font was loaded. Call ImGuiI18n_SetEnabled afterwards.
    void ImGuiI18n_SetFontReady(bool ready);

    // Text the player typed is not menu text: while suppressed (a depth counter, per thread) nothing is
    // translated, so a profile name that happens to equal a table row is drawn as typed.
    void ImGuiI18n_Suppress(bool on);

    // Called once per frame from ImGui::NewFrame(). A translated string stays valid until the next
    // frame starts; before this existed the lookup handed out a ring of eight and a pointer held
    // across more translations than that read freed memory.
    void ImGuiI18n_BeginFrame();

#ifdef __cplusplus
}

// Scope helper for ImGuiI18n_Suppress.
struct ImGuiI18nSuppressScope
{
    bool active;
    explicit ImGuiI18nSuppressScope(bool on) : active(on && ImGuiI18n_On())
    {
        if (active)
            ImGuiI18n_Suppress(true);
    }
    ~ImGuiI18nSuppressScope()
    {
        if (active)
            ImGuiI18n_Suppress(false);
    }
};
#endif

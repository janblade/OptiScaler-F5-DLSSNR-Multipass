#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <format>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace MfgUnlock
{
enum class Family : size_t
{
    XeFG,
    RTX40,
    RTX2030,
    Count
};

enum class FamilyState
{
    Off,
    Waiting,
    Active,
    StoodAside,
    NotNeeded
};

struct PatchStatus
{
    std::string name;
    std::string result;
};

struct FamilyStatus
{
    FamilyState state = FamilyState::Off;
    std::wstring modulePath;
    std::string version;
    std::string sha256;
    std::vector<PatchStatus> patches;
    std::string failure;
    // How the Streamline DLSS-G plugin is paced: "software pacing" (pinned) or "plugin's own pacing"; empty while no
    // plugin of the family is patched. Shown after the patch count. StatusRegistry::Get fills it.
    std::string flipPin;
};

inline constexpr std::array<std::string_view, static_cast<size_t>(Family::Count)> kFamilyNames = { "XeFG", "RTX 40",
                                                                                                   "RTX 20/30" };

class StatusRegistry
{
  public:
    static void Set(Family family, FamilyStatus status)
    {
        std::lock_guard lock(Mutex());
        Statuses()[static_cast<size_t>(family)] = std::move(status);
    }

    static FamilyStatus Get(Family family)
    {
        std::lock_guard lock(Mutex());
        FamilyStatus status = Statuses()[static_cast<size_t>(family)];
        const auto& plugins = Plugins()[static_cast<size_t>(family)];
        status.flipPin = plugins.empty() ? std::string() : plugins.back().second;
        return status;
    }

    // A family has one status slot but several providers, and the nvngx_dlssg status must not lose what the
    // Streamline plugin said about its pacing. So the pacing is kept per patched plugin copy, outside the slot, until
    // that copy goes.
    static void PluginPatched(Family family, const void* plugin, std::string pacing)
    {
        std::lock_guard lock(Mutex());
        auto& plugins = Plugins()[static_cast<size_t>(family)];
        std::erase_if(plugins, [plugin](const auto& entry) { return entry.first == plugin; });
        plugins.emplace_back(plugin, std::move(pacing));
    }

    // Any module may be passed: one that is no patched plugin changes nothing.
    static void PluginGone(const void* plugin)
    {
        std::lock_guard lock(Mutex());
        for (auto& plugins : Plugins())
            std::erase_if(plugins, [plugin](const auto& entry) { return entry.first == plugin; });
    }

  private:
    using PluginList = std::vector<std::pair<const void*, std::string>>;

    static std::array<PluginList, static_cast<size_t>(Family::Count)>& Plugins()
    {
        static std::array<PluginList, static_cast<size_t>(Family::Count)> plugins;
        return plugins;
    }

    static std::array<FamilyStatus, static_cast<size_t>(Family::Count)>& Statuses()
    {
        static std::array<FamilyStatus, static_cast<size_t>(Family::Count)> statuses;
        return statuses;
    }

    static std::mutex& Mutex()
    {
        static std::mutex mutex;
        return mutex;
    }
};

// A job that is asked for many times and done at most once per process.
class RunOnce
{
  public:
    void Request() { _requested.store(true, std::memory_order_release); }

    // True exactly once, for the first call after a request.
    bool Take()
    {
        return _requested.load(std::memory_order_relaxed) && !_taken.load(std::memory_order_relaxed) &&
               !_taken.exchange(true);
    }

  private:
    std::atomic<bool> _requested { false };
    std::atomic<bool> _taken { false };
};

inline std::string FormatStatus(const FamilyStatus& status)
{
    switch (status.state)
    {
    case FamilyState::Off:
        return "off";
    case FamilyState::Waiting:
        return "waiting for a provider";
    case FamilyState::Active:
    {
        size_t found = 0;
        for (const auto& patch : status.patches)
            found += patch.result == "found";
        return std::format("active: {} of {} patches", found, status.patches.size()) +
               (status.flipPin.empty() ? std::string() : ", " + status.flipPin);
    }
    case FamilyState::StoodAside:
        return "stood aside: " + status.failure;
    case FamilyState::NotNeeded:
        return "not needed";
    }

    return "unknown";
}

inline std::wstring WidenAscii(std::string_view value) { return { value.begin(), value.end() }; }

inline std::wstring FormatDiagnostic(Family family, const FamilyStatus& status)
{
    const std::wstring familyName = WidenAscii(kFamilyNames[static_cast<size_t>(family)]);
    const std::wstring statusText = WidenAscii(FormatStatus(status));
    std::wstring result = std::format(L"[MFGUnlock] {}: {}; module {}; version {}; sha256 {}", familyName, statusText,
                                      status.modulePath, WidenAscii(status.version), WidenAscii(status.sha256));
    for (const auto& patch : status.patches)
        result += std::format(L"; patch {}: {}", WidenAscii(patch.name), WidenAscii(patch.result));
    return result;
}
} // namespace MfgUnlock

#pragma once

#include "Image.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace MfgUnlock::Provider
{
// Adapted from KleberMotta/OptiScaler-DLSS5-MFG-RTX40 74c3bac (MIT); see Licenses/MFGUnlock_LICENSE.txt.
inline constexpr std::string_view kNgxMarker = "DLSSG.MultiFrameCountMax";
// The Streamline plugin's flip-metering fallback logs this text. It is the one string the plugin family keys on, and
// the content check for a plugin found by folder rather than by file name.
inline constexpr std::string_view kStreamlineFlipMarker = "FG1 DLL has been detected";

inline std::wstring NormalisePath(std::wstring_view path)
{
    std::wstring result;
    result.reserve(path.size());

    for (wchar_t character : path)
    {
        if (character == L'/')
            character = L'\\';
        else if (character >= L'A' && character <= L'Z')
            character = static_cast<wchar_t>(character - L'A' + L'a');

        if (character == L'\\' && !result.empty() && result.back() == L'\\')
            continue;
        result.push_back(character);
    }

    return result;
}

inline bool IsDlssgPath(std::wstring_view path)
{
    const std::wstring normalised = NormalisePath(path);
    const std::wstring_view view = normalised;
    const size_t slash = view.find_last_of(L'\\');
    const std::wstring_view filename = slash == std::wstring_view::npos ? view : view.substr(slash + 1);
    return filename == L"nvngx_dlssg.dll" || view.find(L"\\models\\dlssg\\") != std::wstring_view::npos;
}

inline bool IsStreamlineDlssgFileName(std::wstring_view path)
{
    const std::wstring normalised = NormalisePath(path);
    const std::wstring_view view = normalised;
    const size_t slash = view.find_last_of(L'\\');
    const std::wstring_view filename = slash == std::wstring_view::npos ? view : view.substr(slash + 1);
    return filename == L"sl.dlss_g.dll";
}

// NVIDIA's downloaded and app-override copies of the plugin are hash-named under these folders, so the file name says
// nothing. The folder is only a hint: callers confirm it with HasStreamlineDlssgMarker.
// Idea from mavismmg/MFGAdaUnlock-RenoDx@fd738a9 src/addons/mfgunlock/addon_streamline.inl and loadhook.hpp (the
// override folder) (MIT); see Licenses/MFGUnlock_LICENSE.txt.
// Narrower on purpose than the load hook (LibraryLoad_Hooks), which hooks any sl_dlss_g_* under \versions\: only
// these two folders are patched.
inline bool IsStreamlineDlssgFolder(std::wstring_view path)
{
    const std::wstring normalised = NormalisePath(path);
    const std::wstring_view view = normalised;
    return view.find(L"\\models\\sl_dlss_g_0\\") != std::wstring_view::npos ||
           view.find(L"\\models\\sl_dlss_g_override_0\\") != std::wstring_view::npos;
}

inline bool IsStreamlineDlssgPath(std::wstring_view path)
{
    return IsStreamlineDlssgFileName(path) || IsStreamlineDlssgFolder(path);
}

inline bool HasImageString(const ImageView& image, std::string_view marker)
{
    if (!image.IsValid())
        return false;

    for (WORD index = 0; index < image.SectionCount(); ++index)
    {
        IMAGE_SECTION_HEADER section {};
        if (!image.SectionAt(index, section) || (section.Characteristics & IMAGE_SCN_MEM_READ) == 0 ||
            section.Misc.VirtualSize < marker.size())
            continue;

        const auto* begin = reinterpret_cast<const char*>(image.Base() + section.VirtualAddress);
        if (std::search(begin, begin + section.Misc.VirtualSize, marker.begin(), marker.end()) !=
            begin + section.Misc.VirtualSize)
            return true;
    }

    return false;
}

inline bool HasNgxMarker(const ImageView& image) { return HasImageString(image, kNgxMarker); }

inline bool HasStreamlineDlssgMarker(const ImageView& image) { return HasImageString(image, kStreamlineFlipMarker); }

// The one rule for "this module is the Streamline DLSS-G plugin": its file name is sl.dlss_g.dll, or it sits in one of
// the two model folders AND carries the marker text. A marker outside those folders does not count, and an
// nvngx_dlssg path is never the plugin.
inline bool IsStreamlineDlssgModule(std::wstring_view path, const ImageView& image)
{
    if (IsDlssgPath(path))
        return false;
    if (IsStreamlineDlssgFileName(path))
        return true;
    return IsStreamlineDlssgFolder(path) && HasStreamlineDlssgMarker(image);
}
} // namespace MfgUnlock::Provider

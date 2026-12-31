#pragma once
// Pure path and extension filtering helpers used by FileBrowser.cpp (no WinRT/D2D dependencies).

#include <cwchar>
#include <cwctype>
#include <string>

namespace dosbox_uwp::filebrowser_detail
{
inline bool WideEqualsIgnoreCase(const std::wstring& a, const wchar_t* b)
{
    if (a.size() != wcslen(b)) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (towlower(a[i]) != towlower(b[i])) return false;
    return true;
}

inline bool HasSupportedExtension(const std::wstring& name)
{
    static const wchar_t* s_supportedExts[] = {
        L".zip", L".dosz", L".exe", L".com", L".bat",
        L".iso", L".chd",  L".cue", L".img", L".ima",
        L".vhd", L".conf"
    };
    size_t dot = name.rfind(L'.');
    if (dot == std::wstring::npos) return false;
    std::wstring ext = name.substr(dot);
    for (const wchar_t* supported : s_supportedExts)
        if (WideEqualsIgnoreCase(ext, supported)) return true;
    return false;
}

inline std::wstring EnsureTrailingSlash(const std::wstring& path)
{
    if (!path.empty() && path.back() != L'\\' && path.back() != L'/')
        return path + L"\\";
    return path;
}

inline std::wstring ComputeParentPath(const std::wstring& path)
{
    if (path.empty()) return path;

    std::wstring p = path;
    while (!p.empty() && (p.back() == L'\\' || p.back() == L'/'))
        p.pop_back();

    size_t lastSlash = p.rfind(L'\\');
    if (lastSlash == std::wstring::npos)
        lastSlash = p.rfind(L'/');

    if (lastSlash == std::wstring::npos)
        return L"";

    return p.substr(0, lastSlash + 1);
}
} // namespace dosbox_uwp::filebrowser_detail

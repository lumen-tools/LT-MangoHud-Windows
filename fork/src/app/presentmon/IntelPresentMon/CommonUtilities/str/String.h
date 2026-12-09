// LT MangoHud Windows: minimal stand-in for PresentMon's string helpers.
#pragma once
#include <string>
#include <windows.h>

namespace pmon::util::str {
inline std::string ToNarrow(const std::wstring& w)
{
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}
}

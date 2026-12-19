#pragma once

#include <string>
#include <windows.h>

namespace windows_path {

inline std::string wideToUtf8(const wchar_t* s) {
    if (!s || !*s) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string out((std::size_t)n, '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, s, -1, out.data(), n, nullptr, nullptr) != n) return {};
    out.pop_back();
    return out;
}

} // namespace windows_path

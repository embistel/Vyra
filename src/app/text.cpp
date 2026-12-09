#include "app/text.h"

#include <windows.h>

#include <atomic>
#include <cstdio>

namespace {
std::atomic<bool> g_korean{false};
}

void Text::setKorean(bool korean) { g_korean = korean; }
bool Text::korean() { return g_korean; }

std::wstring Text::arg(std::wstring pattern, std::initializer_list<std::wstring> values)
{
    // One pass, so a value that itself contains "%2" is left alone.
    std::wstring out;
    out.reserve(pattern.size() + 32);
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        if (pattern[i] == L'%' && i + 1 < pattern.size() && pattern[i + 1] >= L'1' && pattern[i + 1] <= L'9') {
            const std::size_t index = std::size_t(pattern[i + 1] - L'1');
            if (index < values.size()) {
                out += *(values.begin() + index);
                ++i;
                continue;
            }
        }
        out += pattern[i];
    }
    return out;
}

std::wstring Text::widen(const std::string &utf8)
{
    if (utf8.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), nullptr, 0);
    std::wstring out(std::size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), out.data(), n);
    return out;
}

std::string Text::narrow(const std::wstring &text)
{
    if (text.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(std::size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring Text::number(std::uint64_t value) { return std::to_wstring(value); }

std::wstring Text::fixed(double value, int decimals)
{
    wchar_t buffer[64];
    std::swprintf(buffer, 64, L"%.*f", decimals, value);
    return buffer;
}

std::wstring Text::formatSize(std::uint64_t bytes)
{
    if (bytes < 1024) return std::to_wstring(bytes) + (korean() ? L" 바이트" : L" bytes");
    static const wchar_t *units[] = {L"KiB", L"MiB", L"GiB", L"TiB", L"PiB"};
    double value = double(bytes) / 1024.0;
    int unit = 0;
    while (value >= 1024.0 && unit < 4) {
        value /= 1024.0;
        ++unit;
    }
    return fixed(value, 2) + L' ' + units[unit];
}

std::wstring Text::formatDuration(double seconds)
{
    if (seconds < 0) return L"--:--";
    const long long s = (long long)(seconds + 0.5);
    wchar_t buffer[32];
    if (s >= 3600)
        std::swprintf(buffer, 32, L"%lld:%02lld:%02lld", s / 3600, (s / 60) % 60, s % 60);
    else
        std::swprintf(buffer, 32, L"%02lld:%02lld", s / 60, s % 60);
    return buffer;
}

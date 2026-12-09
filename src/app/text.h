#pragma once

// UI text for the Win32 app: the language switch, the English / Korean
// string pairs and small formatting helpers. English is the source language
// and the default; Korean is used when chosen in the settings window.
#include <cstdint>
#include <initializer_list>
#include <string>

#define VYRA_WIDEN_(x) L##x
#define VYRA_WIDEN(x) VYRA_WIDEN_(x)
#define VYRA_VERSION_W VYRA_WIDEN(VYRA_VERSION) // L"0.3.0"

namespace Text {
void setKorean(bool korean);
bool korean();

// The string for the current language: T(L"Close", L"닫기").
inline const wchar_t *T(const wchar_t *english, const wchar_t *korean) { return Text::korean() ? korean : english; }

// "%1", "%2", ... replaced by the arguments in order (Qt's QString::arg).
std::wstring arg(std::wstring pattern, std::initializer_list<std::wstring> values);

std::wstring widen(const std::string &utf8);
std::string narrow(const std::wstring &text);

std::wstring number(std::uint64_t value);
std::wstring fixed(double value, int decimals);
std::wstring formatSize(std::uint64_t bytes);  // "512 bytes", "1.25 MiB", ...
std::wstring formatDuration(double seconds);   // "mm:ss" or "h:mm:ss"; "--:--" when negative
}

using Text::T;

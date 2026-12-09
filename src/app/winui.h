#pragma once

// Small Win32 helpers shared by the windows and the verbs.
#include "core/common.h"

#include <windows.h>

#include <string>
#include <vector>

namespace WinUi {
HINSTANCE instance();
std::wstring executablePath();   // this Vyra.exe, full path
std::wstring environment(const wchar_t *name);

// Absolute, without "." / ".." parts or a trailing separator (except a root).
vyra::fs::path normalizedPath(const vyra::fs::path &path);

// The app icon on a window (title bar and taskbar).
void setWindowIcon(HWND window);

// Bold `points`-point title font (the dialog's typeface) on control `id` of
// `dialog`, for the window's current DPI. Replaces and deletes the previous
// one in `font`; the caller deletes the last one (DeleteObject). Call again
// on kRefreshTitleFont, which handleDpiChange() posts after WM_DPICHANGED.
void setTitleFont(HWND dialog, int id, HFONT &font, double points);
constexpr UINT kRefreshTitleFont = WM_APP + 20;
// For a dialog procedure's WM_DPICHANGED: the dialog manager rescales the
// layout and the template's font; the title font follows via kRefreshTitleFont.
inline INT_PTR handleDpiChange(HWND dialog)
{
    PostMessageW(dialog, kRefreshTitleFont, 0, 0);
    return FALSE;
}

// TaskDialog: buttons are {id, text}; the first is the default. IDCANCEL is
// what Esc and the close box choose. `details` goes into the expandable part.
// Returns the chosen button id.
struct Button {
    int id;
    std::wstring text;
};
int ask(HWND owner, const std::wstring &title, const std::wstring &instruction, const std::wstring &content,
        PCWSTR icon, const std::vector<Button> &buttons, const std::wstring &details = {});
void showError(HWND owner, const std::wstring &title, const std::wstring &message);
void showInfo(HWND owner, const std::wstring &title, const std::wstring &message);

// Documentation aid (VYRA_SCREENSHOT=<folder>): saves the window as a PNG.
bool saveWindowPng(HWND window, const vyra::fs::path &file);
}

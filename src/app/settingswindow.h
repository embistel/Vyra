#pragma once

#include <windows.h>

#include <string>
#include <thread>

// What `Vyra.exe` shows when started without paths: the Explorer menu state
// (add / refresh / remove for a portable copy), the 7z method, the
// compression engine and the language. Changes apply at once.
class SettingsWindow {
public:
    // Shows the window until it is closed.
    static void run();

private:
    static INT_PTR CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void init(HWND hwnd);
    void refreshShellState();
    void installShell();
    void removeShell();
    void languageChanged();
    void gpuStatusArrived(std::wstring *text);
    void takeScreenshot();

    HWND m_hwnd = nullptr;
    HFONT m_titleFont = nullptr;
    std::thread m_gpuQuery;
    bool m_gpuKnown = false;
    std::wstring m_screenshotFolder;
};

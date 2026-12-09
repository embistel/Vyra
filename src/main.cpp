// Vyra.exe: the Explorer verbs and the settings window, on plain Win32
// (comctl32 v6 through resources/vyra.manifest). No UI framework: the
// archive work is the core library's, the windows are dialog templates in
// resources/windows.rc.
#include "app/app.h"
#include "app/settings.h"
#include "app/text.h"

#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <shellapi.h>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    // English is the source language and the default. Korean is used when
    // chosen in the settings window.
    Text::setKorean(Settings::koreanUi());
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS | ICC_WIN95_CLASSES};
    InitCommonControlsEx(&controls);

    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> arguments;
    for (int i = 1; i < argc; ++i) arguments.emplace_back(argv[i]);
    LocalFree(argv);

    const int result = App::run(arguments);
    CoUninitialize();
    return result;
}

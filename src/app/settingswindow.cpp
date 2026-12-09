#include "app/settingswindow.h"

#include "app/resource.h"
#include "app/settings.h"
#include "app/text.h"
#include "app/winui.h"
#include "core/backend.h"
#include "platform/shellintegration.h"

#include <commctrl.h>

namespace {
constexpr UINT kGpuStatusMessage = WM_APP + 1; // lParam: std::wstring * (owned by the receiver)
constexpr UINT_PTR kScreenshotTimer = 1;

void addItem(HWND combo, const std::wstring &text, LPARAM data)
{
    const LRESULT index = SendMessageW(combo, CB_ADDSTRING, 0, LPARAM(text.c_str()));
    SendMessageW(combo, CB_SETITEMDATA, WPARAM(index), data);
}

void selectData(HWND combo, LPARAM data)
{
    const LRESULT count = SendMessageW(combo, CB_GETCOUNT, 0, 0);
    for (LRESULT i = 0; i < count; ++i)
        if (SendMessageW(combo, CB_GETITEMDATA, WPARAM(i), 0) == data) SendMessageW(combo, CB_SETCURSEL, WPARAM(i), 0);
}

LPARAM selectedData(HWND combo)
{
    const LRESULT index = SendMessageW(combo, CB_GETCURSEL, 0, 0);
    return index == CB_ERR ? -1 : LPARAM(SendMessageW(combo, CB_GETITEMDATA, WPARAM(index), 0));
}

void show(HWND hwnd, int id, bool visible) { ShowWindow(GetDlgItem(hwnd, id), visible ? SW_SHOW : SW_HIDE); }
} // namespace

void SettingsWindow::run()
{
    SettingsWindow window;
    window.m_screenshotFolder = WinUi::environment(L"VYRA_SCREENSHOT");
    DialogBoxParamW(WinUi::instance(), MAKEINTRESOURCEW(IDD_SETTINGS), nullptr, proc, LPARAM(&window));
    if (window.m_gpuQuery.joinable()) window.m_gpuQuery.join();
}

void SettingsWindow::init(HWND hwnd)
{
    m_hwnd = hwnd;
    WinUi::setWindowIcon(hwnd);
    WinUi::setTitleFont(hwnd, IDC_S_TITLE, m_titleFont, 11.25); // the template's 9 pt, 1.25 times
    SetDlgItemTextW(hwnd, IDC_S_TITLE, L"Vyra " VYRA_VERSION_W);
    SetDlgItemTextW(hwnd, IDC_S_INTRO,
                    T(L"Right-click files or folders in Explorer to compress them, and archives to extract them. "
                      L"Vyra has no window of its own: a progress window appears while it works.",
                      L"탐색기에서 파일이나 폴더를 오른쪽 클릭해 압축하고, 압축 파일을 오른쪽 클릭해 푸세요. "
                      L"Vyra는 따로 창이 없고, 작업하는 동안 진행률 창만 나타납니다."));

    // Explorer menu
    SetDlgItemTextW(hwnd, IDC_S_SHELL_BOX, T(L"Explorer menu", L"탐색기 메뉴"));
    SetDlgItemTextW(hwnd, IDC_S_SHELL_NOTE,
                    T(L"No administrator rights are needed. On Windows 11 the entries are under \"Show more options\".",
                      L"관리자 권한이 필요 없습니다. Windows 11에서는 \"더 많은 옵션 표시\" 아래에 있습니다."));

    // Compression
    SetDlgItemTextW(hwnd, IDC_S_COMPRESS_BOX, T(L"Compression", L"압축"));
    SetDlgItemTextW(hwnd, IDC_S_METHOD_LABEL, T(L".7z method:", L".7z 방식:"));
    HWND method = GetDlgItem(hwnd, IDC_S_METHOD);
    addItem(method, T(L"Zstd: small and fast (recommended)", L"Zstd: 작고 빠름 (추천)"), LPARAM(vyra::Method::Zstd));
    addItem(method, T(L"LZ4: fastest, larger archives", L"LZ4: 가장 빠름, 파일이 더 큼"), LPARAM(vyra::Method::LZ4));
    selectData(method, LPARAM(Settings::sevenZipMethod()));
    SetDlgItemTextW(hwnd, IDC_S_ENGINE_LABEL, T(L"Engine:", L"엔진:"));
    HWND engine = GetDlgItem(hwnd, IDC_S_ENGINE);
    addItem(engine, T(L"Automatic", L"자동"), LPARAM(vyra::BackendKind::Auto));
    addItem(engine, L"GPU (NVIDIA nvCOMP)", LPARAM(vyra::BackendKind::Gpu));
    addItem(engine, T(L"CPU (all cores)", L"CPU (모든 코어)"), LPARAM(vyra::BackendKind::Cpu));
    selectData(engine, LPARAM(Settings::engine()));
    SetDlgItemTextW(hwnd, IDC_S_GPU, T(L"GPU: checking…", L"GPU: 확인 중…"));
    SetDlgItemTextW(hwnd, IDC_S_COMPAT,
                    T(L".zip uses Deflate and opens anywhere. .7z with Zstd or LZ4 opens in NanaZip, 7-Zip-zstd, "
                      L"or the official 7-Zip with the lz4/zstd codec plugin.",
                      L".zip은 Deflate를 쓰며 어디서나 열립니다. Zstd나 LZ4를 쓰는 .7z는 NanaZip, 7-Zip-zstd, "
                      L"또는 lz4/zstd 코덱 플러그인을 넣은 공식 7-Zip에서 열립니다."));
    // Looking for the GPU loads the CUDA driver: off the window's thread.
    m_gpuQuery = std::thread([hwnd] {
        const vyra::GpuStatus gpu = vyra::queryGpu();
        const std::wstring description = Text::widen(gpu.description);
        auto *text = new std::wstring(gpu.available ? Text::arg(T(L"GPU: %1", L"GPU: %1"), {description})
                                                    : Text::arg(T(L"GPU unavailable (%1): the CPU is used.",
                                                                  L"GPU를 사용할 수 없습니다 (%1). CPU를 사용합니다."),
                                                                {description}));
        if (!PostMessageW(hwnd, kGpuStatusMessage, 0, LPARAM(text))) delete text;
    });

    // Language
    SetDlgItemTextW(hwnd, IDC_S_LANGUAGE_LABEL, T(L"Language:", L"언어:"));
    HWND language = GetDlgItem(hwnd, IDC_S_LANGUAGE);
    addItem(language, L"English", 0);
    addItem(language, L"한국어", 1);
    SendMessageW(language, CB_SETCURSEL, Settings::koreanUi() ? 1 : 0, 0);
    SetDlgItemTextW(hwnd, IDOK, T(L"Close", L"닫기"));

    refreshShellState();
    // Focus on Close: Enter must not change the Explorer menu.
    SetFocus(GetDlgItem(hwnd, IDOK));
    if (!m_screenshotFolder.empty()) SetTimer(hwnd, kScreenshotTimer, 500, nullptr);
}

void SettingsWindow::refreshShellState()
{
    if (ShellIntegration::isInstallerManaged()) {
        if (ShellIntegration::hasPortableMenu()) {
            // HKCU wins over HKLM: a portable copy's menu hides the installer's.
            SetDlgItemTextW(m_hwnd, IDC_S_SHELL_STATE,
                            T(L"Installed by the Vyra installer, but a per-user menu from a portable copy hides it.",
                              L"Vyra 설치 프로그램이 설치했지만, 휴대용 Vyra가 만든 사용자별 메뉴가 그것을 가리고 있습니다."));
            SetDlgItemTextW(m_hwnd, IDC_S_SHELL_REMOVE, T(L"Remove the per-user menu", L"사용자별 메뉴 제거"));
            show(m_hwnd, IDC_S_SHELL_REMOVE, true);
        } else {
            SetDlgItemTextW(m_hwnd, IDC_S_SHELL_STATE,
                            T(L"Installed by the Vyra installer. Change or remove it in Windows Installed apps.",
                              L"Vyra 설치 프로그램이 설치했습니다. 바꾸거나 제거하려면 Windows의 설치된 앱을 사용하세요."));
            show(m_hwnd, IDC_S_SHELL_REMOVE, false);
        }
        show(m_hwnd, IDC_S_SHELL_INSTALL, false);
        return;
    }
    const bool installed = ShellIntegration::isInstalled();
    const std::wstring registered = ShellIntegration::registeredExecutable();
    const bool ours = ShellIntegration::isRegisteredExecutable(WinUi::executablePath());
    std::wstring state;
    if (!installed)
        state = T(L"Not installed.", L"설치되지 않았습니다.");
    else if (ours || registered.empty())
        state = T(L"Installed for the current user.", L"현재 사용자용으로 설치되어 있습니다.");
    else
        state = Text::arg(T(L"Installed for another copy of Vyra:\n%1", L"다른 위치의 Vyra로 설치되어 있습니다:\n%1"), {registered});
    SetDlgItemTextW(m_hwnd, IDC_S_SHELL_STATE, state.c_str());
    SetDlgItemTextW(m_hwnd, IDC_S_SHELL_INSTALL, !installed ? T(L"Add to the Explorer menu", L"탐색기 메뉴에 추가")
                                                 : ours     ? T(L"Refresh", L"새로 고침")
                                                            : T(L"Use this copy", L"이 Vyra로 바꾸기"));
    show(m_hwnd, IDC_S_SHELL_INSTALL, true);
    SetDlgItemTextW(m_hwnd, IDC_S_SHELL_REMOVE, T(L"Remove", L"제거"));
    show(m_hwnd, IDC_S_SHELL_REMOVE, installed);
}

void SettingsWindow::installShell()
{
    std::wstring error;
    if (!ShellIntegration::install(WinUi::executablePath(), Settings::koreanUi(), &error)) WinUi::showError(m_hwnd, L"Vyra", error);
    refreshShellState();
}

void SettingsWindow::removeShell()
{
    std::wstring error;
    if (!ShellIntegration::uninstall(&error)) WinUi::showError(m_hwnd, L"Vyra", error);
    refreshShellState();
}

void SettingsWindow::languageChanged()
{
    const bool korean = selectedData(GetDlgItem(m_hwnd, IDC_S_LANGUAGE)) == 1;
    Settings::setLanguage(korean ? L"ko" : L"en");
    // This copy's menu follows the app language; an MSI menu is in English.
    const std::wstring exe = WinUi::executablePath();
    if (ShellIntegration::hasPortableMenu() && ShellIntegration::isRegisteredExecutable(exe)) ShellIntegration::install(exe, korean);
    SetDlgItemTextW(m_hwnd, IDC_S_LANGUAGE_NOTE, T(L"Applies the next time Vyra starts.", L"다음에 Vyra를 실행할 때 적용됩니다."));
}

void SettingsWindow::gpuStatusArrived(std::wstring *text)
{
    SetDlgItemTextW(m_hwnd, IDC_S_GPU, text->c_str());
    delete text;
    m_gpuKnown = true;
}

// Documentation aid: VYRA_SCREENSHOT=<dir> saves this window as a PNG (once
// the GPU line is known, or after 5 s) and closes it.
void SettingsWindow::takeScreenshot()
{
    static int ticks = 0;
    if (!m_gpuKnown && ++ticks < 10) return;
    KillTimer(m_hwnd, kScreenshotTimer);
    UpdateWindow(m_hwnd);
    WinUi::saveWindowPng(m_hwnd, vyra::fs::path(m_screenshotFolder) / L"settings-window.png");
    EndDialog(m_hwnd, IDOK);
}

INT_PTR CALLBACK SettingsWindow::proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    auto *self = reinterpret_cast<SettingsWindow *>(GetWindowLongPtrW(hwnd, DWLP_USER));
    switch (msg) {
    case WM_INITDIALOG:
        SetWindowLongPtrW(hwnd, DWLP_USER, lp);
        reinterpret_cast<SettingsWindow *>(lp)->init(hwnd);
        return FALSE; // focus set by init()
    case kGpuStatusMessage:
        if (self) self->gpuStatusArrived(reinterpret_cast<std::wstring *>(lp));
        else delete reinterpret_cast<std::wstring *>(lp);
        return TRUE;
    case WM_TIMER:
        if (self && wp == kScreenshotTimer) self->takeScreenshot();
        return TRUE;
    case WM_COMMAND:
        if (!self) return FALSE;
        switch (LOWORD(wp)) {
        case IDOK:
        case IDCANCEL: EndDialog(hwnd, IDOK); return TRUE;
        case IDC_S_SHELL_INSTALL: if (HIWORD(wp) == BN_CLICKED) self->installShell(); return TRUE;
        case IDC_S_SHELL_REMOVE: if (HIWORD(wp) == BN_CLICKED) self->removeShell(); return TRUE;
        case IDC_S_METHOD:
            if (HIWORD(wp) == CBN_SELCHANGE) Settings::setSevenZipMethod(vyra::Method(selectedData(HWND(lp))));
            return TRUE;
        case IDC_S_ENGINE:
            if (HIWORD(wp) == CBN_SELCHANGE) Settings::setEngine(vyra::BackendKind(selectedData(HWND(lp))));
            return TRUE;
        case IDC_S_LANGUAGE:
            if (HIWORD(wp) == CBN_SELCHANGE) self->languageChanged();
            return TRUE;
        }
        return FALSE;
    case WM_DPICHANGED: return WinUi::handleDpiChange(hwnd);
    case WinUi::kRefreshTitleFont:
        if (self) WinUi::setTitleFont(hwnd, IDC_S_TITLE, self->m_titleFont, 11.25);
        return TRUE;
    case WM_DESTROY:
        if (self && self->m_titleFont) DeleteObject(self->m_titleFont);
        return FALSE;
    }
    return FALSE;
}

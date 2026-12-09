#include "app/progressdialog.h"

#include "app/resource.h"
#include "app/text.h"
#include "app/winui.h"

#include <commctrl.h>

namespace {
constexpr UINT_PTR kRefreshTimer = 1;
constexpr int kShowDelayMs = 350;

const wchar_t *phaseText(vyra::Phase phase)
{
    switch (phase) {
    case vyra::Phase::Scanning: return T(L"Scanning files…", L"파일 확인 중…");
    case vyra::Phase::Compressing: return T(L"Compressing…", L"압축 중…");
    case vyra::Phase::Extracting: return T(L"Extracting…", L"압축 푸는 중…");
    case vyra::Phase::Testing: return T(L"Testing…", L"테스트 중…");
    case vyra::Phase::Finalizing: return T(L"Finishing…", L"마무리 중…");
    }
    return L"";
}

// Archive paths use '/'; SS_PATHELLIPSIS shortens at '\'.
std::wstring displayPath(std::wstring path)
{
    for (wchar_t &c : path)
        if (c == L'/') c = L'\\';
    return path;
}
}

ProgressDialog::ProgressDialog(const std::wstring &title, const std::wstring &subtitle, JobRunner &runner)
    : m_title(title), m_subtitle(subtitle), m_runner(runner)
{
}

void ProgressDialog::setText(int id, const std::wstring &text)
{
    // Unchanged text is not set again: that would make the label flicker.
    wchar_t current[1024];
    GetDlgItemTextW(m_hwnd, id, current, 1024);
    if (text != current) SetDlgItemTextW(m_hwnd, id, text.c_str());
}

void ProgressDialog::init(HWND hwnd)
{
    m_hwnd = hwnd;
    WinUi::setWindowIcon(hwnd);
    SetWindowTextW(hwnd, m_title.c_str());
    WinUi::setTitleFont(hwnd, IDC_P_TITLE, m_titleFont, 11.25); // the template's 9 pt, 1.25 times
    SetDlgItemTextW(hwnd, IDC_P_TITLE, m_title.c_str());
    SetDlgItemTextW(hwnd, IDC_P_SUBTITLE, m_subtitle.c_str());
    SetDlgItemTextW(hwnd, IDC_P_PROCESSED_LABEL, T(L"Processed:", L"처리량:"));
    SetDlgItemTextW(hwnd, IDC_P_SPEED_LABEL, T(L"Speed:", L"속도:"));
    SetDlgItemTextW(hwnd, IDC_P_TIME_LABEL, T(L"Elapsed / remaining:", L"경과 / 남은 시간:"));
    SetDlgItemTextW(hwnd, IDC_P_RATIO_LABEL, T(L"Ratio:", L"압축률:"));
    SetDlgItemTextW(hwnd, IDC_P_ENGINE_LABEL, T(L"Engine:", L"엔진:"));
    for (int id : {IDC_P_PROCESSED, IDC_P_SPEED, IDC_P_TIME, IDC_P_RATIO, IDC_P_ENGINE}) SetDlgItemTextW(hwnd, id, L"—");
    SetDlgItemTextW(hwnd, IDCANCEL, T(L"Cancel", L"취소"));
    SendDlgItemMessageW(hwnd, IDC_P_BAR, PBM_SETRANGE32, 0, 1000);
}

void ProgressDialog::requestCancel()
{
    if (m_runner.isCancelRequested()) return;
    m_runner.cancel();
    EnableWindow(GetDlgItem(m_hwnd, IDCANCEL), FALSE);
    SetDlgItemTextW(m_hwnd, IDCANCEL, T(L"Cancelling…", L"취소하는 중…"));
}

void ProgressDialog::refresh()
{
    const vyra::Progress p = m_runner.latest();
    HWND bar = GetDlgItem(m_hwnd, IDC_P_BAR);
    const bool known = p.bytesTotal > 0 && p.phase != vyra::Phase::Scanning;
    if (known == m_marquee || !m_samples.size()) {
        // Marquee while the total is unknown (scanning).
        const LONG_PTR style = GetWindowLongPtrW(bar, GWL_STYLE);
        SetWindowLongPtrW(bar, GWL_STYLE, known ? style & ~LONG_PTR(PBS_MARQUEE) : style | PBS_MARQUEE);
        SendMessageW(bar, PBM_SETMARQUEE, known ? FALSE : TRUE, 30);
        m_marquee = !known;
    }
    std::wstring caption = m_title;
    if (known) {
        const double fraction = double(p.bytesDone) / double(p.bytesTotal);
        SendMessageW(bar, PBM_SETPOS, WPARAM(1000.0 * fraction), 0);
        caption = Text::fixed(100.0 * fraction, 0) + L"% · " + m_title;
    }
    wchar_t current[256];
    GetWindowTextW(m_hwnd, current, 256);
    if (caption != current) SetWindowTextW(m_hwnd, caption.c_str());

    setText(IDC_P_ITEM, std::wstring(phaseText(p.phase)) + L"  " + displayPath(Text::widen(p.currentItem)));
    if (p.phase == vyra::Phase::Scanning)
        setText(IDC_P_PROCESSED, Text::arg(T(L"%1 files · %2", L"파일 %1개 · %2"), {Text::number(p.filesTotal), Text::formatSize(p.bytesTotal)}));
    else
        setText(IDC_P_PROCESSED, Text::arg(T(L"%1 / %2 · %3 / %4 files", L"%1 / %2 · 파일 %3 / %4개"),
                                           {Text::formatSize(p.bytesDone), Text::formatSize(p.bytesTotal),
                                            Text::number(p.filesDone), Text::number(p.filesTotal)}));
    // Speed over the last two seconds; overall average while warming up.
    if (!m_samples.empty() && (p.bytesDone < m_samples.back().bytes || p.elapsedSeconds < m_samples.back().seconds))
        m_samples.clear(); // a new phase started counting again
    m_samples.push_back({p.elapsedSeconds, p.bytesDone});
    while (m_samples.size() > 2 && m_samples.back().seconds - m_samples.front().seconds > 2.0) m_samples.pop_front();
    double speed = 0;
    if (m_samples.size() >= 2 && m_samples.back().seconds > m_samples.front().seconds)
        speed = double(m_samples.back().bytes - m_samples.front().bytes) / (m_samples.back().seconds - m_samples.front().seconds);
    else if (p.elapsedSeconds > 0)
        speed = double(p.bytesDone) / p.elapsedSeconds;
    setText(IDC_P_SPEED, speed > 0 ? Text::formatSize(std::uint64_t(speed)) + L"/s" : std::wstring(L"—"));
    const double remaining = speed > 0 && p.bytesTotal > p.bytesDone ? double(p.bytesTotal - p.bytesDone) / speed : -1;
    setText(IDC_P_TIME, Text::formatDuration(p.elapsedSeconds) + L" / " + Text::formatDuration(remaining));
    if (p.outputBytes && p.bytesDone && p.phase == vyra::Phase::Compressing)
        setText(IDC_P_RATIO, Text::fixed(100.0 * double(p.outputBytes) / double(p.bytesDone), 1) + L"%");
    else if (p.phase != vyra::Phase::Compressing)
        setText(IDC_P_RATIO, L"—");
    if (!p.backend.empty()) setText(IDC_P_ENGINE, Text::widen(p.backend));

    // Documentation aid: VYRA_SCREENSHOT=<dir> saves the window once, a third
    // of the way through.
    if (!m_screenshotTaken && IsWindowVisible(m_hwnd) && p.bytesTotal && p.bytesDone * 3 >= p.bytesTotal) {
        const std::wstring shots = WinUi::environment(L"VYRA_SCREENSHOT");
        if (!shots.empty()) {
            UpdateWindow(m_hwnd);
            WinUi::saveWindowPng(m_hwnd, vyra::fs::path(shots) / L"progress.png");
        }
        m_screenshotTaken = true;
    }
}

INT_PTR CALLBACK ProgressDialog::proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    auto *self = reinterpret_cast<ProgressDialog *>(GetWindowLongPtrW(hwnd, DWLP_USER));
    switch (msg) {
    case WM_INITDIALOG:
        SetWindowLongPtrW(hwnd, DWLP_USER, lp);
        reinterpret_cast<ProgressDialog *>(lp)->init(hwnd);
        return TRUE;
    case WM_TIMER:
        if (self && wp == kRefreshTimer) self->refresh();
        return TRUE;
    case WM_COMMAND:
        if (self && LOWORD(wp) == IDCANCEL) self->requestCancel(); // also Esc and the close box
        return TRUE;
    case WM_DPICHANGED: return WinUi::handleDpiChange(hwnd);
    case WinUi::kRefreshTitleFont:
        if (self) WinUi::setTitleFont(hwnd, IDC_P_TITLE, self->m_titleFont, 11.25);
        return TRUE;
    case WM_DESTROY:
        if (self && self->m_titleFont) DeleteObject(self->m_titleFont);
        return FALSE;
    }
    return FALSE;
}

JobOutcome ProgressDialog::run(const std::wstring &title, const std::wstring &subtitle, JobRunner::Work work)
{
    JobRunner runner(std::move(work));
    runner.start();
    // Quick jobs end before the window would appear.
    if (WaitForSingleObject(runner.finishedEvent(), kShowDelayMs) != WAIT_OBJECT_0) {
        ProgressDialog dialog(title, subtitle, runner);
        HWND hwnd = CreateDialogParamW(WinUi::instance(), MAKEINTRESOURCEW(IDD_PROGRESS), nullptr, proc, LPARAM(&dialog));
        if (hwnd) {
            dialog.refresh();
            ShowWindow(hwnd, SW_SHOWNORMAL);
            SetForegroundWindow(hwnd);
            SetTimer(hwnd, kRefreshTimer, 120, nullptr);
            HANDLE finished = runner.finishedEvent();
            for (;;) {
                const DWORD wait = MsgWaitForMultipleObjectsEx(1, &finished, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                if (wait == WAIT_OBJECT_0) break;
                MSG msg;
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    if (msg.message == WM_QUIT) {
                        PostQuitMessage(int(msg.wParam));
                        break;
                    }
                    if (!IsDialogMessageW(hwnd, &msg)) {
                        TranslateMessage(&msg);
                        DispatchMessageW(&msg);
                    }
                }
            }
            KillTimer(hwnd, kRefreshTimer);
            DestroyWindow(hwnd);
        }
        WaitForSingleObject(runner.finishedEvent(), INFINITE);
    }
    JobOutcome outcome;
    outcome.ok = runner.succeeded();
    outcome.cancelled = runner.cancelled();
    outcome.error = runner.error();
    outcome.result = runner.result();
    return outcome;
}

#pragma once

#include "app/jobrunner.h"

#include <deque>
#include <string>

struct JobOutcome {
    bool ok = false;
    bool cancelled = false;
    std::wstring error;
    vyra::OperationResult result;
};

// Progress window with throughput, ratio and ETA, shown only when a job takes
// longer than a moment (quick jobs never flash a window). Runs `work` on a
// worker thread and returns when it has ended.
class ProgressDialog {
public:
    static JobOutcome run(const std::wstring &title, const std::wstring &subtitle, JobRunner::Work work);

private:
    ProgressDialog(const std::wstring &title, const std::wstring &subtitle, JobRunner &runner);
    static INT_PTR CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void init(HWND hwnd);
    void refresh();
    void requestCancel();
    void setText(int id, const std::wstring &text);

    std::wstring m_title;
    std::wstring m_subtitle;
    JobRunner &m_runner;
    HWND m_hwnd = nullptr;
    HFONT m_titleFont = nullptr;
    bool m_marquee = false;
    struct Sample { double seconds; std::uint64_t bytes; };
    std::deque<Sample> m_samples;
    bool m_screenshotTaken = false;
};

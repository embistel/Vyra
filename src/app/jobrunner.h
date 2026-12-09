#pragma once

#include "core/archive.h"

#include <windows.h>

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

// Runs one long core operation (compress / extract / test) on a worker thread.
// The core reports progress through its callback on that thread; the latest
// snapshot is kept here for the window to poll.
class JobRunner {
public:
    using Work = std::function<vyra::OperationResult(const vyra::ProgressCallback &)>;

    explicit JobRunner(Work work);
    ~JobRunner();
    JobRunner(const JobRunner &) = delete;
    JobRunner &operator=(const JobRunner &) = delete;

    void start();
    void cancel() { m_cancel = true; }
    bool isCancelRequested() const { return m_cancel; }

    // Signalled when the work has ended (manual-reset event).
    HANDLE finishedEvent() const { return m_finished; }
    bool isFinished() const { return WaitForSingleObject(m_finished, 0) == WAIT_OBJECT_0; }

    vyra::Progress latest() const;
    // Valid once finished.
    bool succeeded() const { return m_ok; }
    bool cancelled() const { return m_cancelled; }
    const std::wstring &error() const { return m_error; }
    const vyra::OperationResult &result() const { return m_result; }

private:
    Work m_work;
    std::thread m_thread;
    HANDLE m_finished = nullptr;
    std::atomic<bool> m_cancel{false};
    mutable std::mutex m_mutex;
    vyra::Progress m_progress;
    vyra::OperationResult m_result;
    bool m_ok = false;
    bool m_cancelled = false;
    std::wstring m_error;
};

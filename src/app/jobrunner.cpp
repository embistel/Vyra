#include "app/jobrunner.h"

#include "app/text.h"

JobRunner::JobRunner(Work work) : m_work(std::move(work)), m_finished(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}

JobRunner::~JobRunner()
{
    if (m_thread.joinable()) {
        m_cancel = true;
        m_thread.join();
    }
    CloseHandle(m_finished);
}

void JobRunner::start()
{
    m_thread = std::thread([this] {
        auto callback = [this](const vyra::Progress &p) {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_progress = p;
            }
            return !m_cancel.load();
        };
        try {
            vyra::OperationResult r = m_work(callback);
            std::lock_guard<std::mutex> lock(m_mutex);
            m_result = std::move(r);
            m_ok = true;
        } catch (const vyra::Cancelled &) {
            m_cancelled = true;
        } catch (const std::exception &e) {
            m_error = Text::widen(e.what());
        }
        SetEvent(m_finished);
    });
}

vyra::Progress JobRunner::latest() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_progress;
}

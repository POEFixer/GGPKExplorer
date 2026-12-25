#include "AsyncTaskRunner.h"

namespace GGPKExp {

AsyncTaskRunner::AsyncTaskRunner(size_t threadCount) {
    for (size_t i = 0; i < threadCount; ++i)
        m_workers.emplace_back(&AsyncTaskRunner::WorkerLoop, this);
}

AsyncTaskRunner::~AsyncTaskRunner() {
    {
        std::lock_guard lock(m_mutex);
        m_shutdown = true;
    }
    m_cv.notify_all();
    for (auto& w : m_workers) {
        if (w.joinable()) w.join();
    }
}

void AsyncTaskRunner::Enqueue(std::function<void()> work) {
    {
        std::lock_guard lock(m_mutex);
        m_tasks.push(std::move(work));
    }
    m_cv.notify_one();
}

void AsyncTaskRunner::WorkerLoop() {
    while (true) {
        std::function<void()> task;
        {
            std::unique_lock lock(m_mutex);
            m_cv.wait(lock, [this] { return m_shutdown || !m_tasks.empty(); });
            if (m_shutdown && m_tasks.empty()) return;
            task = std::move(m_tasks.front());
            m_tasks.pop();
        }
        task();
    }
}

} // namespace GGPKExp

#pragma once
#include "Result.h"
#include <atomic>
#include <condition_variable>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace GGPKExp {

/// Runs tasks on a few threads. A task gets the runner's stop flag, set once when the runner is
/// destroyed (which waits for every task, the queued ones too); a task that must stop on its own
/// captures a flag of its own.
class AsyncTaskRunner {
public:
    explicit AsyncTaskRunner(size_t threadCount = 2);
    ~AsyncTaskRunner();

    AsyncTaskRunner(const AsyncTaskRunner&) = delete;
    AsyncTaskRunner& operator=(const AsyncTaskRunner&) = delete;

    /// The task's result; an exception it throws becomes a failed one.
    template <typename T>
    std::future<Result<T>> Submit(std::function<Result<T>(const std::atomic<bool>& stop)> task) {
        auto promise = std::make_shared<std::promise<Result<T>>>();
        auto future = promise->get_future();
        Enqueue([task = std::move(task), promise, this]() {
            Result<T> result;
            try {
                result = task(m_shutdown);
            } catch (const std::exception& e) {
                result = Result<T>::Fail(std::string("Exception: ") + e.what());
            } catch (...) {
                result = Result<T>::Fail("Unknown exception");
            }
            promise->set_value(std::move(result));
        });
        return future;
    }

private:
    void Enqueue(std::function<void()> work);
    void WorkerLoop();

    std::vector<std::thread> m_workers;
    std::queue<std::function<void()>> m_tasks;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::atomic<bool> m_shutdown{false};
};

} // namespace GGPKExp

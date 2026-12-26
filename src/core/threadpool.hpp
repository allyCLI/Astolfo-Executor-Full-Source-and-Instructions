#pragma once

#include <condition_variable>
#include <functional>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

// A fixed-size worker pool for the module's blocking background work.
//
// Yielding::YieldExecution and task_scheduler::RequestExecution used to spawn a
// detached std::thread per call. A script suite that yields in a loop (sUNC
// runs thousands of HTTP/file yields) then accumulated threads faster than they
// exited, and the client itself started failing to create threads for its own
// callbacks ("Not enough resources to create a thread for callback execution").
// The pool keeps a small, bounded set of workers alive and queues the work.
namespace util
{
class WorkerPool
{
public:
    static WorkerPool& Instance()
    {
        static WorkerPool pool;
        return pool;
    }

    void Submit(std::function<void()> task)
    {
        if (!task)
            return;

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_tasks.push(std::move(task));
        }
        m_cv.notify_one();
    }

    WorkerPool(const WorkerPool&) = delete;
    WorkerPool& operator=(const WorkerPool&) = delete;

private:
    WorkerPool()
    {
        unsigned count = std::thread::hardware_concurrency();
        if (count < 4)
            count = 4;
        if (count > 16)
            count = 16;

        m_workers.reserve(count);
        for (unsigned i = 0; i < count; ++i)
            m_workers.emplace_back([this]() { Run(); });
    }

    // The pool is a function-local static that lives for the process lifetime;
    // the destructor only runs during static teardown, where joining is moot.
    ~WorkerPool()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stopping = true;
        }
        m_cv.notify_all();
        for (std::thread& worker : m_workers)
        {
            if (worker.joinable())
                worker.detach();
        }
    }

    void Run()
    {
        for (;;)
        {
            std::function<void()> task;
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_cv.wait(lock, [this]() { return m_stopping || !m_tasks.empty(); });
                if (m_stopping && m_tasks.empty())
                    return;
                task = std::move(m_tasks.front());
                m_tasks.pop();
            }

            // A task that throws must not take the worker down with it.
            try
            {
                task();
            }
            catch (...)
            {
            }
        }
    }

    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::queue<std::function<void()>> m_tasks;
    std::vector<std::thread> m_workers;
    bool m_stopping = false;
};
} // namespace util

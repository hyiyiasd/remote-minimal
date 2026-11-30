#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

using ThreadWorker = std::function<void()>;

class EdoyunThreadPool
{
public:
    explicit EdoyunThreadPool(std::size_t count = 4);
    ~EdoyunThreadPool();

    bool Invoke();
    bool DispatchWorker(ThreadWorker job);
    void Stop();

private:
    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<ThreadWorker> jobs_;
    std::vector<std::thread> threads_;

    bool stopped_ = false;
    std::size_t count_;
};
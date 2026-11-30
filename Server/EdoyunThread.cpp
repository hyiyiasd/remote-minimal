#include "EdoyunThread.h"

#include <windows.h>
#include <utility>

EdoyunThreadPool::EdoyunThreadPool(std::size_t count)
    : count_(count)
{
}

EdoyunThreadPool::~EdoyunThreadPool()
{
    Stop();
}

bool EdoyunThreadPool::Invoke()//启动线程池，一次性创建 count_ 个常驻后台工作线程，让它们不断从任务队列 jobs_ 里领任务执行
{
    try {
        for (std::size_t i = 0; i < count_; ++i) {
            threads_.emplace_back([this] {
                for (;;) {
                    ThreadWorker job;
                    {
                        std::unique_lock<std::mutex> lock(mutex_);
                        ready_.wait(lock, [this] {
                            return stopped_ || !jobs_.empty();
                            });

                        if (jobs_.empty()) {
                            return;
                        }

                        job = std::move(jobs_.front());
                        jobs_.pop_front();
                    }

                    try {
                        job();//就是真正执行具体工作的地方
                    }
                    catch (...) {
                        ::OutputDebugStringW(L"Business job failed\n");
                    }
                }
            });
        }
    }
    catch (...) {
        Stop();
        return false;
    }

    return true;
}


bool EdoyunThreadPool::DispatchWorker(ThreadWorker job)//DispatchWorker 负责往队列放活，Invoke 里的线程负责从队列取活，两者合起来就是一个标准的生产者—消费者模型。
{
    {
        std::lock_guard<std::mutex> lock(mutex_);

        if (stopped_ || jobs_.size() >= 64) {
            return false;
        }

        jobs_.push_back(std::move(job));
    }

    ready_.notify_one();
    return true;
}

void EdoyunThreadPool::Stop()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopped_ = true;
    }

    ready_.notify_all();

    for (std::thread& thread : threads_) {
        if (thread.joinable()) {
            thread.join();
        }
    }

    threads_.clear();
}
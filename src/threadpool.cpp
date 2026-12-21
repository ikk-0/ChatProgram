#include "threadpool.h"
#include <utility>

ThreadPool::ThreadPool(size_t threads) :running(true)
{
    for(size_t i=0;i<threads;i++)
    {
        workers.emplace_back([this]{workerLoop();});
    }
}

ThreadPool::~ThreadPool()
{
    stop();
}

bool ThreadPool::submit(std::function<void()> task)
{
    {
        std::lock_guard<std::mutex> lock(queue_mutex);
        if(!running.load()){
            return false;
        }
        tasks.push(std::move(task));
    }
    condition.notify_one();// 唤醒一个空闲线程来工作
    return true;
}

void ThreadPool::stop()
{
    {
        std::lock_guard<std::mutex> lock(queue_mutex);
        if(!running.exchange(false)){
            return;
        }
    }
    condition.notify_all();

    // 等待线程结束并回收资源
    for(auto& worker : workers)
    {
        if(worker.joinable()) // 判断线程是否被join/detach
        {
            worker.join(); // 阻塞回收线程
        }
    }
}

void ThreadPool::workerLoop() {
    while (true) {
        std::function<void()> task;
 
        {
            std::unique_lock<std::mutex> lock(queue_mutex);
            // 等待任务到来，或者线程池停止
            condition.wait(lock, [this] {
                return !tasks.empty() || !running.load();
            });
            
            // 如果停止且没有任务，退出
            if (!running && tasks.empty()) {
                return;
            }
            
            // 取出任务
            task = std::move(tasks.front());
            tasks.pop();
        }
        
        // 执行任务（不持有锁）
        if (task) {
            task();
        }
    }
}
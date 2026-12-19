#include "serial_frame_dispatcher.h"

#include <utility>

namespace chat::receive
{
    std::shared_ptr<SerialFrameDispatcher> SerialFrameDispatcher::Create( 
        Post post,
        Handler handler,
        std::size_t maxPendingFrames)
    {
        return std::shared_ptr<SerialFrameDispatcher>
            (new SerialFrameDispatcher(std::move(post),std::move(handler),maxPendingFrames));
    }

    SerialFrameDispatcher::SerialFrameDispatcher(
        Post post,
        Handler handler,
        std::size_t maxPendingFrames)
        : post_(std::move(post)),
          handler_(std::move(handler)),
          maxPendingFrames_(maxPendingFrames) {}

    bool SerialFrameDispatcher::Push(chat::protocol::Frame &&frame)
    {
        // 兜底：跨线程任务必须持有 dispatcher 的强引用。
        // 如果对象不是由 shared_ptr 管理，说明生命周期设计错误，禁止投递。
        std::shared_ptr<SerialFrameDispatcher> self;
        try{
            self = shared_from_this();
        }catch (const std::bad_weak_ptr){
            return false;
        }

        bool shouldSchedule = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (closed_ || frames_.size() >= maxPendingFrames_)
            {
                return false;
            }
            frames_.push_back(std::move(frame));
            if (!workerScheduled_)
            {
                workerScheduled_ = true;
                shouldSchedule = true;
            }
        }

        if (!shouldSchedule)
            return true;

        // 任务持有 dispatcher 强引用，避免对象在排队期间被释放。
        const bool posted = post_([self = std::move(self)]{
            self->Drain();
        });
        if (!posted)
        {
            std::lock_guard<std::mutex> lock(mutex_);
            workerScheduled_ = false;
            return false;
        }
        return true;
    }

    void SerialFrameDispatcher::Drain()
    {
        while (1)
        {
            chat::protocol::Frame frame;
            {
                std::lock_guard<std::mutex> lock(mutex_); 
                if (closed_)
                {
                    frames_.clear();
                    workerScheduled_ = false;
                    idle_.notify_all();
                    return;
                }
                if (frames_.empty())
                {
                    // 这里必须在锁内清除 scheduled 标志，避免主线程恰好 push 后
                    // 发现标志仍为 true 而不提交新的 worker。
                    workerScheduled_ = false;
                    idle_.notify_all();
                    return;
                }
                frame = std::move(frames_.front());
                frames_.pop_front();
            }
            handler_(std::move(frame));
        }
    }

    void SerialFrameDispatcher::Close()
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            closed_ = true;
            frames_.clear();
        }
        idle_.notify_all();
    }

    void SerialFrameDispatcher::WaitForIdle()
    {   // 边界情况
        // 如果任务已提交，排入线程池但尚未开始执行，worker仍会在后续运行中执行 Drain()拿到任务，
        // 但此时主线程决定关闭连接（设置 closed_ = true，清空队列），worker刚拿到这个任务，
        // 看到 closed_ 就清除 workerScheduled_，进入Drain()后直接走关闭流程，因此这里不会永久等待。
        /* 即，在“任务已入池但未运行”的边界情况下：任务仍然会被 Worker 取走，但 Drain()
        看到 closed_ == true 后会立刻放弃业务处理、清理 workerScheduled_ 并退出；
        主线程必须通过 WaitForIdle() 等这个空跑任务结束，确认没有任何 Worker 还会碰
        这个连接，之后才能关闭 fd、释放连接资源。
        */
        std::unique_lock<std::mutex> lock(mutex_);
        //为防止虚假唤醒，需要循环处理，传 Lambda 的版本内部自动做`while` 循环，更安全、更简洁
        idle_.wait(lock,[this]{ return !workerScheduled_;}); 
    }

    std::size_t SerialFrameDispatcher::pendingCount() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return frames_.size();
    }

    bool SerialFrameDispatcher::closed() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return closed_;
    }

} // namespace chat::receive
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
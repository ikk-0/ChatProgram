#ifndef CHAT_SERIAL_FRAME_DISPATCHER_H
#define CHAT_SERIAL_FRAME_DISPATCHER_H

#include "frame_decoder.h"

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>

namespace chat::receive{
// 目标：同一连接严格串行，不同连接仍可由线程池并行。
// 这是一个过渡实现：后续 Session 重构时可以把相同语义封装进连接对象
class SerialFrameDispatcher final
    : public std::enable_shared_from_this<SerialFrameDispatcher>
/* std::enable_shared_from_this
调用方释放 `SerialFrameDispatcher`时，Lambda 捕获裸指针 this 会导致对象悬空（崩溃）
它能让一个已经被 std::shared_ptr 管理的对象，能在自己内部安全地“复制”出一个新的 shared_ptr 来延长自己的寿命
*/
{
public:
    using Handler = std::function<void(chat::protocol::Frame&&)>;
    using Post = std::function<bool(std::function<void()>)>;

    // 强制通过 shared_ptr 管理对象，保证 shared_from_this() 始终可用。
    static std::shared_ptr<SerialFrameDispatcher> Create(
        Post post,
        Handler handler,
        std::size_t maxPendingFrames = 64U);
    
    // 只能由 epoll 主线程调用。返回 false 表示队列已满或连接已关闭。
    bool Push(chat::protocol::Frame&& frame);

    // worker 执行入口。它循环处理该连接的全部待处理帧。
    void Drain();

    // 连接关闭时停止接收新帧并丢弃待处理帧。
    void Close();

    // 等待当前已提交的 worker 完全退出。
    // 必须在 Close() 后由 epoll 主线程调用，不能在 handler 内部调用。
    void WaitForIdle();

    std::size_t pendingCount() const;
    bool closed() const;

private:
    SerialFrameDispatcher(Post post,
                      Handler handler,
                      std::size_t maxPendingFrames);

    Post post_;
    Handler handler_;
    std::size_t maxPendingFrames_;

    mutable std::mutex mutex_;
    std::condition_variable idle_;
    std::deque<chat::protocol::Frame> frames_;
    bool workerScheduled_ = false;
    bool closed_ = false;
};

} // namespace chat:::recrive

#endif
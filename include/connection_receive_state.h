// 把“socket 读取结果 -> FrameDecoder -> 完整帧”这一段独立出来
#ifndef CHAT_CONNECTION_RECEIVE_STATE_H
#define CHAT_CONNECTION_RECEIVE_STATE_H

#include "frame_decoder.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace chat::receive{
    enum class ReceiveAction{
        Continue,
        RetryRead, // 重试读取
        WaitForMore,
        CloseConnection
    };
    
    // 连接级状态：一个 socket 对应一个实例，且只由 epoll 线程访问
    class ConnectionReceiveState {
    public:
        explicit ConnectionReceiveState(
            std::size_t maxBufferedBytes = chat::protocol::kMaxFrameSize * 2U,
            std::size_t maxPendingFrames = 64U);

        // 处理一次Recv的结果
        // >0 追加数据; =0 对端关闭 ; <0 传入error
        ReceiveAction ConsumeRecvResult(int recvBytes, int errorCode,
                                        const std::uint8_t* data,
                                        std::size_t dataLength);

        // 从 decoder 取出已到齐的帧，并校验入站 payload 长度。
        ReceiveAction DrainFrames();

        // 从队列中取出一个待处理帧。队列为空时返回 false。
        bool PopFrame(chat::protocol::Frame& frame);

        // 关闭连接时清理所有接收状态。
        void Reset() noexcept;

        std::size_t pendingFrameCount() const noexcept;
        bool fatal() const noexcept;

    private:
        chat::protocol::FrameDecoder decoder_;
        std::deque<chat::protocol::Frame> pendingFrames_;
        std::size_t maxPendingFrames_;
        bool fatal_ = false;
    };

} // namespace chat::receive

#endif
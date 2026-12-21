#include "connection_receive_state.h"

#include <cerrno>
#include <utility>

namespace chat::receive
{
    ConnectionReceiveState::ConnectionReceiveState(
        std::size_t maxBufferedBytes,
        std::size_t maxPendingFrams) 
        : maxPendingFrames_(maxPendingFrams),
          decoder_(maxBufferedBytes) {}

    ReceiveAction ConnectionReceiveState::ConsumeRecvResult(
        int recvBytes,
        int errorCode,
        const std::uint8_t *data,
        std::size_t dataLength)
    {
        if (fatal_)
        {
            return ReceiveAction::CloseConnection;
        }

        if (recvBytes > 0)
        {
            if (data == nullptr ||
                dataLength != static_cast<size_t>(recvBytes))
            {
                fatal_ = true;
                return ReceiveAction::CloseConnection;
            }

            if (decoder_.Append(data, dataLength) !=
                chat::protocol::AppendResult::Accepted)
            {
                fatal_ = true;
                return ReceiveAction::CloseConnection;
            }

            return ReceiveAction::Continue;
        }

        if (recvBytes == 0)
        {
            // 对端完成有序关闭。缓冲区残片不能继续保留。
            fatal_ = true;
            return ReceiveAction::CloseConnection;
        }

        if (errorCode == EINTR)
        {
            // 被信号打断不等于内核接收缓冲已经读空，调用方应重试 recv。
            return ReceiveAction::RetryRead;
        }
        if (errorCode == EAGAIN || errorCode == EWOULDBLOCK)
        {
            return ReceiveAction::WaitForMore;
        }

        //致命错误
        fatal_ = true;
        return ReceiveAction::CloseConnection;
    }
    
    ReceiveAction ConnectionReceiveState::DrainFrames()
    {
        if(fatal_ == true) return ReceiveAction::CloseConnection;

        while (1)
        {
            chat::protocol::Frame frame;
            auto result = decoder_.Next(frame);

            if(result == chat::protocol::FrameDecodeResult::NeedMore){
                return ReceiveAction::WaitForMore;
            }

            if(result == chat::protocol::FrameDecodeResult::FatalError){
                fatal_ = true;
                return ReceiveAction::CloseConnection;
            }

            const MsgType type = static_cast<MsgType>(frame.type);

            // 已知固定消息长度错误、未知入站类型和不应由客户端发送的响应类型，都按协议错误处理，避免把未校验数据送入业务层
            if(!chat::protocol::IsValidInboundPayloadLength(type,frame.payload.size())){
                fatal_ = true;
                return ReceiveAction::CloseConnection;
            }

            if(pendingFrames_.size() >= maxPendingFrames_){
                fatal_ = true;
                return ReceiveAction::CloseConnection; 
            }
            pendingFrames_.push_back(std::move(frame));
        }
    }

    bool ConnectionReceiveState::PopFrame(chat::protocol::Frame& frame){
        if(pendingFrames_.empty()) return false;
        frame = std::move(pendingFrames_.front());
        pendingFrames_.pop_front();
        return true;
    }

    void ConnectionReceiveState::Reset() noexcept{
        decoder_.Reset();
        pendingFrames_.clear();
        fatal_ = false;
    }

    std::size_t ConnectionReceiveState::pendingFrameCount() const noexcept{
        return pendingFrames_.size();
    }

    bool ConnectionReceiveState::fatal() const noexcept{
        return fatal_;
    }
} // namespace chat::receive
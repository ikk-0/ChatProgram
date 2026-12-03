#include <cstring>
#include <new>
#include "frame_decoder.h"

namespace chat::protocol{
    FrameDecoder::FrameDecoder(std::size_t maxBufferedBytes)
        : maxBufferedBytes_(maxBufferedBytes){}
    
    AppendResult FrameDecoder::Append(const std::uint8_t* data,std::size_t len)
    {
        if(error_ != FrameDecodeError::None)
            return AppendResult::FatalError;
        if(data == nullptr && len != 0U)
        {
            error_ = FrameDecodeError::InvalidArgument;
            return AppendResult::FatalError;
        }
        if(len == 0U)
            return AppendResult::Accepted;

        CompactReadPrefix();

        if(buffer_.size() > maxBufferedBytes_ || 
            len > maxBufferedBytes_ - buffer_.size()){
            /*在 C++ 里，size_t 是无符号整数。如果传进来的 len 是个极其巨大（或者被黑客构造的垃圾值）的数字，比如
            SIZE_MAX，加上 buffer_.size() 之后，会产生溢出，变成一个非常小的数字。此时，buffer_.size() + len 
            反而小于 maxBufferedBytes_，判断就会放行，导致后续内存分配直接崩溃。*/
            error_ = FrameDecodeError::BufferLimitExceeded;
            return AppendResult::FatalError;
        }
        
        try{
            buffer_.insert(buffer_.end(),data,data+len);//buffer_.end()（插入位置);data（数据起始指针）;data + len（数据结束指针）
        }catch(const std::bad_alloc&){
            /* 虽然 vector 内部有扩容机制，但如果你要插入的数据量很大（比如 1MB），或者服务器
            当前内存已经极度紧张，insert 内部向操作系统申请新内存时，可能会失败。
            失败时，C++ 标准库会抛出 std::bad_alloc 异常*/
            error_ = FrameDecodeError::AllocationFailure;
            return AppendResult::FatalError;
        }

        return AppendResult::Accepted;
    } 

    FrameDecodeResult FrameDecoder::Next(Frame& frame)
    {
        if(error_ != FrameDecodeError::None)
            return FrameDecodeResult::FatalError;

        const std::size_t available = buffer_.size() - readPos_; //available 当前缓冲区里，还没有被处理过的、真正有效的字节数
        if(available < kLengthFieldSize){
            return FrameDecodeResult::NeedMore;
        }

        // 这里已有 4 个可读字节，因此可以安全调用未对齐长度读取
        const std::uint32_t totalLen = ReadUnalignedNetwork32(buffer_.data() + readPos_);
        if(totalLen < kMinTotalLen || totalLen > kMaxTotalLen)
        {
            error_ = FrameDecodeError::InvalidTotalLength;
            return FrameDecodeResult::FatalError;
        }

        const std::size_t frameSize = 
            kLengthFieldSize + static_cast<std::size_t>(totalLen);
        if(frameSize > available)
            return FrameDecodeResult::NeedMore;

        const std::size_t payloadSize = 
            static_cast<std::size_t>(totalLen) - kMessageTypeSize;
        frame.type = buffer_[readPos_ + kLengthFieldSize]; //获取消息类型
        
        try{
            frame.payload.resize(payloadSize); // vector resize() 动态调整容器大小，分配足够的内存，确保后续memcpy拷贝不会缓冲区溢出
        }
        catch(const std::bad_alloc&){
            error_ = FrameDecodeError::AllocationFailure;
            return FrameDecodeResult::FatalError;
        }

        if(payloadSize != 0U)
        {
            std::memcpy(frame.payload.data(),
                buffer_.data() + readPos_ + kLengthFieldSize + kMessageTypeSize,
                payloadSize);
        }

        // 移动到下一个读取位置（下一个新消息的起始位置）
        readPos_ += frameSize;
        if(readPos_ == buffer_.size())
        {
            buffer_.clear(); // vector 的 clear() 函数用于删除容器中所有元素，将 size() 置为 0，但通常不释放底层内存，capacity 保持不变
            readPos_ = 0;
        }
        return FrameDecodeResult::FrameReady;
    }

    FrameDecodeError FrameDecoder::error()const noexcept{
        return error_;
    }

    std::size_t FrameDecoder::bufferedBytes() const noexcept{
        return buffer_.size() - readPos_;
    }

    void FrameDecoder::Reset() noexcept
    {
        buffer_.clear();
        readPos_ = 0;
        error_ = FrameDecodeError::None;
    }

    void FrameDecoder::CompactReadPrefix()
    {
        if(readPos_ == 0U)
            return;
        if(readPos_ == buffer_.size()){
            buffer_.clear();
        }else{
            buffer_.erase(buffer_.begin(),
                buffer_.begin() + static_cast<std::ptrdiff_t>(readPos_));
            /*vector::erase 删除容器中元素，会触发后续数据的内存搬移，复杂度是 O(n)，
            极其耗性能。这里在 CompactReadPrefix 里使用，是因为它执行的频率极低*/
        }
        readPos_ = 0; 
    }
}// namespace chat::protocol
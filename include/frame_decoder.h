/*分帧解码器，解析消息头，分析消息类型，若消息体完整接收，就把消息体存进
frame结构体中的容器中。解决 TCP 流式传输的边界问题*/
#ifndef CHAT_FRAME_DECODER_H
#define CHAT_FRAME_DECODER_H

#include <cstddef>
#include <cstdint>
#include <vector>
#include "protocol.h"

namespace chat::protocol{
    enum class FrameDecodeResult{
        NeedMore,
        FrameReady,
        FatalError // 致命错误，协议违规
    };

    enum class FrameDecodeError{
        None,                // 没有错误，解析正常
        InvalidArgument,     // 参数非法
        InvalidTotalLength,  // totalLen 本身值非法
        BufferLimitExceeded, // 超出缓冲区上限
        AllocationFailure    // 内存分配失败
    };

    enum class AppendResult{
        Accepted,
        FatalError
    };

    struct Frame{
        // 使用原始类型字节，解码器不依赖具体业务枚举。
        std::uint8_t type = 0; // 消息类型
        std::vector<std::uint8_t> payload;
    };

    // 单连接帧解码器。实例不线程安全，应只由一个网络事件线程访问
    // 让 FrameDecoder 在 epoll 主线程读取和解析，避免为了线程安全加锁影响性能
    class FrameDecoder{
    public:
        // 默认允许保存两个最大帧的待处理字节，避免异常输入无限增长
        explicit FrameDecoder(std::size_t maxBufferedBytes = kMaxFrameSize * 2U); //explicit 禁止隐式类型转换
        /* 为什么要默认允许两个最大帧（kMaxFrameSize * 2U）?
        在网络编程中，FrameDecoder 内部会维护一个接收缓冲区buffer。每次 recv 收到的数据，
        都会先追加到这个 buffer 的尾部，然后再慢慢切包。
        如果不对这个 buffer 的大小做限制，会引发灾难：假设黑客或者一个出 Bug 的客户端，疯
        狂地给你发数据，但故意不发完整（比如只发 3 个字节，永远不满足你前 4 字节的包头解析）
        程序就会一直 buffer.push_back(...)，导致这个 buffer 无限膨胀，直到把你的服务器内存撑爆
        为了防止这种恶意半包攻击，FrameDecoder必须设置一个“天花板”。那为什么是 2 倍（kMaxFrameSize * 2U）？
        kMaxFrameSize 是一个完整合法消息的最大尺寸。因为 TCP 是流式的，现在的 buffer 里可
        能已经攒了 1 个完整的包（等待被切走），此时网络又进来了 0.9 个新包的数据。
        所以，缓冲区里最多同时存在接近 2 个完整包的数据量。设为 2 倍，既给了足够的内存冗余让
        正常业务顺利运转，又能在一个包都切不出来时（说明对方在攻击或协议严重错乱）立刻拦截
        */

        // 追加新收到的字节；不要求 data 正好包含完整帧。
        AppendResult Append(const std::uint8_t* data,std::size_t len);

        // 每调用一次最多取出一帧，调用方应循环到 NeedMore
        FrameDecodeResult Next(Frame& frame);

        FrameDecodeError error() const noexcept;
        std::size_t bufferedBytes() const noexcept;

        // 连接关闭或复用连接对象前清空所有状态
        void Reset() noexcept;

    private:
        void CompactReadPrefix();
        /* 使用readPos_ 往后挪动相应字节数，然后读取并解析数据
        痛点：如果不移动数据，buffer_ 会越来越长。比如你接收了 10 个包，readPos_ 指向了 1000 字节处，前面的 1000 字
        节其实已经是无用的“历史垃圾”了，但依然占着内存。
        作用：CompactReadPrefix()（压缩读取前缀）就是一个内存整理函数。它的逻辑是：发现 readPos_ 已经很大了（比如超过
        了一半），就把后面还没读的有效数据，整体拷贝到 buffer_ 的头部，并把 readPos_ 归零。 这样既复用又节省了内存
        */

        std::vector<std::uint8_t> buffer_;
        std::size_t readPos_ = 0; // 逻辑读指针
        /* 为什么不用 erase 删除已读数据？    
        在过去，很多人会写 buffer_.erase(buffer_.begin(), buffer_.begin() + frame_size)。但是！vector::erase 会
        导致后面的所有数据向前挪动，这是 O(n) 的时间复杂度，在网络高并发下极其耗性能。
        readPos_ 是一个“逻辑读指针”。每当解码器从 buffer_ 里取走一个完整包，它不移动数据，只是把 readPos_ 往后挪动相
        应的字节数。这样，下一帧的解析直接从 buffer_[readPos_] 开始看，完全不需要移动内存数据，性能直接从 O(n) 降到 O(1)
        */
        std::size_t maxBufferedBytes_; // 缓冲区容纳的最大内存值

        FrameDecodeError error_ = FrameDecodeError::None;
    };
}// namespace chat::protocol

#endif
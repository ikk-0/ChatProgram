#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <cstddef> //提供一些常用的常量、宏、类型和函数
#include <cstdint> //提供固定大小的整数类型，专门用于网络通信
#include <cstring> //提供内存操作函数 memset

// 帧格式与边界规则
// 线上格式：[4 字节 totalLen][1 字节消息类型][payload]
// totalLen 包含消息类型字节，不包含前面的 4 字节长度字段。
namespace chat
{
    namespace protocol
    {
        inline constexpr std::size_t kLengthFieldSize = sizeof(std::uint32_t);
        inline constexpr std::size_t kMessageTypeSize = sizeof(std::uint8_t);
        inline constexpr std::size_t kMaxPayloadSize = 64U * 1024U;
        /*
        1.constexpr（编译期常量）
        含义：告诉编译器，这个值在编译代码的时候就已经确定了，而不是等到程序运行的时候才去算。
        2.inline
        在 C++ 中，如果在头文件（`.h`）里定义了一个变量（或函数），然后这个头文件被多个 `.cpp` 文件 `#include`，
        链接时就会报错：**“重复定义（Multiple Definition）”**。因为每个 `.cpp` 都会生成一份该变量的副本。
        在变量前面加 `inline`，意思是告诉链接器：“这个变量在多个文件里出现没关系，它们全都是同一个实体，你随便挑一个保留就行。”
        3. 64 → int 类型（有符号）
        64U → unsigned int 无符号整型
        U 是字面量后缀：unsigned，无符号整数字面量
        */

        // 最小合法帧只有 1 字节消息类型，payload 可以为 0
        inline constexpr std::uint32_t kMinTotalLen =
            static_cast<std::uint32_t>(kMessageTypeSize);
        /* 变量 `kMinTotalLen` 的类型必须和协议里的 totalLen 字段类型保持一致：uint32_t，所以使用static_cast
        `static_cast<T>(val)` 是 C++ 的**静态类型转换**（编译期转换，最常用、推荐的强转，替代 C 风格 `(uint32_t)xxx`）
        特点：
        - 编译时做类型检查，**安全程度高于 C 强制转换**
        - 适合：基础数值类型转换、父子类指针转换
        - 不能去掉 `const`、不能随便转无关类型（这个是和 `reinterpret_cast` 最大区别）
        */

        // totalLen = 消息类型 + payload(负荷，真正的业务数据。即消息体)，因此最大值是 1 + 64 KiB
        inline constexpr std::uint32_t kMaxTotalLen =
            kMinTotalLen + static_cast<std::uint32_t>(kMaxPayloadSize);

        // 完整线上帧 = 4 字节长度字段 + totalLen
        inline constexpr std::size_t kMaxFrameSize =
            kLengthFieldSize + static_cast<std::size_t>(kMaxTotalLen);

        // 枚举类，线上帧的三种状态：合理/太大/太小
        enum class FramelengthStatus
        {
            Vaild,
            TooSmall,
            TooLarge
        };

        inline FramelengthStatus ValidateTotalLength(std::uint32_t totalLen) noexcept
        {
            if (totalLen > kMaxTotalLen)
                return FramelengthStatus::TooLarge;
            if (totalLen < kMinTotalLen)
                return FramelengthStatus::TooSmall;
            return FramelengthStatus::Vaild;
        }
        /* noexcept  向编译器保证，在执行过程中绝对不会抛出任何异常（Exception）
        加上 noexcept 有什么好处？
        1.性能优化：如果编译器知道这个函数不会抛异常，它就不需要生成额外的栈展开（Stack Unwinding）代码，不需要去准备
        异常捕获的上下文。这让函数调用的开销降到极低。
        2.对标准库容器友好：比如 std::vector 在扩容时，如果元素类型有 noexcept 的移动构造函数，它就会采用极快的“内存拷贝”；
        如果没有，为了保证异常安全，它只能采用慢速的“逐个拷贝”。
        3.后果很严重：如果你写了 noexcept，但函数内部居然抛了异常（比如你在里面 new 了一块内存结果失败了），程序会直接触发
        std::terminate() 导致程序闪退（Crash），连 catch 都接不住。
        */

        // 在不依赖平台 htonl 的情况下完成 32 位字节序转换。
        inline std::uint32_t HostToNetwork32(std::uint32_t value) noexcept
        {
            return ((value & 0x000000FFU) << 24U) |
                   ((value & 0x0000FF00U) << 8U) |
                   ((value & 0x00FF0000U) >> 8U) |
                   ((value & 0xFF000000U) >> 24U);
        }

        // 反过来转换的做法也是一样
        inline std::uint32_t NetworkToHost32(std::uint32_t value) noexcept
        {
            return HostToNetwork32(value);
        }

        // TCP 接收缓冲中的 uint32_t 可能未对齐，禁止执行 *(uint32_t*)data。
        // 从 4 个零散的 uint8_t 字节里，拼出一个完整的 32 位长度数字（解决未对齐和字节序问题）
        // 很多 CPU（ARM、老 MIPS 等）原生只支持从「4 的倍数地址」一次性读取 4 字节 int；这个就是对齐访问。
        inline std::uint32_t ReadUnalignedNetwork32(const std::uint8_t *data) noexcept
        {
            return (static_cast<std::uint32_t>(data[0]) << 24U) |
                   (static_cast<std::uint32_t>(data[1]) << 16U) |
                   (static_cast<std::uint32_t>(data[2]) << 8U) |
                   static_cast<std::uint32_t>(data[3]);
        }
        /*
        把 8 位的字节提升成 32 位无符号整数，提升之后，高 24 位全部填充 0。
        所以：提升完之后，值本身就只有低 8 位有效，高位全 0，不需要额外 & 0xFF。

        data[1] 在底层 C++ 编译后，等价于 *(data + 1)。
        data 是一个指向 uint8_t 的指针，指针移动 1 步，地址就往后挪 1 个字节。
        所以：data[0] 指向起始地址（第 1 个字节）,data[1] 指向起始地址 + 1（第 2 个字节）
        */

        // 把一个 32 位长度数字，按网络大端标准，拆成 4 个零散的 uint8_t 写进内存（解决未对齐和字节序问题）。
        inline void WriteUnalignedNetwork32(std::uint8_t *data, std::uint32_t value) noexcept
        {
            data[0] = static_cast<std::uint8_t>((value >> 24U) & 0xFFU);
            data[1] = static_cast<std::uint8_t>((value >> 16U) & 0xFFU);
            data[2] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
            data[3] = static_cast<std::uint8_t>(value & 0xFFU);
        }
        /*
        目前协议是：[4 字节 totalLen][1 字节消息类型][payload]。所以这个函数是将totalLen(1+payloadSize）写进包头.
        并且是将这个数字(totalLen)拆成最小操作单位（一个字节，确保对齐，避开了 4 字节对齐的硬件限制），写进发送缓冲区。data[1]取下标，其实就是指针移动，完成这个四个字节的顺序写入?
        */
    }

    // 消息类型定义
    enum MsgType : uint8_t
    {
        MSG_LOGIN_REQ = 0x01,      // 登录请求
        MSG_LOGIN_RESP = 0x02,     // 登录响应
        MSG_REGISTER_REQ = 0x03,   // 注册请求
        MSG_REGISTER_RESP = 0x04,  // 注册响应
        MSG_CHAT = 0x05,           // 聊天消息（群聊/保留）
        MSG_HEARTBEAT = 0x06,      // 心跳包
        MSG_USER_LIST = 0x10,      // 用户列表同步
        MSG_ONLINE_NOTIFY = 0x11,  // 用户上线通知
        MSG_OFFLINE_NOTIFY = 0x12, // 用户下线通知
        MSG_PRIVATE_CHAT = 0x13    // 私聊消息
    };

    // 登录请求包体
    struct LoginRequest
    {
        char username[32];
        char password[32];

        LoginRequest()
        {
            memset(username, 0, sizeof(username));
            memset(password, 0, sizeof(password));
            /*
            memset(目标内存, 填充值, 字节数)
            这里是把一块内存全部填成 0，也就是清零。
            把固定长度的数组清零，是为了让服务器能准确知道你的字符串在哪里结束，同时防止你发送内存里的脏数据或隐私信息
            */
        }
    };

    // 登录响应包体
    struct LoginResponse
    {
        int result; // 0:成功, 1:密码错误, 2:用户不存在, 3:已在线
        char message[64];

        LoginResponse() : result(0)
        {
            memset(message, 0, sizeof(message));
        }
    };

    // 注册请求包体
    struct RegisterRequest
    {
        char username[32];
        char password[32];
        char nickname[32];

        RegisterRequest()
        {
            memset(username, 0, sizeof(username));
            memset(password, 0, sizeof(password));
            memset(nickname, 0, sizeof(nickname));
        }
    };

    // 注册响应包体
    struct RegisterResponse
    {
        int result; // 0:成功, 1:用户名已存在, 2:其他错误
        char message[64];

        RegisterResponse() : result(0)
        {
            memset(message, 0, sizeof(message));
        }
    };

    // 用户信息结构体
    struct UserInfo
    {
        char username[32];
        char nickname[32];
        int status; // 0:离线, 1:在线

        UserInfo() : status(0)
        {
            memset(username, 0, sizeof(username));
            memset(nickname, 0, sizeof(nickname));
        }
    };

    // 私聊消息结构体
    struct PrivateChat
    {
        char from_user[32];
        char to_user[32];
        char content[1024];

        PrivateChat()
        {
            memset(from_user, 0, sizeof(from_user));
            memset(to_user, 0, sizeof(to_user));
            memset(content, 0, sizeof(content));
        }
    };

    namespace protocol {
        // 当前协议是直接传输结构体的内存布局，所以先用常量和 static_assert 冻结 跨平台内存布局（ABI)
        // 这不能替代后续显式 encode/decode（发送时打包/接收时拆包），但能防止编译器布局变化悄悄破坏协议
        /* 编译器布局变化悄悄破坏协议: 
        1.内存对齐（Padding）:编译器为了 CPU 读取快，可能会在 int code（4字节）后面偷偷塞 4 个空字节，然后再接 char token。
        在 Windows 下可能是 68，在 Linux 下可能是 68，在 ARM 单片机下可能又是另一个数。
        2.编译器差异:今天你用 GCC 编译，明天用 MSVC 编译，或者加了一个 #pragma pack(1)，整个结构体的大小就会变
        */
        inline constexpr std::size_t kLoginRequestPayloadSize = 64U; //结构体字段累加结果
        inline constexpr std::size_t kRegisterRequestPayloadSize = 96U;
        inline constexpr std::size_t kPrivateChatPayloadSize = 1088U; ///包含了大量预留字段
        inline constexpr std::size_t kLoginResponsePayloadSize = 68U;
        inline constexpr std::size_t kRegisterResponsePayloadSize = 68U;
        inline constexpr std::size_t kUserInfoPayloadSize = 68U;

        // 校验客户端发往服务端的消息大小是否合法
        inline bool IsValidInboundPayloadLength(MsgType type,std::size_t payloadSize) noexcept
        {
            switch(type)
            {
                case MSG_LOGIN_REQ:
                    return payloadSize == kLoginRequestPayloadSize;
                case MSG_REGISTER_REQ:
                    return payloadSize == kRegisterRequestPayloadSize;
                case MSG_PRIVATE_CHAT:
                    return payloadSize == kPrivateChatPayloadSize;
                case MSG_CHAT:
                    return payloadSize > 0U && payloadSize <= kMaxPayloadSize;
                case MSG_HEARTBEAT:
                    // 当前先约定无 payload；如果以后需要时间戳或序号，再升级协议版本。
                    return payloadSize == 0U;
                default:
                    // 登录响应、注册响应、用户列表和通知类消息不应该是客户端发往服务器。
                    return false;

            }
        }
    }//nameplace chat::protocol

    static_assert(sizeof(LoginRequest) == chat::protocol::kLoginRequestPayloadSize,
              "LoginRequest wire size changed");
    static_assert(sizeof(RegisterRequest) == chat::protocol::kRegisterRequestPayloadSize,
                "RegisterRequest wire size changed");
    static_assert(sizeof(PrivateChat) == chat::protocol::kPrivateChatPayloadSize,
                "PrivateChat wire size changed");
    static_assert(sizeof(LoginResponse) == chat::protocol::kLoginResponsePayloadSize,
                "LoginResponse wire size changed");
    static_assert(sizeof(RegisterResponse) == chat::protocol::kRegisterResponsePayloadSize,
                "RegisterResponse wire size changed");
    static_assert(sizeof(UserInfo) == chat::protocol::kUserInfoPayloadSize,
                "UserInfo wire size changed");
    /* static_assert
    是 C++11 引入的一种编译时断言机制，用于在编译阶段检查某些条件是否成立。如果条件不满足，编译器会
    报错并输出指定的错误信息。这对于捕获潜在问题、验证模板参数或其他编译时逻辑非常有用
    这是编译阶段检查结构体的大小。如果哪天给结构体加了个字段，导致大小变了，编译器直接报错，代码根本编译不过去
    */
}

#endif
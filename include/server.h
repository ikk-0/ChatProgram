#ifndef SERVER_H
#define SERVER_H

#include <iostream>
#include <string>
#include <cstring>
#include <cstdlib>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/epoll.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <map>
#include <memory>
#include <vector>
#include <atomic>
#include <unordered_map>
#include <mutex>

#include "protocol.h"
#include "connection_receive_state.h"
#include "serial_frame_dispatcher.h"

extern std::atomic<bool> g_stop_requested;

class DataBase;
class ThreadPool;

class TcpServer
{
private:
    int port_;
    std::string ip_;
    int listen_fd; // sfd
    int epfd_;
    bool is_running;

    struct ConnectionRuntime {
        std::unique_ptr<chat::receive::ConnectionReceiveState> receive;
        // 必须通过 SerialFrameDispatcher::Create() 创建，禁止栈对象或裸 new
        std::shared_ptr<chat::receive::SerialFrameDispatcher> dispatcher;
        // 主线程关闭连接时写，worker 回调入口读取。
        std::atomic<bool> closing{false};
    };

    // 只允许 epoll 主线程创建、读取、删除该映射
    // worker 只能拿到 shared_ptr 和已经复制好的 Frame，不直接操作这个 map
    std::unordered_map<int,std::shared_ptr<ConnectionRuntime>> m_connections;

    std::unique_ptr<DataBase> m_db;       // 数据库对象
    std::unique_ptr<ThreadPool> m_threadPool;   // 线程池
    
    // 在线用户表（多线程需要加锁保护）
    std::mutex m_userMutex;                     // 保护在线用户表的锁
    std::map<int,std::string> m_clientUsers;   // 快速查找 fd -> 用户名
    std::map<std::string,int> m_userfds;       // 快速查找 用户名 -> fd

public:
    TcpServer(const std::string &ip, int port);
    ~TcpServer();

    bool Init();
    bool InitDatabase();
    bool StartListen();
    bool Run();
    void Stop();

private:
    int CreateSocket();
    bool BindInfo();

    void HandleClientInfo(int fd);
    bool HandleNewConnection();
    void RemoveClient(int fd);

    std::shared_ptr<ConnectionRuntime> FindOrCreateConnection(int fd);
    std::shared_ptr<ConnectionRuntime> FindConnection(int fd);
    void DispatchFrame(int fd, std::shared_ptr<ConnectionRuntime> connection,
                       chat::protocol::Frame&& frame);
    void CloseConnection(int fd);

    void HandleLogin(int fd, const char *data, int len);
    void HandleRegister(int fd, const char *data, int len);
    void HandleChat(int fd, const char *data, int len);

    void SendResponse(int fd, uint8_t msgType, const char *data, int len);

    void BroadcastUserList();                           // 广播用户列表给所有在线用户
    void SendUserList(int fd);                          // 发送用户列表给指定客户端
    void NotifyUserOnline(const std::string& username); // 通知所有用户某人上线
    void NotifyUserOffline(const std::string& username);// 通知所有用户某人下线
    void HandlePrivateChat(int fd, const char* data, int len);// 处理私聊消息
    void BuildUserList(std::vector<UserInfo>& userList); // 构建用户列表

    // 线程安全的用户表操作
    void AddUser(int fd, const std::string& username);
    void RemoveUser(int fd);
    bool IsUserOnline(const std::string& username);
    int GetUserFd(const std::string& username);
};

#endif
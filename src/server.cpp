#include "server.h"
#include "database.h"
#include "threadpool.h"
#include <vector>
#include <algorithm>
using namespace std;

TcpServer::TcpServer(const std::string &ip, int port)
    : ip_(ip), port_(port), listen_fd(-1), epfd_(-1), is_running(false)
{
    cout << "TcpServer created" << endl;
}

TcpServer::~TcpServer()
{
    if (listen_fd != -1)
    {
        close(listen_fd);
        cout << "listen_fd closed" << endl;
    }
    if (epfd_ != -1)
    {
        close(epfd_);
        cout << "epfd_ closed" << endl;
    }
    cout << "TcpServer destroyed!" << endl;
}

int TcpServer::CreateSocket()
{
    // 创建套接字sfd
    int sfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sfd == -1)
    {
        cerr << "socket error" << endl;
        return -1;
    }
    cout << "socket success! sfd = " << sfd << endl;
    return sfd;
}

bool TcpServer::BindInfo()
{
    /****************************************************/
    // 添加地址复用选项
    int opt = 1;
    if (setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) == -1)
    {
        cerr << "setsockopt error" << endl;
        // 不是致命错误，继续执行
    }
    /*当你的服务器程序异常退出（比如用 Ctrl+C 强制结束）时，操作系统会将端口锁定一段时间，
    通常为 2-4 分钟(防止旧连接的数据包干扰新连接)。在这段时间内，任何程序（包括重新启动的服务器）
    都无法绑定这个端口，导致 bind() 失败。*/
    /****************************************************/

    // 创建地址信息结构体
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));//memset作用： sin 的所有成员（sin_family、sin_port、sin_addr、sin_zero 等）都变成 0，保证结构体干净、没有垃圾数据。
    sin.sin_addr.s_addr = inet_addr(ip_.c_str()); // c_str() 获取 C 风格字符串
    sin.sin_family = AF_INET;
    sin.sin_port = htons(port_);
    // 绑定ip和port
    if (bind(listen_fd, (struct sockaddr *)&sin, sizeof(sin)) == -1)
    {
        cerr << "bind error" << endl;
        return false;
    }
    cout << "bind success!" << endl;
    return true;
}

bool TcpServer::Init()
{
    listen_fd = CreateSocket();
    if (listen_fd == -1)
        return false;
    if (!BindInfo())
        return false;
    // 初始化数据库
    if (!InitDatabase())
    {
        cerr << "DataBase init failed" << endl;
        return false;
    }
    
    // 创建线程池（4个工作线程）
    m_threadPool = make_unique<ThreadPool>(4);
    cout << "ThreadPool created with 4 workers" << endl;
    
    cout << "server information : "
         << "[" << ip_ << ":" << port_ << "]" << endl;
    return true;
}

bool TcpServer::InitDatabase()
{
    m_db = make_unique<DataBase>();
    return m_db->Init("localhost", "root", "1234", "chat", 3306);
}

void TcpServer::SendResponse(int fd, uint8_t msgType, const char *data, int len)
{
    // 消息格式：[4字节包体长度][1字节消息类型][消息体]
    int totalLen = 1 + len;
    char *buffer = new char[4 + totalLen];
    // 写入包体长度（网络字节序）
    uint32_t netLen = htonl(totalLen);
    memcpy(buffer, &netLen, 4);
    // 写入消息类型
    buffer[4] = msgType;
    // 写入消息体
    if (data && len > 0)
    {
        memcpy(buffer + 5, data, len);
    }

    send(fd, buffer, 4 + totalLen, 0);
    delete[] buffer;
}

// ========== 线程安全的用户表操作 ==========

void TcpServer::AddUser(int fd, const std::string& username)
{
    lock_guard<mutex> lock(m_userMutex);
    m_userfds[username] = fd;
    m_clientUsers[fd] = username;
}

void TcpServer::RemoveUser(int fd)
{
    lock_guard<mutex> lock(m_userMutex);
    auto it = m_clientUsers.find(fd);
    if (it != m_clientUsers.end()) {
        string username = it->second;
        m_userfds.erase(username);
        m_clientUsers.erase(it);
    }
}

bool TcpServer::IsUserOnline(const std::string& username)
{
    lock_guard<mutex> lock(m_userMutex);
    return m_userfds.find(username) != m_userfds.end();
}

int TcpServer::GetUserFd(const std::string& username)
{
    lock_guard<mutex> lock(m_userMutex);
    cout << "GetUserFd: looking for " << username << endl;  
    for (auto& pair : m_userfds) {
        cout << "  online: " << pair.first << " -> fd=" << pair.second << endl;  
    }
    auto it = m_userfds.find(username);
    if (it != m_userfds.end()) {
        cout << "  found: fd=" << it->second << endl; 
        return it->second;
    }
    cout << "  NOT found!" << endl; 
    return -1;
}

// ========== 业务处理函数（在工作线程中执行）==========

void TcpServer::HandleLogin(int fd, const char *data, int len)
{
    if (len < sizeof(LoginRequest))
    {
        cerr << "Login request too short" << endl;
        return;
    }
    const LoginRequest *req = reinterpret_cast<const LoginRequest *>(data);
    LoginResponse resp;

    // 检查用户是否在线（使用线程安全版本）
    if (IsUserOnline(req->username))
    {
        resp.result = 3;
        strcpy(resp.message, "用户已经在其他地方登录");
        SendResponse(fd, MSG_LOGIN_RESP, (char *)&resp, sizeof(resp));
        return;
    }

    // 验证用户名密码
    if (m_db->CheckLogin(req->username, req->password))
    {
        // 用户密码正确
        resp.result = 0;
        strcpy(resp.message, "登录成功");

        // 记录用户在线状态（使用线程安全版本）
        AddUser(fd, req->username);
        m_db->SetUserOnline(req->username, 1);

        cout << "User logged in: " << req->username << " (fd=" << fd << ")" << endl;

        // 发送登录响应
        SendResponse(fd, MSG_LOGIN_RESP, (char *)&resp, sizeof(resp));
        
        // 发送当前用户列表给新登录的用户
        SendUserList(fd);
        
        // 通知其他用户有新用户上线
        NotifyUserOnline(req->username);
    }
    else
    {
        // 错误
        resp.result = 2;
        strcpy(resp.message, "用户名或密码错误");
        SendResponse(fd, MSG_LOGIN_RESP, (char *)&resp, sizeof(resp));
    }
}

void TcpServer::HandleRegister(int fd, const char *data, int len)
{
    if (len < sizeof(RegisterRequest))
    {
        cerr << "Register request too short" << endl;
        return;
    }
    const RegisterRequest *req = reinterpret_cast<const RegisterRequest *>(data);
    RegisterResponse resp;

    if (m_db->RegisterUser(req->username, req->password, req->nickname))
    {
        resp.result = 0;
        strcpy(resp.message, "注册成功");
        cout << "New user registered: " << req->username << endl;
    }
    else
    {
        resp.result = 1;
        strcpy(resp.message, "用户名已存在");
    }

    SendResponse(fd, MSG_REGISTER_RESP, (char *)&resp, sizeof(resp));
}

void TcpServer::HandleChat(int fd, const char *data, int len)
{
    string sender;
    {
        lock_guard<mutex> lock(m_userMutex);
        auto it = m_clientUsers.find(fd);
        if (it != m_clientUsers.end()) {
            sender = it->second;
        }
    }
    
    if (sender.empty())
    {
        cerr << "Unknown sender" << endl;
        return;
    }
    // 简单回显
    cout << "Chat from " << sender << ": " << string(data, len) << endl;

    // 回显消息给发送者
    SendResponse(fd, MSG_CHAT, data, len);
}

void TcpServer::HandlePrivateChat(int fd, const char *data, int len)
{
    if (len < (int)sizeof(PrivateChat))
    {
        cerr << "Private chat message too short" << endl;
        return;
    }

    const PrivateChat* chat = reinterpret_cast<const PrivateChat*>(data);
    
    string sender;
    {
        lock_guard<mutex> lock(m_userMutex);
        auto it = m_clientUsers.find(fd);
        if (it != m_clientUsers.end()) {
            sender = it->second;
        }
    }
    
    string target = chat->to_user;

    cout << "Private chat from " << sender << " to " << target << ": " << chat->content << endl;

    cout << "Raw to_user: ";
    for (int i = 0; i < 32; i++) {
        cout << hex << (int)(unsigned char)chat->to_user[i] << " ";
    }
    cout << dec << endl;


    int targetFd = GetUserFd(target);
    if (targetFd != -1)
    {
        // 构建转发消息
        PrivateChat forwardChat;
        strncpy(forwardChat.from_user, sender.c_str(), 31);
        strncpy(forwardChat.to_user, target.c_str(), 31);
        strncpy(forwardChat.content, chat->content, 1023);
        
        SendResponse(targetFd, MSG_PRIVATE_CHAT, (char*)&forwardChat, sizeof(PrivateChat));
    }
    else
    {
        cout << "Target user " << target << " is offline" << endl;
    }
}

// ========== 用户列表相关函数 ==========

void TcpServer::BuildUserList(std::vector<UserInfo>& userList)
{
    lock_guard<mutex> lock(m_userMutex);
    userList.clear();
    for (auto &pair : m_userfds)
    {
        UserInfo info;
        strncpy(info.username, pair.first.c_str(), 31);
        strncpy(info.nickname, pair.first.c_str(), 31);
        info.status = 1;
        userList.push_back(info);
    }
}

void TcpServer::SendUserList(int fd)
{
    std::vector<UserInfo> userList;
    BuildUserList(userList);

    int dataLen = userList.size() * sizeof(UserInfo);
    char *data = new char[dataLen];

    for (size_t i = 0; i < userList.size(); i++)
    {
        memcpy(data + i * sizeof(UserInfo), &userList[i], sizeof(UserInfo));
    }
    SendResponse(fd, MSG_USER_LIST, data, dataLen);
    delete[] data;
}

void TcpServer::BroadcastUserList()
{
    std::vector<UserInfo> userList;
    BuildUserList(userList);

    int dataLen = userList.size() * sizeof(UserInfo);
    char *data = new char[dataLen];

    for (size_t i = 0; i < userList.size(); i++)
    {
        memcpy(data + i * sizeof(UserInfo), &userList[i], sizeof(UserInfo));
    }
    
    lock_guard<mutex> lock(m_userMutex);
    for (auto &pair : m_clientUsers)
    {
        SendResponse(pair.first, MSG_USER_LIST, data, dataLen);
    }

    delete[] data;
}

void TcpServer::NotifyUserOnline(const std::string &username)
{
    UserInfo info;
    strncpy(info.username, username.c_str(), 31);
    strncpy(info.nickname, username.c_str(), 31);
    info.status = 1;

    lock_guard<mutex> lock(m_userMutex);
    for (auto &pair : m_clientUsers)
    {
        if (pair.second != username)
        {
            SendResponse(pair.first, MSG_ONLINE_NOTIFY, (char *)&info, sizeof(UserInfo));
        }
    }
    cout << "Notified: user " << username << " online" << endl;
}

void TcpServer::NotifyUserOffline(const std::string &username)
{
    UserInfo info;
    strncpy(info.username, username.c_str(), 31);
    strncpy(info.nickname, username.c_str(), 31);
    info.status = 0;

    lock_guard<mutex> lock(m_userMutex);
    for (auto &pair : m_clientUsers)
    {
        SendResponse(pair.first, MSG_OFFLINE_NOTIFY, (char *)&info, sizeof(UserInfo));
    }
    cout << "Notified: user " << username << " offline" << endl;
}

// ========== 网络事件处理 ==========

bool TcpServer::StartListen()
{
    // 监听客户端连接
    if (listen(listen_fd, 128) == -1)
    {
        cerr << "listen error" << endl;
        return false;
    }
    cout << "listen success!" << endl;
    return true;
}

shared_ptr<TcpServer::ConnectionRuntime> TcpServer::FindOrCreateConnection(int fd)
{
    // 这段只允许在 epoll 主线程访问。不要把该映射直接暴露给业务线程
    auto it = m_connections.find(fd);
    if(it != m_connections.end()){
        return it->second;
    }

    auto connection = std::make_shared<TcpServer::ConnectionRuntime>(); // dispatcher延迟绑定，暂不进行初始化
    //创建它的 Lambda 需要捕获当前 connection 的 weak_ptr，这需要按照严格的代码顺序来（先有 connection，获取 weak_ptr，再创建 dispatcher）
    connection->receive = std::make_unique<chat::receive::ConnectionReceiveState>();
    connection->closing = false;
    /* 正确所有权：
    1. dispatcher 由 shared_ptr 管理，Push 内部捕获自己的 shared_ptr。
    2. handler_ 不捕获 connection 的 shared_ptr，避免永久循环引用。
    3. handler_ 使用 weak_ptr 在真正执行时确认连接仍然有效*/
    std::weak_ptr<TcpServer::ConnectionRuntime> weakConnection = connection;
    /*这里weak_ptr其实是起一个监视连接状态的作用，并且中途断连，也能够及时lock提升保证当前任务执行完成了再进行断连处理，
    不造成数据丢失,同时不会相互引用(后续handle会引用connection，回指，与dispatcher相互引用，所以用弱引用)造成锁死*/
    connection->dispatcher = chat::receive::SerialFrameDispatcher::Create(
        [this](std::function<void()> task){
            /*TcpServer（服务器本体）和 m_threadPool（线程池）必须活得比所有已经投递出去的任务都要久。绝不能任务还在队列里，线程池就解散了，那样任务会直接崩溃。
            现在捕获的是 [this]（裸指针）。未来得把线程池也改成用 weak_ptr 管理。这样如果线程池解散了，Lambda 在 lock 的时候就能发现，直接安全退出，不会因为用裸指针而崩溃
            当前 ThreadPool::submit 返回 void，无法报告线程池已停止。
            这一步先返回 true；后续应改成 bool submit(...) 并返回真实结果。*/
            m_threadPool->submit(std::move(task)); // 将任务提交到线程池
            return true;
        },
        [weakConnection,fd](chat::protocol::Frame&& frame){
            auto current = weakConnection.lock(); // 产生了一个局部的 std::shared_ptr<ConnectionRuntime> current。这是一个局部变量，它被分配在栈内存上，只有离开作用域就会被析构。此时只是暂时的相互持有引用
            if(!current || current->closing == true){
                return;
            }
            // 这里调用按帧类型分发业务。fd 仍必须结合连接身份校验，
            // 因为 fd 可能在断开后被系统复用
        });
    m_connections.emplace(fd,connection); // 插入新的连接
    return connection;
}   

void TcpServer::HandleClientInfo(int fd)
{
    auto connection = FindOrCreateConnection(fd);
    if(!connection || connection->closing) return;

    // 每次 epoll 事件都把内核接收缓冲区读空。读取块大小不是帧上限。
    for(;;){
        std::uint8_t buffer[4096];
        errno = 0; // 全局错误码变量,一个由操作系统（内核）维护的“诊断结果”，用来记录最近一次系统调用或库函数失败的具体原因
        const int n = recv(fd,buffer,sizeof(buffer),0);

        // 读空内核缓冲区（recv 循环）
        if(n > 0){
            if(connection->receive->ConsumeRecvResult(
                n,0,buffer,static_cast<std::size_t>(n)) 
                != chat::receive::ReceiveAction::Continue) { // 发生错误
                CloseConnection(fd);
                return;
            }
            continue;
        }

        if(n == 0){
            CloseConnection(fd);
            return;
        }

        const int errorCode = errno; // errno可能会被覆盖
        if(errorCode == EINTR) continue;
        if(errorCode == EAGAIN || errorCode == EWOULDBLOCK) break;

        CloseConnection(fd);
        return;
    }

    // 拆包 把所有凑成完整包的帧，全部切出来，放进 pendingFrames_ 队列里
    if(connection->receive->DrainFrames() 
        != chat::receive::ReceiveAction::WaitForMore){ // 发生错误
        CloseConnection(fd);
        return;
    }

    // 交接给业务线程池（PopFrame + Push）
    // 不能把每个 frame 直接扔进线程池，否则同一 fd 的登录和聊天会乱序。
    // dispatcher 在内部(workerScheduled_)保证每连接最多一个已提交 worker，并按 Push 顺序执行。
    chat::protocol::Frame frame;
    while(connection->receive->PopFrame(frame)){
        if(!connection->dispatcher->Push(std::move(frame))){
            CloseConnection(fd);
            return;
        }
    }
}
// CloseConnection 必须先把连接标记为 closing，再关闭 dispatcher：
// connection->closing = true;
// connection->dispatcher->Close();
// 然后删除 epoll 注册、关闭 socket、从 m_connections 删除映射。


bool TcpServer::HandleNewConnection()
{
    struct sockaddr_in cin;
    socklen_t c_socklen = sizeof(cin);
    int newfd = accept(listen_fd, (struct sockaddr *)&cin, &c_socklen);
    if (newfd == -1)
    {
        cerr << "accept error"  << strerror(errno) << endl;
        return false;
    }
    
    char ip[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &cin.sin_addr, ip, sizeof(ip));
    cout << "新客户端连接: " << ip << ":" << ntohs(cin.sin_port)
         << " [fd=" << newfd << "]" << endl;

    // 设置客户端 socket 为非阻塞模式
    int flags = fcntl(newfd, F_GETFL, 0);
    fcntl(newfd, F_SETFL, flags | O_NONBLOCK);

    epoll_event ev;
    ev.data.fd = newfd;
    ev.events = EPOLLIN;
    epoll_ctl(epfd_, EPOLL_CTL_ADD, newfd, &ev);
    return true;
}

void TcpServer::RemoveClient(int fd)
{
    // 获取用户名并移除
    string username;
    {
        lock_guard<mutex> lock(m_userMutex);
        auto it = m_clientUsers.find(fd);
        if (it != m_clientUsers.end())
        {
            username = it->second;
            m_clientUsers.erase(fd);
            m_userfds.erase(username);
            if (m_db)
            {
                m_db->SetUserOnline(username, 0);
            }
        }
    }
    
    // 通知其他用户该用户下线
    if (!username.empty())
    {
        NotifyUserOffline(username);
        cout << "User offline: " << username << endl;
    }
    
    epoll_ctl(epfd_, EPOLL_CTL_DEL, fd, NULL);
    close(fd);
    cout << "移除客户端 [fd=" << fd << "]" << endl;
}

void TcpServer::Stop()
{
    is_running = false;
    
    // 停止线程池
    if (m_threadPool) {
        m_threadPool->stop();
    }

    // 清理所有已连接的客户端
    vector<int> fds_to_remove;
    {
        lock_guard<mutex> lock(m_userMutex);
        for (auto &pair : m_clientUsers)
        {
            fds_to_remove.push_back(pair.first);
        }
    }

    for (int fd : fds_to_remove)
    {
        RemoveClient(fd);
    }

    // 关闭监听 socket 和 epoll
    if (listen_fd != -1)
    {
        close(listen_fd);
        listen_fd = -1;
    }

    if (epfd_ != -1)
    {
        close(epfd_);
        epfd_ = -1;
    }

    cout << "Server stopped, all resources cleaned" << endl;
}

bool TcpServer::Run()
{
    // 创建epoll实例
    epfd_ = epoll_create(1);
    if (epfd_ == -1)
    {
        cerr << "epoll_create error" << endl;
        return false;
    }
    epoll_event ev;
    ev.data.fd = listen_fd;
    ev.events = EPOLLIN;
    epoll_ctl(epfd_, EPOLL_CTL_ADD, listen_fd, &ev);

    // 创建处理事件集合
    epoll_event evs[1024];
    int evs_size = sizeof(evs) / sizeof(evs[0]);

    cout << "Server running... waiting for events" << endl;

    is_running = true;
    while (is_running)
    {
        int num = epoll_wait(epfd_, evs, evs_size, -1);
        cout << "epoll_wait returned " << num << " events" << endl; 
        if (num == -1)
        {
            if (errno == EINTR)
                continue;
            cerr << "epoll_wait error: " << strerror(errno) << endl;
            break;
        }

        for (int i = 0; i < num; i++)
        {
            int fd = evs[i].data.fd;
            if (fd == listen_fd)
            {
                HandleNewConnection();
                continue;
            }
            else
            {
                HandleClientInfo(fd);
            }
        }
    }
    close(epfd_);
    return true;
}
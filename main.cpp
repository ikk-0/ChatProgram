#include "server.h"
#include <atomic>
#include <signal.h>
using namespace std;

#define SER_PORT 8888
#define SER_IP "0.0.0.0" //192.168.233.129

std::atomic<bool> g_stop_requested{false};

void signalHandler(int signo)
{
    if (signo == SIGINT || signo == SIGTERM)
    {
        cout << "\n收到停止信号,正在关闭服务器..." << endl;
        g_stop_requested.store(true);
    }
}

int main(int argc, const char *argv[])
{
    signal(SIGINT, signalHandler);
    signal(SIGTERM, signalHandler);
    signal(SIGPIPE, SIG_IGN); // SIGPIPE 是在向已关闭连接写数据时内核发给进程的信号，默认会直接杀死进程；需要对该信号进行忽略

    TcpServer server(SER_IP, SER_PORT);

    if (!server.Init())
    {
        cerr << "Init failed" << endl;
        return -1;
    }
    if (!server.StartListen())
    {
        cerr << "StartListen failed" << endl;
        return -1;
    }
    if (!server.Run())
    {
        cerr << "Run failed" << endl;
        return -1;
    }

    server.Stop();
    return 0;
}
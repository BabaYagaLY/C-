#include <iostream>
#include <cstring>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <vector>
#include <thread>
#include <mutex>
#include <ctime>
#include <sstream>
#include <algorithm>

#include "Logger.h"

using namespace std;////
// 客户端信息结构体
// 每个在线用户都有一个 fd + 昵称////
struct ClientInfo {
    int fd;         // 套接字描述符
    string name;    // 用户昵称
};

vector<ClientInfo> clients;   // 保存所有在线客户端
mutex clients_mutex;          // 保护 clients 的互斥锁（线程安全）////
// 获取当前时间字符串 HH:MM:S////
string current_time() {
    time_t now = time(nullptr);
    tm* t = localtime(&now);

    char buf[16];
    snprintf(buf, sizeof(buf),
             "%02d:%02d:%02d",
             t->tm_hour,
             t->tm_min,
             t->tm_sec);

    return string(buf);
}

// 广播函数（发送给所有客户端）
// 自动检测断开客户端并移除////
void broadcast(const string& msg) {
    Logger& logger = Logger::instance();

    lock_guard<mutex> lock(clients_mutex);

    // 遍历所有客户端
    for (auto it = clients.begin(); it != clients.end();) {

        int n = send(it->fd,
                     msg.c_str(),
                     (int)msg.size(),
                     0);

        if (n <= 0) {
            // 发送失败说明客户端断开
            logger.info("Client removed (send fail): " + it->name);

            close(it->fd);
            it = clients.erase(it); // 从列表删除
        } else {
            ++it;
        }
    }
}
// 文件转发函数
// 从发送者读数据 -> 转发给多个客户
void forward_file(int sender_fd,
                  const string& sender_name,
                  const string& filename,
                  long filesize,
                  const vector<int>& targets) {

    Logger& logger = Logger::instance();

    logger.info("File transfer start: " +
                sender_name +
                " file=" + filename +
                " size=" + to_string(filesize));

    char buffer[4096];
    long received = 0;

    // 先发送文件头
    string header =
        "[FILE] " + sender_name + " " +
        filename + " " +
        to_string(filesize) + "\n";

    for (int fd : targets)
        send(fd, header.c_str(), (int)header.size(), 0);

    // 核心逻辑：
    // 必须严格读取 filesize 字节
    // 否则会把聊天数据误当文件数据（大坑）
    while (received < filesize) {

        int need =
            min((long)sizeof(buffer),
                filesize - received);

        int total = 0;

        // 确保本轮读取满 need 字节
        while (total < need) {
            int r = recv(sender_fd,
                         buffer + total,
                         need - total,
                         0);
            if (r <= 0) {
                logger.error("File interrupted");
                return;
            }
            total += r;
        }

        // 转发给所有目标，每次send至少是一个完整 buffer 或文件剩余部分。
        for (int fd : targets)
            send(fd, buffer, total, 0);

        received += total;
    }

    logger.info("File transfer finished");
}////

// 单个客户端处理线程
void handle_client(int* pclient_fd) {

    Logger& logger = Logger::instance();

    int client_fd = *pclient_fd;
    delete pclient_fd;

    logger.info("Client thread started fd=" +
                to_string(client_fd));

    char buffer[1024];

    // 1. 接收昵称
    int n = recv(client_fd,
                 buffer,
                 sizeof(buffer),
                 0);

    string nickname =
        (n > 0) ? string(buffer, n)
                : "Guest";

    {
        lock_guard<mutex> lock(clients_mutex);
        clients.push_back({client_fd, nickname});
    }

    logger.info("User login: " + nickname);

    broadcast("[" + current_time() +
              "][Server]:" +
              nickname +
              " joined the chat.\n");

    // 2. 主循环：持续接收消息
    while (true) {
        n = recv(client_fd,
                 buffer,
                 sizeof(buffer),
                 0);

        if (n <= 0) break;

        // 注意必须 string(buffer,n)
        //注意这里不能用string(buffer)，因为它依赖 '\0' 作为结束标志，会把残留数据也读进去
        string input(buffer, n);

        // 删除换行符
        input.erase(remove(input.begin(),
                           input.end(),
                           '\n'),
                    input.end());
        // /list 命令
     
        if (input == "/list") {

            logger.info(nickname +
                        " requested /list");

            string user_list =
                "[" + current_time() +
                "][Server]:Online users:\n";

            {
                lock_guard<mutex> lock(clients_mutex);
                for (auto& c : clients)
                    user_list += "- " + c.name + "\n";
            }

            send(client_fd,
                 user_list.c_str(),
                 (int)user_list.size(),
                 0);
            continue;
        }
        // 私聊 @user msg
        if (!input.empty() &&
            input[0] == '@') {

            size_t f = input.find(' ');
            size_t s = input.find(' ', f + 1);

            if (s == string::npos)
                continue;

            string target =
                input.substr(f + 1,
                             s - f - 1);

            string msg =
                input.substr(s + 1);

            logger.info("Private: " +
                        nickname +
                        " -> " +
                        target);

            bool found = false;

            lock_guard<mutex> lock(clients_mutex);

            for (auto& c : clients) {
                if (c.name == target) {
                    string m =
                        "[" + current_time() +
                        "][Private from " +
                        nickname +
                        "]:" +
                        msg + "\n";

                    send(c.fd,
                         m.c_str(),
                         (int)m.size(),
                         0);

                    found = true;
                    break;
                }
            }

            if (!found) {
                string err =
                    "[" + current_time() +
                    "][Server]:User not found\n";

                send(client_fd,
                     err.c_str(),
                     (int)err.size(),
                     0);
            }

            continue;
        }
        // 文件发送 /sendfile
        if (input.rfind("/sendfile ", 0) == 0) {

            istringstream iss(input);

            string cmd, target, filename;
            long size;

            iss >> cmd >> target
                >> filename >> size;

            logger.info("Sendfile from " +
                        nickname +
                        " to " +
                        target);

            vector<int> targets;

            {
                lock_guard<mutex> lock(clients_mutex);
                for (auto& c : clients)
                    if (c.name == target)
                        targets.push_back(c.fd);
            }

            if (!targets.empty())
                forward_file(client_fd,
                             nickname,
                             filename,
                             size,
                             targets);

            continue;
        }

        // 文件广播 /sendall
        if (input.rfind("/sendall ", 0) == 0) 
        {

            istringstream iss(input);
            string cmd, filename;
            long size;

            iss >> cmd >> filename >> size;  // 解析命令和文件大小

            logger.info("Sendall from " + nickname + " file=" + filename);

            vector<int> targets;

            {
                lock_guard<mutex> lock(clients_mutex);
                for (auto& c : clients) {
                    if (c.fd != client_fd)  // 不发回自己
                        targets.push_back(c.fd);
                }
            }

            if (!targets.empty())
                forward_file(client_fd, nickname, filename, size, targets);

            continue;
        }


        // 普通聊天广播
        logger.info("Msg from " +
                    nickname +
                    ": " +
                    input);

        string msg =
            "[" + current_time() +
            "][" + nickname +
            "]:" +
            input + "\n";

        broadcast(msg);
    }

    // 客户端断开
    logger.info("Client disconnected: " +
                nickname);

    {
        lock_guard<mutex> lock(clients_mutex);
        clients.erase(remove_if(
            clients.begin(),
            clients.end(),
            [client_fd](const ClientInfo& c) {
                return c.fd == client_fd;
            }),
            clients.end());
    }

    broadcast("[" + current_time() +
              "][Server]:" +
              nickname +
              " left the chat.\n");

    close(client_fd);
}////
//主函s数
int main() {

    Logger& logger = Logger::instance();

    // 1. 创建socket
    int listen_fd =
        socket(AF_INET,
               SOCK_STREAM,
               0);

    if (listen_fd < 0) {
        logger.error("Socket creation failed");
        return -1;
    }

    // 2. 绑定端口
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(8888);
    addr.sin_addr.s_addr = INADDR_ANY;

    if (bind(listen_fd,
             (sockaddr*)&addr,
             sizeof(addr)) < 0) {

        logger.error("Bind failed");
        return -1;
    }

    // 3. 开始监听
    if (listen(listen_fd, 10) < 0) {
        logger.error("Listen failed");
        return -1;
    }

    logger.info("Server started on port 8888");

    // 4. 接受连接
    while (true) {

        int client_fd =
            accept(listen_fd,
                   nullptr,
                   nullptr);

        if (client_fd < 0)
            continue;

        logger.info("New connection fd=" +
                    to_string(client_fd));

        int* p = new int(client_fd);

        // 每个客户端一个线程
        thread t(handle_client, p);
        t.detach();
    }

    close(listen_fd);
    return 0;
}

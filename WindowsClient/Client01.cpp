#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <iostream>
#include <string>
#include <thread>
#include <mutex>
#include <fstream>
#include <sstream>
#include <ctime>
#include <algorithm>

#pragma comment(lib, "ws2_32.lib") // 链接 Winsock 库

using namespace std;

const string PROMPT = "请输入：";
SOCKET sock = INVALID_SOCKET;
mutex cout_mutex;  // 保护 cout 输出线程安全
bool stop_flag = false;

// 获取当前时间 HH:MM:SS
string current_time() {
    time_t now = time(nullptr);
    tm* t = localtime(&now);
    char buf[16];
    snprintf(buf, sizeof(buf), "%02d:%02d:%02d", t->tm_hour, t->tm_min, t->tm_sec);
    return string(buf);
}



// 接收文件
void recv_file(const string& header) {
    istringstream iss(header);
    string tag, sender, filename;
    long filesize;
    iss >> tag >> sender >> filename >> filesize;

    if (filesize <= 0) {
        cout << "[Error] 文件头不合法\n";
        return;
    }

    cout << "[" << current_time() << "] 接收文件: " << filename
         << " 来自 " << sender << " (" << filesize << " bytes)" << endl;

    ofstream fout(filename, ios::binary);
    if (!fout.is_open()) {
        cout << "[Error] 无法创建文件: " << filename << endl;
        // 吞掉数据，防止干扰聊天
        char tmp[1024];
        long skipped = 0;
        while (skipped < filesize) {
            int toread = (int)min((long)sizeof(tmp), filesize - skipped);
            int r = recv(sock, tmp, toread, 0);
            if (r <= 0) break;
            skipped += r;
        }
        return;
    }

    char buffer[4096];
    long received = 0;
    while (received < filesize) {
        int toread = (int)min((long)sizeof(buffer), filesize - received);

        int r = recv(sock, buffer, toread, 0);//每次 recv() 读多少写多少到文件，循环直到收到完整文件即可
        //客户端每次 recv 至少会拿到一个完整 buffer 或文件剩余部分。

        if (r <= 0) {
            cout << "[Error] 文件传输中断\n";
            break;
        }
        fout.write(buffer, r);
        received += r;
    }
    fout.close();
    cout << "[" << current_time() << "] 文件接收完成: " << filename << endl;
}

// 发送文件
void send_file(const string& cmd_type, const string& target, const string& filename) {
    ifstream fin(filename, ios::binary | ios::ate);
    if (!fin.is_open()) {
        cout << "[Error] 无法打开文件: " << filename << endl;
        return;
    }

    long filesize = fin.tellg();
    if (filesize <= 0) {
        cout << "[Error] 文件为空: " << filename << endl;
        fin.close();
        return;
    }
    fin.seekg(0, ios::beg);//回到文件开头

    // 直接发送 /sendfile 或 /sendall 命令给服务端
    string header;
    if (cmd_type == "/sendfile")
        header = "/sendfile " + target + " " + filename + " " + to_string(filesize) + "\n";
    else
        header = "/sendall " + filename + " " + to_string(filesize) + "\n";

    send(sock, header.c_str(), (int)header.size(), 0);

    char buffer[4096];//buffer 是我们用来存文件块的临时数组。
    long sent = 0;
    while (sent < filesize) {
        int chunk = (int)min((long)sizeof(buffer), filesize - sent);//chunk 表示这次 本次读取文件的最大字节数。min 防止最后一次读取时 超过剩余文件长度。
        fin.read(buffer, chunk);//读取 chunk 字节到 buffer 中
        int n = (int)fin.gcount();//文件末尾可能小于 chunk，所以要用实际读取的字节数。
        int offset = 0;
        while (offset < n) {//每次最大发送buffer大小的数据，当前 buffer 还有数据没发送完。
            int s = send(sock, buffer + offset, n - offset, 0);//一次 send() 并不保证把 n - offset 字节全部发送出去。
            if (s <= 0) {
                cout << "[Error] 文件发送失败\n";
                return;
            }
            offset += s;
        }
        sent += n;
    }
    fin.close();
    cout << "[" << current_time() << "] 文件发送完成: " << filename << endl;
}

// 接收线程：处理服务端消息
void recv_thread() {
    string leftover;

    char buffer[1024];
    while (!stop_flag) {
        int ret = recv(sock, buffer, sizeof(buffer), 0);
        if (ret <= 0) break; // 服务器断开

        leftover += string(buffer, ret);//保存从套接字读取但还未处理完整一行的“残留数据”。

        size_t pos;
        while ((pos = leftover.find('\n')) != string::npos) {//找到一条完整消息的结尾。
            string line = leftover.substr(0, pos);//提取一条完整消息。
            leftover.erase(0, pos + 1);//移除已经处理的部分，保留未完整读取的残留数据。

            lock_guard<mutex> lock(cout_mutex);
            // 清空当前输入行
            cout << "\r" << string(PROMPT.size() + 50, ' ') << "\r";//清空当前用户输入行，避免新消息覆盖输入的文字

            // 文件头消息
            if (line.rfind("[FILE] ", 0) == 0) {
                recv_file(line);
            } else {
                cout << line << "\n"; // 普通聊天消息
            }

            // 打印输入提示
            cout << PROMPT;
            cout.flush();
        }
    }

    lock_guard<mutex> lock(cout_mutex);
    cout << "\n[INFO] 与服务器断开连接\n";
    stop_flag = true;
}

int main() {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);

    // 初始化 Winsock
    WSADATA wsaData;
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
        cout << "WSAStartup failed\n";
        return 1;
    }

    sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock == INVALID_SOCKET) {
        cout << "socket 创建失败\n";
        WSACleanup();
        return 1;
    }

    sockaddr_in serverAddr;
    memset(&serverAddr, 0, sizeof(serverAddr));
    serverAddr.sin_family = AF_INET;
    serverAddr.sin_port = htons(8888);
    if (inet_pton(AF_INET, "192.168.136.10", &serverAddr.sin_addr) != 1) {
        cout << "IP 地址不合法\n";
        closesocket(sock);
        WSACleanup();
        return 1;
    }

    if (connect(sock, (sockaddr*)&serverAddr, sizeof(serverAddr)) == SOCKET_ERROR) {
        cout << "连接服务器失败, WSAGetLastError=" << WSAGetLastError() << "\n";
        closesocket(sock);
        WSACleanup();
        return 1;
    }

    // 输入昵称
    string nickname;
    cout << "请输入昵称：";
    getline(cin, nickname);
    //nickname += "\n";
    send(sock, nickname.c_str(), (int)nickname.size(), 0);

    // 启动接收线程
    thread t(recv_thread);
    t.detach();

    string input;
    while (!stop_flag) {
        {
            lock_guard<mutex> lock(cout_mutex);
            cout << PROMPT;
            cout.flush();
        }

        if (!getline(cin, input)) break;
        if (input.empty()) continue;
        if (input == "exit") break;

        // 文件发送命令
        if (input.rfind("/sendfile ", 0) == 0 || input.rfind("/sendall ", 0) == 0) {
            istringstream iss(input);
            string cmd, target, filename;
            iss >> cmd;
            if (cmd == "/sendfile") iss >> target >> filename;
            else iss >> filename;

            send_file(cmd, target, filename);
            continue;
        }

        // 普通消息发送
        input += "\n";//在末尾加上换行符 \n，方便服务器按行解析,\n为结束
        int send_len = send(sock, input.c_str(), (int)input.size(), 0);
        if (send_len <= 0) break;
    }

    stop_flag = true;
    closesocket(sock);
    WSACleanup();
    return 0;
}

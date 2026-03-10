#pragma once// logger.h,防止重复包含
#include<fstream>
#include<iostream>
#include<ctime>
#include<string>
#include<mutex> // 为了使用std::mutex,确保线程安全
#include<thread>// 为了使用std::this_thread::get_id(),获取线程ID
#include<functional>// 为了使用std::hash,对线程ID进行哈希处理
using namespace std;

class Logger{
    public:
         static Logger& instance() {// 单例模式，获取Logger实例
            static Logger logger("server.log");// 静态局部变量，确保只创建一次
            return logger;
         }
    
    //输出INFO级别日志
    void info(const string& msg)//const string中const表示msg不可修改，&表示传引用，避免拷贝开销
    {
        log("INFO", msg);
    }

    //输出ERROR级别日志
    void error(const string& msg)   //const string中const表示msg不可修改，&表示传引用，避免拷贝开销
    {
        log("ERROR", msg);
    }

    private:
        ofstream ofs;// 输出文件流对象
        mutex mtx;// 互斥锁，确保多线程环境下日志写入

        // 私有构造函数，防止外部创建实例
        Logger(const string& filename)
        {
            //以追加的方式打开日志文件
            ofs.open(filename,ios::app);
        }
        // 私有析构函数，关闭文件流
        ~Logger()
        {
            ofs.close();
        }

        //获取当前时间，格式化成字符串
        string now(){
            //获取当前时间
            time_t t=time(nullptr);
            //用于存放格式化后的时间字符串
            char buf[64];
            //将时间格式化为"YYYY-MM-DD HH:MM:SS"格式strftime函数返回值为size_t类型
            strftime(buf,sizeof(buf),"%Y-%m-%d %H:%M:%S",localtime(&t));//localtime函数将time_t转换为本地时间的tm结构体指针
            return buf;
        }

        //日志写入函数
        void log(const string& level,const string& msg)
        {
            //加锁，确保线程安全
            //lock_guard在作用域结束时自动释放锁
            lock_guard<mutex> lock(mtx);

            //获取当前线程ID
            auto tid=this_thread::get_id();//thread::id 不能直接输出

            //使用hash函数将线程ID转换为数值类型，便于输出
            size_t thread_hash=hash<thread::id>{}(tid);//将thread::id的值映射为size_t类型的哈希值（size_t是无符号整数类型）

            //拼接完整日志行
            string line=
                "["+now()+"]"+
                "["+level+"]"+
                "[Thread-"+to_string(thread_hash)+"]"+
                msg+"\n";
            //输出终端
            cout<<line<<endl;

            //写入日志文件
            ofs<<line<<endl;

            //立即刷新输出缓冲区，确保日志及时写入文件
            ofs.flush();
        }
};





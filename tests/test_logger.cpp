/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

#include <iostream>
#if !defined(_WIN32)
#include <unistd.h>
#endif
#include "Network/Socket.h"
#include "Util/logger.h"
using namespace std;
using namespace toolkit;

class TestLog {
public:
    template <typename T>
    TestLog(const T &t) {
        _ss << t;
    };
    ~TestLog() {};

    // 通过此友元方法，可以打印自定义数据类型  [AUTO-TRANSLATED:f9d17d41]
    //  Through this friend method, you can print custom data types
    friend ostream &operator<<(ostream &out, const TestLog &obj) { return out << obj._ss.str(); }

private:
    stringstream _ss;
};

// 日志选项测试：限制打印次数、自定义标记、key=value输出
class LogOptionTester {
public:
    // 按对象限制打印次数，计数器由对象自己持有，同一个对象最多打印3次
    void testObj() {
        for (int i = 0; i < 5; ++i) {
            InfoL << LogOption::obj(_obj_times, 3) << "LogOption::obj: 本对象此日志最多打印3次, i=" << i;
        }
    }

    // 按线程限制打印次数，每个线程最多打印2次
    void testThread() {
        for (int i = 0; i < 4; ++i) {
            InfoL << LogOption::thread(2) << "LogOption::thread: 本线程此日志最多打印2次, i=" << i;
        }
    }

    // 按进程限制打印次数，所有线程共享同一份计数，一共最多打印5次
    void testProcess() {
        vector<thread> threads;
        for (int i = 0; i < 2; ++i) {
            threads.emplace_back([this]() {
                for (int j = 0; j < 5; ++j) {
                    logProcessLevel(j);
                }
            });
        }
        for (auto &th : threads) {
            th.join();
        }
    }

    // 不指定次数时默认只打印1次
    void testDefault() {
        for (int i = 0; i < 3; ++i) {
            InfoL << LogOption::thread() << "LogOption::thread: 不指定次数时默认只打印1次, i=" << i;
        }
    }

    // 自定义日志标记与key=value输出
    void testTagAndKv() {
        InfoL << LogOption::tag("MyTag") << "LogOption::tag: 用自定义标记替换logger名";

        int code = 0;
        string msg = "success";
        InfoL << LOG_KV(code) << LOG_KV(msg);

        int size = 1024;
        // 一次输出多组key=value，每个参数名都会自动成为key
        InfoL << LOG_KV(size, msg) << "一次输出多组key=value";
    }

    // 多个选项可以组合使用：限制次数 + 自定义标记 + key=value
    void testCombine() {
        for (int i = 0; i < 3; ++i) {
            InfoL << LogOption::obj(_combo_times, 1) << LogOption::tag("Combo") << LOG_KV(i) << "多个选项可以组合使用，本条只会打印1次";
        }
    }

    // 日志目录下的last.log软链接始终指向当前正在写入的日志文件
    void testLastLogLink() {
#if !defined(_WIN32)
        auto link = exeDir() + "log/last.log";
        char buf[1024] = { 0 };
        auto n = (int)readlink(link.data(), buf, sizeof(buf) - 1);
        if (n > 0) {
            InfoL << "last.log -> " << buf;
        } else {
            WarnL << "last.log 软链接不存在: " << link;
        }
#else
        InfoL << "windows下不支持last.log软链接";
#endif
    }

private:
    void logProcessLevel(int index) { InfoL << LogOption::process(5) << "LogOption::process: 本进程(所有线程)此日志最多打印5次, i=" << index; }

private:
    int _obj_times = 0;
    int _combo_times = 0;
};

int main() {
    // 初始化日志系统  [AUTO-TRANSLATED:25c549de]
    //  Initialize the logging system
    Logger::Instance().add(std::make_shared<ConsoleChannel>());
    Logger::Instance().add(std::make_shared<FileChannel>());
    Logger::Instance().setWriter(std::make_shared<AsyncLogWriter>());

    InfoL << "测试std::cout风格打印：";
    // ostream支持的数据类型都支持,可以通过友元的方式打印自定义类型数据  [AUTO-TRANSLATED:c857af94]
    //  All data types supported by ostream are supported, and custom type data can be printed through friend methods
    TraceL << "object int" << TestLog((int)1) << endl;
    DebugL << "object short:" << TestLog((short)2) << endl;
    InfoL << "object float:" << TestLog((float)3.12345678) << endl;
    WarnL << "object double:" << TestLog((double)4.12345678901234567) << endl;
    ErrorL << "object void *:" << TestLog((void *)0x12345678) << endl;
    ErrorL << "object string:" << TestLog("test string") << endl;

    // 这是ostream原生支持的数据类型  [AUTO-TRANSLATED:c431abc8]
    //  These are the data types natively supported by ostream
    TraceL << "int" << (int)1 << endl;
    DebugL << "short:" << (short)2 << endl;
    InfoL << "float:" << (float)3.12345678 << endl;
    WarnL << "double:" << (double)4.12345678901234567 << endl;
    ErrorL << "void *:" << (void *)0x12345678 << endl;
    // 根据RAII的原理，此处不需要输入 endl，也会在被函数栈pop时打印log  [AUTO-TRANSLATED:1ca0e0f7]
    //  Based on the RAII principle, there is no need to input endl here, and the log will be printed when the function is popped from the stack
    ErrorL << "without endl!";

    PrintI("测试printf风格打印：");
    PrintT("this is a %s test:%d", "printf trace", 124);
    PrintD("this is a %s test:%p", "printf debug", (void *)124);
    PrintI("this is a %s test:%c", "printf info", 'a');
    PrintW("this is a %s test:%X", "printf warn", 0x7F);
    PrintE("this is a %s test:%x", "printf err", 0xab);

    LogI("测试可变长度模板样式打印：");
    LogT(1, "+", "2", '=', 3);
    LogD(1, "+", "2", '=', 3);
    LogI(1, "+", "2", '=', 3);
    LogW(1, "+", "2", '=', 3);
    LogE(1, "+", "2", '=', 3);

    for (int i = 0; i < 2; ++i) {
        DebugL << "this is a repeat 2 times log";
        this_thread::sleep_for(chrono::milliseconds(10));
    }

    for (int i = 0; i < 3; ++i) {
        DebugL << "this is a repeat 3 times log";
        this_thread::sleep_for(chrono::milliseconds(10));
    }

    for (int i = 0; i < 100; ++i) {
        DebugL << "this is a repeat 100 log";
        this_thread::sleep_for(chrono::milliseconds(10));
    }

    toolkit::SockException ex((ErrCode)1, "test");
    DebugL << "sock exception: " << ex;

    // 新增功能：日志选项与最新日志软链接
    LogOptionTester tester;
    tester.testObj();
    tester.testThread();
    tester.testProcess();
    tester.testDefault();
    tester.testTagAndKv();
    tester.testCombine();
    tester.testLastLogLink();

    InfoL << "done!";
    return 0;
}

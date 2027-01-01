/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

// 回归用例：没有设置写日志器时，多个线程同时写日志，日志通道不应被同时调用，也不应丢失日志；
// 日志通道里再写日志不应死锁。
// Regression test: without a log writer, a log channel must not be called by several threads at the same time and no log may be lost.
// Writing logs in a channel must not deadlock.

#include <atomic>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "Util/logger.h"

using namespace std;
using namespace toolkit;

class TestChannel : public LogChannel {
public:
    TestChannel() : LogChannel("TestChannel") {}

    void write(const Logger &logger, const LogContextPtr &ctx) override {
        static thread_local bool nested = false;
        if (nested) {
            ++_nested;
            return;
        }
        if (_writing.exchange(true)) {
            ++_overlapped;
        }
        ++_total;
        nested = true;
        InfoL << "nested " << _total;
        nested = false;
        _writing = false;
    }

    atomic<bool> _writing { false };
    atomic<int> _overlapped { 0 };
    atomic<int> _total { 0 };
    atomic<int> _nested { 0 };
};

int main() {
    static constexpr int kThreads = 8;
    static constexpr int kLogs = 2000;

    auto channel = make_shared<TestChannel>();
    Logger::Instance().add(channel);

    vector<thread> threads;
    for (int i = 0; i < kThreads; ++i) {
        threads.emplace_back([i]() {
            for (int k = 0; k < kLogs; ++k) {
                InfoL << i << " " << k;
            }
        });
    }
    for (auto &thread : threads) {
        thread.join();
    }

    // 之后的日志不再经过该通道
    // The channel gets no more logs
    Logger::Instance().del(channel->name());
    if (channel->_overlapped || channel->_total != kThreads * kLogs || channel->_nested != kThreads * kLogs) {
        cerr << "test_loggerThreads failed: overlapped " << channel->_overlapped << ", total " << channel->_total << ", nested " << channel->_nested << endl;
        return -1;
    }
    cout << "test_loggerThreads passed" << endl;
    return 0;
}

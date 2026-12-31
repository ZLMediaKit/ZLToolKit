/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

// 回归用例：读事件回调中发送数据的同时，其他线程也在发送数据，不应死锁；
// 以及发送结果回调中重设回调、再次发送、关闭socket均应安全，发送字节统计应准确。
// Regression test: sending in the read callback while another thread is sending must not deadlock.
// Resetting the callback, sending again and closing the socket in the send result callback must be safe,
// and the statistics of the sent bytes must be correct.

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <string>
#include <thread>

#include "Network/Socket.h"
#include "Thread/semaphore.h"
#include "Util/logger.h"

using namespace std;
using namespace toolkit;

// clang-format off
#define CHECK(exp)                                                                                                     \
    do {                                                                                                               \
        if (!(exp)) {                                                                                                  \
            cerr << "test_multiThreadSend failed: " << #exp << ", line " << __LINE__ << ", " << s_case << endl;     \
            _Exit(1);                                                                                                  \
        }                                                                                                              \
    } while (0)
// clang-format on

static string s_case;

// 一对已连接的socket，_local为被测对象，两者属于同一个poller线程
// A pair of connected sockets on the same poller thread, _local is the one to be tested
struct SocketPair {
    SocketPair(bool udp, bool enable_mutex) {
        _poller = EventPollerPool::Instance().getPoller();
        _local = Socket::createSocket(_poller, enable_mutex);
        _local->setOnErr([](const SockException &) {});
        semaphore sem;
        if (udp) {
            _remote = Socket::createSocket(_poller);
            _poller->sync([&]() {
                // 不复用端口，防止分配到其他程序正在使用的端口
                // Do not reuse the port, otherwise a port used by another program may be allocated
                CHECK(_local->bindUdpSock(0, "127.0.0.1", false));
                CHECK(_remote->bindUdpSock(0, "127.0.0.1", false));
                auto addr = SockUtil::make_sockaddr("127.0.0.1", _remote->get_local_port());
                CHECK(_local->bindPeerAddr((struct sockaddr *)&addr));
                addr = SockUtil::make_sockaddr("127.0.0.1", _local->get_local_port());
                CHECK(_remote->bindPeerAddr((struct sockaddr *)&addr));
            });
        } else {
            _listener = Socket::createSocket(_poller);
            // accept得到的socket默认关闭互斥锁，此处需要在其他线程发送数据，所以要开启
            // The mutex of an accepted socket is disabled by default, enable it because data is sent in another thread
            _listener->setOnBeforeAccept([](const EventPoller::Ptr &poller) { return Socket::createSocket(poller); });
            _listener->setOnAccept([&](Socket::Ptr &sock, shared_ptr<void> &) {
                _remote = sock;
                _remote->setOnErr([](const SockException &) {});
                sem.post();
            });
            CHECK(_listener->listen(0, "127.0.0.1"));
            _local->connect("127.0.0.1", _listener->get_local_port(), [&](const SockException &ex) {
                CHECK(!ex);
                sem.post();
            });
            CHECK(sem.wait(10000));
            CHECK(sem.wait(10000));
        }
        _remote->setOnRead([this](const Buffer::Ptr &buf, struct sockaddr *, int) { _received += buf->size(); });
    }

    ~SocketPair() {
        _poller->sync([this]() {
            _local.reset();
            _remote.reset();
            _listener.reset();
        });
    }

    void waitReceived(size_t bytes) {
        for (int i = 0; i < 1000 && _received != bytes; ++i) {
            this_thread::sleep_for(chrono::milliseconds(10));
        }
        CHECK(_received == bytes);
    }

    EventPoller::Ptr _poller;
    Socket::Ptr _listener;
    Socket::Ptr _local;
    Socket::Ptr _remote;
    atomic<size_t> _received { 0 };
};

// 读事件回调尚未返回时，另一个线程发送数据，然后回调中也发送数据
// Another thread sends data while the read callback is running, then the callback sends data too
static void testSendInTwoThreads(bool udp, bool enable_speed, bool enable_result) {
    static constexpr size_t kRounds = 10;
    SocketPair pair(udp, true);
    if (enable_speed) {
        pair._local->getSendSpeed();
    }
    atomic<size_t> success { 0 };
    function<void(const Buffer::Ptr &, bool)> on_result = [&](const Buffer::Ptr &, bool flag) {
        success += flag;
        // 回调中重设回调
        // Set the callback again in the callback
        pair._local->setOnSendResult(on_result);
    };
    if (enable_result) {
        pair._local->setOnSendResult(on_result);
    }

    semaphore in_callback, finished;
    pair._local->setOnRead([&](const Buffer::Ptr &, struct sockaddr *, int) {
        in_callback.post();
        this_thread::sleep_for(chrono::milliseconds(10));
        CHECK(pair._local->send("1") == 1);
        finished.post();
    });
    for (size_t i = 0; i < kRounds; ++i) {
        CHECK(pair._remote->send("1") == 1);
        CHECK(in_callback.wait(10000));
        CHECK(pair._local->send("1") == 1);
        CHECK(finished.wait(10000));
    }
    pair.waitReceived(2 * kRounds);
    pair._poller->sync([&]() {
        CHECK(pair._local->getSendTotalBytes() == (enable_speed ? 2 * kRounds : 0));
        CHECK(success == (enable_result ? 2 * kRounds : 0));
    });
}

// 关闭互斥锁时，所有操作都在poller线程进行
// All operations are performed on the poller thread when the mutex is disabled
static void testSendInPoller(bool udp, bool enable_mutex, bool enable_speed) {
    static constexpr size_t kCount = 10;
    SocketPair pair(udp, enable_mutex);
    size_t success = 0;
    pair._poller->sync([&]() {
        if (enable_speed) {
            pair._local->getSendSpeed();
        }
        // 第一次回调中再次发送并重设回调，新回调只对之后发送的数据生效
        // Send again and reset the callback in the first callback, the new one only takes effect for the data sent afterwards
        pair._local->setOnSendResult([&](const Buffer::Ptr &, bool flag) {
            CHECK(flag);
            if (++success == 1) {
                pair._local->setOnSendResult(nullptr);
                CHECK(pair._local->send("1") == 1);
            }
        });
        for (size_t i = 0; i < kCount; ++i) {
            CHECK(pair._local->send("1", 1, nullptr, 0, false) == 1);
        }
        CHECK(pair._local->flushAll() == 0);
        CHECK(success == kCount);
        CHECK(pair._local->getSendTotalBytes() == (enable_speed ? kCount + 1 : 0));
    });
    pair.waitReceived(kCount + 1);
}

// 发送缓存已满时关闭socket，或者在发送结果回调中关闭socket
// Close the socket when its send buffer is full, or in the send result callback
static void testClose(bool enable_mutex, bool enable_speed, bool close_in_callback) {
    static constexpr size_t kBatch = 200;
    semaphore eof;
    SocketPair pair(false, enable_mutex);
    size_t sent = 0, success = 0, failed = 0, bytes = 0;
    pair._poller->sync([&]() {
        pair._remote->enableRecv(false);
        pair._remote->setOnErr([&](const SockException &) { eof.post(); });
        if (enable_speed) {
            pair._local->getSendSpeed();
        }
        pair._local->setOnSendResult([&](const Buffer::Ptr &, bool flag) {
            ++(flag ? success : failed);
            if (flag && success == 1 && close_in_callback) {
                pair._local->closeSock();
            }
            if (!flag && failed == 1) {
                CHECK(pair._local->send("1") == -1);
            }
        });
        Buffer::Ptr buf = std::make_shared<BufferString>(string(64 * 1024, '1'));
        do {
            for (size_t i = 0; i < kBatch; ++i) {
                pair._local->send(buf, nullptr, 0, false);
            }
            sent += kBatch;
            CHECK(pair._local->flushAll() == 0);
        } while (!close_in_callback && !pair._local->isSocketBusy());
        bytes = pair._local->getSendTotalBytes();
        pair._local->closeSock();
        CHECK(success + failed == sent);
        CHECK(success && (failed || close_in_callback));
        pair._remote->enableRecv(true);
    });
    // 只发送了一部分的数据也应计入统计，所以统计值应等于对端收到的字节数；关闭socket后不再统计
    // Partially sent data is counted too, so the statistics equal the bytes received by the peer; nothing is counted after closing
    CHECK(eof.wait(10000));
    CHECK(!enable_speed || close_in_callback || pair._received == bytes);
}

// 发送过程中其他线程重设发送结果回调
// Another thread resets the send result callback while sending
static void testResetCallback() {
    SocketPair pair(false, true);
    atomic<bool> exit_flag { false };
    thread setter([&]() {
        while (!exit_flag) {
            auto count = std::make_shared<atomic<size_t>>(0);
            pair._local->setOnSendResult([count](const Buffer::Ptr &, bool) { ++*count; });
        }
    });
    for (int i = 0; i < 100; ++i) {
        pair._poller->sync([&]() {
            for (int j = 0; j < 100; ++j) {
                CHECK(pair._local->send("1") == 1);
            }
        });
    }
    exit_flag = true;
    setter.join();
}

// 旧的回调析构时不应持有锁，否则其持有的对象析构时如果发送数据或等待发送线程，会与其他发送线程死锁
// No lock is held when the old callback is destroyed, otherwise it deadlocks with another sending thread, if an object held by
// the callback sends data or waits for that thread when it is destroyed
static void testDestroyCallback() {
    SocketPair pair(false, true);
    shared_ptr<void> holder(nullptr, [&](void *) {
        semaphore sent;
        thread sender([&]() {
            pair._local->send("1");
            sent.post();
        });
        CHECK(sent.wait(10000));
        sender.join();
    });
    pair._local->setOnSendResult([holder](const Buffer::Ptr &, bool) {});
    holder = nullptr;
    pair._local->setOnSendResult(nullptr);
    pair.waitReceived(1);
}

static void runTests() {
    for (int i = 0; i < 8; ++i) {
        s_case = "send in two threads, case " + to_string(i);
        testSendInTwoThreads(i & 1, i & 2, i & 4);
    }
    for (int i = 0; i < 8; ++i) {
        s_case = "send in poller, case " + to_string(i);
        testSendInPoller(i & 1, i & 2, i & 4);
    }
    for (int i = 0; i < 8; ++i) {
        s_case = "close, case " + to_string(i);
        testClose(i & 1, i & 2, i & 4);
    }
    s_case = "reset callback";
    testResetCallback();
    s_case = "destroy callback";
    testDestroyCallback();
}

int main() {
    Logger::Instance().add(std::make_shared<ConsoleChannel>());
    Logger::Instance().setWriter(std::make_shared<AsyncLogWriter>());

    EventPollerPool::setPoolSize(1);
    // 死锁的线程无法退出，所以在主线程等待，超时后直接结束进程
    // The deadlocked threads can not exit, so wait in the main thread and end the process directly on timeout
    semaphore done;
    thread worker([&]() {
        runTests();
        done.post();
    });
    if (!done.wait(60 * 1000)) {
        cerr << "test_multiThreadSend failed: timeout, " << s_case << endl;
        _Exit(1);
    }
    worker.join();
    cout << "test_multiThreadSend passed" << endl;
    return 0;
}

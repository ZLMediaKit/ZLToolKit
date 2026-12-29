/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

// 回归用例：udp服务器启动时，如果客户端已经在持续发送数据，新建的会话也必须绑定服务器的监听端口。
// Regression test: if clients are already sending data when a udp server is started, the new sessions must be
// bound to the listening port of the server too.

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <thread>
#include <vector>

#include "Network/Session.h"
#include "Network/UdpServer.h"
#include "Util/logger.h"

using namespace std;
using namespace toolkit;

#define CHECK(exp)                                                                                                     \
    do {                                                                                                               \
        if (!(exp)) {                                                                                                  \
            cerr << "test_udpServerPort failed: " << #exp << ", line " << __LINE__ << endl;                            \
            _Exit(1);                                                                                                  \
        }                                                                                                              \
    } while (0)

static constexpr int kStartCount = 100;
static constexpr int kClientCount = 16;
static constexpr int kPollerCount = 4;

static atomic<int> s_session_count { 0 };
static atomic<int> s_wrong_port_count { 0 };

class TestSession : public Session {
public:
    TestSession(const Socket::Ptr &sock) : Session(sock) {}
    void onRecv(const Buffer::Ptr &) override {}
    void onError(const SockException &) override {}
    void onManager() override {}
};

// 多个客户端不断向port发送数据，不管是否有服务器在监听
// Several clients keep sending data to port, no matter whether a server is listening or not
static void sendLoop(uint16_t port, const atomic<bool> &running) {
    vector<SockNum::Ptr> clients;
    for (int i = 0; i < kClientCount; ++i) {
        clients.emplace_back(make_shared<SockNum>(SockUtil::bindUdpSock(0, "127.0.0.1"), SockNum::Sock_UDP));
        CHECK(clients.back()->rawFd() != -1);
    }
    auto addr = SockUtil::make_sockaddr("127.0.0.1", port);
    auto addr_len = SockUtil::get_sock_len((struct sockaddr *)&addr);
    while (running) {
        for (auto &client : clients) {
            ::sendto(client->rawFd(), "1", 1, 0, (struct sockaddr *)&addr, addr_len);
        }
    }
}

static UdpServer::Ptr startServer(uint16_t port) {
    auto server = make_shared<UdpServer>();
    server->start<TestSession>(port, "127.0.0.1", [port](shared_ptr<TestSession> &session) {
        if (session->get_local_port() != port) {
            ++s_wrong_port_count;
        }
        ++s_session_count;
    });
    return server;
}

static void testSessionPort() {
    // 获取一个空闲的端口，之后反复在该端口启动服务器
    // Get a free port, then servers are started at this port again and again
    auto port = startServer(0)->getPort();
    atomic<bool> running { true };
    thread sender([&]() { sendLoop(port, running); });
    for (int i = 0; i < kStartCount; ++i) {
        // 本线程先忙碌一会，并且(仅linux)与一个poller线程绑定到同一个cpu，这样启动服务器时更容易被该线程抢占
        // Keep this thread busy for a while, and bind it to the same cpu as one of the poller threads (linux only),
        // so that it is more likely to be preempted by that thread when starting the server
        setThreadAffinity(i % kPollerCount);
        for (Ticker ticker; ticker.elapsedTime() < 5;) {
        }
        auto count = s_session_count.load();
        auto server = startServer(port);
        for (int j = 0; j < 10000 && s_session_count == count; ++j) {
            this_thread::sleep_for(chrono::milliseconds(1));
        }
        CHECK(s_session_count > count);
    }
    running = false;
    sender.join();
    cout << "sessions: " << s_session_count << ", bound to a wrong port: " << s_wrong_port_count << endl;
    CHECK(s_wrong_port_count == 0);
}

// 加入poll监听失败后，socket应该是未打开的状态，并且可以重新绑定端口
// If a socket can not be added to the poll monitoring, it must not be left open and can be bound again
static void testAttachFailed() {
#if defined(HAS_EPOLL) || defined(HAS_KQUEUE)
    auto poller = EventPollerPool::Instance().getPoller();
    auto sock = Socket::createSocket(poller);
    poller->sync([&]() {
        CHECK(!sock->fromSock(-1, SockNum::Sock_UDP));
        CHECK(!sock->alive());
        CHECK(sock->bindUdpSock(0, "127.0.0.1"));
        CHECK(sock->alive() && sock->get_local_port() != 0);
    });
#endif
}

int main() {
    Logger::Instance().add(std::make_shared<ConsoleChannel>("ConsoleChannel", LError));
    Logger::Instance().setWriter(std::make_shared<AsyncLogWriter>());

    EventPollerPool::setPoolSize(kPollerCount);
    // 一直持有各poller共享的读缓存，防止在多个线程同时创建和释放，这不是本用例测试的内容
    // Hold the shared read buffer of each poller, so that it is not created and released on several threads at the
    // same time, which is not what this test is about
    vector<SocketRecvBuffer::Ptr> buffers;
    EventPollerPool::Instance().for_each([&](const TaskExecutor::Ptr &executor) {
        buffers.emplace_back(static_pointer_cast<EventPoller>(executor)->getSharedBuffer(true));
    });

    testSessionPort();
    testAttachFailed();
    cout << "test_udpServerPort passed" << endl;
    // poller线程可能还在释放会话，所以直接退出，不析构全局对象
    // The poller threads may still be releasing the sessions, so exit without destroying the global objects
    _Exit(0);
}

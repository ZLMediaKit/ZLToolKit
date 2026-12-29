/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

// 回归用例：udp绑定随机端口时，不能分配到其他socket正在使用的端口；分配之后仍然允许指定该端口复用。
// Regression test: a random udp port must not be a port which is being used by another socket, and the port can still
// be shared by specifying it explicitly once it is allocated.

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <set>
#include <thread>
#include <vector>
#if !defined(_WIN32)
#include <sys/resource.h>
#endif

#include "Network/Session.h"
#include "Network/UdpClient.h"
#include "Network/UdpServer.h"
#include "Util/logger.h"

using namespace std;
using namespace toolkit;

#define CHECK(exp)                                                                                                     \
    do {                                                                                                               \
        if (!(exp)) {                                                                                                  \
            cerr << "test_randomUdpPort failed: " << #exp << ", line " << __LINE__ << endl;                            \
            _Exit(1);                                                                                                  \
        }                                                                                                              \
    } while (0)

static constexpr int kSocketCount = 900;
static constexpr int kClientCount = 32;
static constexpr int kPollerCount = 4;

static atomic<int> s_session_count { 0 };
static atomic<int> s_wrong_port_count { 0 };

class EchoSession : public Session {
public:
    EchoSession(const Socket::Ptr &sock) : Session(sock) {}
    void onRecv(const Buffer::Ptr &buf) override { send(buf); }
    void onError(const SockException &) override {}
    void onManager() override {}
};

static SockNum::Ptr bindPort(uint16_t port, bool enable_reuse = true) {
    int fd = SockUtil::bindUdpSock(port, "127.0.0.1", enable_reuse);
    return fd == -1 ? nullptr : make_shared<SockNum>(fd, SockNum::Sock_UDP);
}

// 同时打开的随机端口不能重复；如果会重复，900个socket全部不重复的概率不到百万分之一
// The random ports which are open at the same time must be different. If they could be the same, the probability that
// 900 sockets all get different ports would be less than one in a million
static void testUniquePort() {
#if !defined(_WIN32)
    struct rlimit limit;
    CHECK(getrlimit(RLIMIT_NOFILE, &limit) == 0);
    if (limit.rlim_cur < kSocketCount + 100) {
        limit.rlim_cur = kSocketCount + 100;
        CHECK(setrlimit(RLIMIT_NOFILE, &limit) == 0);
    }
#endif
    vector<SockNum::Ptr> socks;
    set<uint16_t> ports;
    for (int i = 0; i < kSocketCount; ++i) {
        socks.emplace_back(bindPort(0));
        CHECK(socks.back());
        ports.emplace(SockUtil::get_local_port(socks.back()->rawFd()));
    }
    cout << "sockets: " << socks.size() << ", different ports: " << ports.size() << endl;
    CHECK(ports.size() == socks.size());
}

// 端口分配之后能否被其他socket复用，仍然由enable_reuse决定
// Whether the port can be shared by other sockets after it is allocated is still determined by enable_reuse
static void testSharePort() {
    auto shared = bindPort(0);
    CHECK(shared);
    CHECK(bindPort(SockUtil::get_local_port(shared->rawFd())));
#if !defined(_WIN32)
    // windows下其他socket设置SO_REUSEADDR后仍可能绑定成功，不检查
    // Another socket with SO_REUSEADDR may still be bound on windows, so it is not checked
    auto exclusive = bindPort(0, false);
    CHECK(exclusive);
    CHECK(!bindPort(SockUtil::get_local_port(exclusive->rawFd())));
#endif
}

// UdpClient使用随机端口时不能与其他socket共用；使用指定的端口时可以共用
// The port of UdpClient must not be shared with other sockets if it is random, and can be shared if it is specified
static void testUdpClient() {
    auto shared = bindPort(0);
    CHECK(shared);
    auto port = SockUtil::get_local_port(shared->rawFd());
    auto poller = EventPollerPool::Instance().getPoller();
    poller->sync([&]() {
        auto client = make_shared<UdpClient>(poller);
        client->setNetAdapter("127.0.0.1");
        client->startConnect("127.0.0.1", 9000, port);
        CHECK(client->get_local_port() == port);
#if !defined(_WIN32)
        // windows下其他socket设置SO_REUSEADDR后仍可能绑定成功，不检查
        // Another socket with SO_REUSEADDR may still be bound on windows, so it is not checked
        client = make_shared<UdpClient>(poller);
        client->setNetAdapter("127.0.0.1");
        client->startConnect("127.0.0.1", 9000);
        CHECK(client->get_local_port() != 0);
        CHECK(!bindPort(client->get_local_port()));
#endif
    });
}

// udp服务器监听随机端口时，各线程的监听socket和每个会话的socket都要绑定该端口
// If a udp server listens on a random port, the listening sockets of all threads and the sockets of all sessions must
// be bound to that port
static void testUdpServer() {
    auto server = make_shared<UdpServer>();
    server->start<EchoSession>(0, "127.0.0.1", [&](shared_ptr<EchoSession> &session) {
        if (session->get_local_port() != server->getPort()) {
            ++s_wrong_port_count;
        }
        ++s_session_count;
    });
    CHECK(server->getPort() != 0);

    atomic<int> echo_count { 0 };
    vector<Socket::Ptr> clients;
    for (int i = 0; i < kClientCount; ++i) {
        auto client = Socket::createSocket();
        client->setOnRead([&](const Buffer::Ptr &, struct sockaddr *, int) { ++echo_count; });
        CHECK(client->bindUdpSock(0, "127.0.0.1"));
        clients.emplace_back(std::move(client));
    }
    auto addr = SockUtil::make_sockaddr("127.0.0.1", server->getPort());
    for (auto &client : clients) {
        CHECK(client->send("1", 1, (struct sockaddr *)&addr) > 0);
    }
    for (int i = 0; i < 1000 && echo_count < kClientCount; ++i) {
        this_thread::sleep_for(chrono::milliseconds(10));
    }
    cout << "sessions: " << s_session_count << ", bound to a wrong port: " << s_wrong_port_count << ", echo: " << echo_count << endl;
    CHECK(s_session_count == kClientCount);
    CHECK(s_wrong_port_count == 0);
    CHECK(echo_count == kClientCount);
}

int main() {
    Logger::Instance().add(std::make_shared<ConsoleChannel>("ConsoleChannel", LError));
    Logger::Instance().setWriter(std::make_shared<AsyncLogWriter>());
    EventPollerPool::setPoolSize(kPollerCount);

    testUniquePort();
    testSharePort();
    testUdpClient();
    testUdpServer();
    cout << "test_randomUdpPort passed" << endl;
    // poller线程可能还在释放会话，所以直接退出，不析构全局对象
    // The poller threads may still be releasing the sessions, so exit without destroying the global objects
    _Exit(0);
}

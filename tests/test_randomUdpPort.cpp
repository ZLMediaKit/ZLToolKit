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
static constexpr int kProbeCount = 20000;
static constexpr int kClientCount = 32;
static constexpr int kPollerCount = 4;

static atomic<int> s_session_count { 0 };
static atomic<int> s_wrong_port_count { 0 };
static atomic<int> s_reply_count { 0 };
static atomic<bool> s_replied[kClientCount];

class EchoSession : public Session {
public:
    EchoSession(const Socket::Ptr &sock) : Session(sock) {}
    void onRecv(const Buffer::Ptr &buf) override { send(buf); }
    void onError(const SockException &) override {}
    void onManager() override {}
};

static SockNum::Ptr bindPort(uint16_t port, bool enable_reuse = true, const char *local_ip = "127.0.0.1") {
    int fd = SockUtil::bindUdpSock(port, local_ip, enable_reuse);
    return fd == -1 ? nullptr : make_shared<SockNum>(fd, SockNum::Sock_UDP);
}

// 同时打开的随机端口不能重复，无论这些socket是否已经连接到对端
// The random ports which are open at the same time must be different, no matter whether the sockets are connected
static void testUniquePort(const char *local_ip) {
#if !defined(_WIN32)
    struct rlimit limit;
    CHECK(getrlimit(RLIMIT_NOFILE, &limit) == 0);
    if (limit.rlim_cur < kSocketCount + 100) {
        limit.rlim_cur = kSocketCount + 100;
        CHECK(setrlimit(RLIMIT_NOFILE, &limit) == 0);
    }
#endif
    auto peer = SockUtil::make_sockaddr(SockUtil::is_ipv6(local_ip) && SockUtil::support_ipv6() ? "::1" : "127.0.0.1", 9);
    vector<SockNum::Ptr> socks;
    set<uint16_t> ports;
    for (int i = 0; i < kSocketCount; ++i) {
        socks.emplace_back(bindPort(0, true, local_ip));
        CHECK(socks.back());
        ports.emplace(SockUtil::get_local_port(socks.back()->rawFd()));
        if (i % 2) {
            // 系统没有ipv6回环地址时会失败，此时按未连接检查
            // It fails if there is no ipv6 loopback address, then the socket is checked as an unconnected one
            ::connect(socks.back()->rawFd(), (struct sockaddr *)&peer, SockUtil::get_sock_len((struct sockaddr *)&peer));
        }
    }
    cout << "sockets: " << socks.size() << ", different ports: " << ports.size() << endl;
    CHECK(ports.size() == socks.size());

    // 再逐个分配并关闭端口，数量大于windows和macos的随机端口总数(16384)，这样即使系统按顺序分配，也会轮到上面正在使用的端口
    // Then allocate and close more ports one by one. There are only 16384 random ports on windows and macos, so the turn
    // of the ports in use comes even if the system allocates them in order
    for (int i = 0; i < kProbeCount; ++i) {
        auto sock = bindPort(0, true, local_ip);
        CHECK(sock);
        CHECK(!ports.count(SockUtil::get_local_port(sock->rawFd())));
    }
}

// 端口分配之后能否被其他socket复用，仍然由enable_reuse决定
// 双方绑定的地址相同时，各系统的结果是一致的；windows的依据是微软文档中同一用户的绑定结果表
// Whether the port can be shared by other sockets after it is allocated is still determined by enable_reuse.
// The result is the same on all the systems if both sockets are bound to the same address. For windows, it is specified
// by the table of the bind calls made under the same user account in
// https://learn.microsoft.com/en-us/windows/win32/winsock/using-so-reuseaddr-and-so-exclusiveaddruse
static void testSharePort(const char *local_ip) {
    auto shared = bindPort(0, true, local_ip);
    CHECK(shared);
    CHECK(bindPort(SockUtil::get_local_port(shared->rawFd()), true, local_ip));

    auto exclusive = bindPort(0, false, local_ip);
    CHECK(exclusive);
    CHECK(!bindPort(SockUtil::get_local_port(exclusive->rawFd()), true, local_ip));
}

// UdpClient的端口不能与其他socket共用，无论是随机分配的还是指定的
// The port of UdpClient must not be shared with other sockets, no matter whether it is random or specified
static void testUdpClient() {
    auto poller = EventPollerPool::Instance().getPoller();
    poller->sync([&]() {
        auto client = make_shared<UdpClient>(poller);
        client->setNetAdapter("127.0.0.1");
        client->startConnect("127.0.0.1", 9000);
        auto port = client->get_local_port();
        CHECK(port != 0);
        CHECK(!bindPort(port));

        // 在poller线程且不在client的回调中重连时，原来的socket先关闭，所以可以继续使用同一个端口
        // The old socket is closed first when reconnecting in the poller thread and not in a callback of the client, so the
        // same port can still be used
        client->startConnect("127.0.0.1", 9000, port);
        CHECK(client->get_local_port() == port);
        CHECK(!bindPort(port));

        // 指定的端口已被占用时应绑定失败，即使占用者开启了端口复用
        // Binding must fail if the specified port is in use, even if port reuse is enabled for the socket using it
        auto shared = bindPort(0);
        CHECK(shared);
        client->startConnect("127.0.0.1", 9000, SockUtil::get_local_port(shared->rawFd()));
        CHECK(!client->getSock()->alive());
    });
}

// udp服务器监听随机端口时，各线程的监听socket和每个会话的socket都要绑定该端口
// If a udp server listens on a random port, the listening sockets of all threads and the sockets of all sessions must
// be bound to that port
static void testUdpServer() {
    // 监听时在本线程创建各线程的监听socket，会话的socket之后在poller线程创建
    // The listening sockets of all threads are created in this thread when the server starts, and the sockets of the
    // sessions are created in the poller threads later
    vector<Socket::Ptr> listeners;
    auto main_thread = this_thread::get_id();
    auto server = make_shared<UdpServer>();
    server->setOnCreateSocket([&listeners, main_thread](const EventPoller::Ptr &poller, const Buffer::Ptr &, struct sockaddr *, int) {
        auto socket = Socket::createSocket(poller, false);
        if (this_thread::get_id() == main_thread) {
            listeners.emplace_back(socket);
        }
        return socket;
    });
    server->start<EchoSession>(0, "127.0.0.1", [&](shared_ptr<EchoSession> &session) {
        if (session->get_local_port() != server->getPort()) {
            ++s_wrong_port_count;
        }
        ++s_session_count;
    });
    CHECK(server->getPort() != 0);
    CHECK(listeners.size() == kPollerCount);
    for (auto &listener : listeners) {
        CHECK(listener->get_local_port() == server->getPort());
    }

    vector<Socket::Ptr> clients;
    for (int i = 0; i < kClientCount; ++i) {
        auto client = Socket::createSocket();
        client->setOnRead([i](const Buffer::Ptr &, struct sockaddr *, int) {
            if (!s_replied[i].exchange(true)) {
                ++s_reply_count;
            }
        });
        CHECK(client->bindUdpSock(0, "127.0.0.1"));
        clients.emplace_back(std::move(client));
    }
    auto addr = SockUtil::make_sockaddr("127.0.0.1", server->getPort());
    // udp包可能丢失，例如windows下由共用端口的哪个socket收到是不确定的，会话的socket连接对端时还会丢弃已排队的包；
    // 所以没有收到回复的客户端每100毫秒重发，最多10秒
    // Packets may be lost. For example, on windows, it is indeterminate which of the sockets sharing the port receives a
    // packet, and the queued packets are discarded when the socket of a session is connected. So the clients without a
    // reply send again every 100 milliseconds, for 10 seconds at most
    for (int i = 0; i < 1000 && s_reply_count < kClientCount; ++i) {
        for (int j = 0; i % 10 == 0 && j < kClientCount; ++j) {
            if (!s_replied[j]) {
                clients[j]->send("1", 1, (struct sockaddr *)&addr);
            }
        }
        this_thread::sleep_for(chrono::milliseconds(10));
    }
    cout << "sessions: " << s_session_count << ", bound to a wrong port: " << s_wrong_port_count << ", replies: " << s_reply_count << endl;
    CHECK(s_wrong_port_count == 0);
    CHECK(s_reply_count == kClientCount);
    CHECK(s_session_count >= kClientCount);
}

int main() {
    Logger::Instance().add(std::make_shared<ConsoleChannel>("ConsoleChannel", LError));
    Logger::Instance().setWriter(std::make_shared<AsyncLogWriter>());
    EventPollerPool::setPoolSize(kPollerCount);

    // udp服务器默认监听"::"
    // A udp server listens on "::" by default
    for (auto local_ip : { "127.0.0.1", "::" }) {
        testUniquePort(local_ip);
        testSharePort(local_ip);
    }
    testUdpClient();
    testUdpServer();
    cout << "test_randomUdpPort passed" << endl;
    // poller线程可能还在释放会话，所以直接退出，不析构全局对象
    // The poller threads may still be releasing the sessions, so exit without destroying the global objects
    _Exit(0);
}

/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

// 回归用例：其他线程给poller添加socket监听(accept新连接，或绑定udp端口)时，会获取该poller共享的读缓存，
// 此时该poller线程也可能正在获取，不应相互影响。
// Regression test: when another thread adds a socket to a poller (accepting a connection or binding a udp port),
// it gets the shared read buffer of that poller, while the poller thread may be getting it too.

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "Network/Socket.h"
#include "Thread/semaphore.h"
#include "Util/logger.h"

using namespace std;
using namespace toolkit;

// clang-format off
#define CHECK(exp)                                                                                                     \
    do {                                                                                                               \
        if (!(exp)) {                                                                                                  \
            cerr << "test_pollerSharedBuffer failed: " << #exp << ", line " << __LINE__ << endl;                       \
            _Exit(1);                                                                                                  \
        }                                                                                                              \
    } while (0)
// clang-format on

static constexpr int kCount = 500;

// 在poller线程不断获取共享的读缓存；持有期间，再次获取的必须是同一个对象
// Keep getting the shared read buffer on the poller thread, it must be the same object as long as it is held
static void checkBuffer(const EventPoller::Ptr &poller, bool udp, const shared_ptr<atomic<bool>> &running) {
    poller->async(
        [=]() {
            for (int i = 0; i < 100; ++i) {
                auto buffer = poller->getSharedBuffer(udp);
                for (int j = 0; j < 10; ++j) {
                    CHECK(poller->getSharedBuffer(udp) == buffer);
                }
            }
            if (*running) {
                checkBuffer(poller, udp, running);
            }
        },
        false);
}

// 新连接归属poller，由另一个线程accept
// The accepted connections belong to poller, but they are accepted on another thread
static void testAccept(const EventPoller::Ptr &listen_poller, const EventPoller::Ptr &poller) {
    auto running = make_shared<atomic<bool>>(true);
    checkBuffer(poller, false, running);

    semaphore finished;
    auto listener = Socket::createSocket(listen_poller, false);
    listener->setOnBeforeAccept([&](const EventPoller::Ptr &) { return Socket::createSocket(poller, false); });
    listener->setOnAccept([&](Socket::Ptr &sock, shared_ptr<void> &complete) {
        poller->async(
            [&, sock, complete]() {
                // 持有sock，直到对端关闭连接
                // Hold sock until the peer closes the connection
                auto received = make_shared<string>();
                sock->setOnRead([received](const Buffer::Ptr &buf, struct sockaddr *, int) { received->append(buf->data(), buf->size()); });
                auto holder = make_shared<Socket::Ptr>(sock);
                sock->setOnErr([&, holder, received](const SockException &) {
                    CHECK(*received == "1");
                    *holder = nullptr;
                    finished.post();
                });
            },
            false);
        // 等待poller线程先释放complete，这样最后由本线程添加监听
        // Wait for the poller thread to release complete first, so that this thread adds the socket to the poller
        while (complete.use_count() > 1) {
            this_thread::yield();
        }
    });
    CHECK(listener->listen(0, "127.0.0.1"));

    for (int i = 0; i < kCount; ++i) {
        auto client = Socket::createSocket(listen_poller);
        client->setOnErr([](const SockException &) {});
        client->connect("127.0.0.1", listener->get_local_port(), [&](const SockException &ex) {
            CHECK(!ex);
            CHECK(client->send("1") == 1);
            client->closeSock();
        });
        CHECK(finished.wait(10000));
        listen_poller->sync([&]() { client.reset(); });
    }
    listen_poller->sync([&]() { listener.reset(); });
    poller->sync([&]() { *running = false; });
}

// 在其他线程绑定udp端口
// Bind udp ports on another thread
static void testBindUdp(const EventPoller::Ptr &poller) {
    auto running = make_shared<atomic<bool>>(true);
    checkBuffer(poller, true, running);
    for (int i = 0; i < kCount; ++i) {
        CHECK(Socket::createSocket(poller)->bindUdpSock(0, "127.0.0.1"));
        poller->sync([]() {});
    }
    poller->sync([&]() { *running = false; });
}

int main() {
    Logger::Instance().add(std::make_shared<ConsoleChannel>());
    Logger::Instance().setWriter(std::make_shared<AsyncLogWriter>());

    EventPollerPool::setPoolSize(2);
    vector<EventPoller::Ptr> pollers;
    EventPollerPool::Instance().for_each([&](const TaskExecutor::Ptr &executor) { pollers.emplace_back(static_pointer_cast<EventPoller>(executor)); });
    testAccept(pollers[0], pollers[1]);
    testBindUdp(pollers[1]);
    cout << "test_pollerSharedBuffer passed" << endl;
    return 0;
}

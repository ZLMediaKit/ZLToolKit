/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

// 日志标识回归用例：标识必须属于打印日志的对象，宁可为空也不能是其他对象的
// Regression tests for the log label: a log carries the label of the object printing it; the label may be missing but must
// never be the one of another object.

#include <chrono>
#include <functional>
#include <iostream>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "Network/TcpClient.h"
#include "Network/TcpServer.h"
#include "Network/UdpClient.h"
#include "Network/UdpServer.h"
#include "Util/NoticeCenter.h"
#include "Util/RingBuffer.h"
#include "Util/logger.h"

using namespace std;
using namespace toolkit;

namespace {

void expect(bool cond, const string &message) {
    if (!cond) {
        throw runtime_error(message);
    }
}

LogLabel makeLabel(const string &label) {
    return make_shared<const string>(label);
}

string currentLabel() {
    auto label = LogLabelScope::current();
    return label ? *label : "";
}

// 记录实际写出的日志：内容 --> 标识
// Record the logs actually written: content --> labels
class RecordChannel : public LogChannel {
public:
    RecordChannel() : LogChannel("RecordChannel", LTrace) {}

    void write(const Logger &logger, const LogContextPtr &ctx) override {
        lock_guard<mutex> lck(_mtx);
        _logs[ctx->str()].emplace_back(ctx->_flag);
        _count += ctx->_repeat ? ctx->_repeat : 1;
    }

    // 日志总条数，包括被合并的日志
    // The total number of logs, including the merged ones
    int count() {
        lock_guard<mutex> lck(_mtx);
        return _count;
    }

    vector<string> get(const string &content) {
        lock_guard<mutex> lck(_mtx);
        return _logs[content];
    }

private:
    mutex _mtx;
    int _count = 0;
    map<string, vector<string>> _logs;
};

shared_ptr<RecordChannel> s_channel;

// 等待日志出现，并要求其标识全部与预期一致
// Wait for the log and require all its labels to match
void expectLog(const string &content, const string &label, size_t count = 1) {
    vector<string> labels;
    for (int i = 0; i < 1000 && labels.size() < count; ++i) {
        labels = s_channel->get(content);
        this_thread::sleep_for(chrono::milliseconds(10));
    }
    expect(labels.size() >= count, "log not found: " + content);
    for (auto &item : labels) {
        expect(item == label, "log \"" + content + "\" expect label \"" + label + "\", but got \"" + item + "\"");
    }
}

void testScope() {
    expect(currentLabel().empty(), "no label by default");
    auto a = makeLabel("a");
    auto b = makeLabel("b");
    {
        LogLabelScope scope_a(a);
        expect(currentLabel() == "a", "scope should take effect");
        {
            LogLabelScope scope_b(b);
            expect(currentLabel() == "b", "inner scope should win");
            LogLabelScope clear;
            expect(currentLabel().empty(), "label should be cleared");
        }
        expect(currentLabel() == "a", "outer label should be restored");
        try {
            LogLabelScope scope_b(b);
            throw runtime_error("");
        } catch (exception &) {
        }
        expect(currentLabel() == "a", "outer label should be restored after an exception");

        // 拥有者在作用域内释放了标识，作用域仍然持有
        // The owner released the label within the scope, which still holds it
        a = nullptr;
        expect(currentLabel() == "a", "the scope should hold the label");
        a = makeLabel("a");

        // 同一次事件内更换了标识(例如长连接的下一个请求)，后续日志必须使用新标识
        // The label is replaced while handling an event (next request of a keep-alive connection for instance), the logs
        // printed afterwards must carry the new one
        LogLabelScope scope_live(&a);
        a = makeLabel("a2");
        expect(currentLabel() == "a2", "changing the label should take effect immediately");
        a = nullptr;
        expect(currentLabel().empty(), "resetting the label should take effect immediately");

        a = makeLabel("a3");
        string other_thread = "unset";
        thread([&]() { other_thread = currentLabel(); }).join();
        expect(other_thread.empty(), "label must not leak to other threads");
    }
    expect(currentLabel().empty(), "label should be removed after the scope");
}

void testLogContext() {
    auto a = makeLabel("a");
    auto b = makeLabel("b");
    InfoL << "log without scope";
    for (int i = 0; i < 100; ++i) {
        // 位置和内容都相同时，标识不同也要合并
        // Logs with the same location and content are merged, even if their labels are different
        LogLabelScope scope(i % 2 ? b : a);
        InfoL << "log of several objects";
    }
    {
        LogLabelScope scope(a);
        LogContextCapture(getLogger(), LInfo, __FILE__, __FUNCTION__, __LINE__, "explicit") << "log with explicit flag";
    }
    expectLog("log without scope", "");
    expectLog("log with explicit flag", "explicit");
    // 日志按顺序异步写入，等到最后一条即可
    // Logs are written asynchronously in order, waiting for the last one is enough
    InfoL << "log context done";
    expectLog("log context done", "");
    // 合并后打印的是第一条和最后一条，标识属于各自的对象
    // The first and the last one are printed after merging, each with the label of its own object
    auto merged = s_channel->get("log of several objects");
    expect(merged.size() < 100, "repeated logs of several objects should be merged");
    expect(merged.front() == "a" && merged.back() == "b", "merged logs should carry the label of their own objects");
}

// 未设置写日志器时，多个线程可以同时写日志
// Several threads can write logs at the same time when the log writer is not set
void testWithoutWriter() {
    Logger logger("logger without writer");
    auto channel = make_shared<RecordChannel>();
    logger.add(channel);
    vector<thread> threads;
    for (int i = 0; i < 8; ++i) {
        threads.emplace_back([&, i]() {
            // 线程名不同的日志不会合并
            // Logs of threads with different names are not merged
            setThreadName(("log thread " + to_string(i)).data());
            for (int j = 0; j < 10000; ++j) {
                LogContextCapture(logger, LInfo, __FILE__, __FUNCTION__, __LINE__) << "log of several threads";
            }
        });
    }
    for (auto &item : threads) {
        item.join();
    }
    // 写入不同的日志后，最后一批重复日志才会打印
    // The last batch of repeated logs is printed after writing a different log
    LogContextCapture(logger, LInfo, __FILE__, __FUNCTION__, __LINE__) << "log of several threads done";
    expect(channel->count() == 8 * 10000 + 1, "logs of several threads are lost");
}

void testCallback() {
    auto poller = EventPollerPool::Instance().getPoller();
    using Ring = RingBuffer<string>;
    string changed;
    auto ring = make_shared<Ring>(32, [&](int) { changed += currentLabel(); });
    // 未设置标识、设置了标识的读者
    // A reader without label and another one with label
    Ring::RingReader::Ptr readers[2];
    string read[2], message[2], detach[2];
    poller->sync([&]() {
        for (int i = 0; i < 2; ++i) {
            read[i] = message[i] = detach[i] = "unset";
            readers[i] = ring->attach(poller, false);
            if (i) {
                readers[i]->setLogLabel(makeLabel("reader"));
            }
            readers[i]->setReadCB([&, i](const string &) { read[i] = currentLabel(); });
            readers[i]->setMessageCB([&, i](const Any &) { message[i] = currentLabel(); });
            readers[i]->setDetachCB([&, i]() { detach[i] = currentLabel(); });
        }
    });

    string listener = "unset";
    static const string s_event = "test_logLabel";
    NoticeCenter::Instance().addListener(&listener, s_event, [&](int) { listener = currentLabel(); });

    auto writer = makeLabel("writer");
    string after, posted = "unset";
    // 写入者与读者、监听者在同一个线程
    // The writer runs in the same thread as the reader and the listener
    poller->sync([&]() {
        LogLabelScope scope(writer);
        ring->write("data");
        ring->sendMessage(Any());
        NoticeCenter::Instance().emitEvent(s_event, 1);
        // 投递到当前线程会立即执行，也不能带上投递者的标识，否则是否带标识取决于对方恰好在哪个线程
        // Executed immediately since posted to the current thread, the label of the poster must not be carried either,
        // otherwise it depends on which thread the target happens to be in
        poller->async([&]() { posted = currentLabel(); });
        after = currentLabel();
    });
    poller->sync([&]() {
        LogLabelScope scope(writer);
        // 增加、减少一个读者
        // Add and remove a reader
        ring->attach(poller, false);
        ring = nullptr;
    });
    for (int i = 0; i < 2; ++i) {
        poller->async([]() {}, false);
        poller->sync([]() {});
    }
    NoticeCenter::Instance().delListener(&listener, s_event);

    for (int i = 0; i < 2; ++i) {
        string label = i ? "reader" : "";
        expect(read[i] == label, "wrong label while reading the ring: " + read[i]);
        expect(message[i] == label, "wrong label while receiving a ring message: " + message[i]);
        expect(detach[i] == label, "wrong label while being detached from the ring: " + detach[i]);
    }
    expect(changed.empty(), "the reader count callback must not carry the label of a reader: " + changed);
    expect(posted.empty(), "an async task must not carry the label of the poster: " + posted);
    expect(listener.empty(), "listener must not carry the label of the emitter: " + listener);
    expect(after == "writer", "label of the writer should be restored");
}

// 收到的内容即为自己的新标识，"close"则断开
// The received content becomes the new label, "close" to disconnect
class LabelSession : public Session {
public:
    LabelSession(const Socket::Ptr &sock) : Session(sock) {
        // 会话创建于监听socket的事件内
        // The session is created within an event of the listening socket
        InfoL << "session created";
    }

    void onRecv(const Buffer::Ptr &buf) override {
        string name = buf->toString();
        if (name == "close") {
            shutdown();
            return;
        }
        InfoL << "before " << name;
        setLogLabel(makeLabel(name));
        _name = name;
        InfoL << "session recv " << name;
        SockSender::send(name);
    }
    void onError(const SockException &err) override { InfoL << "session error " << _name; }
    void onManager() override {
        if (!_name.empty()) {
            InfoL << "session manager " << _name;
        }
    }

private:
    string _name;
};

template <typename Client>
class LabelClient : public Client {
public:
    LabelClient(const string &name, const string &peer) : _name(name), _peer(peer) { this->setLogLabel(makeLabel(name)); }

    void onRecv(const Buffer::Ptr &buf) override { InfoL << "client recv " << _name; }
    void onError(const SockException &err) override { InfoL << "client error " << _name; }
    void onManager() override { InfoL << "client manager " << _name; }

protected:
    string _name;
    string _peer;
};

class LabelTcpClient : public LabelClient<TcpClient> {
public:
    using LabelClient<TcpClient>::LabelClient;
    void onConnect(const SockException &err) override {
        InfoL << "client connect " << _name;
        SockSender::send(_peer);
    }
};

void testNetwork() {
    auto tcp_server = make_shared<TcpServer>();
    tcp_server->start<LabelSession>(0, "127.0.0.1");
    auto udp_server = make_shared<UdpServer>();
    udp_server->start<LabelSession>(0, "127.0.0.1");

    vector<shared_ptr<LabelTcpClient>> clients;
    vector<string> names = { "s1", "s2", "s3" };
    for (auto &name : names) {
        auto client = make_shared<LabelTcpClient>("client " + name, name);
        client->startConnect("127.0.0.1", tcp_server->getPort());
        clients.emplace_back(client);
    }

    vector<Socket::Ptr> udp_clients;
    auto poller = EventPollerPool::Instance().getPoller();
    for (string name : { "u1", "u2" }) {
        auto sock = Socket::createSocket(poller, false);
        sock->bindUdpSock(0, "127.0.0.1");
        auto addr = SockUtil::make_sockaddr("127.0.0.1", udp_server->getPort());
        sock->bindPeerAddr((struct sockaddr *)&addr);
        sock->setLogLabel(makeLabel("client " + name));
        sock->setOnRead([name](Buffer::Ptr &, struct sockaddr *, int) { InfoL << "client recv client " << name; });
        sock->send(name);
        udp_clients.emplace_back(sock);
    }

    expectLog("session created", "", 5);
    for (string name : { "s1", "s2", "s3", "u1", "u2" }) {
        expectLog("before " + name, "");
        expectLog("session recv " + name, name);
        expectLog("client recv client " + name, "client " + name);
        expectLog("session manager " + name, name);
    }
    for (auto &name : names) {
        expectLog("client connect client " + name, "client " + name);
        expectLog("client manager client " + name, "client " + name);
    }

    // 同一条连接更换标识后，旧标识不能残留
    // The old label must not remain after the same connection changes its label
    clients[0]->SockSender::send("s4");
    expectLog("before s4", "s1");
    expectLog("session recv s4", "s4");
    expectLog("session manager s4", "s4");

    clients[1]->SockSender::send("close");
    expectLog("session error s2", "s2");
    expectLog("client error client s2", "client s2");

    // 不在自身事件内主动断开
    // Disconnected outside of its own events
    clients[2]->getPoller()->sync([&]() { clients[2]->shutdown(); });
    expectLog("client error client s3", "client s3");

    // 在所属线程释放，避免进程退出时连接仍在处理事件
    // Release in the owner thread, so that no connection is still handling events when the process exits
    poller->sync([&]() {
        clients.clear();
        udp_clients.clear();
    });
    // 客户端释放后连接才真正关闭
    // The connections are not really closed until the clients are released
    expectLog("session error s3", "s3");
    expectLog("session error s4", "s4");
    poller->sync([&]() {
        tcp_server = nullptr;
        udp_server = nullptr;
    });
    poller->sync([]() {});
}

// 两个会话共用一个socket时，其标识属于最先设置的会话
// When two sessions share a socket, its label belongs to the session setting it first
void testSharedSocket() {
    auto poller = EventPollerPool::Instance().getPoller();
    auto sock = Socket::createSocket(poller, false);
    LabelSession first(sock), second(sock);
    first.setLogLabel(makeLabel("first"));
    second.setLogLabel(makeLabel("second"));
    expect(*sock->getLogLabel() == "first", "label of the shared socket is overwritten: " + *sock->getLogLabel());
    expect(*second.getLogLabel() == "second", "the session should still have its own label");
    first.setLogLabel(makeLabel("renamed"));
    expect(*sock->getLogLabel() == "renamed", "the first session should be able to change the label of its socket");
    first.setLogLabel(nullptr);
    expect(!sock->getLogLabel(), "the first session should be able to clear the label of its socket");
}

#if defined(__linux__)
// 会话的socket收到其他对端的数据时会创建新会话，新会话不能带上该会话的标识
// A new session is created when the socket of a session receives data of another peer, it must not carry the label of that
// session
void testUdpDispatch() {
    auto poller = EventPollerPool::Instance().getPoller();
    auto server = make_shared<UdpServer>();
    vector<Socket::Ptr> sockets;
    server->setOnCreateSocket([&](const EventPoller::Ptr &poller, const Buffer::Ptr &, struct sockaddr *, int) {
        sockets.emplace_back(Socket::createSocket(poller, false));
        return sockets.back();
    });
    server->start<LabelSession>(0, "127.0.0.1");
    vector<Socket::Ptr> clients;
    auto send = [&](const string &name) {
        auto sock = Socket::createSocket(poller, false);
        sock->bindUdpSock(0, "127.0.0.1");
        auto addr = SockUtil::make_sockaddr("127.0.0.1", server->getPort());
        sock->bindPeerAddr((struct sockaddr *)&addr);
        sock->send(name);
        clients.emplace_back(sock);
    };
    send("d0");
    expectLog("session recv d0", "d0");
    // 解除第一个会话socket的对端绑定，相当于停留在bind与connect之间，系统会把部分新对端的数据分给它
    // Dissolve the association of the socket of the first session as if it stayed between bind and connect, so that the
    // system delivers the data of some new peers to it
    poller->sync([&]() {
        struct sockaddr addr = {};
        addr.sa_family = AF_UNSPEC;
        expect(::connect(sockets.back()->rawFD(), &addr, sizeof(addr)) == 0, "dissolve the association failed");
    });
    for (int i = 1; i <= 16; ++i) {
        send("d" + to_string(i));
    }
    for (int i = 1; i <= 16; ++i) {
        expectLog("session recv d" + to_string(i), "d" + to_string(i));
    }
    expectLog("session created", "");
    poller->sync([&]() {
        clients.clear();
        server = nullptr;
        sockets.clear();
    });
    poller->sync([]() {});
}
#endif

} // namespace

int main() {
    s_channel = make_shared<RecordChannel>();
    Logger::Instance().add(s_channel);
    Logger::Instance().add(make_shared<ConsoleChannel>());
    // 多线程写日志必须使用异步写入
    // Asynchronous writing is required for logs of several threads
    Logger::Instance().setWriter(make_shared<AsyncLogWriter>());
    // 所有对象共用一个线程，最容易互相串标识
    // Every object shares a single thread, which is the easiest way to mix labels up
    EventPollerPool::setPoolSize(1);
    try {
        testScope();
        testLogContext();
        testWithoutWriter();
        testCallback();
        testNetwork();
        testSharedSocket();
#if defined(__linux__)
        testUdpDispatch();
#endif
    } catch (const exception &ex) {
        cerr << "test failed: " << ex.what() << endl;
        return 1;
    }
    cout << "all log label tests passed" << endl;
    return 0;
}

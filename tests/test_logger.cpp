/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

#include <atomic>
#include <climits>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <vector>
#if defined(_MSC_VER)
#include <process.h>
#endif
#if !defined(_WIN32)
#include <unistd.h>
#endif
#include "Network/Socket.h"
#include "Util/File.h"
#include "Util/NoticeCenter.h"
#include "Util/logger.h"
using namespace std;
using namespace toolkit;

#define CHECK(exp)                                                                                                     \
    do {                                                                                                               \
        if (!(exp)) {                                                                                                  \
            cerr << "test_logger failed: " << #exp << ", line " << __LINE__ << endl;                                   \
            _Exit(1);                                                                                                  \
        }                                                                                                              \
    } while (0)

// 捕获日志内容与标记，供断言使用
// Captures the formatted line and the tag of each log, for assertions
class CaptureChannel : public LogChannel {
public:
    CaptureChannel() : LogChannel("capture", LTrace) {}

    void write(const Logger &logger, const LogContextPtr &ctx) override {
        if (_level > ctx->_level) {
            return;
        }
        ostringstream ost;
        format(logger, ost, ctx, true);
        _lines.push_back(ost.str());
        _tags.push_back(ctx->_tag);
        _contexts.push_back(ctx);
    }

    vector<string> _lines;
    vector<string> _tags;
    vector<LogContextPtr> _contexts;
};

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
            InfoL << LogOption::obj(_obj_times, 3) << "LogOption::obj: this object logs at most 3 times, i=" << i;
        }
    }

    // 按线程限制打印次数，每个线程最多打印2次
    void testThread() {
        for (int i = 0; i < 4; ++i) {
            InfoL << LogOption::thread(2) << "LogOption::thread: this thread logs at most 2 times, i=" << i;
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
            InfoL << LogOption::thread() << "LogOption::thread: default limit prints only once, i=" << i;
        }
    }

    // 自定义日志标记与key=value输出
    void testTagAndKv() {
        InfoL << LogOption::tag("MyTag") << "LogOption::tag: use a custom tag instead of the logger name";

        int code = 0;
        string msg = "success";
        InfoL << LOG_KV(code) << LOG_KV(msg);

        int size = 1024;
        // 一次输出多组key=value，每个参数名都会自动成为key
        InfoL << LOG_KV(size, msg) << "multiple key=value pairs in one log";
    }

    // 多个选项可以组合使用：限制次数 + 自定义标记 + key=value
    void testCombine() {
        for (int i = 0; i < 3; ++i) {
            InfoL << LogOption::obj(_combo_times, 1) << LogOption::tag("Combo") << LOG_KV(i) << "multiple options combined, printed only once";
        }
    }

    // trace id：线程级设置、LogOption覆盖以及TRACE_CTX作用域
    void testTraceID() {
        InfoL << "trace id: no trace id in this log";

        LogContext::setTraceID("thread-trace-id");
        InfoL << "trace id: set by LogContext::setTraceID for the current thread";
        InfoL << LogOption::traceID("option-trace-id") << "trace id: overridden by LogOption::traceID for this log";
        InfoL << LogOption::traceID("") << "trace id: cleared by LogOption::traceID(\"\") for this log";
        LogContext::setTraceID("");

        {
            TRACE_CTX("scope-trace-id");
            InfoL << "trace id: set by TRACE_CTX in this scope";
        }
        InfoL << "trace id: cleared after leaving the TRACE_CTX scope";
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
            WarnL << "last.log symlink does not exist: " << link;
        }
#else
        InfoL << "last.log symlink is not supported on Windows";
#endif
    }

private:
    void logProcessLevel(int index) { InfoL << LogOption::process(5) << "LogOption::process: this process (all threads) logs at most 5 times, i=" << index; }

private:
    int _obj_times = 0;
    int _combo_times = 0;
};

// 持锁调用通道时，EventChannel 的同步监听器若等待另一个线程写日志会死锁
// If the logger lock is held while calling channels, a synchronous EventChannel listener
// waiting for another thread to log deadlocks
static void checkEventChannelNoDeadlock() {
    Logger sync_logger("deadlock_test");
    // EventChannel级别为LInfo，只广播trigger；worker写LDebug，不会再次触发监听器造成递归，
    // 但仍会进入writeChannels竞争_logger的_mutex
    // The EventChannel filters at LInfo so only the trigger broadcasts; the worker logs at LDebug
    // to avoid re-entering the listener, yet still enters writeChannels to contend for _mutex
    auto event = make_shared<EventChannel>("event", LInfo);
    sync_logger.add(event);
    auto done = make_shared<atomic<bool>>(false);
    void *tag = nullptr;
    NoticeCenter::Instance().addListener(tag, EventChannel::getBroadcastLogEventName(), [&](BroadcastLogEventArgs) {
        thread worker([&]() {
            {
                // 在作用域结束时析构cap并真正执行writeChannels，之后才置位done
                // Let cap destruct and actually run writeChannels before setting done
                LogContextCapture cap(sync_logger, LDebug, __FILE__, __FUNCTION__, __LINE__);
                cap << "worker log";
            }
            done->store(true);
        });
        for (int i = 0; i < 200 && !done->load(); ++i) {
            this_thread::sleep_for(chrono::milliseconds(10));
        }
        CHECK(done->load());
        worker.join();
    });
    {
        LogContextCapture cap(sync_logger, LInfo, __FILE__, __FUNCTION__, __LINE__);
        cap << "trigger event";
    }
    NoticeCenter::Instance().delListener(tag, EventChannel::getBroadcastLogEventName());
}

// 保存的 LOG_KV 选项在后续语句使用时，不能访问已销毁的实参
// A saved LOG_KV option applied in a later statement must not read destroyed operands
static void checkSavedKvOption() {
    Logger logger("kv_test");
    auto sink = make_shared<CaptureChannel>();
    logger.add(sink);
    auto opt = LogOption::kv("rvalue_key", string("rvalue_value_long_enough_for_heap"));
    // 覆盖刚释放的堆内存，让悬垂引用更容易暴露
    // Overwrite recently freed heap memory so a dangling reference surfaces reliably
    string churn(40, 'X');
    CHECK(churn.size() == 40);
    {
        LogContextCapture cap(logger, LInfo, "kv_case.cpp", "fn", 1);
        cap << opt << " tail";
    }
    CHECK(sink->_lines.size() == 1);
    CHECK(sink->_lines[0].find("(rvalue_key=rvalue_value_long_enough_for_heap)") != string::npos);

    int left_val = 42;
    auto multi = LogOption::kv("left", left_val, "right", string("rval_long_enough_for_heap"));
    string churn2(40, 'Y');
    CHECK(churn2.size() == 40);
    {
        LogContextCapture cap(logger, LInfo, "kv_case.cpp", "fn", 2);
        cap << multi;
    }
    CHECK(sink->_lines.size() == 2);
    CHECK(sink->_lines[1].find("(left=42)") != string::npos);
    CHECK(sink->_lines[1].find("(right=rval_long_enough_for_heap)") != string::npos);

    // LOG_KV多参数宏展开成多对(key=value)
    // The multi-argument LOG_KV macro expands into several (key=value) pairs
    int size = 1024;
    string status = "ok";
    {
        LogContextCapture cap(logger, LInfo, "kv_case.cpp", "fn", 3);
        cap << LOG_KV(size, status);
    }
    CHECK(sink->_lines.size() == 3);
    CHECK(sink->_lines[2].find("(size=1024)") != string::npos);
    CHECK(sink->_lines[2].find("(status=ok)") != string::npos);
    int a = 1, b = 2, c = 3, d = 4, e = 5, f = 6, g = 7, h = 8;
    auto saved = LOG_KV(size, status, a, b, c, d, e, f, g, h);
    size = 0;
    status.clear();
    LogContext record(LInfo, "kv_case.cpp", "fn", 4);
    saved(record);
    CHECK(record.str() == "(size=1024) (status=ok) (a=1) (b=2) (c=3) (d=4) (e=5) (f=6) (g=7) (h=8)");

    // 键值对与前后内容之间只保留一个空格，结果不含首尾空格
    // Single spaces separate pairs and adjacent content; no leading or trailing spaces
    LogContext spaced(LInfo, "kv_case.cpp", "fn", 5);
    auto kv1 = LOG_KV(size, status);
    auto kv2 = LOG_KV(a, b);
    spaced << "prefix";
    kv1(spaced);
    kv2(spaced);
    spaced << "suffix";
    CHECK(spaced.str() == "prefix (size=0) (status=) (a=1) (b=2) suffix");
    LogContext leading(LInfo, "kv_case.cpp", "fn", 6);
    auto kv3 = LOG_KV(a);
    kv3(leading);
    leading << " tail";
    CHECK(leading.str() == "(a=1) tail");
}

// 复用同一个 tag 选项时，每次都应带上标记
// Reusing the same tag option must supply the tag on every application
static void checkReusableTagOption() {
    Logger logger("tag_test");
    auto sink = make_shared<CaptureChannel>();
    logger.add(sink);
    auto tag = LogOption::tag("MyTag");
    for (int i = 0; i < 2; ++i) {
        LogContextCapture cap(logger, LInfo, "tag_case.cpp", "fn", 1);
        cap << tag << " msg" << i;
    }
    CHECK(sink->_lines.size() == 2);
    CHECK(sink->_tags[0] == "MyTag");
    CHECK(sink->_tags[1] == "MyTag");
}

// LogOption::level 可提升或降低本条日志的级别，并与其它选项组合使用
// LogOption::level promotes or demotes the level of this log line and combines with other options
static void checkLevelOption() {
    Logger logger("level_test");
    auto sink = make_shared<CaptureChannel>();
    sink->setLevel(LWarn);
    logger.add(sink);
    {
        LogContextCapture cap(logger, LInfo, "level_case.cpp", "fn", 1);
        cap << "filtered";
    }
    {
        LogContextCapture cap(logger, LDebug, "level_case.cpp", "fn", 2);
        cap << LogOption::level(LWarn) << LogOption::tag("LvTag") << "promoted";
    }
    auto opt = LogOption::level(LDebug);
    {
        LogContextCapture cap(logger, LError, "level_case.cpp", "fn", 3);
        cap << opt << "demoted";
    }
    CHECK(sink->_lines.size() == 1);
    CHECK(sink->_contexts[0]->_level == LWarn);
    CHECK(sink->_lines[0].find(" W [LvTag]") != string::npos);
    CHECK(sink->_lines[0].find("promoted") != string::npos);

    // 超出枚举范围的级别按边界值处理
    // Levels outside the enum range are clamped to the boundary values
    Logger clamp_logger("level_clamp");
    auto clamp_sink = make_shared<CaptureChannel>();
    clamp_logger.add(clamp_sink);
    {
        LogContextCapture cap(clamp_logger, LInfo, "level_case.cpp", "fn", 4);
        cap << LogOption::level(-1) << "clamp_low";
    }
    {
        LogContextCapture cap(clamp_logger, LInfo, "level_case.cpp", "fn", 5);
        cap << LogOption::level(LError + 10) << "clamp_high";
    }
    CHECK(clamp_sink->_lines.size() == 2);
    CHECK(clamp_sink->_contexts[0]->_level == LTrace);
    CHECK(clamp_sink->_contexts[1]->_level == LError);
}

// trace id：线程级设置、作用域宏、LogOption覆盖及格式化输出
// Trace id: thread level setting, scope macro, LogOption override and formatted output
static void checkTraceId() {
    Logger logger("trace_test");
    auto sink = make_shared<CaptureChannel>();
    logger.add(sink);
    // 每条日志使用不同的行号与正文，避免被重复日志去重逻辑合并
    // Give each log a distinct line and text so repeat dedupe does not merge them
    int next_line = 0;
    auto emit = [&]() {
        int n = ++next_line;
        LogContextCapture cap(logger, LInfo, "trace_case.cpp", "fn", n);
        cap << "msg" << n;
        return n;
    };

    // 未设置时没有trace id，也不输出[]
    // No trace id is printed when unset
    LogContext::setTraceID("");
    int line = emit();
    CHECK(sink->_contexts.back()->_trace_id.empty());
    CHECK(sink->_lines.back().find("] trace_case.cpp:" + to_string(line) + " fn | msg" + to_string(line)) != string::npos);

    // 设置后当前线程创建的日志在细节中输出(trace_id)
    // Logs created after setting include (trace_id) in the detail
    LogContext::setTraceID("tid-1");
    line = emit();
    CHECK(sink->_contexts.back()->_trace_id == "tid-1");
    CHECK(sink->_lines.back().find("(tid-1) trace_case.cpp:" + to_string(line)) != string::npos);

    // 传入空字符串清空
    // Empty string clears the trace id
    LogContext::setTraceID("");
    emit();
    CHECK(sink->_contexts.back()->_trace_id.empty());
    CHECK(sink->_lines.back().find("(tid-1)") == string::npos);

    // trace id按线程隔离，子线程不继承主线程的值
    // The trace id is thread local and is not inherited by child threads
    LogContext::setTraceID("main-tid");
    thread worker([&]() {
        emit();
        CHECK(sink->_contexts.back()->_trace_id.empty());
        LogContext::setTraceID("worker-tid");
        emit();
        CHECK(sink->_contexts.back()->_trace_id == "worker-tid");
    });
    worker.join();
    emit();
    CHECK(sink->_contexts.back()->_trace_id == "main-tid");
    LogContext::setTraceID("");

    // TRACE_CTX在作用域内设置，离开作用域自动清空
    // TRACE_CTX sets the trace id in the scope and clears it on exit
    {
        TRACE_CTX("scope-tid");
        emit();
        CHECK(sink->_contexts.back()->_trace_id == "scope-tid");
        {
            TRACE_CTX(string("inner-tid"));
            emit();
            CHECK(sink->_contexts.back()->_trace_id == "inner-tid");
        }
        emit();
        CHECK(sink->_contexts.back()->_trace_id.empty());
    }
    emit();
    CHECK(sink->_contexts.back()->_trace_id.empty());

    // LogOption::traceID 覆盖当前线程的trace id，且选项可复用
    // LogOption::traceID overrides the thread trace id and the option is reusable
    LogContext::setTraceID("thread-tid");
    {
        LogContextCapture cap(logger, LInfo, "trace_case.cpp", "fn", 1001);
        cap << LogOption::traceID("option-tid") << "msg";
    }
    CHECK(sink->_contexts.back()->_trace_id == "option-tid");
    CHECK(sink->_lines.back().find("(option-tid) trace_case.cpp:1001") != string::npos);
    auto opt = LogOption::traceID("reuse-tid");
    for (int i = 0; i < 2; ++i) {
        {
            LogContextCapture cap(logger, LInfo, "trace_case.cpp", "fn", 1002);
            cap << opt << "msg" << i;
        }
        CHECK(sink->_contexts.back()->_trace_id == "reuse-tid");
    }
    // 传空字符串覆盖后不打印trace id
    // An empty string overrides the thread trace id and prints none
    {
        LogContextCapture cap(logger, LInfo, "trace_case.cpp", "fn", 1003);
        cap << LogOption::traceID("") << "msg";
    }
    CHECK(sink->_contexts.back()->_trace_id.empty());
    CHECK(sink->_lines.back().find("(reuse-tid)") == string::npos);

    // 不输出细节时也不打印trace id
    // No trace id is printed when details are disabled
    auto no_detail_ctx = make_shared<LogContext>(LInfo, "trace_case.cpp", "fn", 1004);
    *no_detail_ctx << "payload";
    ostringstream no_detail;
    DefaultLogFormat().format(no_detail, logger, *no_detail_ctx, false);
    CHECK(no_detail.str().find("thread-tid") == string::npos);

    // 拷贝构造需要保留trace id
    // The copy constructor must preserve the trace id
    LogContext src(LInfo, "trace_case.cpp", "fn", 1005);
    LogContext copy(src);
    CHECK(src._trace_id == "thread-tid");
    CHECK(copy._trace_id == src._trace_id);
    LogContext::setTraceID("");
}

// 不同目录下同名文件、同一行号是两个不同的调用点，不应共用限流计数
// The same line in different directories with the same file name is two distinct call sites
static void checkLogSiteUsesFullPath() {
    Logger logger("site_test");
    auto sink = make_shared<CaptureChannel>();
    logger.add(sink);
    auto opt = LogOption::thread(1);
    auto emit = [&](const char *file, int n) {
        auto ctx = make_shared<LogContext>(LInfo, file, "fn", 42);
        *ctx << "msg" << n;
        opt(*ctx);
        logger.write(ctx);
    };
    emit("a/worker.cpp", 1);
    emit("b/worker.cpp", 2);
    CHECK(sink->_lines.size() == 2);
}

// 计数器接近 INT_MAX 时不得溢出，超过上限后不再输出
// Counters near INT_MAX must saturate without overflow and stop emitting
static void checkCounterSaturation() {
    Logger logger("sat_test");
    auto sink = make_shared<CaptureChannel>();
    logger.add(sink);
    int counter = INT_MAX - 1;
    auto opt = LogOption::obj(counter, INT_MAX);
    for (int i = 0; i < 3; ++i) {
        auto ctx = make_shared<LogContext>(LInfo, "sat_case.cpp", "fn", 7);
        *ctx << "msg" << i;
        opt(*ctx);
        logger.write(ctx);
    }
    CHECK(counter == INT_MAX);
    CHECK(sink->_lines.size() == 1);
}

static void checkDroppedOptions() {
    Logger logger("drop_test");
    auto sink = make_shared<CaptureChannel>();
    logger.add(sink);
    int first = 0, second = 0;
    LogContextCapture(logger, LInfo, __FILE__, __FUNCTION__, __LINE__) << LogOption::obj(first, 0) << LogOption::obj(second) << "dropped";
    CHECK(second == 0);
    CHECK(sink->_lines.empty());
}

static string repeatTime(const LogContextPtr &ctx) {
    auto ms = chrono::duration_cast<chrono::milliseconds>(ctx->_time.time_since_epoch()).count();
    timeval tv{};
    tv.tv_sec = static_cast<decltype(tv.tv_sec)>(ms / 1000);
    tv.tv_usec = static_cast<decltype(tv.tv_usec)>((ms % 1000) * 1000);
    return LogChannel::printTime(tv);
}

static void checkAlternatingTags() {
    Logger logger("alternating");
    auto sink = make_shared<CaptureChannel>();
    logger.add(sink);
    auto start = chrono::system_clock::now();
    for (int i = 0; i < 200; ++i) {
        auto ctx = make_shared<LogContext>(LWarn, "a/source.cpp", "fn", 5);
        LogOption::tag(i % 2 ? "B" : "A")(*ctx);
        ctx->_time = start + chrono::milliseconds(i);
        *ctx << "same warning";
        logger.write(ctx);
    }
    CHECK(sink->_lines.size() == 1);
    LogContextCapture(logger, LWarn, "a/source.cpp", "fn", 6) << "next";
    CHECK(sink->_lines.size() == 3);
    auto summary = sink->_contexts[1];
    CHECK(summary->_repeat == 199);
    CHECK(summary->_time == start + chrono::milliseconds(199));
    CHECK(sink->_lines[1] == repeatTime(summary) + " Last message repeated 199 times\n");
}

static void checkDedupe() {
    Logger logger("dedupe_test");
    auto sink = make_shared<CaptureChannel>();
    logger.add(sink);
    auto start = chrono::system_clock::now();
    auto emit = [&](const char *file, int line, const char *tag, const char *text, int ms) {
        auto ctx = make_shared<LogContext>(LInfo, file, "fn", line);
        LogOption::tag(tag)(*ctx);
        ctx->_time = start + chrono::milliseconds(ms);
        *ctx << text;
        logger.write(ctx);
    };
    emit("a/source.cpp", 5, "A", "payload", 0);
    thread other([&]() {
        auto ctx = make_shared<LogContext>(LError, "a/source.cpp", "other", 5);
        LogOption::tag("A")(*ctx);
        ctx->_thread_name = "other thread";
        ctx->_time = start + chrono::milliseconds(1);
        *ctx << "payload";
        logger.write(ctx);
    });
    other.join();
    CHECK(sink->_lines.size() == 1);

    // A different path, line or message ends the run.
    emit("b/source.cpp", 5, "A", "payload", 2);
    CHECK(sink->_lines.size() == 3);
    CHECK(sink->_contexts[0]->_repeat == 0);
    CHECK(sink->_contexts[0]->str() == "payload");
    auto summary = sink->_contexts[1];
    CHECK(summary->_repeat == 1);
    CHECK(summary->str() == "Last message repeated 1 time");
    CHECK(sink->_lines[1] == repeatTime(summary) + " Last message repeated 1 time\n");
    CHECK(summary->_level == LInfo && summary->_tag == "A");
    CHECK(summary->_file == "source.cpp" && summary->_line == 5);
    CHECK(summary->_function == "fn");
    CHECK(summary->_time == start + chrono::milliseconds(1));
    ostringstream color;
    ColorLogFormat().format(color, logger, *summary);
    CHECK(color.str() == "\033[36m" + repeatTime(summary) + " Last message repeated 1 time\033[0m\n");
    emit("b/source.cpp", 6, "A", "payload", 3);
    emit("b/source.cpp", 6, "B", "payload", 4);
    emit("b/source.cpp", 6, "B", "changed", 5);
    CHECK(sink->_lines.size() == 6);
    CHECK(sink->_contexts[2]->_repeat == 0);
    CHECK(sink->_contexts[3]->_repeat == 0);
    CHECK(sink->_contexts[4]->_repeat == 1);
    CHECK(sink->_contexts[5]->_repeat == 0);

    // 每个窗口只汇总新增次数，跨窗口保持原文作为比较依据。
    // Only count new repeats in each window and keep matching against the original.
    emit("b/source.cpp", 6, "B", "changed", 505);
    CHECK(sink->_lines.size() == 6);
    emit("b/source.cpp", 6, "B", "changed", 506);
    CHECK(sink->_lines.size() == 7);
    CHECK(sink->_lines[6] == repeatTime(sink->_contexts[6]) + " Last message repeated 2 times\n");
    emit("b/source.cpp", 6, "B", "changed", 507);
    emit("b/source.cpp", 6, "B", "changed", 508);
    emit("b/source.cpp", 6, "B", "changed", 509);
    emit("b/source.cpp", 6, "B", "next", 510);
    CHECK(sink->_lines.size() == 9);
    CHECK(sink->_contexts[7]->_repeat == 3);
    CHECK(sink->_lines[7] == repeatTime(sink->_contexts[7]) + " Last message repeated 3 times\n");
    CHECK(sink->_contexts[8]->str() == "next");
    CHECK(summary->str() == "Last message repeated 1 time");
}

// 广播通道直接读取 str()，跨线程重复日志也只能收到一份正文。
// Event listeners read str() directly and should see only one copy of the message.
static void checkConcurrentDedupe() {
    Logger source("repeat_event");
    source.add(make_shared<EventChannel>());
    vector<LogContextPtr> events;
    mutex guard;
    auto &event = EventChannel::getBroadcastLogEventName();
    NoticeCenter::Instance().addListener(&source, event, [&](BroadcastLogEventArgs) {
        if (&logger == &source) {
            lock_guard<mutex> lock(guard);
            events.emplace_back(ctx);
        }
    });
    auto start = chrono::system_clock::now();
    vector<thread> workers;
    for (int i = 0; i < 4; ++i) {
        workers.emplace_back([&, i]() {
            for (int j = 0; j < 250; ++j) {
                auto ctx = make_shared<LogContext>(i % 2 ? LInfo : LWarn, "same.cpp", "fn", 13);
                LogOption::tag("stream")(*ctx);
                ctx->_time = start;
                *ctx << "same payload";
                source.write(ctx);
            }
        });
    }
    for (auto &worker : workers) {
        worker.join();
    }
    LogContextCapture(source, LInfo, __FILE__, __FUNCTION__, __LINE__) << "next";
    NoticeCenter::Instance().delListener(&source, event);
    CHECK(events.size() == 3);
    CHECK(events[0]->str() == "same payload" && events[0]->_repeat == 0);
    CHECK(events[1]->str() == "Last message repeated 999 times" && events[1]->_repeat == 999);
    CHECK(events[2]->str() == "next");
}

static void checkLongPrintf() {
    Logger logger("printf_test");
    auto sink = make_shared<CaptureChannel>();
    logger.add(sink);
    auto payload = string(4096, 'x');
    LoggerWrapper::printLog(logger, LInfo, __FILE__, __FUNCTION__, __LINE__, "%s:%d", payload.c_str(), 42);
    LoggerWrapper::printLog(logger, LError + 1, __FILE__, __FUNCTION__, __LINE__, "invalid");
    CHECK(sink->_lines.size() == 1);
    CHECK(sink->_lines[0].find(payload + ":42\n") != string::npos);

    // 内嵌的空字符也是正文的一部分，覆盖栈缓冲边界及扩容后的路径。
    // Embedded nulls count as payload on both sides of the stack buffer boundary.
    for (size_t length : { 7, 1023, 1024, 4096 }) {
        string tail(length - 2, 'z');
        LoggerWrapper::printLog(logger, LInfo, __FILE__, __FUNCTION__, __LINE__, "a%c%s", 0, tail.c_str());
        auto expected = string("a\0", 2) + tail;
        CHECK(sink->_contexts.back()->str() == expected);
        CHECK(sink->_lines.back().find(expected + "\n") != string::npos);
    }
}

static void checkFormattedLine() {
    Logger logger("line_test");
    LogContext ctx(LInfo, "dir/source.cpp", "fn", 8);
    timeval tv = {};
    tv.tv_sec = 1700000000;
    tv.tv_usec = 7999;
    ctx._time = chrono::system_clock::from_time_t(tv.tv_sec) + chrono::microseconds(tv.tv_usec);
    ostringstream plain, color;
    ColorLogFormat().format(color, logger, ctx, false);
    CHECK(color.str().empty());
    ctx << "payload";
    DefaultLogFormat().format(plain, logger, ctx);
    ColorLogFormat().format(color, logger, ctx);
    auto timestamp = getTimeStr("%Y-%m-%d %H:%M:%S", tv.tv_sec) + ".007";
    CHECK(LogChannel::printTime(tv) == timestamp);
    CHECK(plain.str().find(timestamp + " I [line_test]") == 0);
    CHECK(plain.str().find(" source.cpp:8 fn | payload\n") != string::npos);
    CHECK(color.str() == "\033[36m" + plain.str().substr(0, plain.str().size() - 1) + "\033[0m\n");
    tv.tv_usec = 999999;
    CHECK(LogChannel::printTime(tv) == timestamp.substr(0, 20) + "999");

    for (int line : { 0, -1, INT_MIN, INT_MAX }) {
        ctx._line = line;
        ostringstream output;
        DefaultLogFormat().format(output, logger, ctx);
        CHECK(output.str().find(" source.cpp:" + to_string(line) + " fn | payload\n") != string::npos);
    }
}

class CustomFormat : public DefaultLogFormat {
public:
    void format(ostream &ost, const Logger &logger, const LogContext &ctx, bool enable_detail = true) const override {
        ost << "CUSTOM|" << ctx.str() << '\n';
    }
};

class ColorToggleChannel : public LogChannel {
public:
    ColorToggleChannel() : LogChannel("toggle", LTrace) {}

    void emit(const Logger &logger, const LogContextPtr &ctx, bool enable_color) {
        ostringstream ost;
        format(logger, ost, ctx, enable_color);
        _last = ost.str();
    }

    string _last;
};

// 禁用颜色时仍应使用 setFormat 安装的自定义格式化器
// Disabling color must still use the formatter installed through setFormat
static void checkCustomFormatWhenColorDisabled() {
    Logger logger("format_test");
    ColorToggleChannel channel;
    channel.setFormat(make_shared<CustomFormat>());
    auto ctx = make_shared<LogContext>(LInfo, "format_case.cpp", "fn", 9);
    *ctx << "hello";
    channel.emit(logger, ctx, false);
    CHECK(channel._last.find("CUSTOM|hello") != string::npos);
}

// 分别用单字符和整段写入跨越行缓冲区边界，验证切换缓冲区后前后缀完整。
// Cross the line buffer boundary with both put() and write(), preserving prefix and suffix.
static void checkLineBuffer() {
    struct MemoryChannel : LogChannel {
        MemoryChannel() : LogChannel("memory") {}
        std::ostream &ostream() override { return output; }
        ostringstream output;
    } channel;
    struct BracketFormat : LogFormat {
        void format(ostream &out, const Logger &, const LogContext &ctx, bool) const override {
            out.put('[');
            out.write(ctx.str().data(), ctx.str().size());
            out.put(']');
            out << "tail";
        }
    };
    channel.setFormat(make_shared<BracketFormat>());
    Logger logger("line_buffer");
    for (size_t length : { 0, 506, 510, 511, 512, 4096, 1 }) {
        auto ctx = make_shared<LogContext>(LInfo, __FILE__, __FUNCTION__, __LINE__);
        string payload(length, 'x');
        if (length) {
            payload[length / 2] = '\0';
        }
        *ctx << payload;
        channel.write(logger, ctx);
        CHECK(channel.output.str() == "[" + payload + "]tail");
        channel.output.str("");
    }
}

struct TestLogDir {
    const string path = exeDir() + "test_logger_" + makeRandStr(12) + "/";
    TestLogDir() { CHECK(File::create_path(path, 0755)); }
    ~TestLogDir() { File::delete_file(path); }
};

static void checkFileChannelFiltering() {
    TestLogDir dir;
    Logger logger("filter_test");
    FileChannel channel("file", dir.path, LWarn);
    auto ctx = make_shared<LogContext>(LInfo, __FILE__, __FUNCTION__, __LINE__);
    channel.write(logger, ctx);
    CHECK(channel.path().empty());
}

static void checkConcurrentFileWrites() {
    TestLogDir dir;
    Logger logger("concurrent_test");
    auto channel = make_shared<FileChannel>("file", dir.path);
    channel->setFormat(make_shared<CustomFormat>());
    logger.add(channel);
    vector<thread> threads;
    auto now = chrono::system_clock::now();
    threads.emplace_back([&]() {
        for (int i = 0; i < 250; ++i) {
            channel->setFormat(make_shared<CustomFormat>());
            logger.setLevel(i % 2 ? LInfo : LTrace);
        }
    });
    for (int i = 0; i < 4; ++i) {
        threads.emplace_back([&, i]() {
            for (int j = 0; j < 250; ++j) {
                auto ctx = make_shared<LogContext>(LInfo, __FILE__, __FUNCTION__, __LINE__);
                ctx->_time = now;
                *ctx << i << '-' << j;
                logger.write(ctx);
            }
        });
    }
    for (auto &th : threads) {
        th.join();
    }
    ifstream input(channel->path());
    set<string> lines;
    string line;
    while (getline(input, line)) {
        CHECK(lines.emplace(line).second);
    }
    CHECK(lines.size() == 1000);
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 250; ++j) {
            CHECK(lines.count("CUSTOM|" + to_string(i) + "-" + to_string(j)));
        }
    }
}

// Logger 独占写入器，提交后立即析构，最后一批日志也必须按顺序写完。
// Destroy the sole owner immediately after enqueueing. The final batch must stay in order.
static void checkAsyncWriterExit() {
    auto sink = make_shared<CaptureChannel>();
    {
        Logger logger("async_exit");
        logger.add(sink);
        logger.setWriter(make_shared<AsyncLogWriter>());
        for (int i = 0; i < 500; ++i) {
            LogContextCapture(logger, LInfo, __FILE__, __FUNCTION__, __LINE__) << i;
        }
    }
    CHECK(sink->_contexts.size() == 500);
    for (int i = 0; i < 500; ++i) {
        CHECK(sink->_contexts[i]->str() == to_string(i));
    }
}

// 每个生产者的 flush 返回时，该生产者在这批中提交的日志都应已按序写完。
// Each producer's flush must wait for its own messages to be delivered in order.
static void checkConcurrentFlush() {
    struct OrderedChannel : LogChannel {
        OrderedChannel() : LogChannel("ordered") {
            for (auto &count : counts) {
                count = 0;
            }
        }
        void write(const Logger &, const LogContextPtr &ctx) override {
            auto &count = counts[ctx->_line];
            CHECK(ctx->str() == to_string(count.load()));
            ++count;
        }
        atomic<int> counts[4];
    };
    auto sink = make_shared<OrderedChannel>();
    auto writer = make_shared<AsyncLogWriter>();
    Logger logger("concurrent_flush");
    logger.add(sink);
    logger.setWriter(writer);
    vector<thread> producers;
    for (int i = 0; i < 4; ++i) {
        producers.emplace_back([&, i]() {
            for (int n = 0; n < 500; ++n) {
                LogContextCapture(logger, LInfo, __FILE__, __FUNCTION__, i) << n;
                if (n % 5 == 4) {
                    writer->flush();
                    CHECK(sink->counts[i] == n + 1);
                }
            }
        });
    }
    for (auto &producer : producers) {
        producer.join();
    }
    writer->flush();
}

#if defined(_MSC_VER)
// Simulate DLL shutdown while a shared writer has a flush in progress.
static void checkWorkerExitDuringFlush() {
    struct ExitChannel : CaptureChannel {
        semaphore started, stop;
        void write(const Logger &logger, const LogContextPtr &ctx) override {
            if (ctx->str() == "stop worker") {
                started.post();
                stop.wait();
                this_thread::sleep_for(chrono::milliseconds(200));
                _endthreadex(0);
            }
            CaptureChannel::write(logger, ctx);
        }
    };
    auto sink = make_shared<ExitChannel>();
    auto writer = make_shared<AsyncLogWriter>();
    Logger logger("worker_exit");
    logger.add(sink);
    logger.setWriter(writer);
    LogContextCapture(logger, LInfo, __FILE__, __FUNCTION__, __LINE__) << "stop worker";
    sink->started.wait();
    LogContextCapture(logger, LInfo, __FILE__, __FUNCTION__, __LINE__) << "queued";
    sink->stop.post();
    logger.setWriter(nullptr);
    CHECK(sink->_contexts.size() == 1);
    CHECK(sink->_contexts[0]->str() == "queued");
}
#endif

static void checkSharedAsyncWriter() {
    auto writer = make_shared<AsyncLogWriter>();
    auto sink = make_shared<CaptureChannel>();
    {
        Logger logger("async_test");
        logger.add(sink);
        logger.setWriter(writer);
        for (int i = 0; i < 500; ++i) {
            LogContextCapture(logger, LInfo, __FILE__, __FUNCTION__, __LINE__) << "entry " << i;
        }
        logger.setWriter(nullptr);
        CHECK(sink->_lines.size() == 500);
        logger.setWriter(writer);
        auto last = make_shared<LogContext>(LInfo, __FILE__, __FUNCTION__, __LINE__);
        *last << "last entry";
        for (int i = 0; i < 3; ++i) {
            logger.write(last);
        }
    }
    CHECK(sink->_lines.size() == 502);
    CHECK(sink->_lines[500].find("last entry") != string::npos);
    CHECK(sink->_lines[501] == repeatTime(sink->_contexts[501]) + " Last message repeated 2 times\n");
    CHECK(sink->_contexts[500]->_repeat == 0);
    CHECK(sink->_contexts[501]->_repeat == 2);
}

#if !defined(_WIN32)
static void checkExistingLastLog() {
    TestLogDir dir;
    CHECK(File::saveFile("keep", dir.path + "last.log"));
    CHECK(File::saveFile("temp", dir.path + "last.log.tmp"));
    {
        Logger logger("existing_test");
        logger.add(make_shared<FileChannel>("file", dir.path));
        LogContextCapture(logger, LInfo, __FILE__, __FUNCTION__, __LINE__) << "hello";
    }
    CHECK(File::loadFile(dir.path + "last.log") == "keep");
    CHECK(File::loadFile(dir.path + "last.log.tmp") == "temp");
}
#endif

// 切片按数值排序，相同序号的不同路径均应被追踪，其他文件不参与清理。
// Sort slices numerically, track distinct paths with the same index and leave unrelated files alone.
static void checkFileChannelMapAndLastLink() {
    TestLogDir dir;
    auto ctx = make_shared<LogContext>(LInfo, __FILE__, __FUNCTION__, __LINE__);
    auto prefix = dir.path + getTimeStr("%Y-%m-%d_", chrono::system_clock::to_time_t(ctx->_time));
    CHECK(File::saveFile("a", dir.path + "app.log"));
    CHECK(File::saveFile("b", dir.path + "error.log"));
    CHECK(File::saveFile("old", prefix + "99.log"));
    CHECK(File::saveFile("old", prefix + "099.log"));
    CHECK(File::saveFile("current", prefix + "100.log"));
    CHECK(File::saveFile("other", prefix + "101.extra.log"));

    Logger logger("map_test");
    auto channel = make_shared<FileChannel>("file", dir.path, LTrace);
    channel->setFileMaxCount(1);
    *ctx << "hello";
    channel->write(logger, ctx);

    CHECK(File::fileExist(dir.path + "app.log"));
    CHECK(File::fileExist(dir.path + "error.log"));
    CHECK(File::fileExist(prefix + "101.extra.log"));
    CHECK(!File::fileExist(prefix + "99.log"));
    CHECK(!File::fileExist(prefix + "099.log"));
    CHECK(channel->path() == prefix + "100.log");
    CHECK(File::fileExist(channel->path()));
#if !defined(_WIN32)
    char buf[1024] = { 0 };
    auto n = (int)readlink((dir.path + "last.log").data(), buf, sizeof(buf) - 1);
    CHECK(n > 0);
    CHECK(dir.path + buf == channel->path());
#endif
}

// LogContext的拷贝构造应完整复制内容与元数据，且ostream重绑到新对象
// LogContext's copy constructor must copy the content and metadata and rebind the stream
static void checkLogContextCopy() {
    LogContext src(LInfo, "a/dir/source.cpp", "func", 42);
    LogOption::tag("MyTag")(src);
    src << "payload 123";
    LogContext copy(src);
    CHECK(copy.str() == "payload 123");
    CHECK(copy._line == src._line);
    CHECK(copy._file == "source.cpp");
    CHECK(copy._file == src._file);
    CHECK(copy._function == src._function);
    CHECK(copy._thread_name == src._thread_name);
    CHECK(copy._tag == src._tag);
    CHECK(copy._level == src._level);
    CHECK(copy._time == src._time);
    CHECK(copy == src);
    // 修改副本不应影响原对象
    // Modifying the copy must not affect the original
    copy << " extra";
    CHECK(src.str() == "payload 123");
    CHECK(copy.str() == "payload 123 extra");
}

// 运行期增删通道后，通道快照应同步更新，后续日志走新的通道集合
// Adding or removing channels at runtime must refresh the snapshot used for writing
static void checkChannelSnapshot() {
    Logger logger("snapshot_test");
    auto first = make_shared<CaptureChannel>();
    logger.add(first);
    {
        LogContextCapture cap(logger, LInfo, __FILE__, __FUNCTION__, __LINE__);
        cap << "one";
    }
    CHECK(first->_lines.size() == 1);
    logger.del("capture");
    {
        LogContextCapture cap(logger, LInfo, __FILE__, __FUNCTION__, __LINE__);
        cap << "two";
    }
    CHECK(first->_lines.size() == 1);
    auto second = make_shared<CaptureChannel>();
    logger.add(second);
    {
        LogContextCapture cap(logger, LInfo, __FILE__, __FUNCTION__, __LINE__);
        cap << "three";
    }
    CHECK(second->_lines.size() == 1);
    CHECK(second->_lines[0].find("three") != string::npos);
}

// 可选传入单个用例名便于单独复现；无参数时运行全部
// An optional case name runs a single case; without it all cases run
static void runRegressionTests(int argc, char **argv) {
    string only = argc > 1 ? argv[1] : "";
    auto run = [&](const string &name, void (*fn)()) {
        if (only.empty() || only == name) {
            fn();
        }
    };
    run("deadlock", checkEventChannelNoDeadlock);
    run("kv", checkSavedKvOption);
    run("tag", checkReusableTagOption);
    run("level", checkLevelOption);
    run("trace", checkTraceId);
    run("site", checkLogSiteUsesFullPath);
    run("saturation", checkCounterSaturation);
    run("dropped", checkDroppedOptions);
    run("dedupe", checkDedupe);
    run("alternating", checkAlternatingTags);
    run("concurrent_dedupe", checkConcurrentDedupe);
    run("printf", checkLongPrintf);
    run("line", checkFormattedLine);
    run("format", checkCustomFormatWhenColorDisabled);
    run("line_buffer", checkLineBuffer);
    run("filter", checkFileChannelFiltering);
    run("concurrent", checkConcurrentFileWrites);
    run("async_exit", checkAsyncWriterExit);
    run("concurrent_flush", checkConcurrentFlush);
#if defined(_MSC_VER)
    run("worker_exit", checkWorkerExitDuringFlush);
#endif
    run("async", checkSharedAsyncWriter);
#if !defined(_WIN32)
    run("existing", checkExistingLastLog);
#endif
    run("filemap", checkFileChannelMapAndLastLink);
    run("copy", checkLogContextCopy);
    run("snapshot", checkChannelSnapshot);
}

int main(int argc, char **argv) {
    // 传入单个用例名时直接运行该用例，跳过耗时较长的演示输出
    // With a single case name, run only that case and skip the slow demo output
    if (argc > 1) {
        runRegressionTests(argc, argv);
        return 0;
    }
    // 初始化日志系统  [AUTO-TRANSLATED:25c549de]
    //  Initialize the logging system
    Logger::Instance().add(std::make_shared<ConsoleChannel>());
    Logger::Instance().add(std::make_shared<FileChannel>());
    Logger::Instance().setWriter(std::make_shared<AsyncLogWriter>());

    InfoL << "Testing std::cout-style logging:";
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

    PrintI("Testing printf-style logging:");
    PrintT("this is a %s test:%d", "printf trace", 124);
    PrintD("this is a %s test:%p", "printf debug", (void *)124);
    PrintI("this is a %s test:%c", "printf info", 'a');
    PrintW("this is a %s test:%X", "printf warn", 0x7F);
    PrintE("this is a %s test:%x", "printf err", 0xab);

    LogI("Testing variadic template-style logging:");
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
    tester.testTraceID();
    tester.testLastLogLink();

    runRegressionTests(argc, argv);

    InfoL << "done!";
    return 0;
}

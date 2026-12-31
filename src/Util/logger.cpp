/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

#include "logger.h"

#include <sys/stat.h>

#include <cerrno>
#include <climits>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <iostream>
#include <typeinfo>

#include "File.h"
#include "NoticeCenter.h"
#include "ResourcePool.h"
#include "local_time.h"
#include "onceToken.h"

#if defined(_WIN32)
#include "strptime_win.h"
#else
#include <unistd.h>
#endif
#ifdef ANDROID
#include <android/log.h>
#endif // ANDROID

#if defined(__MACH__) || ((defined(__linux) || defined(__linux__)) && !defined(ANDROID))
#include <sys/syslog.h>
#endif

using namespace std;

namespace toolkit {
#ifdef _WIN32
#define printf_pid() GetCurrentProcessId()
#else
#define printf_pid() getpid()
#endif

#define CLEAR_COLOR "\033[0m"
// 各日志级别的颜色: 蓝/绿/青/黄/红
// The color of each log level: blue, green, cyan, yellow and red
static const char *LOG_COLOR_TABLE[] = {
    "\033[34m", // LTrace
    "\033[32m", // LDebug
    "\033[36m", // LInfo
    "\033[33m", // LWarn
    "\033[31m" // LError
};

// 各日志级别的单字符标记
// The single character mark of each log level
static const char *LOG_LEVEL_TABLE[] = { "T", "D", "I", "W", "E" };

static inline const char *getLevelMark(LogLevel level) {
    return LOG_LEVEL_TABLE[level];
}

Logger *g_defaultLogger = nullptr;

Logger &getLogger() {
    return g_defaultLogger ? *g_defaultLogger : Logger::Instance();
}

void setLogger(Logger *logger) {
    g_defaultLogger = logger;
}

///////////////////LogFormat///////////////////

static inline const char *getFileName(const char *file) {
    auto pos = strrchr(file, '/');
#ifdef _WIN32
    auto backslash = strrchr(file, '\\');
    if (backslash && (!pos || backslash > pos)) {
        pos = backslash;
    }
#endif
    return pos ? pos + 1 : file;
}

static inline const char *getFunctionName(const char *func) {
#ifndef _WIN32
    return func;
#else
    auto pos = strrchr(func, ':');
    return pos ? pos + 1 : func;
#endif
}

// FNV-1a 64位哈希：把完整源文件路径压缩为定长调用点键，避免每条日志保存完整路径字符串
// FNV-1a 64-bit hash: compress the full source path into a fixed-size call-site key so that
// no full path string has to be stored for every log line
static uint64_t hashFilePath(const char *file) {
    uint64_t hash = 14695981039346656037ULL;
    if (!file) {
        return hash;
    }
    for (auto p = reinterpret_cast<const unsigned char *>(file); *p; ++p) {
        hash ^= *p;
        hash *= 1099511628211ULL;
    }
    return hash;
}

// 同一秒内只更新毫秒部分，避免每条日志都进行本地时间转换和区域设置查询。
// Cache the local time prefix per thread. Only the milliseconds change within a second.
static const char *formatTime(time_t second, int millis) {
    static thread_local time_t last_second;
    static thread_local char buf[40];
    static thread_local int length;
    if (!length || last_second != second) {
        auto tm = getLocalTime(second);
        length = snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d.", 1900 + tm.tm_year, 1 + tm.tm_mon, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
        if (length <= 0 || (size_t)length > sizeof(buf) - 4) {
            length = 0;
            return "";
        }
        last_second = second;
    }
    buf[length] = '0' + millis / 100;
    buf[length + 1] = '0' + millis / 10 % 10;
    buf[length + 2] = '0' + millis % 10;
    buf[length + 3] = '\0';
    return buf;
}

static const char *formatTime(const chrono::system_clock::time_point &time) {
    auto millis = chrono::duration_cast<chrono::milliseconds>(time.time_since_epoch()).count();
    return formatTime((time_t)(millis / 1000), (int)(millis % 1000));
}

static void formatLine(std::ostream &ost, const Logger &logger, const LogContext &ctx, bool enable_detail, bool color) {
    if (!enable_detail && ctx.str().empty()) {
        // 没有任何信息可以打印
        // Nothing to print
        return;
    }

    if (color) {
        ost << LOG_COLOR_TABLE[ctx._level];
    }
    ost << formatTime(ctx._time) << ' ';
    if (!ctx._repeat) {
        ost << getLevelMark(ctx._level) << ' ';
        if (enable_detail) {
            ost << '[' << (!ctx._tag.empty() ? ctx._tag : logger.getName()) << "] ";
            ost << '[' << std::to_string(printf_pid()) << '-' << ctx._thread_name << "] ";
            // 有trace id时在细节中打印
            // Print the trace id in the detail when present
            if (!ctx._trace_id.empty()) {
                ost << '(' << ctx._trace_id << ") ";
            }
            ost << ctx._file << ':' << std::to_string(ctx._line) << ' ' << ctx._function << " | ";
        }
    }
    ost << ctx.str();
    if (color) {
        ost << CLEAR_COLOR;
    }
    ost << '\n';
}

void DefaultLogFormat::format(std::ostream &ost, const Logger &logger, const LogContext &ctx, bool enable_detail) const {
    formatLine(ost, logger, ctx, enable_detail, false);
}

void ColorLogFormat::format(std::ostream &ost, const Logger &logger, const LogContext &ctx, bool enable_detail) const {
    formatLine(ost, logger, ctx, enable_detail, true);
}

///////////////////LogOption///////////////////

// 一条日志语句(调用点)由完整源文件路径的哈希和行号唯一确定，
// LogOption的线程级、进程级计数以该组合作为键；_file只保存basename用于显示和兼容，
// _file_hash保存完整路径哈希，避免不同目录下同名文件的同一行号共用计数
// A log statement (call site) is identified by the hash of the full source path together with
// the line number, LogOption uses this pair as the key of its thread/process level counters;
// _file keeps only the basename for display and compatibility while _file_hash tells
// same-named files in different directories apart
// 分两级查找，命中时无需构造临时pair键。
// Look up the hash and line separately to avoid constructing a temporary pair key.
using LogCounters = map<uint64_t, map<int, int>>;

// 计数器自增前先判断是否已达上限，避免signed int溢出导致未定义行为
// Check the quota before incrementing so a signed int never overflows
static inline bool bumpCounter(int &counter, int max) {
    if (counter >= max) {
        return false;
    }
    ++counter;
    return true;
}

// 线程级计数表，随线程退出自动析构
// The thread level counter table, destructed automatically when the thread exits
static LogCounters &getThreadLogCounter() {
    static thread_local LogCounters s_counter;
    return s_counter;
}

// 进程级计数表与互斥锁，随进程退出自动析构
// The process level counter table and its mutex, destructed automatically when the process exits
static LogCounters &getProcessLogCounter() {
    static LogCounters s_counter;
    return s_counter;
}

static mutex &getProcessLogMutex() {
    static mutex s_mutex;
    return s_mutex;
}

LogOption LogOption::obj(int &counter, int max) {
    LogOption option;
    option._option = [&counter, max](LogContext &ctx) {
        if (!bumpCounter(counter, max)) {
            ctx._dropped = true;
        }
    };
    return option;
}

LogOption LogOption::thread(int max) {
    LogOption option;
    option._option = [max](LogContext &ctx) {
        if (!bumpCounter(getThreadLogCounter()[ctx._file_hash][ctx._line], max)) {
            ctx._dropped = true;
        }
    };
    return option;
}

LogOption LogOption::process(int max) {
    LogOption option;
    option._option = [max](LogContext &ctx) {
        lock_guard<mutex> lck(getProcessLogMutex());
        if (!bumpCounter(getProcessLogCounter()[ctx._file_hash][ctx._line], max)) {
            ctx._dropped = true;
        }
    };
    return option;
}

LogOption LogOption::tag(std::string tag) {
    LogOption option;
    // 复制而非move，保证同一个选项复用时每次都带上标记
    // Copy instead of moving so reusing the same option supplies the tag every time
    option._option = [tag](LogContext &ctx) { ctx._tag = tag; };
    return option;
}

LogOption LogOption::level(int level) {
    LogOption option;
    option._option = [level](LogContext &ctx) {
        if (level < LTrace) {
            ctx._level = LTrace;
        } else if (level > LError) {
            ctx._level = LError;
        } else {
            ctx._level = (LogLevel)level;
        }
    };
    return option;
}

LogOption LogOption::traceID(std::string trace_id) {
    LogOption option;
    // 复制而非move，保证同一个选项复用时每次都带上trace id
    // Copy instead of moving so reusing the same option supplies the trace id every time
    option._option = [trace_id](LogContext &ctx) { ctx._trace_id = trace_id; };
    return option;
}

///////////////////Logger///////////////////

INSTANCE_IMP(Logger, exeName())

#if defined(_WIN32)
// 标准输出是否可以显示ANSI颜色；重定向到文件或旧版终端时为false，避免转义序列污染输出
// Whether stdout supports ANSI color; false when redirected to a file or on an older terminal,
// so escape sequences never pollute the output
static bool consoleSupportsColor() {
    HANDLE handle = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    return handle && GetConsoleMode(handle, &mode) && (mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING);
}
#endif

Logger::Logger(const string &loggerName) : _logger_name(loggerName) {
#if defined(_WIN32)
    // 开启控制台UTF8与ANSI颜色支持，必须在创建默认ConsoleChannel之前
    // Enable UTF8 and ANSI color support of the console, before creating the default ConsoleChannel
    SetConsoleOutputCP(CP_UTF8);
    HANDLE handle = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (handle && GetConsoleMode(handle, &mode)) {
        SetConsoleMode(handle, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }
#endif
    _default_channel = std::make_shared<ConsoleChannel>("default", LTrace);
    updateChannelsSnapshot();
}

void Logger::updateChannelsSnapshot() {
    auto snapshot = std::make_shared<vector<std::shared_ptr<LogChannel>>>();
    if (_channels.empty()) {
        snapshot->push_back(_default_channel);
    } else {
        snapshot->reserve(_channels.size());
        for (auto &chn : _channels) {
            snapshot->push_back(chn.second);
        }
    }
    _channels_snapshot = std::move(snapshot);
}

Logger::~Logger() {
    setWriter(nullptr);
    writeChannels(nullptr);
}

void Logger::add(const std::shared_ptr<LogChannel> &channel) {
    lock_guard<recursive_mutex> lock(_mutex);
    _channels[channel->name()] = channel;
    updateChannelsSnapshot();
}

void Logger::del(const string &name) {
    lock_guard<recursive_mutex> lock(_mutex);
    _channels.erase(name);
    updateChannelsSnapshot();
}

std::shared_ptr<LogChannel> Logger::get(const string &name) {
    lock_guard<recursive_mutex> lock(_mutex);
    auto it = _channels.find(name);
    if (it == _channels.end()) {
        return nullptr;
    }
    return it->second;
}

void Logger::setWriter(const std::shared_ptr<LogWriter> &writer) {
    if (_writer == writer) {
        return;
    }
    auto previous = std::move(_writer);
    _writer = writer;
    // 独占的 AsyncLogWriter 在析构时收尾。共享写入器的队列还可能持有本 Logger 的裸指针。
    // A sole AsyncLogWriter drains on destruction. A shared writer may keep raw Logger pointers.
    auto *ptr = previous.get();
    if (ptr && (previous.use_count() > 1 || typeid(*ptr) != typeid(AsyncLogWriter))) {
        previous->flush();
    }
}

void Logger::write(const LogContextPtr &ctx) {
    if (ctx->_dropped) {
        // 被LogOption丢弃的日志不再输出
        // Drop the log line discarded by LogOption
        return;
    }
    if (_writer) {
        _writer->write(ctx, *this);
    } else {
        writeChannels(ctx);
    }
}

void Logger::setLevel(LogLevel level) {
    lock_guard<recursive_mutex> lock(_mutex);
    for (auto &chn : *_channels_snapshot) {
        chn->setLevel(level);
    }
}

// 返回毫秒
static int64_t timeDiff(const std::chrono::system_clock::time_point &a, const std::chrono::system_clock::time_point &b) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(b - a).count();
}

void Logger::writeChannels(const LogContextPtr &ctx) {
    // 在锁内只做重复判断、更新状态并拷贝通道快照，释放锁后再调用通道的write，
    // 避免持锁执行EventChannel监听器等任意回调时与其它线程写日志互相等待而死锁
    // Only detect duplicates, update state and copy the channel snapshot under the lock; invoke
    // channel writes after unlocking so arbitrary callbacks such as EventChannel listeners cannot
    // deadlock against another thread that logs synchronously
    LogContextPtr first;
    int repeats = 0;
    chrono::system_clock::time_point repeat_time;
    bool duplicate;
    std::shared_ptr<const vector<std::shared_ptr<LogChannel>>> channels;
    {
        lock_guard<recursive_mutex> lock(_mutex);
        duplicate = ctx && _last_log && *ctx == *_last_log;
        if (duplicate) {
            ++_last_repeat;
            _last_repeat_time = ctx->_time;
            auto elapsed = timeDiff(_last_report_time, ctx->_time);
            if (elapsed >= 0 && elapsed <= 500 && _last_repeat < INT_MAX) {
                return;
            }
        }
        if (_last_repeat) {
            first = _last_log;
            repeats = _last_repeat;
            repeat_time = _last_repeat_time;
            _last_repeat = 0;
            if (!_repeat_pool) {
                _repeat_pool.reset(new ResourcePool<LogContext>());
            }
        }
        if (!duplicate) {
            _last_log = ctx;
        }
        if (ctx) {
            _last_report_time = ctx->_time;
        }
        channels = _channels_snapshot;
    }
    if (first) {
        // 摘要不复制原文。通道可能持有上下文，最后一个引用释放后才可复用。
        // Never copy the payload. Recycle a summary only after all channels release it.
        auto summary = _repeat_pool->obtain2();
        summary->setRepeat(*first, repeats, repeat_time);
        for (auto &chn : *channels) {
            chn->write(*this, summary);
        }
    }
    if (ctx && !duplicate) {
        for (auto &chn : *channels) {
            chn->write(*this, ctx);
        }
    }
}

const string &Logger::getName() const {
    return _logger_name;
}

///////////////////LogContext///////////////////

// 当前线程的trace id，创建LogContext时读取
// Trace id of the current thread, read when a LogContext is created
static thread_local string s_trace_id;

void LogContext::setTraceID(string trace_id) {
    s_trace_id = std::move(trace_id);
}

LogContext::LogContext(LogLevel level, const char *file, const char *function, int line)
    : std::ostream(this), _level(level), _line(line), _file(getFileName(file)), _file_hash(hashFilePath(file)),
      _function(getFunctionName(function)), _thread_name(getThreadName()), _trace_id(s_trace_id) {}

bool LogContext::operator==(const LogContext &that) const {
    return _line == that._line && _file_hash == that._file_hash && str() == that.str();
}

bool LogContext::formatPrintf(const char *fmt, va_list ap) {
    // 短日志使用栈缓冲，超长时直接写入正文。按返回长度保留内嵌的空字符。
    // Retry long lines directly in the payload. Use the returned length to preserve embedded nulls.
    char stack_buf[1024];
    char *buf = stack_buf;
    size_t size = sizeof(stack_buf);
    while (true) {
        va_list args;
        va_copy(args, ap);
        auto len = vsnprintf(buf, size, fmt, args);
        va_end(args);
        if (len < 0) {
            return false;
        }
        if ((size_t)len < size) {
            if (buf == stack_buf) {
                _content.assign(buf, len);
            } else {
                _content.resize(len);
            }
            return true;
        }
        size = (size_t)len + 1;
        _content.resize(size);
        buf = &_content[0];
    }
}

void LogContext::setRepeat(const LogContext &first, int count, chrono::system_clock::time_point time) {
    // 摘要沿用首条日志的来源和过滤级别，时间取最后一次重复的时间。
    // Keep the first line's origin and filtering level, and the last repeat's timestamp.
    LogBuffer::setPendingSeparator(false);
    _level = first._level;
    _line = first._line;
    _file = first._file;
    _file_hash = first._file_hash;
    _function = first._function;
    _thread_name = first._thread_name;
    _tag = first._tag;
    _time = time;
    _dropped = false;
    _repeat = count;
    if (count == 1) {
        _content = "Last message repeated 1 time";
    } else {
        _content = "Last message repeated ";
        _content += to_string(count);
        _content += " times";
    }
}

///////////////////LogContextCapture///////////////////

LogContextCapture::LogContextCapture(Logger &logger, LogLevel level, const char *file, const char *function, int line)
    : _ctx(std::make_shared<LogContext>(level, file, function, line)), _logger(logger) {}

LogContextCapture::LogContextCapture(const LogContextCapture &that) : _ctx(std::move(that._ctx)), _logger(that._logger) {}

LogContextCapture::~LogContextCapture() {
    *this << endl;
}

LogContextCapture &LogContextCapture::operator<<(ostream &(*f)(ostream &)) {
    if (!_ctx) {
        return *this;
    }
    if (_ctx->_dropped) {
        // 日志已被LogOption丢弃，不再输出
        // The log line has been discarded by LogOption and is not output
        _ctx.reset();
        return *this;
    }
    _logger.write(_ctx);
    _ctx.reset();
    return *this;
}

void LogContextCapture::clear() {
    _ctx.reset();
}

///////////////////AsyncLogWriter///////////////////

AsyncLogWriter::AsyncLogWriter() {
    _thread = std::make_shared<thread>([this]() { this->run(); });
}

AsyncLogWriter::~AsyncLogWriter() {
    _exit_flag = true;
    _sem.post();
    _thread->join();
    Batch batch;
    flushAll(batch);
}

void AsyncLogWriter::write(const LogContextPtr &ctx, Logger &logger) {
    bool wake;
    {
        lock_guard<mutex> lock(_mutex);
        wake = _pending.empty();
        _pending.logs.emplace_back(ctx, &logger);
    }
    if (wake) {
        _sem.post();
    }
}

void AsyncLogWriter::run() {
    setThreadName("async log");
    // 交替复用两个批次的存储，避免每次唤醒后重新分配队列。
    // Swap the emptied batch back to producers to reuse its storage on the next wakeup.
    Batch batch;
    while (!_exit_flag) {
        _sem.wait();
        flushAll(batch);
    }
}

void AsyncLogWriter::flushAll(Batch &batch) {
    {
        lock_guard<mutex> lock(_mutex);
        batch.logs.swap(_pending.logs);
        batch.waiters.swap(_pending.waiters);
    }
    for (auto &entry : batch.logs) {
        entry.second->writeChannels(entry.first);
    }
    batch.logs.clear();
    // 突发积压后释放超大队列，不限制入队条数。
    // Release oversized buffers after a burst without limiting the number of queued lines.
    constexpr size_t max_cached_entries = 4096;
    if (batch.logs.capacity() > max_cached_entries) {
        decltype(batch.logs)().swap(batch.logs);
    }
    for (auto waiter : batch.waiters) {
        waiter->post();
    }
    batch.waiters.clear();
}

void AsyncLogWriter::flush() {
    if (this_thread::get_id() == _thread->get_id()) {
        return;
    }
    // 写线程同时取出日志和本批次的等待者，后续入队的日志不影响本次 flush。
    // Take the waiter with its batch so later writes cannot delay this flush.
    semaphore done;
    bool wake;
    {
        lock_guard<mutex> lock(_mutex);
        wake = _pending.empty();
        _pending.waiters.emplace_back(&done);
    }
    if (wake) {
        _sem.post();
    }
#if defined(_MSC_VER)
    // During DLL shutdown the worker can exit before or while we wait.
    // Only drain inline after the thread handle signals, never on a slow write.
    while (WaitForSingleObject(_thread->native_handle(), 0) != WAIT_OBJECT_0) {
        if (done.wait(100)) {
            return;
        }
    }
    Batch batch;
    flushAll(batch);
#else
    done.wait();
#endif
}

///////////////////LogChannel///////////////////
LogChannel::LogChannel(const string &name, LogLevel level) : _name(name), _level(level) {
    _plain_format = std::make_shared<DefaultLogFormat>();
    _format = _plain_format;
}

LogChannel::~LogChannel() {}

const string &LogChannel::name() const {
    return _name;
}

void LogChannel::setLevel(LogLevel level) {
    _level.store(level, memory_order_relaxed);
}

void LogChannel::setFormat(const std::shared_ptr<LogFormat> &format) {
    if (format) {
        auto next = format;
        lock_guard<mutex> lock(_format_mutex);
        _format.swap(next);
        _custom_format = true;
    }
}

std::string LogChannel::printTime(const timeval &tv) {
    return formatTime(tv.tv_sec, (int)(tv.tv_usec / 1000));
}

void LogChannel::format(const Logger &logger, std::ostream &ost, const LogContextPtr &ctx, bool enable_color, bool enable_detail) {
    // 只有未安装自定义格式化器时，禁用颜色才回退到纯文本格式化器
    // Fall back to the plain formatter when disabling color only if no custom formatter was installed
    std::shared_ptr<LogFormat> fmt;
    {
        lock_guard<mutex> lock(_format_mutex);
        fmt = (enable_color || _custom_format) && _format ? _format : _plain_format;
    }
    fmt->format(ost, logger, *ctx, enable_detail);
}

std::ostream &LogChannel::ostream() {
    return cout;
}

namespace {

// 常见日志整行在栈上完成。自定义格式化器也可能写出任意长度的内容，超出后转交 LogBuffer。
// Keep short lines on the stack. A custom formatter can emit any length, so spill to LogBuffer as needed.
class LogLineBuffer final : public LogBuffer {
public:
    LogLineBuffer() { setp(_buf, _buf + sizeof(_buf)); }

    void writeTo(std::ostream &os) const {
        if (pbase()) {
            os.write(pbase(), pptr() - pbase());
        } else {
            os.write(str().data(), str().size());
        }
    }

protected:
    int_type overflow(int_type c) override {
        if (!traits_type::eq_int_type(c, traits_type::eof())) {
            spill(1);
        }
        return LogBuffer::overflow(c);
    }

    std::streamsize xsputn(const char *data, std::streamsize size) override {
        if (size <= 0) {
            return 0;
        }
        if (pbase() && size <= epptr() - pptr()) {
            memcpy(pptr(), data, size);
            pbump((int)size);
            return size;
        }
        spill(size);
        return LogBuffer::xsputn(data, size);
    }

private:
    void spill(size_t extra) {
        if (pbase()) {
            reserve(sizeof(_buf) + extra);
            LogBuffer::xsputn(pbase(), pptr() - pbase());
            setp(nullptr, nullptr);
        }
    }

    char _buf[512];
};

} // namespace

void LogChannel::write(const Logger &logger, const LogContextPtr &ctx) {
    if (_level.load(memory_order_relaxed) > ctx->_level) {
        return;
    }
    LogLineBuffer buffer;
    std::ostream ost(&buffer);
    format(logger, ost, ctx);

    // 文件轮转和整行写入必须在同一个临界区内，不能持锁调用自定义格式化器。
    // Rotation and output share one critical section. Run user formatters outside it.
    lock_guard<mutex> lock(_write_mutex);
    if (!prepareWrite(*ctx)) {
        return;
    }
    auto &os = ostream();
    buffer.writeTo(os);
    os.flush();
}

///////////////////EventChannel////////////////////

const string EventChannel::kBroadcastLogEvent = "kBroadcastLogEvent";

EventChannel::EventChannel(const string &name, LogLevel level) : LogChannel(name, level) {}

void EventChannel::write(const Logger &logger, const LogContextPtr &ctx) {
    if (_level > ctx->_level) {
        return;
    }
    NOTICE_EMIT(BroadcastLogEventArgs, kBroadcastLogEvent, logger, ctx);
}

const std::string &EventChannel::getBroadcastLogEventName() {
    return kBroadcastLogEvent;
}

///////////////////ConsoleChannel///////////////////

ConsoleChannel::ConsoleChannel(const string &name, LogLevel level) : LogChannel(name, level) {
#if defined(_WIN32)
    // 仅当标准输出启用了ANSI颜色时才输出颜色，避免重定向输出混入转义序列
    // Enable color only when ANSI color is active on stdout, so redirected output stays clean
    if (consoleSupportsColor()) {
        _format = std::make_shared<ColorLogFormat>();
    }
#elif !defined(OS_IPHONE) && !defined(ANDROID)
    // 终端输出启用颜色
    // Enable color for terminal output
    _format = std::make_shared<ColorLogFormat>();
#endif
}

void ConsoleChannel::write(const Logger &logger, const LogContextPtr &ctx) {
#if defined(ANDROID)
    if (_level > ctx->_level) {
        return;
    }
    static android_LogPriority LogPriorityArr[10];
    static onceToken s_token([]() {
        LogPriorityArr[LTrace] = ANDROID_LOG_VERBOSE;
        LogPriorityArr[LDebug] = ANDROID_LOG_DEBUG;
        LogPriorityArr[LInfo] = ANDROID_LOG_INFO;
        LogPriorityArr[LWarn] = ANDROID_LOG_WARN;
        LogPriorityArr[LError] = ANDROID_LOG_ERROR;
    });
    __android_log_print(LogPriorityArr[ctx->_level], "JNI", "%s %s", ctx->_function.data(), ctx->str().data());
#else
    LogChannel::write(logger, ctx);
#endif
}

///////////////////SysLogChannel///////////////////

#if defined(__MACH__) || ((defined(__linux) || defined(__linux__)) && !defined(ANDROID))

SysLogChannel::SysLogChannel(const string &name, LogLevel level) : LogChannel(name, level) {}

void SysLogChannel::write(const Logger &logger, const LogContextPtr &ctx) {
    if (_level > ctx->_level) {
        return;
    }
    static int s_syslog_lev[10];
    static onceToken s_token(
        []() {
            s_syslog_lev[LTrace] = LOG_DEBUG;
            s_syslog_lev[LDebug] = LOG_INFO;
            s_syslog_lev[LInfo] = LOG_NOTICE;
            s_syslog_lev[LWarn] = LOG_WARNING;
            s_syslog_lev[LError] = LOG_ERR;
        },
        nullptr);

    syslog(s_syslog_lev[ctx->_level], "-> %s %d\r\n", ctx->_file.c_str(), ctx->_line);
    syslog(s_syslog_lev[ctx->_level], "## %s %s | %s %s\r\n", formatTime(ctx->_time), getLevelMark(ctx->_level), ctx->_function.data(), ctx->str().data());
}

#endif // #if defined(__MACH__) || ((defined(__linux) || defined(__linux__)) &&  !defined(ANDROID))

///////////////////FileChannelBase///////////////////

FileChannelBase::FileChannelBase(const string &name, const string &path, LogLevel level) : LogChannel(name, level), _path(path) {}

FileChannelBase::~FileChannelBase() {
    close();
}

std::ostream &FileChannelBase::ostream() {
    return _fstream;
}

bool FileChannelBase::prepareWrite(const LogContext &) {
    return _fstream.is_open() || open();
}

bool FileChannelBase::setPath(const string &path) {
    lock_guard<mutex> lock(_write_mutex);
    _path = path;
    return open();
}

const string &FileChannelBase::path() const {
    return _path;
}

bool FileChannelBase::open() {
    // Ensure a path was set
    if (_path.empty()) {
        throw runtime_error("Log file path must be set");
    }
    // Open the file stream
    _fstream.close();
#if !defined(_WIN32)
    // 创建文件夹
    // Create the folder
    File::create_path(_path, S_IRWXO | S_IRWXG | S_IRWXU, false);
#else
    File::create_path(_path, 0, false);
#endif
    _fstream.open(_path.data(), ios::out | ios::app);
    if (!_fstream.is_open()) {
        return false;
    }
    // 打开文件成功
    // The file is opened successfully
    return true;
}

void FileChannelBase::close() {
    _fstream.close();
}

size_t FileChannelBase::size() {
    return (_fstream << std::flush).tellp();
}

///////////////////FileChannel///////////////////

static const auto s_second_per_day = 24 * 60 * 60;

// 最新日志软链接的文件名
// File name of the symlink to the latest log
static const char *kLastLogLinkName = "last.log";

// 根据GMT UNIX时间戳生产日志文件名
// 切片序号至少两位，超过99个切片时按实际位数(三位及以上)输出
// Generate the log file name from the GMT UNIX timestamp
// The slice index is at least two digits wide; once there are more than 99 slices per day it is
// printed with the digits it needs (three or more)
static string getLogFilePath(const string &dir, time_t second, size_t index) {
    auto tm = getLocalTime(second);
    char buf[64];
    snprintf(buf, sizeof(buf), "%d-%02d-%02d_%02zu.log", 1900 + tm.tm_year, 1 + tm.tm_mon, tm.tm_mday, index);
    return dir + buf;
}

// 按日志发生时的时区偏移计算本地日期，保持与文件名一致。
// Use the offset at the time of the log so the day always matches the file name.
static uint64_t getDay(time_t second) {
    return ((int64_t)second + get_local_gmtoff(second)) / s_second_per_day;
}

// 只管理 YYYY-MM-DD_NN.log 切片。将文件名里的日历日期直接换算为天序，避免夏令时影响。
// Only manage YYYY-MM-DD_NN.log slices. Convert the calendar date to a day number without DST.
static bool parseLogSlice(const char *name, uint64_t &day, size_t &index) {
    struct tm date = {};
    auto suffix = strptime(name, "%Y-%m-%d_", &date);
    if (!suffix || suffix != name + 11 || suffix[0] < '0' || suffix[0] > '9' || suffix[1] < '0' || suffix[1] > '9') {
        return false;
    }
    char *end = nullptr;
    auto number = strtoull(suffix, &end, 10);
    if (strcmp(end, ".log") != 0 || number >= SIZE_MAX) {
        return false;
    }
    auto original = date;
#ifdef _WIN32
    auto seconds = _mkgmtime(&date);
#else
    auto seconds = timegm(&date);
#endif
    if (seconds < 0 || date.tm_year != original.tm_year || date.tm_mon != original.tm_mon || date.tm_mday != original.tm_mday) {
        return false;
    }
    day = seconds / s_second_per_day;
    index = (size_t)number;
    return true;
}

FileChannel::FileChannel(const string &name, const string &dir, LogLevel level) : FileChannelBase(name, "", level), _dir(dir) {
    if (_dir.empty()) {
        _dir = "./log/";
    }
    if (_dir.back() != '/') {
        _dir.append("/");
    }

    // clang-format off
    File::scanDir(_dir, [this](const string &path, bool isDir) {
        uint64_t day;
        size_t index;
        if (!isDir && parseLogSlice(getFileName(path.c_str()), day, index)) {
            _log_files.emplace(day, index, path);
        }
        return true;
    }, false);
    // clang-format on
}

bool FileChannel::prepareWrite(const LogContext &ctx) {
    auto second = (time_t)chrono::duration_cast<chrono::seconds>(ctx._time.time_since_epoch()).count();
    auto day = getDay(second);
    if ((int64_t)day != _last_day) {
        // 启动或日期跳变时，续写这一天编号最大的切片。
        // Resume the highest slice of this day on startup or after a date change.
        _index = 0;
        auto it = _log_files.lower_bound(make_tuple(day + 1, 0, string()));
        if (it != _log_files.begin() && std::get<0>(*--it) == day) {
            _index = std::get<1>(*it);
        }
        _last_day = day;
        // 获取日志当天对应的文件，每天可能有多个日志切片文件
        // Get the file of the day, there may be multiple log slices per day
        changeFile(second);
    } else {
        // 检查该天日志是否需要重新分片
        // Check whether the log of the day needs a new slice
        checkSize(second);
    }

    return _can_write;
}

void FileChannel::clean() {
    auto today = getDay(time(nullptr));
    for (auto it = _log_files.begin(); it != _log_files.end();) {
        auto day = std::get<0>(*it);
        const auto &file = std::get<2>(*it);
        // 回拨或延迟送达的日志可能正在写入旧日期的文件。
        // A delayed line or a clock rollback may have opened an older file.
        if (file == _path) {
            break;
        }
        if (_log_files.size() <= _log_max_count && (day > today || today - day < _log_max_day)) {
            break;
        }
        if (std::remove(file.c_str()) != 0 && errno != ENOENT) {
            ++it;
            continue;
        }
        it = _log_files.erase(it);
    }
}

void FileChannel::checkSize(time_t second) {
    // 每60秒检查一下文件大小，防止频繁flush日志文件
    // Check the file size every 60 seconds to avoid flushing the log file frequently
    if (second < _last_check_time || second - _last_check_time > 60) {
        if (!_can_write || FileChannelBase::size() > _log_max_size * 1024 * 1024) {
            changeFile(second);
        }
        _last_check_time = second;
    }
}

void FileChannel::changeFile(time_t second) {
    _path = getLogFilePath(_dir, second, _index);
    _can_write = open();
    if (!_can_write) {
        // 写文件失败时不能递归调用当前日志通道，也不能清理旧切片。
        // Never re-enter this channel or remove old slices when opening the file fails.
        _last_check_time = second;
        fprintf(stderr, "Failed to open log file: %s\n", _path.c_str());
        return;
    }
    _log_files.emplace(_last_day, _index++, _path);
    updateLastLink(_path);
    // 尝试删除过期的日志文件
    // Try to delete expired log files
    clean();
}

void FileChannel::updateLastLink(const string &log_file) {
#if !defined(_WIN32)
    // 软链接的目标使用相对路径(仅文件名)，整个日志目录被移动后链接依然有效；
    // 先创建临时链接再rename替换，保证读端看到的last.log始终指向一个存在的文件
    // The target of the symlink is relative (file name only), so the link still works after the
    // whole log directory is moved; a temporary link is created and renamed into place, which
    // guarantees that a reader always sees a last.log pointing to an existing file
    auto link = _dir + kLastLogLinkName;
    struct stat st;
    if (::lstat(link.c_str(), &st) != 0) {
        // symlink 不覆盖已存在的文件
        // symlink never overwrites an existing file
        ::symlink(getFileName(log_file.data()), link.c_str());
        return;
    }
    if (!S_ISLNK(st.st_mode)) {
        return;
    }
    static atomic<unsigned> sequence(0);
    auto tmp_link = link + ".tmp." + to_string(printf_pid()) + "." + to_string(sequence.fetch_add(1, memory_order_relaxed));
    if (::symlink(getFileName(log_file.data()), tmp_link.c_str()) == 0) {
        if (::rename(tmp_link.c_str(), link.c_str()) != 0) {
            ::unlink(tmp_link.c_str());
        }
    }
#endif
}

void FileChannel::setMaxDay(size_t max_day) {
    lock_guard<mutex> lock(_write_mutex);
    _log_max_day = max_day > 1 ? max_day : 1;
}

void FileChannel::setFileMaxSize(size_t max_size) {
    lock_guard<mutex> lock(_write_mutex);
    _log_max_size = max_size > 1 ? max_size : 1;
}

void FileChannel::setFileMaxCount(size_t max_count) {
    lock_guard<mutex> lock(_write_mutex);
    _log_max_count = max_count > 1 ? max_count : 1;
}

//////////////////////////////////////////////////////////////////////////////////////////////////

void LoggerWrapper::printLogV(Logger &logger, int level, const char *file, const char *function, int line, const char *fmt, va_list ap) {
    if (level < LTrace || level > LError) {
        return;
    }
    auto ctx = std::make_shared<LogContext>((LogLevel)level, file, function, line);
    if (ctx->formatPrintf(fmt, ap)) {
        logger.write(ctx);
    }
}

void LoggerWrapper::printLog(Logger &logger, int level, const char *file, const char *function, int line, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printLogV(logger, level, file, function, line, fmt, ap);
    va_end(ap);
}

} /* namespace toolkit */

/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

#ifndef UTIL_LOGGER_H_
#define UTIL_LOGGER_H_

#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <ostream>
#include <set>
#include <streambuf>
#include <string>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "Thread/semaphore.h"
#include "onceToken.h"
#include "util.h"

namespace toolkit {

class LogContext;
class LogFormat;
class LogChannel;
class LogWriter;
class Logger;
class LogOption;
template <typename C>
class ResourcePool;

using LogContextPtr = std::shared_ptr<LogContext>;

typedef enum { LTrace = 0, LDebug, LInfo, LWarn, LError } LogLevel;

Logger &getLogger();
void setLogger(Logger *logger);

///////////////////LogFormat///////////////////
/**
 * 日志格式化器
 * 把一条日志上下文格式化为文本，通道可以替换格式化器以改变输出格式
 * Log formatter
 * Formats a log context into text, a channel can change the output format by replacing it
 */
class LogFormat {
public:
    virtual ~LogFormat() = default;

    /**
     * @param ost 输出流
     * @param logger 产生这条日志的logger
     * @param ctx 日志上下文
     * @param enable_detail 是否打印细节(tag、pid、线程名、源码位置)
     * Format a log context into the output stream
     * @param ost Output stream
     * @param logger The logger which produced this log line
     * @param ctx Log context
     * @param enable_detail Whether to print details (tag, pid, thread name, source location)
     */
    virtual void format(std::ostream &ost, const Logger &logger, const LogContext &ctx, bool enable_detail = true) const = 0;
};

/**
 * 默认日志格式化器
 * Default log formatter
 */
class DefaultLogFormat : public LogFormat {
public:
    void format(std::ostream &ost, const Logger &logger, const LogContext &ctx, bool enable_detail = true) const override;
};

/**
 * 带颜色的日志格式化器，用于终端输出
 * Log formatter with color, used for terminal output
 */
class ColorLogFormat : public DefaultLogFormat {
public:
    void format(std::ostream &ost, const Logger &logger, const LogContext &ctx, bool enable_detail = true) const override;
};

///////////////////Logger///////////////////
/**
 * 日志类
 * Log class
 */
class Logger : public std::enable_shared_from_this<Logger>, public noncopyable {
public:
    friend class AsyncLogWriter;
    using Ptr = std::shared_ptr<Logger>;

    /**
     * 获取日志单例
     * @return
     * Get log singleton
     * @return
     */
    static Logger &Instance();

    explicit Logger(const std::string &loggerName);
    ~Logger();

    /**
     * 添加日志通道，线程安全
     * @param channel log通道
     * Add log channel, thread-safe
     * @param channel log channel
     */
    void add(const std::shared_ptr<LogChannel> &channel);

    /**
     * 删除日志通道，线程安全
     * @param name log通道名
     * Delete log channel, thread-safe
     * @param name log channel name
     */
    void del(const std::string &name);

    /**
     * 获取日志通道，线程安全
     * @param name log通道名
     * @return 线程通道
     * Get log channel, thread-safe
     * @param name log channel name
     * @return log channel
     */
    std::shared_ptr<LogChannel> get(const std::string &name);

    /**
     * 设置写log器，非线程安全的
     * @param writer 写log器
     * Set log writer, not thread-safe
     * @param writer log writer
     */
    void setWriter(const std::shared_ptr<LogWriter> &writer);

    /**
     * 设置所有日志通道的log等级
     * @param level log等级
     * Set log level for all log channels
     * @param level log level
     */
    void setLevel(LogLevel level);

    /**
     * 获取logger名
     * @return logger名
     * Get logger name
     * @return logger name
     */
    const std::string &getName() const;

    /**
     * 写日志
     * @param ctx 日志信息
     * Write log
     * @param ctx log information
     */
    void write(const LogContextPtr &ctx);

private:
    /**
     * 写日志到各通道，析构时传入空指针只输出尚未写出的重复日志。
     * Write to each channel. A null context at shutdown only flushes pending duplicates.
     */
    void writeChannels(const LogContextPtr &ctx);
    // 在_channels变化后重建通道快照，调用方需持有_mutex
    // Rebuild the channel snapshot after _channels changes; caller must hold _mutex
    void updateChannelsSnapshot();

private:
    LogContextPtr _last_log;
    // 保留首次输出的正文，后续窗口只输出该窗口的重复次数。
    // Keep the original message and report only new repeats in each window.
    int _last_repeat = 0;
    std::chrono::system_clock::time_point _last_report_time;
    std::chrono::system_clock::time_point _last_repeat_time;
    std::unique_ptr<ResourcePool<LogContext>> _repeat_pool;
    std::string _logger_name;
    std::shared_ptr<LogWriter> _writer;
    std::shared_ptr<LogChannel> _default_channel;
    // 保护_channels、_channels_snapshot与_last_log，日志通道可能在运行期被增删
    // Protect _channels, _channels_snapshot and _last_log; log channels may be added or removed at runtime
    mutable std::recursive_mutex _mutex;
    std::map<std::string, std::shared_ptr<LogChannel>> _channels;
    // 不可变的通道快照，写日志时只需在锁内拷贝此shared_ptr即可在锁外安全写出，
    // 避免每条日志都遍历_channels并构造vector
    // Immutable channel snapshot: writing a log only copies this shared_ptr under the lock and
    // emits outside it, avoiding a map traversal and vector allocation per log line
    std::shared_ptr<const std::vector<std::shared_ptr<LogChannel>>> _channels_snapshot;
};

///////////////////LogContext///////////////////
/**
 * 日志内容缓冲区
 * 只需实现overflow/xsputn即可把流入的数据追加到内部字符串，比std::ostringstream更轻量
 * Log content buffer
 * Implementing only overflow/xsputn appends the incoming data to the inner string, which is
 * lighter than std::ostringstream
 */
class LogBuffer : public std::streambuf {
public:
    LogBuffer() = default;
    // Older libstdc++ versions make the streambuf copy constructor private.
    LogBuffer(const LogBuffer &other) : std::streambuf(), _content(other._content), _pending_separator(other._pending_separator) {}

    void reserve(size_t size) { _content.reserve(size); }
    const std::string &str() const { return _content; }

protected:
    int_type overflow(int_type c) override {
        if (!traits_type::eq_int_type(c, traits_type::eof())) {
            auto ch = traits_type::to_char_type(c);
            appendPendingSeparator(ch);
            _content.push_back(ch);
        }
        return traits_type::not_eof(c);
    }

    std::streamsize xsputn(const char *data, std::streamsize size) override {
        if (size > 0) {
            appendPendingSeparator(data[0]);
            _content.append(data, (size_t)size);
        }
        return size;
    }

private:
    static bool isWhitespace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

    // 键值对选项输出后，与后续内容之间按需插入一个空格，已有空白时不重复添加。
    // After a key=value option, insert one space before following content unless whitespace is already present.
    void appendPendingSeparator(char first) {
        if (!_pending_separator) {
            return;
        }
        _pending_separator = false;
        if (!_content.empty() && !isWhitespace(_content.back()) && !isWhitespace(first)) {
            _content.push_back(' ');
        }
    }

    void setPendingSeparator(bool on = true) { _pending_separator = on; }

private:
    friend class LogContext;
    std::string _content;
    bool _pending_separator = false;
};

/**
 * 日志上下文
 * Log Context
 */
class LogContext : private LogBuffer, public std::ostream {
public:
    // _file,_function改成string保存，目的是有些情况下，指针可能会失效
    // 比如说动态库中打印了一条日志，然后动态库卸载了，那么指向静态数据区的指针就会失效
    // _file and _function are stored as string, because the pointers may become invalid in
    // some cases, for example, the dynamic library that printed the log is unloaded
    LogContext() : std::ostream(this) {}
    LogContext(LogLevel level, const char *file, const char *function, int line);

    /**
     * 设置当前线程的trace id，设置后当前线程创建的日志在输出细节中会打印(trace_id)，传空字符串表示清除
     * Set the trace id of the current thread; logs created on this thread afterwards print
     * a (trace_id) field in the output detail; pass an empty string to clear it
     * @param trace_id trace id
     */
    static void setTraceID(std::string trace_id);

    // std::ostream不可拷贝，这里显式重绑输出到新对象的LogBuffer，使上下文可以按值复制
    // std::ostream is not copyable; rebind the stream to this object's LogBuffer so the context
    // can be copied by value
    LogContext(const LogContext &that)
        : LogBuffer(that), std::ostream(this), _level(that._level), _line(that._line), _repeat(that._repeat), _file(that._file),
          _file_hash(that._file_hash), _function(that._function), _thread_name(that._thread_name), _tag(that._tag),
          _trace_id(that._trace_id), _time(that._time), _dropped(that._dropped) {}

    LogLevel _level = LTrace;
    int _line = 0;
    // 正文为 0，摘要为本次省略的日志条数，str() 返回摘要文本。
    // Zero for a regular message. For a summary, the number of suppressed lines.
    int _repeat = 0;
    // _file保存basename用于显示和兼容(如日志事件回调)，_file_hash保存完整源文件路径的哈希，
    // 用于LogOption的调用点计数键和日志去重，避免不同目录下同名文件的同一行号冲突
    // _file stores the basename for display and compatibility (e.g. log event callbacks);
    // _file_hash stores the hash of the full source path, used by LogOption call-site counters
    // and dedupe so same-named files in different directories do not collide
    std::string _file;
    uint64_t _file_hash = 0;
    std::string _function;
    std::string _thread_name;
    // 日志标记，为空时使用Logger名
    // Log tag, falls back to the logger name when empty
    std::string _tag;
    // 创建日志时当前线程的trace id，不为空时在输出细节中打印
    // Trace id of the current thread when this log line is created, printed in the output detail when non-empty
    std::string _trace_id;
    // 本条日志的时间戳
    // The timestamp of this log line
    std::chrono::time_point<std::chrono::system_clock> _time = std::chrono::system_clock::now();

    // 本条日志是否被LogOption丢弃，被丢弃的日志不会输出
    // Whether this log line is discarded by LogOption; a discarded line is never output
    bool _dropped = false;

    const std::string &str() { return LogBuffer::str(); }
    const std::string &str() const { return LogBuffer::str(); }

    // Match the full source path (hash), line and text across tags, threads and levels.
    bool operator==(const LogContext &that) const;

private:
    friend class Logger;
    friend class LoggerWrapper;
    friend class LogOption;
    void setPendingSeparator() { LogBuffer::setPendingSeparator(); }
    bool formatPrintf(const char *fmt, va_list ap);
    void setRepeat(const LogContext &first, int count, std::chrono::system_clock::time_point time);
};

/**
 * 日志选项
 * 选项本质是一个作用于日志上下文的回调，通过LogContextCapture的<<运算符作用于本条日志，支持：
 * 1、按对象、按线程、按进程限制同一处日志的打印次数，超过上限后本条日志被丢弃(不再输出)；
 * 2、设置日志标记tag，替代输出格式中的logger名；
 * 3、设置本条日志的日志级别；
 * 4、设置本条日志的trace id；
 * 5、kv(key=value)形式的日志输出，key与value都作为kv的参数传入
 * Log option
 * An option is essentially a callback applied to the log context by the << operator of
 * LogContextCapture, it supports:
 * 1. limiting the print count of one log statement per object, per thread and per process; the
 *    counter is increased when the log is captured and the line is dropped once it exceeds the limit;
 * 2. setting a tag which replaces the logger name in the output prefix;
 * 3. setting the log level of this log line;
 * 4. setting the trace id of this log line;
 * 5. key=value output, both the key and the value are passed to kv as arguments
 */
class LogOption {
private:
    // 逐对输出tuple中的(key=value)，对与对之间用单个空格分隔，首尾不带空格，
    // 每次前进两格，用标签分发终止，兼容老编译器
    // Output (key=value) pairs from the tuple separated by single spaces, with no leading
    // or trailing space; advance two elements at a time, tag-dispatched for old compilers
    template <typename Tuple, size_t I>
    static void appendKvTuple(LogContext &ctx, const Tuple &t, std::true_type) {}

    template <typename Tuple, size_t I>
    static void appendKvTuple(LogContext &ctx, const Tuple &t, std::false_type) {
        if (I > 0) {
            ctx << ' ';
        }
        ctx << '(' << std::get<I>(t) << '=' << std::get<I + 1>(t) << ')';
        appendKvTuple<Tuple, I + 2>(ctx, t, std::integral_constant<bool, (I + 2 >= std::tuple_size<Tuple>::value)>());
    }

    template <typename Tuple>
    static void appendKv(LogContext &ctx, const Tuple &t) {
        const auto &content = ctx.str();
        if (!content.empty()) {
            auto last = content.back();
            if (last != ' ' && last != '\t' && last != '\r' && last != '\n') {
                ctx << ' ';
            }
        }
        appendKvTuple<Tuple, 0>(ctx, t, std::false_type());
        // 与后续普通内容之间按需补一个空格，由LogBuffer在下次写入时处理
        // The buffer adds a separator before following plain content when needed
        ctx.setPendingSeparator();
    }

    // GCC 4.8 can crash when a lambda captures the tuple in the variadic kv function.
    template <typename Tuple>
    struct KvWriter {
        Tuple params;
        void operator()(LogContext &ctx) const { appendKv(ctx, params); }
    };

public:
    /**
     * 本对象此日志最多打印max次
     * @param counter 计数器，由调用方持有(通常是类的成员变量)，首次使用前需初始化为0
     *                多线程共享时，调用方需同步对计数器的访问
     * @param max 最多打印次数，默认1次
     * This log statement is printed at most max times for this object
     * @param counter The counter owned by the caller (usually a member of the class),
     *                initialize to zero and synchronize access if shared between threads
     * @param max The maximum print count, 1 by default
     */
    static LogOption obj(int &counter, int max = 1);

    /**
     * 本线程此日志最多打印max次
     * @param max 最多打印次数，默认1次
     * This log statement is printed at most max times for this thread
     * @param max The maximum print count, 1 by default
     */
    static LogOption thread(int max = 1);

    /**
     * 本进程此日志最多打印max次
     * @param max 最多打印次数，默认1次
     * This log statement is printed at most max times for this process
     * @param max The maximum print count, 1 by default
     */
    static LogOption process(int max = 1);

    /**
     * 设置本条日志的标记，替代输出格式中的logger名
     * @param tag 日志标记
     * Set the tag of this log line, replacing the logger name in the output prefix
     * @param tag The log tag
     */
    static LogOption tag(std::string tag);

    /**
     * 设置本条日志的日志级别
     * @param level 日志级别，小于LTrace按LTrace处理，大于LError按LError处理
     * Set the log level of this log line
     * @param level The log level; values below LTrace are clamped to LTrace,
     *              values above LError are clamped to LError
     */
    static LogOption level(int level);

    /**
     * 设置本条日志的trace id，替代当前线程通过LogContext::setTraceID设置的trace id，传空字符串表示不打印
     * @param trace_id trace id
     * Set the trace id of this log line, replacing the one set by LogContext::setTraceID
     * for the current thread; pass an empty string to print none
     * @param trace_id trace id
     */
    static LogOption traceID(std::string trace_id);

    /**
     * 本条日志以(key=value)的形式输出
     * @param key 键名，一般由LOG_KV宏自动生成
     * @param value 键值，支持任意可打印类型
     * This log line is output in (key=value) form
     * @param key The key name, usually generated by the LOG_KV macro automatically
     * @param value The key value, any printable type is supported
     */
    template <typename K, typename V>
    static LogOption kv(K &&key, V &&value) {
        LogOption option;
        // 与多参数版本统一用tuple保存实参副本，避免保存后的选项访问已销毁的实参，右值直接移动
        // Store argument copies in a tuple like the multi-argument overload so a saved option
        // never reads destroyed arguments; rvalues are moved instead of copied
        auto params = std::make_tuple(std::forward<K>(key), std::forward<V>(value));
        option._option = KvWriter<decltype(params)>{std::move(params)};
        return option;
    }

    /**
     * 本条日志以多个(key=value)的形式输出
     * @param key 第一个键名
     * @param value 第一个键值
     * @param args 其余的键值对，依次为key1, value1, key2, value2 ...
     * This log line is output in multiple (key=value) form
     * @param key The first key name
     * @param value The first key value
     * @param args The remaining key value pairs, that is key1, value1, key2, value2 ...
     */
    template <typename K, typename V, typename... ARGS>
    static LogOption kv(K &&key, V &&value, ARGS &&...args) {
        // 参数必须成对传入，否则appendKvTuple会越界访问tuple
        // Arguments must come in key/value pairs, otherwise appendKvTuple indexes past the tuple
        static_assert(sizeof...(ARGS) % 2 == 0, "LogOption::kv requires key/value pairs");
        LogOption option;
        auto params = std::make_tuple(std::forward<K>(key), std::forward<V>(value), std::forward<ARGS>(args)...);
        option._option = KvWriter<decltype(params)>{std::move(params)};
        return option;
    }

    /**
     * 把本选项作用于指定的日志上下文
     * Apply this option to the given log context
     */
    void operator()(LogContext &ctx) const {
        if (!ctx._dropped && _option) {
            _option(ctx);
        }
    }

private:
    // 日志选项回调，选项只是对该回调的一次封装
    // Log option callback; an option is only a wrapper of this callback
    using option = std::function<void(LogContext &ctx)>;

    LogOption() = default;

private:
    option _option;
};

/**
 * 日志上下文捕获器
 * Log Context Capturer
 */
class LogContextCapture {
public:
    using Ptr = std::shared_ptr<LogContextCapture>;

    LogContextCapture(Logger &logger, LogLevel level, const char *file, const char *function, int line);
    LogContextCapture(const LogContextCapture &that);
    ~LogContextCapture();

    /**
     * 输入std::endl(回车符)立即输出日志
     * @param f std::endl(回车符)
     * @return 自身引用
     * Input std::endl (newline character) to output log immediately
     * @param f std::endl (newline character)
     * @return Self-reference
     */
    LogContextCapture &operator<<(std::ostream &(*f)(std::ostream &));

    template <typename T>
    LogContextCapture &operator<<(T &&data) {
        if (!_ctx || _ctx->_dropped) {
            return *this;
        }
        // LogOption作为日志选项处理，其余数据类型作为日志内容输出
        // LogOption is handled as a log option, other types are output as content
        _append(std::forward<T>(data), typename std::is_same<typename std::decay<T>::type, LogOption>::type());
        return *this;
    }

    void clear();

private:
    template <typename T>
    void _append(T &&data, std::false_type) {
        (*_ctx) << std::forward<T>(data);
    }

    void _append(const LogOption &option, std::true_type) {
        // 应用日志选项，效果等同于日志上下文执行<<操作
        // Apply the log option, which is equivalent to the log context performing the << operation
        option(*_ctx);
    }

private:
    mutable LogContextPtr _ctx;
    Logger &_logger;
};

///////////////////LogWriter///////////////////
/**
 * 写日志器
 * Log Writer
 */
class LogWriter : public noncopyable {
public:
    LogWriter() = default;
    virtual ~LogWriter() = default;

    virtual void write(const LogContextPtr &ctx, Logger &logger) = 0;

    // 切换写入器或销毁 Logger 前，等待已提交的日志写完。
    // Finish queued writes before a logger detaches this writer.
    virtual void flush() {}
};

/**
 * 异步写日志器
 * 日志先进入队列，由独立的写日志线程批量写入各通道
 * Asynchronous log writer
 * Log lines are queued first and written to all channels in batches by a dedicated thread
 */
class AsyncLogWriter : public LogWriter {
public:
    AsyncLogWriter();
    ~AsyncLogWriter() override;
    void flush() override;

private:
    struct Batch {
        std::vector<std::pair<LogContextPtr, Logger *>> logs;
        std::vector<semaphore *> waiters;

        bool empty() const { return logs.empty() && waiters.empty(); }
    };

    void run();
    void flushAll(Batch &batch);
    void write(const LogContextPtr &ctx, Logger &logger) override;

private:
    std::atomic_bool _exit_flag { false };
    semaphore _sem;
    std::mutex _mutex;
    std::shared_ptr<std::thread> _thread;
    Batch _pending;
};

///////////////////LogChannel///////////////////
/**
 * 日志通道
 * 一个通道由名字、日志等级、格式化器和输出流组成，默认实现负责等级过滤、格式化与写流
 * Log Channel
 * A channel consists of a name, a log level, a formatter and an output stream; the default
 * implementation filters by level, formats the line and writes it to the stream
 */
class LogChannel : public noncopyable {
public:
    LogChannel(const std::string &name, LogLevel level = LTrace);
    virtual ~LogChannel();

    virtual void write(const Logger &logger, const LogContextPtr &ctx);
    const std::string &name() const;
    void setLevel(LogLevel level);
    void setFormat(const std::shared_ptr<LogFormat> &format);
    static std::string printTime(const timeval &tv);

protected:
    /**
     * 打印日志至输出流
     * @param ost 输出流
     * @param enable_color 是否启用颜色
     * @param enable_detail 是否打印细节(函数名、源码文件名、源码行)
     * Print log to output stream
     * @param ost Output stream
     * @param enable_color Whether to enable color
     * @param enable_detail Whether to print details (function name, source file name, source line)
     */
    virtual void format(const Logger &logger, std::ostream &ost, const LogContextPtr &ctx, bool enable_color = true, bool enable_detail = true);

    /**
     * 通道的输出流，默认实现输出至终端
     * The output stream of the channel, the default implementation outputs to the terminal
     */
    virtual std::ostream &ostream();

    // 在输出锁内打开或切换文件，格式化器已在锁外执行
    // Open or rotate the stream under the output lock, after formatting outside the lock
    virtual bool prepareWrite(const LogContext &) { return true; }

protected:
    std::string _name;
    std::atomic<LogLevel> _level;
    std::mutex _write_mutex;
    std::mutex _format_mutex;
    std::shared_ptr<LogFormat> _format;
    // 不启用颜色时使用的格式化器
    // The formatter used when color is disabled
    std::shared_ptr<LogFormat> _plain_format;
    // 是否通过setFormat安装过自定义格式化器；若是，禁用颜色时也应使用自定义格式化器
    // Whether a custom formatter was installed through setFormat; if so, disabling color must
    // still use it
    bool _custom_format = false;
};

/**
 * 输出日志到广播
 * Output log to broadcast
 */
class EventChannel : public LogChannel {
public:
    // 输出日志时的广播名
    // Broadcast name when outputting log
    static const std::string kBroadcastLogEvent;
    // toolkit目前仅只有一处全局变量被外部引用，减少导出相关定义，导出以下函数避免导出kBroadcastLogEvent
    // The toolkit currently only has one global variable referenced externally, reducing the export of
    // related definitions, and exporting the following functions to avoid exporting kBroadcastLogEvent
    static const std::string &getBroadcastLogEventName();
// 日志广播参数类型和列表
// Log broadcast parameter type and list
#define BroadcastLogEventArgs const Logger &logger, const LogContextPtr &ctx

    EventChannel(const std::string &name = "EventChannel", LogLevel level = LTrace);
    ~EventChannel() override = default;

    void write(const Logger &logger, const LogContextPtr &ctx) override;
};

/**
 * 输出日志至终端，支持输出日志至android logcat
 * Output logs to the terminal, supporting output to Android logcat
 */
class ConsoleChannel : public LogChannel {
public:
    ConsoleChannel(const std::string &name = "ConsoleChannel", LogLevel level = LTrace);
    ~ConsoleChannel() override = default;

    void write(const Logger &logger, const LogContextPtr &logContext) override;
};

/**
 * 输出日志至文件
 * Output logs to a file
 */
class FileChannelBase : public LogChannel {
public:
    FileChannelBase(const std::string &name = "FileChannelBase", const std::string &path = exePath() + ".log", LogLevel level = LTrace);
    ~FileChannelBase() override;

    bool setPath(const std::string &path);
    const std::string &path() const;

protected:
    bool prepareWrite(const LogContext &ctx) override;
    virtual bool open();
    virtual void close();
    virtual size_t size();
    std::ostream &ostream() override;

protected:
    std::string _path;
    std::ofstream _fstream;
};

class Ticker;

/**
 * 自动清理的日志文件通道
 * 默认最多保存30天的日志
 * 仅清理 YYYY-MM-DD_NN.log 切片。非 Windows 平台用 last.log 软链接指向当前文件，保留同名普通文件。
 * Auto-cleaning log file channel
 * Default to keep logs for up to 30 days
 * Only YYYY-MM-DD_NN.log slices are cleaned. On POSIX, last.log links to the active slice
 * unless a regular file already occupies that name.
 */
class FileChannel : public FileChannelBase {
public:
    FileChannel(const std::string &name = "FileChannel", const std::string &dir = exeDir() + "log/", LogLevel level = LTrace);
    ~FileChannel() override = default;

    /**
     * 设置日志最大保存天数
     * @param max_day 天数
     * Set the maximum number of days to keep logs
     * @param max_day Number of days
     */
    void setMaxDay(size_t max_day);

    /**
     * 设置日志切片文件最大大小
     * @param max_size 单位MB
     * Set the maximum size of log slice files
     * @param max_size Unit: MB
     */
    void setFileMaxSize(size_t max_size);

    /**
     * 设置日志切片文件最大个数
     * @param max_count 个数
     * Set the maximum number of log slice files
     * @param max_count Number of files
     */
    void setFileMaxCount(size_t max_count);

private:
    bool prepareWrite(const LogContext &ctx) override;

    /**
     * 删除日志切片文件，条件为超过最大保存天数与最大切片个数
     * Delete log slice files, conditions are exceeding the maximum number of days and slices
     */
    void clean();

    /**
     * 检查当前日志切片文件大小，如果超过限制，则创建新的日志切片文件
     * Check the current log slice file size, if exceeded the limit, create a new log slice file
     */
    void checkSize(time_t second);

    /**
     * 创建并切换到下一个日志切片文件
     * Create and switch to the next log slice file
     */
    void changeFile(time_t second);

    /**
     * 把last.log软链接指向指定的日志文件
     * Point the last.log symlink to the given log file
     */
    void updateLastLink(const std::string &log_file);

private:
    bool _can_write = false;
    // 默认最多保存30天的日志文件
    // Default to keep log files for up to 30 days
    size_t _log_max_day = 30;
    // 每个日志切片文件最大默认128MB
    // Maximum default size of each log slice file is 128MB
    size_t _log_max_size = 128;
    // 最多默认保持30个日志切片文件
    // Default to keep up to 30 log slice files
    size_t _log_max_count = 30;
    // 当前日志切片文件索引
    // Current log slice file index
    size_t _index = 0;
    int64_t _last_day = -1;
    time_t _last_check_time = 0;
    std::string _dir;
    // 先按日期和切片序号数值排序，路径用于区分相同序号的文件。
    // Sort by date and numeric slice index, with the path as a tie breaker.
    std::set<std::tuple<uint64_t, size_t, std::string>> _log_files;
};

#if defined(__MACH__) || ((defined(__linux) || defined(__linux__)) && !defined(ANDROID))
class SysLogChannel : public LogChannel {
public:
    SysLogChannel(const std::string &name = "SysLogChannel", LogLevel level = LTrace);
    ~SysLogChannel() override = default;

    void write(const Logger &logger, const LogContextPtr &logContext) override;
};

#endif // #if defined(__MACH__) || ((defined(__linux) || defined(__linux__)) &&  !defined(ANDROID))

class LoggerWrapper {
public:
    template <typename First, typename... ARGS>
    static inline void printLogArray(Logger &logger, LogLevel level, const char *file, const char *function, int line, First &&first, ARGS &&...args) {
        LogContextCapture log(logger, level, file, function, line);
        log << std::forward<First>(first);
        appendLog(log, std::forward<ARGS>(args)...);
    }

    static inline void printLogArray(Logger &logger, LogLevel level, const char *file, const char *function, int line) {
        LogContextCapture log(logger, level, file, function, line);
    }

    template <typename Log, typename First, typename... ARGS>
    static inline void appendLog(Log &out, First &&first, ARGS &&...args) {
        out << std::forward<First>(first);
        appendLog(out, std::forward<ARGS>(args)...);
    }

    template <typename Log>
    static inline void appendLog(Log &out) {}

    // printf样式的日志打印
    // printf style log print
    static void printLog(Logger &logger, int level, const char *file, const char *function, int line, const char *fmt, ...);
    static void printLogV(Logger &logger, int level, const char *file, const char *function, int line, const char *fmt, va_list ap);
};

// 可重置默认值
// Can reset default value
extern Logger *g_defaultLogger;

// 用法: DebugL << 1 << "+" << 2 << '=' << 3; // 输出1+2=3
// 用法: DebugL << LogOption::thread(3) << "本线程最多打印3次";
// Usage: DebugL << 1 << "+" << 2 << '=' << 3;
// Usage: DebugL << LogOption::thread(3) << "printed at most 3 times in this thread";
#define WriteL(level) ::toolkit::LogContextCapture(::toolkit::getLogger(), level, __FILE__, __FUNCTION__, __LINE__)
#define TraceL WriteL(::toolkit::LTrace)
#define DebugL WriteL(::toolkit::LDebug)
#define InfoL WriteL(::toolkit::LInfo)
#define WarnL WriteL(::toolkit::LWarn)
#define ErrorL WriteL(::toolkit::LError)

// TRACE_CTX辅助宏：拼接行号或计数器生成唯一的变量名
// Helper macros of TRACE_CTX: concatenate the line number or counter to build a unique variable name
#define TOOLKIT_TRACE_CTX_CONCAT_(a, b) a##b
#define TOOLKIT_TRACE_CTX_CONCAT(a, b) TOOLKIT_TRACE_CTX_CONCAT_(a, b)
#ifdef __COUNTER__
#define TOOLKIT_TRACE_CTX_COUNTER __COUNTER__
#else
#define TOOLKIT_TRACE_CTX_COUNTER __LINE__
#endif

// 用法: TRACE_CTX(trace_id);
// 在当前作用域内设置当前线程的trace id，离开作用域时自动清空
// Usage: TRACE_CTX(trace_id);
// Sets the trace id of the current thread within the scope and clears it when leaving the scope
#define TRACE_CTX(trace_id)                                                                                          \
    ::toolkit::onceToken TOOLKIT_TRACE_CTX_CONCAT(_trace_ctx_, TOOLKIT_TRACE_CTX_COUNTER)(                            \
        [&]() { ::toolkit::LogContext::setTraceID(trace_id); },                                                      \
        []() {                                                                                                       \
            static const std::string s_empty_trace_id;                                                               \
            ::toolkit::LogContext::setTraceID(s_empty_trace_id);                                                     \
        })

// LOG_KV的辅助宏：把每个参数展开成 "#参数名, 参数" 的形式，最多支持10个参数；
// 每个宏用显式形参，不在内部再转发__VA_ARGS__，避免MSVC传统预处理器把包当单个参数
// Helper macros of LOG_KV: expand each argument into "#name, name", up to 10 arguments;
// each macro takes explicit parameters and does not forward __VA_ARGS__ internally, because the
// traditional MSVC preprocessor treats a forwarded pack as a single argument
#define TOOLKIT_LOG_KV_1(a) #a, a
#define TOOLKIT_LOG_KV_2(a, b) #a, a, #b, b
#define TOOLKIT_LOG_KV_3(a, b, c) #a, a, #b, b, #c, c
#define TOOLKIT_LOG_KV_4(a, b, c, d) #a, a, #b, b, #c, c, #d, d
#define TOOLKIT_LOG_KV_5(a, b, c, d, e) #a, a, #b, b, #c, c, #d, d, #e, e
#define TOOLKIT_LOG_KV_6(a, b, c, d, e, f) #a, a, #b, b, #c, c, #d, d, #e, e, #f, f
#define TOOLKIT_LOG_KV_7(a, b, c, d, e, f, g) #a, a, #b, b, #c, c, #d, d, #e, e, #f, f, #g, g
#define TOOLKIT_LOG_KV_8(a, b, c, d, e, f, g, h) #a, a, #b, b, #c, c, #d, d, #e, e, #f, f, #g, g, #h, h
#define TOOLKIT_LOG_KV_9(a, b, c, d, e, f, g, h, i) #a, a, #b, b, #c, c, #d, d, #e, e, #f, f, #g, g, #h, h, #i, i
#define TOOLKIT_LOG_KV_10(a, b, c, d, e, f, g, h, i, j)                                                                                                       \
    #a, a, #b, b, #c, c, #d, d, #e, e, #f, f, #g, g, #h, h, #i, i, #j, j
#define TOOLKIT_LOG_KV_N(_1, _2, _3, _4, _5, _6, _7, _8, _9, _10, NAME, ...) NAME
// 按参数个数选择展开规则。EXPAND包一层强制额外一轮展开：MSVC传统预处理器在把__VA_ARGS__
// 传给另一个宏时不会按逗号拆分成多个实参，而是当成单个参数，不加这层会误选成TOOLKIT_LOG_KV_1
// 并把所有参数名拼成一个字符串。末尾的占位参数保证TOOLKIT_LOG_KV_N可变参数部分非空
// Select the expander by the argument count. The EXPAND wrapper forces an extra rescan: the
// traditional MSVC preprocessor passes __VA_ARGS__ to another macro as a single argument instead
// of splitting on commas, which without this wrapper picks TOOLKIT_LOG_KV_1 and stringizes all
// names as one. The trailing placeholder keeps the variadic part of TOOLKIT_LOG_KV_N non-empty
#define TOOLKIT_LOG_KV_EXPAND(x) x
#define TOOLKIT_LOG_KV(...)                                                                                                                                    \
    TOOLKIT_LOG_KV_EXPAND(TOOLKIT_LOG_KV_N(__VA_ARGS__, TOOLKIT_LOG_KV_10, TOOLKIT_LOG_KV_9, TOOLKIT_LOG_KV_8, TOOLKIT_LOG_KV_7,                               \
                                           TOOLKIT_LOG_KV_6, TOOLKIT_LOG_KV_5, TOOLKIT_LOG_KV_4, TOOLKIT_LOG_KV_3, TOOLKIT_LOG_KV_2,                          \
                                           TOOLKIT_LOG_KV_1, 0)(__VA_ARGS__))

// 用法: InfoL << LOG_KV(status);                    // 输出: (status=200)
// 用法: InfoL << LOG_KV(status, url);               // 输出: (status=200) (url=...)
// 每个参数名都会自动成为一个key(即参数名的字符串形式)，参数本身作为该key的value
// Usage: InfoL << LOG_KV(status); outputs (status=200)
// Usage: InfoL << LOG_KV(status, url); outputs (status=200) (url=...)
// Each argument name becomes a key (the stringized parameter name) and the argument itself is the value
#define LOG_KV(...) ::toolkit::LogOption::kv(TOOLKIT_LOG_KV(__VA_ARGS__))

// 用法: PrintD("%d + %s = %c", 1, "2", 'c');
// Usage: PrintD("%d + %s = %c", 1, "2", 'c');
#define PrintLog(level, ...) ::toolkit::LoggerWrapper::printLog(::toolkit::getLogger(), level, __FILE__, __FUNCTION__, __LINE__, ##__VA_ARGS__)
#define PrintT(...) PrintLog(::toolkit::LTrace, ##__VA_ARGS__)
#define PrintD(...) PrintLog(::toolkit::LDebug, ##__VA_ARGS__)
#define PrintI(...) PrintLog(::toolkit::LInfo, ##__VA_ARGS__)
#define PrintW(...) PrintLog(::toolkit::LWarn, ##__VA_ARGS__)
#define PrintE(...) PrintLog(::toolkit::LError, ##__VA_ARGS__)

// 用法: LogD(1, "+", "2", '=', 3);
// Usage: LogD(1, "+", "2", '=', 3);
// 用于模板实例化的原因，如果每次打印参数个数和类型不一致，可能会导致二进制代码膨胀
// Used for template instantiation, because if the number and type of print parameters are
// inconsistent each time, it may cause binary code bloat
#define LogL(level, ...) ::toolkit::LoggerWrapper::printLogArray(::toolkit::getLogger(), (LogLevel)level, __FILE__, __FUNCTION__, __LINE__, ##__VA_ARGS__)
#define LogT(...) LogL(::toolkit::LTrace, ##__VA_ARGS__)
#define LogD(...) LogL(::toolkit::LDebug, ##__VA_ARGS__)
#define LogI(...) LogL(::toolkit::LInfo, ##__VA_ARGS__)
#define LogW(...) LogL(::toolkit::LWarn, ##__VA_ARGS__)
#define LogE(...) LogL(::toolkit::LError, ##__VA_ARGS__)

} /* namespace toolkit */
#endif /* UTIL_LOGGER_H_ */

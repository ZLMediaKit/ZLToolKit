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

#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <type_traits>

#include "List.h"
#include "util.h"

namespace toolkit {

class LogContext;
class LogFormat;
class LogChannel;
class LogWriter;
class Logger;
class LogOption;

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
     * @param enable_detail 是否打印细节(标记、pid、线程名、源码位置)
     * Format a log context into the output stream
     * @param ost Output stream
     * @param logger The logger which produced this log line
     * @param ctx Log context
     * @param enable_detail Whether to print details (flag, pid, thread name, source location)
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
     * 写日志到各channel，仅供AsyncLogWriter调用
     * @param ctx 日志信息
     * Write log to each channel, only for AsyncLogWriter to call
     * @param ctx log information
     */
    void writeChannels(const LogContextPtr &ctx);
    void writeChannels_l(const LogContextPtr &ctx);

private:
    LogContextPtr _last_log;
    std::string _logger_name;
    std::shared_ptr<LogWriter> _writer;
    std::shared_ptr<LogChannel> _default_channel;
    // 保护_channels与_last_log，日志通道可能在运行期被增删
    // Protect _channels and _last_log, log channels may be added or removed at runtime
    mutable std::recursive_mutex _mutex;
    std::map<std::string, std::shared_ptr<LogChannel>> _channels;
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
    const std::string &str() const { return _content; }

protected:
    int_type overflow(int_type c) override {
        if (!traits_type::eq_int_type(c, traits_type::eof())) {
            _content.push_back(traits_type::to_char_type(c));
        }
        return traits_type::not_eof(c);
    }

    std::streamsize xsputn(const char *data, std::streamsize size) override {
        _content.append(data, (size_t)size);
        return size;
    }

private:
    std::string _content;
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
    LogContext(LogLevel level, const char *file, const char *function, int line, const char *module_name, const char *flag);

    LogLevel _level = LTrace;
    int _line = 0;
    int _repeat = 0;
    std::string _file;
    std::string _function;
    std::string _thread_name;
    std::string _module_name;
    std::string _flag;
    // 本条日志的时间戳
    // The timestamp of this log line
    std::chrono::time_point<std::chrono::system_clock> _time = std::chrono::system_clock::now();

    // 本条日志是否被LogOption丢弃，被丢弃的日志不会输出
    // Whether this log line is discarded by LogOption; a discarded line is never output
    bool _dropped = false;

    const std::string &str() { return LogBuffer::str(); }
    const std::string &str() const { return LogBuffer::str(); }
};

/**
 * 日志选项
 * 选项本质是一个作用于日志上下文的回调，通过LogContextCapture的<<运算符作用于本条日志，支持：
 * 1、按对象、按线程、按进程限制同一处日志的打印次数，超过上限后本条日志被丢弃(不再输出)；
 * 2、设置日志标记tag，替代输出格式中的logger名；
 * 3、kv(key=value)形式的日志输出，key与value都作为kv的参数传入
 * Log option
 * An option is essentially a callback applied to the log context by the << operator of
 * LogContextCapture, it supports:
 * 1. limiting the print count of one log statement per object, per thread and per process; the
 *    counter is increased when the log is captured and the line is dropped once it exceeds the limit;
 * 2. setting a tag which replaces the logger name in the output prefix;
 * 3. key=value output, both the key and the value are passed to kv as arguments
 */
class LogOption {
public:
    /**
     * 本对象此日志最多打印max次
     * @param counter 计数器，由调用方持有(通常是类的成员变量)，首次使用前需初始化为0
     * @param max 最多打印次数，默认1次
     * This log statement is printed at most max times for this object
     * @param counter The counter owned by the caller (usually a member of the class),
     *                it must be initialized to zero before the first use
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
        // 选项在同一条日志语句中同步执行，形参是引用，引用捕获的是调用方的实参，期间始终有效
        // The option runs synchronously in the same log statement; the parameters are references, so
        // capturing them by reference captures the caller's arguments which stay valid all the time
        option._option = [&](LogContext &ctx) { ctx << " (" << key << "=" << value << ") "; };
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
        LogOption option;
        // 逐对构造并串联，每对都由一个独立的选项负责输出
        // Build and chain the pairs one by one; each pair is output by its own option
        option._option = [&](LogContext &ctx) {
            kv(std::forward<K>(key), std::forward<V>(value))(ctx);
            kv(std::forward<ARGS>(args)...)(ctx);
        };
        return option;
    }

    /**
     * 把本选项作用于指定的日志上下文
     * Apply this option to the given log context
     */
    void operator()(LogContext &ctx) const {
        if (_option) {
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

    LogContextCapture(Logger &logger, LogLevel level, const char *file, const char *function, int line, const char *flag = "");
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
        if (!_ctx) {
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
        if (!_ctx->_dropped) {
            (*_ctx) << std::forward<T>(data);
        }
    }

    void _append(const LogOption &option, std::true_type) {
        // 应用日志选项，效果等同于日志上下文执行<<操作
        // Apply the log option, which is equivalent to the log context performing the << operation
        option(*_ctx);
    }

private:
    LogContextPtr _ctx;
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

private:
    void run();
    void flushAll();
    void write(const LogContextPtr &ctx, Logger &logger) override;

private:
    bool _exit_flag = false;
    std::mutex _mutex;
    std::condition_variable _cond;
    std::shared_ptr<std::thread> _thread;
    List<std::pair<LogContextPtr, Logger *>> _pending;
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

protected:
    std::string _name;
    LogLevel _level;
    std::shared_ptr<LogFormat> _format;
    // 不启用颜色时使用的格式化器
    // The formatter used when color is disabled
    std::shared_ptr<LogFormat> _plain_format;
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

    void write(const Logger &logger, const LogContextPtr &ctx) override;
    bool setPath(const std::string &path);
    const std::string &path() const;

protected:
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
 * 目录中会维护一个last.log软链接，始终指向当前正在写入的最新日志文件
 * Auto-cleaning log file channel
 * Default to keep logs for up to 30 days
 * A last.log symlink is maintained in the directory and always points to the log file in use
 */
class FileChannel : public FileChannelBase {
public:
    FileChannel(const std::string &name = "FileChannel", const std::string &dir = exeDir() + "log/", LogLevel level = LTrace);
    ~FileChannel() override = default;

    /**
     * 写日志时才会触发新建日志文件或者删除老的日志文件
     * @param logger
     * @param stream
     * Trigger new log file creation or deletion of old log files when writing logs
     * @param logger
     * @param stream
     */
    void write(const Logger &logger, const LogContextPtr &ctx) override;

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
    // 日志切片文件的路径表，按(天序, 切片序号)排序：切片序号超过两位后(如2026-12-31_100.log)，
    // 文件名的字典序不再与时间序一致，直接用文件路径排序会导致按序清理时删错文件
    // Paths of the log slices, ordered by (day number, slice index): once the slice index exceeds two
    // digits (e.g. 2026-12-31_100.log) the lexicographic order of the file names no longer matches
    // the time order, so ordering by path directly would delete the wrong files
    std::map<std::pair<uint64_t, size_t>, std::string> _log_file_map;
};

#if defined(__MACH__) || ((defined(__linux) || defined(__linux__)) && !defined(ANDROID))
class SysLogChannel : public LogChannel {
public:
    SysLogChannel(const std::string &name = "SysLogChannel", LogLevel level = LTrace);
    ~SysLogChannel() override = default;

    void write(const Logger &logger, const LogContextPtr &logContext) override;
};

#endif // #if defined(__MACH__) || ((defined(__linux) || defined(__linux__)) &&  !defined(ANDROID))

class BaseLogFlagInterface {
protected:
    virtual ~BaseLogFlagInterface() {}
    // 获得日志标记Flag
    // Get log flag
    const char *getLogFlag() { return _log_flag; }
    void setLogFlag(const char *flag) { _log_flag = flag; }

private:
    const char *_log_flag = "";
};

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

// 只能在虚继承BaseLogFlagInterface的类中使用
// Can only be used in classes that virtually inherit from BaseLogFlagInterface
#define WriteF(level) ::toolkit::LogContextCapture(::toolkit::getLogger(), level, __FILE__, __FUNCTION__, __LINE__, getLogFlag())
#define TraceF WriteF(::toolkit::LTrace)
#define DebugF WriteF(::toolkit::LDebug)
#define InfoF WriteF(::toolkit::LInfo)
#define WarnF WriteF(::toolkit::LWarn)
#define ErrorF WriteF(::toolkit::LError)

// LOG_KV的辅助宏：把每个参数展开成 "#参数名, 参数" 的形式，最多支持10个参数
// Helper macros of LOG_KV: expand each argument into "#name, name", up to 10 arguments
#define TOOLKIT_LOG_KV_1(a) #a, a
#define TOOLKIT_LOG_KV_2(a, ...) #a, a, TOOLKIT_LOG_KV_1(__VA_ARGS__)
#define TOOLKIT_LOG_KV_3(a, ...) #a, a, TOOLKIT_LOG_KV_2(__VA_ARGS__)
#define TOOLKIT_LOG_KV_4(a, ...) #a, a, TOOLKIT_LOG_KV_3(__VA_ARGS__)
#define TOOLKIT_LOG_KV_5(a, ...) #a, a, TOOLKIT_LOG_KV_4(__VA_ARGS__)
#define TOOLKIT_LOG_KV_6(a, ...) #a, a, TOOLKIT_LOG_KV_5(__VA_ARGS__)
#define TOOLKIT_LOG_KV_7(a, ...) #a, a, TOOLKIT_LOG_KV_6(__VA_ARGS__)
#define TOOLKIT_LOG_KV_8(a, ...) #a, a, TOOLKIT_LOG_KV_7(__VA_ARGS__)
#define TOOLKIT_LOG_KV_9(a, ...) #a, a, TOOLKIT_LOG_KV_8(__VA_ARGS__)
#define TOOLKIT_LOG_KV_10(a, ...) #a, a, TOOLKIT_LOG_KV_9(__VA_ARGS__)
#define TOOLKIT_LOG_KV_N(_1, _2, _3, _4, _5, _6, _7, _8, _9, _10, NAME, ...) NAME
// 按参数个数选择展开规则：候选宏必须直接写进实参列表，对象宏展开后的逗号不会被重新分割；
// 末尾的占位参数保证TOOLKIT_LOG_KV_N可变参数部分非空，否则MSVC会报C4003并选错候选宏
// Select the expander by the argument count: the candidates must be written in the argument list
// directly, commas produced by an object-like macro are not re-split into separate arguments;
// the trailing placeholder keeps the variadic part of TOOLKIT_LOG_KV_N non-empty, otherwise MSVC
// reports C4003 and picks the wrong candidate
#define TOOLKIT_LOG_KV(...)                                                                                                                                    \
    TOOLKIT_LOG_KV_N(__VA_ARGS__, TOOLKIT_LOG_KV_10, TOOLKIT_LOG_KV_9, TOOLKIT_LOG_KV_8, TOOLKIT_LOG_KV_7, TOOLKIT_LOG_KV_6,                                   \
                     TOOLKIT_LOG_KV_5, TOOLKIT_LOG_KV_4, TOOLKIT_LOG_KV_3, TOOLKIT_LOG_KV_2, TOOLKIT_LOG_KV_1, 0)(__VA_ARGS__)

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

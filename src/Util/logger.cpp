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

#include <cstdarg>
#include <cstring>
#include <iomanip>
#include <iostream>

#include "File.h"
#include "NoticeCenter.h"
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
    if (!g_defaultLogger) {
        g_defaultLogger = &Logger::Instance();
    }
    return *g_defaultLogger;
}

void setLogger(Logger *logger) {
    g_defaultLogger = logger;
}

///////////////////LogFormat///////////////////

static inline const char *getFileName(const char *file) {
    auto pos = strrchr(file, '/');
#ifdef _WIN32
    if (!pos) {
        pos = strrchr(file, '\\');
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

/**
 * 输出时间，格式为 YYYY-MM-DD HH:MM:SS.mmm
 * 时间先截断到秒，再用剩余毫秒拼装，避免to_time_t的取整影响毫秒部分；
 * 本地时间用getLocalTime获取，它内部使用localtime_r/localtime_s，而std::localtime用的是
 * 静态缓冲区，多线程同时格式化时会互相覆盖
 * Print the time as YYYY-MM-DD HH:MM:SS.mmm
 * The time is truncated to seconds and the remaining milliseconds are appended, so that the
 * rounding of to_time_t does not affect the milliseconds; the local time is obtained by
 * getLocalTime which uses localtime_r/localtime_s internally, while std::localtime uses a static
 * buffer which corrupts the result when multiple threads format at the same time
 */
static void printTime(std::ostream &ost, const std::chrono::system_clock::time_point &time) {
    auto seconds = std::chrono::duration_cast<std::chrono::seconds>(time.time_since_epoch());
    auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch() - seconds);
    auto tm = getLocalTime((time_t)seconds.count());
    ost << std::put_time(&tm, "%Y-%m-%d %H:%M:%S") << '.' << std::setw(3) << std::setfill('0') << millis.count();
}

static std::string formatTime(const std::chrono::system_clock::time_point &time) {
    std::ostringstream ost;
    printTime(ost, time);
    return ost.str();
}

void DefaultLogFormat::format(std::ostream &ost, const Logger &logger, const LogContext &ctx, bool enable_detail) const {
    if (!enable_detail && ctx.str().empty()) {
        // 没有任何信息可以打印
        // Nothing to print
        return;
    }

    // 时间与日志级别
    // Time and log level
    printTime(ost, ctx._time);
    ost << " " << getLevelMark(ctx._level) << " ";

    if (enable_detail) {
        // 日志标记(或logger名)
        // The log flag (or the logger name)
        ost << "[" << (!ctx._flag.empty() ? ctx._flag : logger.getName()) << "] ";
        // pid与线程名
        // pid and thread name
        ost << "[" << printf_pid() << "-" << ctx._thread_name << "] ";
        // 源码位置
        // Source location
        ost << ctx._file << ":" << ctx._line << " " << ctx._function << " | ";
    }

    // 日志内容
    // Log content
    ost << ctx.str();

    if (ctx._repeat > 1) {
        // 重复日志次数
        // The repeat count of the log
        ost << "\r\n    Last message repeated " << ctx._repeat << " times";
    }

    ost << '\n';
}

void ColorLogFormat::format(std::ostream &ost, const Logger &logger, const LogContext &ctx, bool enable_detail) const {
    ostringstream tmp;
    DefaultLogFormat::format(tmp, logger, ctx, enable_detail);
    auto line = tmp.str();
    if (line.empty()) {
        // 没有任何信息可以打印
        // Nothing to print
        return;
    }
    // 颜色结束符放在换行符之前，避免它出现在下一行的行首
    // The color terminator is placed before the newline so that it does not appear at the
    // beginning of the next line
    if (line.back() == '\n') {
        line.pop_back();
    }
    ost << LOG_COLOR_TABLE[ctx._level] << line << CLEAR_COLOR << '\n';
}

///////////////////LogOption///////////////////

// 一条日志语句(调用点)由源码文件名和行号唯一确定，
// LogOption的线程级、进程级计数以该组合作为键
// A log statement (call site) is identified by the source file name together with the line
// number, LogOption uses this pair as the key of its thread level and process level counters
using LogSite = std::pair<std::string, int>;

static inline LogSite getLogSite(const LogContext &ctx) {
    return LogSite(ctx._file, ctx._line);
}

// 线程级计数表，随线程退出自动析构
// The thread level counter table, destructed automatically when the thread exits
static map<LogSite, int> &getThreadLogCounter() {
    static thread_local map<LogSite, int> s_counter;
    return s_counter;
}

// 进程级计数表与互斥锁，随进程退出自动析构
// The process level counter table and its mutex, destructed automatically when the process exits
static map<LogSite, int> &getProcessLogCounter() {
    static map<LogSite, int> s_counter;
    return s_counter;
}

static mutex &getProcessLogMutex() {
    static mutex s_mutex;
    return s_mutex;
}

LogOption LogOption::obj(int &counter, int max) {
    LogOption option;
    // 计数器属于某个对象，同一个对象只被一个线程访问，普通自增即可；
    // counter是引用(指向调用方的计数器)，max是值，必须按值捕获
    // The counter belongs to an object which is only accessed by one thread, so a plain increment
    // is enough; counter is a reference to the caller's counter while max is a value which must be
    // captured by value
    option._option = [&counter, max](LogContext &ctx) {
        if (++counter > max) {
            ctx._dropped = true;
        }
    };
    return option;
}

LogOption LogOption::thread(int max) {
    LogOption option;
    option._option = [max](LogContext &ctx) {
        if (++getThreadLogCounter()[getLogSite(ctx)] > max) {
            ctx._dropped = true;
        }
    };
    return option;
}

LogOption LogOption::process(int max) {
    LogOption option;
    option._option = [max](LogContext &ctx) {
        lock_guard<mutex> lck(getProcessLogMutex());
        if (++getProcessLogCounter()[getLogSite(ctx)] > max) {
            ctx._dropped = true;
        }
    };
    return option;
}

LogOption LogOption::tag(std::string tag) {
    LogOption option;
    option._option = [tag](LogContext &ctx) mutable { ctx._flag = std::move(tag); };
    return option;
}

///////////////////Logger///////////////////

INSTANCE_IMP(Logger, exeName())

Logger::Logger(const string &loggerName) : _logger_name(loggerName) {
    _last_log = std::make_shared<LogContext>();
    _default_channel = std::make_shared<ConsoleChannel>("default", LTrace);

#if defined(_WIN32)
    // 开启控制台UTF8与ANSI颜色支持
    // Enable UTF8 and ANSI color support of the console
    SetConsoleOutputCP(CP_UTF8);
    HANDLE handle = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (handle && GetConsoleMode(handle, &mode)) {
        SetConsoleMode(handle, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }
#endif
}

Logger::~Logger() {
    _writer.reset();
    {
        // 异步写日志线程已退出，此处这条日志是同步输出的，
        // 它确保进程退出前的日志不丢失
        // The async writer has exited, so this log line is written synchronously to make sure logs
        // are not lost before the process exits
        LogContextCapture(*this, LInfo, __FILE__, __FUNCTION__, __LINE__);
    }
    lock_guard<recursive_mutex> lock(_mutex);
    _channels.clear();
}

void Logger::add(const std::shared_ptr<LogChannel> &channel) {
    lock_guard<recursive_mutex> lock(_mutex);
    _channels[channel->name()] = channel;
}

void Logger::del(const string &name) {
    lock_guard<recursive_mutex> lock(_mutex);
    _channels.erase(name);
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
    _writer = writer;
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
    for (auto &chn : _channels) {
        chn.second->setLevel(level);
    }
}

void Logger::writeChannels_l(const LogContextPtr &ctx) {
    lock_guard<recursive_mutex> lock(_mutex);
    if (_channels.empty()) {
        _default_channel->write(*this, ctx);
    } else {
        for (auto &chn : _channels) {
            chn.second->write(*this, ctx);
        }
    }
    _last_log = ctx;
    _last_log->_repeat = 0;
}

// 返回毫秒
static int64_t timeDiff(const std::chrono::system_clock::time_point &a, const std::chrono::system_clock::time_point &b) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(b - a).count();
}

void Logger::writeChannels(const LogContextPtr &ctx) {
    lock_guard<recursive_mutex> lock(_mutex);
    if (ctx->_line == _last_log->_line && ctx->_file == _last_log->_file && ctx->_thread_name == _last_log->_thread_name && ctx->str() == _last_log->str()) {
        // 重复的日志每隔500ms打印一次，过滤频繁的重复日志
        // Repeated log lines are printed once every 500ms to filter frequent duplicates
        ++_last_log->_repeat;
        if (timeDiff(_last_log->_time, ctx->_time) > 500) {
            ctx->_repeat = _last_log->_repeat;
            writeChannels_l(ctx);
        }
        return;
    }
    if (_last_log->_repeat) {
        writeChannels_l(_last_log);
    }
    writeChannels_l(ctx);
}

const string &Logger::getName() const {
    return _logger_name;
}

///////////////////LogContext///////////////////

LogContext::LogContext(LogLevel level, const char *file, const char *function, int line, const char *module_name, const char *flag)
    : std::ostream(this), _level(level), _line(line), _file(getFileName(file)), _function(getFunctionName(function)), _module_name(module_name), _flag(flag) {
    _thread_name = getThreadName();
}

///////////////////LogContextCapture///////////////////

static string s_module_name = exeName(false);

LogContextCapture::LogContextCapture(Logger &logger, LogLevel level, const char *file, const char *function, int line, const char *flag)
    : _ctx(new LogContext(level, file, function, line, s_module_name.c_str() ? s_module_name.c_str() : "", flag)), _logger(logger) {}

LogContextCapture::LogContextCapture(const LogContextCapture &that) : _ctx(that._ctx), _logger(that._logger) {
    const_cast<LogContextPtr &>(that._ctx).reset();
}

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
    {
        lock_guard<mutex> lock(_mutex);
        _exit_flag = true;
    }
    _cond.notify_all();
    if (_thread && _thread->joinable()) {
        _thread->join();
    }
    // 线程退出后可能还有来不及写的日志，这里补写一次
    // Some log lines may be left after the thread exits, flush them here
    flushAll();
}

void AsyncLogWriter::write(const LogContextPtr &ctx, Logger &logger) {
    {
        lock_guard<mutex> lock(_mutex);
        _pending.emplace_back(std::make_pair(ctx, &logger));
    }
    _cond.notify_one();
}

void AsyncLogWriter::run() {
    setThreadName("async log");
    unique_lock<mutex> lock(_mutex);
    while (!_exit_flag) {
        if (_pending.empty()) {
            _cond.wait(lock);
            continue;
        }
        // 批量写日志时不持锁，避免阻塞其它线程写日志
        // Write logs in batches without holding the lock, so that other threads are not blocked
        lock.unlock();
        flushAll();
        lock.lock();
    }
    lock.unlock();
    flushAll();
}

void AsyncLogWriter::flushAll() {
    decltype(_pending) tmp;
    {
        lock_guard<mutex> lock(_mutex);
        tmp.swap(_pending);
    }
    tmp.for_each([&](std::pair<LogContextPtr, Logger *> &pr) { pr.second->writeChannels(pr.first); });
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
    _level = level;
}

void LogChannel::setFormat(const std::shared_ptr<LogFormat> &format) {
    if (format) {
        _format = format;
    }
}

std::string LogChannel::printTime(const timeval &tv) {
    // 兼容旧的timeval接口，转换成chrono时间点后复用同一套格式化
    // Compatible with the legacy timeval interface, convert it to a chrono time point and reuse
    // the same formatting
    std::chrono::system_clock::time_point time(std::chrono::seconds(tv.tv_sec) + std::chrono::microseconds(tv.tv_usec));
    return formatTime(time);
}

void LogChannel::format(const Logger &logger, std::ostream &ost, const LogContextPtr &ctx, bool enable_color, bool enable_detail) {
    auto fmt = enable_color ? _format : _plain_format;
    if (!fmt) {
        fmt = _plain_format;
    }
    fmt->format(ost, logger, *ctx, enable_detail);
}

std::ostream &LogChannel::ostream() {
    return cout;
}

void LogChannel::write(const Logger &logger, const LogContextPtr &ctx) {
    if (_level > ctx->_level) {
        return;
    }
    // 整行日志一次写出并刷新，避免每个字段各刷新一次
    // Write and flush the whole line at once instead of flushing each part of it
    ostringstream ost;
    format(logger, ost, ctx);
    auto &os = ostream();
    os << ost.str();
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
    // 终端输出启用颜色
    // Enable color for terminal output
    _format = std::make_shared<ColorLogFormat>();
}

void ConsoleChannel::write(const Logger &logger, const LogContextPtr &ctx) {
    if (_level > ctx->_level) {
        return;
    }

#if defined(OS_IPHONE)
    // ios禁用日志颜色
    // ios disables log color
    ostringstream ost;
    format(logger, ost, ctx, false);
    cout << ost.str() << flush;
#elif defined(ANDROID)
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

    syslog(s_syslog_lev[ctx->_level], "-> %s %d\r\n", ctx->_file.data(), ctx->_line);
    syslog(
        s_syslog_lev[ctx->_level], "## %s %s | %s %s\r\n", formatTime(ctx->_time).data(), getLevelMark(ctx->_level), ctx->_function.data(), ctx->str().data());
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

void FileChannelBase::write(const Logger &logger, const std::shared_ptr<LogContext> &ctx) {
    if (_level > ctx->_level) {
        return;
    }
    if (!_fstream.is_open() && !open()) {
        return;
    }
    // 打印至文件，默认格式化器不启用颜色
    // Print to the file, the default formatter does not enable color
    LogChannel::write(logger, ctx);
}

bool FileChannelBase::setPath(const string &path) {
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
    File::create_path(_path, S_IRWXO | S_IRWXG | S_IRWXU);
#else
    File::create_path(_path, 0);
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

// 根据日志文件名返回GMT UNIX时间戳
// Return the GMT UNIX timestamp according to the log file name
static time_t getLogFileTime(const string &full_path) {
    auto name = getFileName(full_path.data());
    struct tm tm {
        0
    };
    if (!strptime(name, "%Y-%m-%d", &tm)) {
        return 0;
    }
    // 此处刻意保持tm_isdst为0(即按标准时解释该日期)，不要改成-1：
    // getDay()一律用"当前时刻"的偏移去换算天序，只要这里取的偏移不大于当前偏移，天序就正确。
    // 标准时通常是该时区最小的偏移，满足该条件；而-1会取这一天真实的历史偏移，夏令时期间写的
    // 日志在冬天被清理时，偏移反而比当前大一小时，天序倒退一天，日志会被提前一天删除。
    // 例外是以夏季时间为标准时、冬季反过来记为负夏令时的时区(时区数据库默认格式下的Europe/Dublin、
    // Africa/Casablanca；用rearguard格式编译的发行版把它们表示成正夏令时，不受影响)：那里标准时
    // 反而是较大的偏移，冬季清理时所有文件的天序都倒退一天，日志会提前一天删除。该问题在本次修改
    // 之前就存在，此处不处理。
    // Keep tm_isdst at zero on purpose, that is, read the date as standard time; do not change it
    // to -1: getDay() always converts using the offset of the current moment, so the day number is
    // right as long as the offset used here is not greater than the current one. Standard time is
    // normally the smallest offset of a timezone and satisfies that, whereas -1 picks the real
    // historical offset of that day, which for logs written during the daylight saving period is
    // one hour larger than the current offset when they are cleaned up in winter; the day number
    // then goes back by one and the logs get deleted a day early.
    // The exception are timezones whose standard time is the summer one, with winter recorded as
    // a negative daylight saving time instead (Europe/Dublin and Africa/Casablanca in the default
    // format of the timezone database; distributions compiling the rearguard format express them
    // as a positive daylight saving time and are unaffected): there standard time is the larger
    // offset, the day number of every file goes back by one during a winter cleanup and the logs
    // get deleted a day early. That predates this change and is left alone here.
    // 此函数会把本地时间转换成GMT时间戳
    // This function converts the local time to a GMT timestamp
    return mktime(&tm);
}

// 获取1970年以来的第几天
// Get the day number since 1970
static uint64_t getDay(time_t second) {
    return (second + getGMTOff()) / s_second_per_day;
}

// 获取日志切片文件的(天序, 切片序号)，用于按时间顺序管理切片文件
// Get the (day number, slice index) of a log file, used to keep the slices in time order
static std::pair<uint64_t, size_t> getLogFileSlice(const string &full_path) {
    size_t index = 0;
    // 切片序号位数不固定(不足100个切片时为两位)，解析失败时按0处理
    // The slice index does not have a fixed width (two digits while there are fewer than 100
    // slices), a file name that cannot be parsed is treated as slice zero
    sscanf(getFileName(full_path.data()), "%*d-%*d-%*d_%zu.log", &index);
    return { getDay(getLogFileTime(full_path)), index };
}

FileChannel::FileChannel(const string &name, const string &dir, LogLevel level) : FileChannelBase(name, "", level), _dir(dir) {
    if (_dir.empty()) {
        _dir = "./log/";
    }
    if (_dir.back() != '/') {
        _dir.append("/");
    }

    // 收集所有日志文件，last.log是软链接，不参与切片文件的统计与清理
    // Collect all log files; last.log is a symlink and does not participate in the slice statistics
    // clang-format off
    File::scanDir(_dir, [this](const string &path, bool isDir) -> bool {
        if (!isDir && end_with(path, ".log") && strcmp(getFileName(path.data()), kLastLogLinkName) != 0) {
            _log_file_map.emplace(getLogFileSlice(path), path);
        }
        return true;
    }, false);
    // clang-format on

    // 获取今天日志文件的最大index号
    // Get the maximum index of today's log files
    auto today = getDay(time(nullptr));
    for (auto &pr : _log_file_map) {
        // 筛选出今天所有的日志文件
        // Filter out all log files of today
        if (pr.first.first == today) {
            // 今天第几个文件
            // The index of the log file of today
            _index = pr.first.second > _index ? pr.first.second : _index;
        }
    }
}

void FileChannel::write(const Logger &logger, const LogContextPtr &ctx) {
    // GMT UNIX时间戳
    // GMT UNIX timestamp
    // 这条日志的时间戳(截断到秒)
    // The timestamp of this log line (truncated to seconds)
    auto second = (time_t)std::chrono::duration_cast<std::chrono::seconds>(ctx->_time.time_since_epoch()).count();
    // 这条日志所在第几天
    // The day number of this log line
    auto day = getDay(second);
    if ((int64_t)day != _last_day) {
        if (_last_day != -1 && (int64_t)day > _last_day) {
            // 重置日志index
            // Reset the log index
            _index = 0;
        }
        // 日期倒退(时钟被回拨，或夏令时在本地零点结束的时区)时不重置index：切片编号只在日期前进时
        // 归零，回退到的那一天从当前编号继续，通常是一个新文件；若该编号的切片已存在则追加，与日期
        // 前进时打开当天00号切片的做法相同
        // The index is not reset when the date goes backwards (the clock is set back, or daylight
        // saving time ends at local midnight in that timezone): the slice number only restarts at
        // zero when the date moves forward, the day gone back to continues from the current number,
        // usually a new file; if a slice with that number already exists it is appended to, just
        // like slice 00 of the day is when the date moves forward
        // 这条日志是新的一天，记录这一天
        // This log line belongs to a new day, remember it
        _last_day = day;
        // 获取日志当天对应的文件，每天可能有多个日志切片文件
        // Get the file of the day, there may be multiple log slices per day
        changeFile(second);
    } else {
        // 检查该天日志是否需要重新分片
        // Check whether the log of the day needs a new slice
        checkSize(second);
    }

    // 写日志
    // Write the log
    if (_can_write) {
        FileChannelBase::write(logger, ctx);
    }
}

void FileChannel::clean() {
    // 获取今天是第几天
    // Get the day number of today
    auto today = getDay(time(nullptr));
    // 遍历所有日志文件，删除超过若干天前的过期日志文件
    // Traverse all log files and delete the expired ones
    for (auto it = _log_file_map.begin(); it != _log_file_map.end();) {
        auto day = it->first.first;
        if (today < day + _log_max_day) {
            // 这个日志文件距今尚未超过一定天数,后面的文件更新，所以停止遍历
            // This file is not older than the limit and the following files are newer, so stop
            break;
        }
        // 这个文件距今超过了一定天数，则删除文件
        // This file is older than the limit, delete it
        File::delete_file(it->second);
        // 删除这条记录
        // Erase this record
        it = _log_file_map.erase(it);
    }

    // 按文件个数清理，限制最大文件切片个数
    // Clean up by count, limiting the maximum number of log slices
    while (_log_file_map.size() > _log_max_count) {
        auto it = _log_file_map.begin();
        if (it->second == path()) {
            // 当前文件，停止删除
            // It is the current file, stop deleting
            break;
        }
        // 删除文件
        // Delete the file
        File::delete_file(it->second);
        // 删除这条记录
        // Erase this record
        _log_file_map.erase(it);
    }
}

void FileChannel::checkSize(time_t second) {
    // 每60秒检查一下文件大小，防止频繁flush日志文件
    // Check the file size every 60 seconds to avoid flushing the log file frequently
    if (second - _last_check_time > 60) {
        if (FileChannelBase::size() > _log_max_size * 1024 * 1024) {
            changeFile(second);
        }
        _last_check_time = second;
    }
}

void FileChannel::changeFile(time_t second) {
    auto index = _index++;
    auto log_file = getLogFilePath(_dir, second, index);
    // 记录所有的日志文件，以便后续删除老的日志
    // Record all log files so that old logs can be deleted later
    _log_file_map.emplace(std::make_pair(getDay(second), index), log_file);
    // 打开新的日志文件
    // Open the new log file
    _can_write = setPath(log_file);
    if (!_can_write) {
        ErrorL << "Failed to open log file: " << _path;
    } else {
        // 把last.log指向当前正在写入的日志文件
        // Point last.log to the log file in use
        updateLastLink(log_file);
    }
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
    auto tmp_link = link + ".tmp";
    ::unlink(tmp_link.c_str());
    if (::symlink(getFileName(log_file.data()), tmp_link.c_str()) == 0) {
        if (::rename(tmp_link.c_str(), link.c_str()) != 0) {
            ::unlink(tmp_link.c_str());
        }
    }
#endif
}

void FileChannel::setMaxDay(size_t max_day) {
    _log_max_day = max_day > 1 ? max_day : 1;
}

void FileChannel::setFileMaxSize(size_t max_size) {
    _log_max_size = max_size > 1 ? max_size : 1;
}

void FileChannel::setFileMaxCount(size_t max_count) {
    _log_max_count = max_count > 1 ? max_count : 1;
}

//////////////////////////////////////////////////////////////////////////////////////////////////

void LoggerWrapper::printLogV(Logger &logger, int level, const char *file, const char *function, int line, const char *fmt, va_list ap) {
    LogContextCapture info(logger, (LogLevel)level, file, function, line);
    // 优先使用栈空间, 超长时再分配到堆上, 避免使用vasprintf
    // The stack buffer is preferred and the heap is used only for long lines, avoiding vasprintf
    char stack_buf[1024];
    char *ptr = stack_buf;
    size_t size = sizeof(stack_buf);
    while (true) {
        va_list args;
        va_copy(args, ap);
        auto ret = vsnprintf(ptr, size, fmt, args);
        va_end(args);
        if (ret < 0) {
            break;
        }
        if ((size_t)ret < size) {
            info << ptr;
            break;
        }
        auto bigger = (char *)realloc(ptr == stack_buf ? nullptr : ptr, ret + 1);
        if (!bigger) {
            break;
        }
        ptr = bigger;
        size = ret + 1;
    }
    if (ptr != stack_buf) {
        free(ptr);
    }
}

void LoggerWrapper::printLog(Logger &logger, int level, const char *file, const char *function, int line, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printLogV(logger, level, file, function, line, fmt, ap);
    va_end(ap);
}

} /* namespace toolkit */

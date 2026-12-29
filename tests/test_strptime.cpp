/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

// Windows版strptime的回归用例；其他平台编译到的是系统自带的strptime，不作为门禁
// Regression tests for the strptime of Windows; elsewhere this is built against the one of the
// system and does not belong to the gate

#include <iostream>
#include <stdexcept>
#include <string>
#include "Util/strptime_win.h"

using namespace std;

namespace {

const char kDate[] = "%Y-%m-%d";
const char kClock[] = "%Y%m%dT%H%M%SZ";
const char kCookie[] = "%a, %b %d %Y %H:%M:%S %Z";

//解析前预先填入的值，用于判断字段是否被改动
//Filled in before parsing to tell whether a field has been changed
const int kUntouched = 12345;

struct Example {
    const char *fmt;
    string input;
    //被解析的长度，-1表示应当失败
    //Length consumed, -1 if parsing is expected to fail
    int consumed;
    //年、月、日、时、分、秒，年月日按日常写法
    //Year, month, day, hour, minute and second, the date is written the usual way
    int fields[6];
};

void check(bool ok, const Example &example, const string &what) {
    if (!ok) {
        throw runtime_error(what + ", format [" + example.fmt + "], input [" + example.input + "]");
    }
}

struct tm testExample(const Example &example) {
    struct tm tm;
    tm.tm_year = tm.tm_mon = tm.tm_mday = tm.tm_hour = tm.tm_min = tm.tm_sec = kUntouched;
    tm.tm_wday = tm.tm_yday = tm.tm_isdst = kUntouched;

    auto begin = example.input.data();
    auto end = strptime(begin, example.fmt, &tm);
    if (example.consumed < 0) {
        check(!end, example, "should fail");
        return tm;
    }
    check(end != nullptr, example, "should succeed");
    check(end - begin == example.consumed, example, "wrong end position");
    check(tm.tm_year == example.fields[0] - 1900 && tm.tm_mon == example.fields[1] - 1 && tm.tm_mday == example.fields[2], example, "wrong date");

    if (example.fmt == kDate) {
        check(tm.tm_hour == kUntouched && tm.tm_min == kUntouched && tm.tm_sec == kUntouched, example, "time changed");
    } else {
        check(tm.tm_hour == example.fields[3] && tm.tm_min == example.fields[4] && tm.tm_sec == example.fields[5], example, "wrong time");
    }
    //日志清理依赖tm_isdst保持不变
    //Cleaning up the logs relies on tm_isdst being left alone
    check(tm.tm_isdst == kUntouched, example, "tm_isdst changed");
    return tm;
}

} // namespace

int main() {
    static const Example s_examples[] = {
        //日志文件名，日期之后还有内容
        //Log file names, there is something after the date
        { kDate, "2024-01-02", 10, { 2024, 1, 2 } },
        { kDate, "2024-12-31_00.log", 10, { 2024, 12, 31 } },
        { kDate, "2024-1-2_00.log", 8, { 2024, 1, 2 } },
        { kDate, "2024/01/02", -1, {} },
        { kDate, "2024-13-01", -1, {} },
        { kDate, "2024-00-01", -1, {} },
        { kDate, "2024-01-00", -1, {} },
        { kDate, "2024-01-32", -1, {} },
        //40已超过上限，因此只取4
        //40 is beyond the limit already, so only the 4 is taken
        { kDate, "2024-01-45", 9, { 2024, 1, 4 } },
        { kDate, "2024-01-xx", -1, {} },
        { kDate, "2024-01-\x82\xFF", -1, {} },
        { kDate, "server.log", -1, {} },

        //各字段之间没有分隔符
        //No separator between the fields
        { kClock, "19961108T143720Z", 16, { 1996, 11, 8, 14, 37, 20 } },
        { kClock, "20240229T000000Z-", 16, { 2024, 2, 29, 0, 0, 0 } },
        { kClock, "20240102T235959Z", 16, { 2024, 1, 2, 23, 59, 59 } },
        { kClock, "20240102t030405Z", -1, {} },
        { kClock, "20240102T030405z", -1, {} },
        { kClock, "20240102T240000Z", -1, {} },
        { kClock, "20240102T036000Z", -1, {} },
        { kClock, "20240102T030461Z", 16, { 2024, 1, 2, 3, 4, 61 } },
        { kClock, "20240102T030462Z", -1, {} },
        { kClock, "20240102Txx0405Z", -1, {} },
        { kClock, "20240102TZ", -1, {} },
        { kClock, "19961108T143720.25Z", -1, {} },
        { kClock, "npt=0.000-", -1, {} },

        //cookie的过期时间，名称不区分大小写
        //Expiration time of a cookie, names are case-insensitive
        { kCookie, "Fri, Jan 02 2026 03:04:05 GMT", 29, { 2026, 1, 2, 3, 4, 5 } },
        { kCookie, "Sat, May  2 2026 13:14:15 GMT", 29, { 2026, 5, 2, 13, 14, 15 } },
        { kCookie, "Fri, Jan 02 2026 03:04:05 GMT x", 29, { 2026, 1, 2, 3, 4, 5 } },
        { kCookie, "Fri, Jan 02 2026 03:04:05", 25, { 2026, 1, 2, 3, 4, 5 } },
        { kCookie, "fri, JAN 02 2026 03:04:05 GMT", 29, { 2026, 1, 2, 3, 4, 5 } },
        { kCookie, "Wednesday, September 30 2026 03:04:05 GMT", 41, { 2026, 9, 30, 3, 4, 5 } },
        { kCookie, "Fri, 02 Jan 2026 03:04:05 GMT", -1, {} },
        { kCookie, "Fri, Foo 02 2026 03:04:05 GMT", -1, {} },
        { kCookie, "Fry, Jan 02 2026 03:04:05 GMT", -1, {} },
        { kCookie, "Fri, Jan 02 2026 24:04:05 GMT", -1, {} },
        { kCookie, "Fri, Jan 02 2026 03-04-05 GMT", -1, {} },
        { kCookie, "Fri, Jan 02 2026 :04:05 GMT", -1, {} },
        { kCookie, "Fri, Jan 02 2026 03::05 GMT", -1, {} },
        { kCookie, "Fri, Jan 02 2026 03:04: GMT", -1, {} },

        //不支持的转换与不完整的格式
        //Unsupported conversion and incomplete format
        { "%Y-%Q", "2024-01", -1, {} },
        { "%Y%", "2024", -1, {} },
    };

    try {
        for (auto &example : s_examples) {
            testExample(example);
        }
        //全部月份与星期，全名和缩写都要识别
        //Every month and weekday, both the full name and the abbreviation are recognized
        static const string s_months[] = { "January", "February", "March", "April", "May", "June", "July",
                                           "August", "September", "October", "November", "December" };
        for (int i = 0; i < 12; ++i) {
            for (auto &name : { s_months[i], s_months[i].substr(0, 3) }) {
                auto text = "Thu, " + name + " 15 2026 03:04:05 GMT";
                testExample({ kCookie, text, (int)text.size(), { 2026, i + 1, 15, 3, 4, 5 } });
            }
        }
        static const string s_weekdays[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
        for (int i = 0; i < 7; ++i) {
            for (auto &name : { s_weekdays[i], s_weekdays[i].substr(0, 3) }) {
                //2026年3月1日是星期日
                //March 1, 2026 is a Sunday
                auto text = name + ", Mar 0" + to_string(i + 1) + " 2026 03:04:05 GMT";
                Example example = { kCookie, text, (int)text.size(), { 2026, 3, i + 1, 3, 4, 5 } };
                check(testExample(example).tm_wday == i, example, "wrong weekday");
            }
        }
    } catch (const exception &ex) {
        cerr << "test_strptime failed: " << ex.what() << endl;
        return 1;
    }
    cout << "test_strptime passed" << endl;
    return 0;
}

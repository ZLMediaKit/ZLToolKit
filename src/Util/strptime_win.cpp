/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

#include "strptime_win.h"

#if defined(_WIN32)
#include <cstddef>

//没有使用std::get_time：MSVC的实现不支持%Z，普通字符不区分大小写，也不便取得解析结束的位置
//std::get_time is not used: the one of MSVC does not support %Z, compares ordinary characters
//case-insensitively and offers no convenient way to get the position where parsing ended

static const char *const s_weekdays[] = { "sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday" };
static const char *const s_months[] = { "january", "february", "march", "april", "may", "june", "july",
                                        "august", "september", "october", "november", "december" };

//不使用isspace等函数，它们受语言环境影响，且不接受负的char
//isspace and the like are avoided, they depend on the locale and do not accept a negative char
static bool isSpace(char ch) {
    return ch == ' ' || (ch >= '\t' && ch <= '\r');
}

//读取最多width位的十进制数，再读任何一位都会超过max时提前停止(例如日期45只取4)；失败返回-1
//Read a decimal number of at most width digits, stopping early if whatever digit follows would exceed
//max (only the 4 of the day 45 is taken for instance); returns -1 on failure
static int parseNumber(const char *&str, int width, int min, int max) {
    int value = 0;
    int digits = 0;
    while (digits < width && *str >= '0' && *str <= '9' && value * 10 <= max) {
        value = value * 10 + (*str++ - '0');
        ++digits;
    }
    return digits > 0 && value >= min && value <= max ? value : -1;
}

//匹配英文全名或前三个字母的缩写，返回其序号；失败返回-1
//Match a full English name or its three letter abbreviation and return its index, -1 on failure
static int parseName(const char *&str, const char *const *names, int count) {
    for (int i = 0; i < count; ++i) {
        size_t len = 0;
        //名称全为小写字母，与0x20相或即可忽略大小写
        //The names are all lower case letters, so or-ing 0x20 is enough to ignore the case
        while (names[i][len] && (str[len] | 0x20) == names[i][len]) {
            ++len;
        }
        if (len >= 3) {
            str += names[i][len] ? 3 : len;
            return i;
        }
    }
    return -1;
}

char *strptime(const char *buf, const char *fmt, struct tm *tm) {
    for (; *fmt; ++fmt) {
        if (isSpace(*fmt)) {
            while (isSpace(*buf)) {
                ++buf;
            }
            continue;
        }
        if (*fmt != '%') {
            if (*buf != *fmt) {
                return nullptr;
            }
            ++buf;
            continue;
        }
        int value = 0;
        switch (*++fmt) {
            case 'Y': value = parseNumber(buf, 4, 0, 9999); tm->tm_year = value - 1900; break;
            case 'm': value = parseNumber(buf, 2, 1, 12); tm->tm_mon = value - 1; break;
            case 'd': value = parseNumber(buf, 2, 1, 31); tm->tm_mday = value; break;
            case 'H': value = parseNumber(buf, 2, 0, 23); tm->tm_hour = value; break;
            case 'M': value = parseNumber(buf, 2, 0, 59); tm->tm_min = value; break;
            case 'S': value = parseNumber(buf, 2, 0, 61); tm->tm_sec = value; break;
            case 'a': value = parseName(buf, s_weekdays, 7); tm->tm_wday = value; break;
            case 'b': value = parseName(buf, s_months, 12); tm->tm_mon = value; break;
            case 'Z':
                while (*buf && !isSpace(*buf)) {
                    ++buf;
                }
                break;
            default: return nullptr;
        }
        if (value < 0) {
            return nullptr;
        }
    }
    return const_cast<char *>(buf);
}

#endif // defined(_WIN32)

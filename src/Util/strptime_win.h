/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

#ifndef UTIL_STRPTIME_WIN_H_
#define UTIL_STRPTIME_WIN_H_

#include <ctime>

#if defined(_WIN32)
/**
 * Windows没有strptime，此处按POSIX的定义实现本项目用到的转换：%Y %m %d %H %M %S %a %b %Z
 * 星期与月份只识别英文(缩写或全名，不分大小写)，不受系统语言影响；%Z只跳过时区文字
 * @param buf 待解析的字符串
 * @param fmt 格式，使用其他转换时视为失败
 * @param tm 只写入格式中出现的字段，其他字段(例如tm_isdst、tm_yday)保持不变
 * @return 第一个未被解析的字符，失败时返回空指针，此时tm可能已被部分写入
 * Windows has no strptime; this implements the conversions used by this project as defined by
 * POSIX: %Y %m %d %H %M %S %a %b %Z
 * Only English weekday and month names are recognized (abbreviated or full, case-insensitive)
 * whatever the system language is; %Z just skips the timezone text
 * @param buf the text to parse
 * @param fmt the format, any other conversion is treated as a failure
 * @param tm only the fields named by the format are written, the others (tm_isdst and tm_yday
 *        for instance) are left untouched
 * @return the first character not consumed, or a null pointer on failure, in which case tm may
 *         have been written partially
 */
char *strptime(const char *buf, const char *fmt, struct tm *tm);
#endif // defined(_WIN32)

#endif // UTIL_STRPTIME_WIN_H_

#ifndef ZLMEDIAKIT_STRPTIME_WIN_H
#define ZLMEDIAKIT_STRPTIME_WIN_H

#include <ctime>
#ifdef _WIN32
// windows平台自己实现strptime，linux已经提供
// Implement strptime on Windows, Linux already provides it
char *strptime(const char *buf, const char *fmt, struct tm *tm);
#endif
#endif // ZLMEDIAKIT_STRPTIME_WIN_H

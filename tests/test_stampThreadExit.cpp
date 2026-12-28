/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

// 回归用例：进程在时间戳线程启动后立即退出时不应崩溃。
// 是否触发取决于线程调度，因此反复启动自身多次。
// Regression test: the process must not crash when it exits right after the stamp thread is created.
// It depends on the thread scheduling, so this program starts itself many times.

#include <cstdlib>
#include <iostream>
#include <string>

#include "Util/logger.h"
#include "Util/util.h"

using namespace std;
using namespace toolkit;

int main(int argc, char *argv[]) {
    if (argc > 1) {
        // 先创建时间戳线程，再使用日志，然后立即退出
        // Create the stamp thread, use the logger, and then exit immediately
        getCurrentMillisecond();
        Logger::Instance();
        return 0;
    }

    static constexpr int kCount = 50;
    auto cmd = "\"" + exePath() + "\" child";
#if defined(_WIN32)
    // cmd会去掉首尾的引号，因此再加一层
    // cmd strips the first and the last quotes, so add another pair
    cmd = "\"" + cmd + "\"";
#endif
    for (int i = 0; i < kCount; ++i) {
        auto ret = system(cmd.data());
        if (ret) {
            cerr << "test_stampThreadExit failed: run " << i << " returned " << ret << endl;
            return 1;
        }
    }
    cout << "test_stampThreadExit passed" << endl;
    return 0;
}

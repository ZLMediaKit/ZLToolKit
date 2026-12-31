/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

// 多个线程同时创建同一个目录时，每个线程都应该成功
// When several threads create the same directory at the same time, each of them should succeed
#include <atomic>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "Util/File.h"
#include "Util/util.h"

using namespace std;
using namespace toolkit;

int main() {
    const string root = exeDir() + "test_createPath_" + makeRandStr(8) + "/";
    static constexpr int kThreads = 8;
    static constexpr int kRounds = 200;
    atomic<int> arrived { 0 };
    atomic<int> failed { 0 };
    vector<thread> threads;
    for (int i = 0; i < kThreads; ++i) {
        threads.emplace_back([&]() {
            for (int round = 0; round < kRounds; ++round) {
                // 每一轮等待全部线程到齐后再同时创建
                // In each round, wait for all the threads and then create the directory at the same time
                ++arrived;
                while (arrived < (round + 1) * kThreads) {
                    this_thread::yield();
                }
                if (!File::create_path(root + to_string(round) + "/a/b/c/", 0777)) {
                    ++failed;
                }
            }
        });
    }
    for (auto &th : threads) {
        th.join();
    }

    int ret = 0;
    if (failed) {
        cerr << "create_path failed " << failed << " times" << endl;
        ret = -1;
    }
    if (!File::is_dir(root + to_string(kRounds - 1) + "/a/b/c/")) {
        cerr << "the directory is not created" << endl;
        ret = -1;
    }
    // 上级是文件时无法创建，仍应返回失败
    // It can not be created if its parent is a file, which should still be reported as a failure
    File::saveFile("test", root + "file");
    for (auto path : { "file/", "file/a", "file/a/" }) {
        if (File::create_path(root + path, 0777)) {
            cerr << "create_path should fail if the parent is a file: " << path << endl;
            ret = -1;
        }
    }
    File::delete_file(root);
    if (!ret) {
        cout << "test_createPath passed" << endl;
    }
    return ret;
}

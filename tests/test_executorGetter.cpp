/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

// 回归用例：线程都空闲时，异步获取任务执行器应轮流选中所有线程，而不是总集中到同一个；繁忙的线程应避开；多个线程同时获取时也应如此。
// Regression test: when all threads are idle, getting the executors asynchronously should select all of them in turn instead of
// always the same one, and a busy thread should be avoided. It should also be so when they are got in several threads at the same time.

#include <atomic>
#include <iostream>
#include <memory>
#include <thread>
#include <vector>

#include "Thread/TaskExecutor.h"

using namespace std;
using namespace toolkit;

// 空闲时立即执行任务，繁忙时不执行，因此结果不受线程调度影响
// Execute the task immediately if idle, and do not execute it if busy, so that the result does not depend on the scheduling of threads
class FakeExecutor : public TaskExecutor {
public:
    Task::Ptr async(TaskIn task, bool may_sync = true) override {
        if (!busy) {
            task();
        }
        return nullptr;
    }

    bool busy = false;
    atomic<int> selected { 0 };
};

class FakeExecutorGetter : public TaskExecutorGetterImp {
public:
    explicit FakeExecutorGetter(size_t size) {
        for (size_t i = 0; i < size; ++i) {
            _threads.emplace_back(make_shared<FakeExecutor>());
        }
    }

    FakeExecutor &at(size_t index) { return static_cast<FakeExecutor &>(*_threads[index]); }
};

// 获取多次后，每个空闲线程都应被选中足够的次数，繁忙的线程不应被选中；与同步获取交替调用时也一样
// After getting them many times, every idle thread should be selected enough times, and the busy one should not be selected; so it is when
// called alternately with getting synchronously
static bool check(size_t size, int busy_index, bool alternate) {
    static constexpr int kRounds = 10;
    FakeExecutorGetter getter(size);
    if (busy_index >= 0) {
        getter.at(busy_index).busy = true;
    }
    for (size_t i = 0; i < size * kRounds; ++i) {
        getter.getExecutor([](const TaskExecutor::Ptr &executor) { ++static_cast<FakeExecutor &>(*executor).selected; });
        if (alternate) {
            getter.getExecutor();
        }
    }
    for (size_t i = 0; i < size; ++i) {
        int selected = getter.at(i).selected;
        if ((int)i == busy_index ? selected != 0 : selected < kRounds) {
            cerr << "test_executorGetter failed: thread " << i << " of " << size << " is selected " << selected << " times, busy thread: " << busy_index
                 << ", alternate: " << alternate << endl;
            return false;
        }
    }
    return true;
}

// 多个线程同时获取时，每次的起始线程都不同，所以每个线程被选中的次数应相等
// When they are got in several threads at the same time, each one begins with a different thread, so all threads should be selected
// the same number of times
static bool checkConcurrent() {
    static constexpr int kThreads = 4, kExecutors = 5, kRounds = 20000;
    FakeExecutorGetter getter(kExecutors);
    atomic<int> ready { 0 };
    vector<thread> threads;
    for (int i = 0; i < kThreads; ++i) {
        threads.emplace_back([&]() {
            ++ready;
            while (ready < kThreads) {
                this_thread::yield();
            }
            for (int j = 0; j < kExecutors * kRounds; ++j) {
                getter.getExecutor([](const TaskExecutor::Ptr &executor) { ++static_cast<FakeExecutor &>(*executor).selected; });
            }
        });
    }
    for (auto &th : threads) {
        th.join();
    }
    for (int i = 0; i < kExecutors; ++i) {
        int selected = getter.at(i).selected;
        if (selected != kThreads * kRounds) {
            cerr << "test_executorGetter failed: thread " << i << " is selected " << selected << " times concurrently" << endl;
            return false;
        }
    }
    return true;
}

int main() {
    for (size_t size = 1; size <= 8; ++size) {
        // -1表示没有繁忙的线程；只有一个线程时，它不能繁忙
        // -1 means no busy thread; the only thread can not be busy
        for (int busy = -1; busy < (size > 1 ? (int)size : 0); ++busy) {
            if (!check(size, busy, false) || !check(size, busy, true)) {
                return 1;
            }
        }
    }
    if (!checkConcurrent()) {
        return 1;
    }
    cout << "test_executorGetter passed" << endl;
    return 0;
}

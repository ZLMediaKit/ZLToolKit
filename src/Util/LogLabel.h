/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

#ifndef UTIL_LOGLABEL_H_
#define UTIL_LOGLABEL_H_

#include <memory>
#include <string>
#include "util.h"

namespace toolkit {

/**
 * 日志标识(例如流名)，内容不可变；控制台、文件日志将其打印在原本显示logger名的位置
 * Log label (a stream name for instance), its content is immutable; the console and file logs print it in the place of the
 * logger name
 */
using LogLabel = std::shared_ptr<const std::string>;

/**
 * 在作用域内为本线程打印的日志带上标识，可嵌套，离开作用域后恢复外层标识。
 * 标识只应由拥有它的对象(连接、流等)打开，不会传递给其他线程或异步任务，未打开作用域时日志不带标识。
 * Attach a label to every log printed by this thread within the scope; scopes can be nested and the outer label is
 * restored on leaving. Only the object owning the label (a connection, a stream...) should open the scope; the label never
 * propagates to other threads or asynchronous tasks, and logs carry no label when no scope is open.
 */
class LogLabelScope : public noncopyable {
public:
    /**
     * 清除标识，用于调用不属于当前对象的代码之前(例如用户回调、其他连接)
     * Clear the label, to be used before calling code that does not belong to the current object (user callbacks, other
     * connections...)
     */
    LogLabelScope();

    /**
     * 作用域持有标识，即使拥有者在作用域内被释放也是安全的
     * The label is held by the scope, so it is safe even if its owner is released within the scope
     */
    explicit LogLabelScope(LogLabel label);

    /**
     * 只保存指针，因此在作用域内修改标识后立即生效；调用者需确保其生命周期长于本作用域
     * Only the pointer is kept so that changing the label within the scope takes effect immediately; it must outlive this
     * scope
     */
    explicit LogLabelScope(const LogLabel *label);
    ~LogLabelScope();

    /**
     * 获取本线程当前的标识，可能为空
     * Get the current label of this thread, may be null
     */
    static LogLabel current();

private:
    LogLabel _holder;
    const LogLabel *_last;
};

} // namespace toolkit

#endif // UTIL_LOGLABEL_H_

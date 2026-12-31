/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

// 命令行解析回归用例。Windows使用自带的src/win32/getopt.c，其他平台使用系统的getopt_long，
// 因此这里只检查各平台应当一致的行为。
// Regression tests for the command line parser. Windows uses the bundled src/win32/getopt.c, the
// other platforms use the getopt_long of the system, so only behaviours that every platform has
// to share are checked here.

#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "Util/CMD.h"

using namespace std;
using namespace toolkit;

namespace {

class CMD_test : public CMD {
public:
    CMD_test() {
        _parser = make_shared<OptionParser>(nullptr);
        (*_parser) << Option('p', "port", Option::ArgRequired, nullptr, false, "", nullptr)
                   << Option('n', "name", Option::ArgOptional, nullptr, false, "", nullptr)
                   << Option('v', "verbose", Option::ArgNone, nullptr, false, "", nullptr)
                   // 返回false会立即结束解析
                   // Returning false stops the parsing at once
                   << Option('s', "stop", Option::ArgNone, nullptr, false, "",
                             [](const shared_ptr<ostream> &, const string &) { return false; })
                   // 以下没有短参数
                   // The ones below have no short option
                   << Option(0, "path", Option::ArgRequired, nullptr, false, "", nullptr)
                   << Option(0, "max", Option::ArgRequired, nullptr, false, "", nullptr)
                   << Option(0, "max_day", Option::ArgRequired, nullptr, false, "", nullptr);
    }
};

string dump(const mINI &args) {
    stringstream ss;
    for (auto &pr : args) {
        ss << pr.first << "=" << pr.second << ";";
    }
    return ss.str();
}

// 返回解析结果，参数有误返回"error"，触发帮助返回"help"
// Returns what was parsed, "error" for invalid arguments and "help" when the help is triggered
string parse(vector<string> args, int hidden = 0) {
    args.insert(args.begin(), "test");
    vector<char *> argv;
    for (auto &arg : args) {
        argv.push_back(&arg[0]);
    }
    argv.push_back(nullptr);

    CMD_test cmd;
    try {
        cmd((int) args.size() - hidden, &argv[0]);
    } catch (const invalid_argument &ex) {
        return string(ex.what()).find("--verbose") == string::npos ? "error" : "help";
    }
    return dump(cmd);
}

void expect(const string &result, const string &expected, const string &what) {
    if (result != expected) {
        throw runtime_error(what + ": expected \"" + expected + "\", got \"" + result + "\"");
    }
}

struct Case {
    vector<string> args;
    string expected;
};

void testParse() {
    const vector<Case> cases = {
        // 短参数，含合并写法
        // Short options, combined ones included
        { {}, "" },
        { { "-p", "80" }, "port=80;" },
        { { "-p80" }, "port=80;" },
        { { "-p", "-1" }, "port=-1;" },
        { { "-p", "--", "-v" }, "port=--;verbose=;" },
        { { "-p", "" }, "port=;" },
        { { "-vp80" }, "port=80;verbose=;" },
        { { "-vp", "80" }, "port=80;verbose=;" },
        { { "-hv" }, "help" },

        // 长参数，含唯一前缀缩写；完整匹配优先于前缀匹配
        // Long options, unique prefixes included; an exact match wins over a prefix match
        { { "--port", "80" }, "port=80;" },
        { { "--port=80" }, "port=80;" },
        { { "--port=" }, "port=;" },
        { { "--port=a=b" }, "port=a=b;" },
        { { "--po", "80" }, "port=80;" },
        { { "--verb", "--pat=/a" }, "path=/a;verbose=;" },
        { { "--max=1", "--max_d=2" }, "max=1;max_day=2;" },
        { { "--he" }, "help" },

        // 可选参数只能紧跟在后面，不会取走下一个参数
        // An optional argument has to be attached, the next one is never consumed
        { { "-n" }, "name=;" },
        { { "-nfoo" }, "name=foo;" },
        { { "-n", "foo" }, "name=;" },
        { { "--name" }, "name=;" },
        { { "--name=foo" }, "name=foo;" },
        { { "--name", "foo", "-v" }, "name=;verbose=;" },

        // 夹在中间的非选项参数被跳过，"--"之后不再解析
        // Non-options in between are skipped and nothing is parsed after "--"
        { { "a", "-v", "b", "", "-p", "80", "-", "--name=n", "c" }, "name=n;port=80;verbose=;" },
        { { "a", "-v", "--", "-p", "80" }, "verbose=;" },

        // 中文参数
        // Chinese arguments
        { { "中文", "-p", "中文", "--name=中文" }, "name=中文;port=中文;" },
        { { "-p中文" }, "port=中文;" },

        // 未知选项、缺少参数、多余参数、缩写有歧义
        // Unknown options, missing arguments, unwanted arguments and ambiguous prefixes
        { { "-x" }, "error" },
        { { "-中" }, "error" },
        { { "--none" }, "error" },
        { { "--中文=1" }, "error" },
        { { "-p" }, "error" },
        { { "-vp" }, "error" },
        { { "--port" }, "error" },
        { { "-v", "--path" }, "error" },
        { { "--verbose=1" }, "error" },
        { { "--p=1" }, "error" },
        { { "--ma=1" }, "error" },

        // 在一组合并的短参数中途结束，不得影响下一次解析
        // Ending in the middle of combined short options must not affect the next parsing
        { { "a", "-vxp80" }, "error" },
        { { "a", "-vsp80" }, "stop=;verbose=;" },
    };

    // 每个用例之前都先跑一遍其他用例，覆盖重复解析
    // Every case runs after every other one, which covers repeated parsing
    for (auto &previous : cases) {
        for (auto &current : cases) {
            parse(previous.args);
            string what;
            for (auto &arg : current.args) {
                what += "[" + arg + "]";
            }
            expect(parse(current.args), current.expected, what);
        }
    }
}

void testCommandLine() {
    REGIST_CMD(test);
    CMDRegister::Instance()("test  a -v --port 80\r\n");
    expect(dump(GET_CMD("test")), "port=80;verbose=;", "command line");
}

void testArgcBound() {
    // 自带的实现与glibc一样不依赖argv[argc]，只检查这两种实现
    // Like glibc, the bundled implementation does not depend on argv[argc]; only these two are
    // checked
#if defined(_WIN32) || defined(__GLIBC__)
    expect(parse({ "--port", "80" }, 1), "error", "[--port] followed by a hidden argument");
    expect(parse({ "-p", "80" }, 1), "error", "[-p] followed by a hidden argument");
#endif
}

} // namespace

int main() {
    try {
        testParse();
        testCommandLine();
        testArgcBound();
        cout << "test_cmd passed" << endl;
    } catch (const exception &ex) {
        cerr << "test_cmd failed: " << ex.what() << endl;
        return -1;
    }
    return 0;
}

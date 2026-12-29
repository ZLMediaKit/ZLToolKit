/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

// CMDRegister按行解析命令的回归用例：拆分出的参数、argc以及argv结尾的空指针
// Regression tests for the command lines parsed by CMDRegister: the arguments a line is split
// into, argc, and the null pointer argv ends with

#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "Util/CMD.h"

using namespace std;
using namespace toolkit;

namespace {

void expect(bool cond, const string &message) {
    if (!cond) {
        throw runtime_error(message);
    }
}

class LineRegister : public CMDRegister {
public:
    using CMDRegister::getArgs;
};

void testGetArgs(const string &line, const vector<string> &expected) {
    LineRegister reg;
    string buf = line;
    vector<char *> argv;
    size_t argc = reg.getArgs(&buf[0], argv);

    expect(argc == expected.size(), "wrong argc for \"" + line + "\": " + to_string(argc));
    expect(argv.size() > argc && argv[argc] == nullptr, "argv[argc] is not null for \"" + line + "\"");
    for (size_t i = 0; i < argc; ++i) {
        expect(expected[i] == argv[i], "wrong argument for \"" + line + "\": " + argv[i]);
    }
}

class CMD_test : public CMD {
public:
    CMD_test() {
        _parser = make_shared<OptionParser>(nullptr);
        (*_parser) << Option('p', "port", Option::ArgRequired, nullptr, false, "", nullptr);
        (*_parser) << Option('v', "verbose", Option::ArgNone, nullptr, false, "", nullptr);
    }
};

void testCommandLine() {
    LineRegister reg;
    auto cmd = make_shared<CMD_test>();
    reg.registCMD("test", cmd);
    reg("test  a -v --port 80\r\n");
    expect(cmd->size() == 2 && cmd->hasKey("verbose") && (*cmd)["port"] == "80", "wrong options parsed from the line");
}

} // namespace

int main() {
    try {
        testGetArgs("", {});
        testGetArgs(" \t\r\n", {});
        testGetArgs("test", { "test" });
        testGetArgs("test -v", { "test", "-v" });
        testGetArgs("  test\t--port  80 \r\n", { "test", "--port", "80" });
        testGetArgs("test --name=中文 中文", { "test", "--name=中文", "中文" });

        // 参数个数覆盖数组的多次扩容
        // Enough arguments for the array to grow several times
        string line;
        vector<string> expected;
        for (int i = 0; i < 100; ++i) {
            expected.emplace_back(to_string(i));
            line += expected.back() + " ";
            testGetArgs(line, expected);
        }

        testCommandLine();
        cout << "test_lineArgs passed" << endl;
    } catch (const exception &ex) {
        cerr << "test_lineArgs failed: " << ex.what() << endl;
        return -1;
    }
    return 0;
}

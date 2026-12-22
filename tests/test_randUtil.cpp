/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

// 随机数工具回归用例：makeRandStr / makeRandNum / makeUuidStr
// Regression tests for makeRandStr / makeRandNum / makeUuidStr.

#include <cstdint>
#include <exception>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>

#include "Util/util.h"

using namespace std;
using namespace toolkit;

namespace {

void expect(bool cond, const string &message) {
    if (!cond) {
        throw runtime_error(message);
    }
}

bool is_alnum(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool is_lower_hex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}

void testMakeRandStr() {
    expect(makeRandStr(0).empty(), "zero length should return empty string");
    expect(makeRandStr(-1).empty(), "negative length should return empty string");

    auto printable = makeRandStr(4096, true);
    expect(printable.size() == 4096, "printable random string length mismatch");
    for (char c : printable) {
        expect(is_alnum(c), "printable mode must only output alphanumeric characters");
    }

    auto default_printable = makeRandStr(32);
    expect(default_printable.size() == 32, "default printable length mismatch");
    for (char c : default_printable) {
        expect(is_alnum(c), "default mode must only output alphanumeric characters");
    }

    auto binary = makeRandStr(256, false);
    expect(binary.size() == 256, "binary random string length mismatch");
    bool has_non_printable = false;
    for (unsigned char c : binary) {
        if (c < 0x20 || c >= 0x80) {
            has_non_printable = true;
            break;
        }
    }
    expect(has_non_printable, "non-printable mode should produce full 8-bit random bytes");

    expect(printable != makeRandStr(4096, true), "two printable random strings must differ");
    expect(binary != makeRandStr(256, false), "two binary random strings must differ");

    cout << "makeRandStr(32, printable=true): " << default_printable << endl;
    cout << "makeRandStr(256, printable=false) sample: " << hexmem(binary.data(), 16) << endl;
}

void testMakeRandNum() {
    set<uint64_t> values;
    for (int i = 0; i < 8; ++i) {
        values.insert(makeRandNum());
    }
    expect(values.size() > 1, "makeRandNum should produce varying values");

    uint64_t first = makeRandNum();
    uint64_t second = makeRandNum();
    expect(first != second, "two makeRandNum calls should differ");
    cout << "makeRandNum: " << first << ", " << second << endl;
}

void testMakeUuidStr() {
    set<string> values;
    for (int i = 0; i < 8; ++i) {
        auto uuid = makeUuidStr();
        expect(uuid.size() == 36, "UUID length must be 36");
        expect(uuid[8] == '-' && uuid[13] == '-' && uuid[18] == '-' && uuid[23] == '-',
               "UUID hyphen positions are invalid");
        expect(uuid[14] == '4', "UUID version nibble must be 4");
        expect(uuid[19] == '8' || uuid[19] == '9' || uuid[19] == 'a' || uuid[19] == 'b',
               "UUID variant nibble must be 8/9/a/b");
        for (size_t pos = 0; pos < uuid.size(); ++pos) {
            if (pos == 8 || pos == 13 || pos == 18 || pos == 23) {
                continue;
            }
            expect(is_lower_hex(uuid[pos]), "UUID must contain only lowercase hex digits");
        }
        if (i == 0) {
            cout << "makeUuidStr: " << uuid << endl;
        }
        values.insert(uuid);
    }
    expect(values.size() > 1, "makeUuidStr should produce varying values");
}

} // namespace

int main() {
    try {
        testMakeRandStr();
        testMakeRandNum();
        testMakeUuidStr();
        cout << "test_randUtil passed" << endl;
    } catch (const exception &ex) {
        cerr << "test_randUtil failed: " << ex.what() << endl;
        return -1;
    }
    return 0;
}

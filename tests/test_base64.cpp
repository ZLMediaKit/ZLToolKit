/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

// base64回归用例：RFC 4648的例子，以及解码对非规范输入的处理规则
// Regression tests for base64: the examples of RFC 4648 and how non-canonical input is decoded

#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include "Util/base64.h"
#include "Util/util.h"

using namespace std;
using namespace toolkit;

namespace {

void expectEqual(const string &actual, const string &expected, const string &what) {
    if (actual != expected) {
        throw runtime_error(what + ": expected [" + hexdump(expected.data(), expected.size()) + "], got [" + hexdump(actual.data(), actual.size()) + "]");
    }
}

void testRfcExamples() {
    //RFC 4648第10节
    //RFC 4648 section 10
    static const char *const s_examples[][2] = {
        { "", "" }, { "f", "Zg==" }, { "fo", "Zm8=" }, { "foo", "Zm9v" }, { "foob", "Zm9vYg==" }, { "fooba", "Zm9vYmE=" }, { "foobar", "Zm9vYmFy" },
    };
    for (auto &example : s_examples) {
        expectEqual(encodeBase64(example[0]), example[1], string("encode ") + example[0]);
        expectEqual(decodeBase64(example[1]), example[0], string("decode ") + example[1]);
    }
}

void testDecodeRules() {
    struct Example {
        const char *what;
        string input;
        string expected;
    };
    static const Example s_examples[] = {
        { "zero bytes in the result", "AAAA", string(3, '\0') },
        { "missing padding, 1 byte", "TQ", "M" },
        { "missing padding, 2 bytes", "TWE", "Ma" },
        { "excess padding", "TWFu=", "Man" },
        { "excess padding, 1 byte", "TQ===", "M" },
        { "content after the padding", "TQ==TWFu", "M" },
        { "invalid content after the padding", "TQ==\r\n", "M" },
        { "padding only", "=", "" },
        { "padding first", "=TWFu", "" },
        { "white space", "TWFu TWFu", "" },
        { "trailing line break", "TWFu\r\n", "" },
        { "invalid character right before the padding", "TWFuT!==", "" },
        { "url safe alphabet", "-_-_", "" },
        { "zero byte ends the input", string("TWFu\0TWFu", 9), "Man" },
        { "zero byte first", string("\0TWFu", 5), "" },
        { "a single character", "T", "" },
        { "one character left over", "TWFuT", "Man" },
        { "non-zero trailing bits, 1 byte", "TR==", "M" },
        { "non-zero trailing bits, 2 bytes", "TWF=", "Ma" },
    };
    for (auto &example : s_examples) {
        expectEqual(decodeBase64(example.input), example.expected, example.what);
    }
}

void testEveryCharacter() {
    const string alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    expectEqual(encodeBase64(decodeBase64(alphabet)), alphabet, "the whole alphabet");
    for (int i = 0; i < 256; ++i) {
        //'='与0字节表示结束，字母表以外的其他字符使整个结果为空
        //'=' and the zero byte end the input, any other character outside the alphabet empties the result
        auto ch = (char)i;
        bool accepted = ch == '=' || alphabet.find(ch) != string::npos || i == 0;
        expectEqual(decodeBase64(string("TWFu") + ch), accepted ? "Man" : "", "character " + to_string(i));
    }
}

void testRoundTrip() {
    string plain;
    for (int len = 0; len <= 600; ++len) {
        auto encoded = encodeBase64(plain);
        if (encoded.size() != (plain.size() + 2) / 3 * 4) {
            throw runtime_error("wrong encoded length for " + to_string(len) + " bytes");
        }
        expectEqual(decodeBase64(encoded), plain, "round trip of " + to_string(len) + " bytes");
        //去掉填充后结果不变
        //Removing the padding does not change the result
        encoded.erase(encoded.find_last_not_of('=') + 1);
        expectEqual(decodeBase64(encoded), plain, "round trip without padding of " + to_string(len) + " bytes");
        //7与256互质，因此会覆盖全部字节值
        //7 and 256 are coprime, so every byte value is covered
        plain.push_back((char)(len * 7));
    }
}

} // namespace

int main() {
    try {
        testRfcExamples();
        testDecodeRules();
        testEveryCharacter();
        testRoundTrip();
    } catch (const exception &ex) {
        cerr << "test_base64 failed: " << ex.what() << endl;
        return 1;
    }
    cout << "test_base64 passed" << endl;
    return 0;
}

/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

#include <cstdint>
#include <cstring>
#include "base64.h"

using namespace std;

static const char s_alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

namespace {

//字符到6位数值的对照表，不在字母表中的字符为-1
//Maps a character to its 6-bit value, -1 for characters outside the alphabet
struct DecodeTable {
    int8_t values[256];

    DecodeTable() {
        memset(values, -1, sizeof(values));
        for (int i = 0; i < 64; ++i) {
            values[(uint8_t)s_alphabet[i]] = (int8_t)i;
        }
    }
};

} // namespace

string encodeBase64(const string &txt) {
    //每3字节编码为4个字符，预先填满'='，末尾没有写到的位置就是填充
    //Every 3 bytes become 4 characters; prefilled with '=', whatever is not overwritten is the padding
    string ret((txt.size() + 2) / 3 * 4, '=');
    auto in = (const uint8_t *)txt.data();
    auto out = &ret[0];
    auto left = txt.size();
    for (; left >= 3; left -= 3) {
        uint32_t group = in[0] << 16 | in[1] << 8 | in[2];
        out[0] = s_alphabet[group >> 18];
        out[1] = s_alphabet[group >> 12 & 0x3F];
        out[2] = s_alphabet[group >> 6 & 0x3F];
        out[3] = s_alphabet[group & 0x3F];
        in += 3;
        out += 4;
    }
    if (left) {
        uint32_t group = in[0] << 16 | (left == 2 ? in[1] << 8 : 0);
        out[0] = s_alphabet[group >> 18];
        out[1] = s_alphabet[group >> 12 & 0x3F];
        if (left == 2) {
            out[2] = s_alphabet[group >> 6 & 0x3F];
        }
    }
    return ret;
}

string decodeBase64(const string &txt) {
    static const DecodeTable s_table;

    //n个字符最多解码出n*3/4字节，写成这样是为了避免乘法溢出
    //n characters decode to at most n*3/4 bytes, written this way to keep the product from overflowing
    string ret(txt.size() / 4 * 3 + txt.size() % 4 * 3 / 4, '\0');
    auto out = &ret[0];
    //当前这组已读到的字符数及其数值，每4个字符还原为3字节
    //Number of characters read in the current group and their bits, every 4 characters make 3 bytes
    int count = 0;
    uint32_t group = 0;
    for (uint8_t ch : txt) {
        auto value = s_table.values[ch];
        if (value < 0) {
            if (ch == '=' || ch == '\0') {
                break;
            }
            return "";
        }
        group = group << 6 | value;
        if (++count == 4) {
            out[0] = (char)(group >> 16);
            out[1] = (char)(group >> 8);
            out[2] = (char)group;
            out += 3;
            count = 0;
        }
    }
    //剩余2个字符含1字节，3个字符含2字节，单独1个字符不足一字节
    //2 remaining characters hold 1 byte, 3 hold 2 bytes, a single one does not make up a byte
    if (count == 2) {
        *out++ = (char)(group >> 4);
    } else if (count == 3) {
        *out++ = (char)(group >> 10);
        *out++ = (char)(group >> 2);
    }
    ret.resize(out - &ret[0]);
    return ret;
}

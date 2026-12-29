/*
 * Copyright (c) 2016 The ZLToolKit project authors. All Rights Reserved.
 *
 * This file is part of ZLToolKit(https://github.com/ZLMediaKit/ZLToolKit).
 *
 * Use of this source code is governed by MIT license that can be found in the
 * LICENSE file in the root of the source tree. All contributing project authors
 * may be found in the AUTHORS file in the root of the source tree.
 */

#ifndef UTIL_BASE64_H_
#define UTIL_BASE64_H_

#include <string>

/**
 * base64编码，使用RFC 4648第4节的标准字母表，以'='补齐，不换行
 * @param txt 明文，可以是任意二进制数据
 * @return 编码结果
 * Encode with the standard alphabet of RFC 4648 section 4, padded with '=' and without line breaks
 * @param txt plain data, arbitrary binary data is allowed
 * @return encoded text
 */
std::string encodeBase64(const std::string &txt);

/**
 * base64解码，使用标准字母表
 * 遇到第一个'='或0字节即结束，其后的内容不检查，因此缺少或多余的填充都可以接受；
 * 末尾不足一个字节的位会被忽略
 * @param txt base64字符串
 * @return 解码结果；结束位置之前含有字母表以外的字符(包括空白)时返回空字符串
 * Decode with the standard alphabet
 * Decoding ends at the first '=' or zero byte and whatever follows is not checked, so missing or
 * excess padding is accepted; trailing bits that do not make up a whole byte are ignored
 * @param txt base64 text
 * @return decoded data; an empty string if a character outside the alphabet (white space included)
 *         appears before the end
 */
std::string decodeBase64(const std::string &txt);

#endif // UTIL_BASE64_H_

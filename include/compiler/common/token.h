#pragma once

#include <string>

namespace compiler
{

    // 一个单词：类别码 + 字符/字符串形式 + 所在行号
    struct Token
    {
        std::string code;
        std::string text;
        int line = 0;

        bool isEof() const { return code == "EOF"; }
    };

}

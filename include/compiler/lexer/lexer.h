#pragma once

#include <string>
#include <vector>

#include "compiler/common/error_sink.h"
#include "compiler/common/token.h"

namespace compiler
{

    // 词法分析器：源程序文本 -> 单词序列。
    // 词法错误（类别码 'a'）写入构造时传入的 ErrorSink。
    // 返回的序列末尾总会追加一个 EOF 单词，方便语法分析器判断结束。
    class Lexer
    {
    public:
        explicit Lexer(ErrorSink &errors);

        std::vector<Token> tokenize(const std::string &source) const;

    private:
        ErrorSink &errors_;
    };

} // namespace compiler

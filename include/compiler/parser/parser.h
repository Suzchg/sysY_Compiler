#pragma once

#include <memory>
#include <string>
#include <vector>

#include "compiler/common/error_sink.h"
#include "compiler/common/token.h"

namespace compiler
{

    namespace ast
    {
        struct CompUnit;
    }

    // 递归子程序法语法分析器。
    // 输入：以 EOF 结尾的单词序列（通常由 Lexer 产生）。
    // 输出：与原来 parser.txt 完全一致的文本；语法错误写入 ErrorSink。
    // 同时构建语法树，供后续语义分析使用。
    class Parser
    {
    public:
        Parser(const std::vector<Token> &tokens, ErrorSink &errors);
        ~Parser();

        Parser(Parser &&) noexcept;
        Parser &operator=(Parser &&) noexcept;

        Parser(const Parser &) = delete;
        Parser &operator=(const Parser &) = delete;

        std::string parse();

        // 最近一次 parse() 构建的语法树。未调用 parse() 时返回空树。
        const ast::CompUnit &compUnit() const;

    private:
        class Impl;
        std::unique_ptr<Impl> impl_;
    };

} // namespace compiler

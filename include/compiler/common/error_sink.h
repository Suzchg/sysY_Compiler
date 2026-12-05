#pragma once

#include <set>
#include <string>
#include <utility>
#include <vector>

namespace compiler
{

    // 错误收集器。
    // dedupeByLine 为 true 时每个行号只保留最先发现的一个错误（lexer/parser 的原行为）；
    // 为 false 时保留所有错误（语义分析阶段需要同一行输出多个错误码）。
    class ErrorSink
    {
    public:
        explicit ErrorSink(bool dedupeByLine = true);

        void put(int line, char type);

        bool empty() const { return items_.empty(); }

        // 按发现顺序返回错误。
        const std::vector<std::pair<int, char>> &items() const { return items_; }

        // 渲染成 "<行号> <错误类别>\n" 的形式。
        // sorted 为 true 时按行号升序输出（parser 的写法），否则保持发现顺序（lexer 的写法）。
        std::string format(bool sorted) const;

    private:
        bool dedupeByLine_;
        std::vector<std::pair<int, char>> items_;
        std::set<int> usedLines_;
    };

} // namespace compiler

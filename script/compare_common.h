#pragma once

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

// compare_lexer / compare_parser 共用的读取与切行工具。
// 仅用于测试脚本，不参与编译器本体。
namespace compare_script
{

    inline std::string readFileOrExit(const std::string &path)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in)
        {
            std::cerr << "cannot open file: " << path << "\n";
            std::exit(1);
        }
        std::ostringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }

    // 按行切开，顺带去掉 Windows 的 '\r'。
    // getline 在读到末尾换行后不会再多产生一个空行，所以这里不需要额外处理结尾换行，
    // 也因此 "a\n" 和 "a" 视为相同的单行内容。
    inline std::vector<std::string> splitLines(const std::string &text)
    {
        std::vector<std::string> lines;
        std::istringstream in(text);
        std::string line;
        while (getline(in, line))
        {
            if (!line.empty() && line[line.size() - 1] == '\r')
            {
                line.erase(line.size() - 1);
            }
            lines.push_back(line);
        }
        return lines;
    }

} // namespace compare_script

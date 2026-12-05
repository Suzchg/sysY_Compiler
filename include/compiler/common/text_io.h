#pragma once

#include <string>

namespace compiler
{

    // 以二进制方式读取整个文件，保留原始行尾（后续由词法分析器统一处理 \r）。
    // 打开失败时抛出 std::runtime_error，消息为 "cannot open file: <path>"。
    std::string readFile(const std::string &path);

} // namespace compiler

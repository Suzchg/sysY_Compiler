// 比较 parser 输出与参考答案；不一致时打印第一处差异。
// 用法：compare_parser [<实际输出> <参考答案>]
//   默认：../parser.txt ../answer.txt（在 build/script 目录下运行）

#include <algorithm>
#include <iostream>
#include <string>
#include <vector>

#include "compare_common.h"

int main(int argc, char **argv)
{
    if (argc != 1 && argc != 3)
    {
        std::cerr << "usage: compare_parser [<actual> <expected>]\n";
        return 1;
    }

    const std::string actualPath = argc == 3 ? argv[1] : "../parser.txt";
    const std::string expectedPath = argc == 3 ? argv[2] : "../answer.txt";

    std::vector<std::string> got = compare_script::splitLines(compare_script::readFileOrExit(actualPath));
    std::vector<std::string> want = compare_script::splitLines(compare_script::readFileOrExit(expectedPath));

    size_t n = std::max(got.size(), want.size());
    for (size_t i = 0; i < n; i++)
    {
        std::string a = i < got.size() ? got[i] : "";
        std::string b = i < want.size() ? want[i] : "";
        if (i < got.size() && i < want.size() && a == b)
        {
            continue;
        }

        std::cout << "false\n";
        std::cout << "line " << i + 1 << "\n";
        if (i >= got.size())
        {
            std::cout << "  " << actualPath << ": (没有这一行)\n";
        }
        else
        {
            std::cout << "  " << actualPath << ": " << a << "\n";
        }
        if (i >= want.size())
        {
            std::cout << "  " << expectedPath << ": (没有这一行)\n";
        }
        else
        {
            std::cout << "  " << expectedPath << ": " << b << "\n";
        }
        return 0;
    }

    std::cout << "true\n";
    return 0;
}

// 比较 lexer 输出与参考答案是否逐字节一致。
// 用法：compare_lexer [<实际输出> <参考答案>]
//   默认：../lexer.txt ../answers.txt（在 build/script 目录下运行）

#include <iostream>
#include <string>

#include "compare_common.h"

int main(int argc, char **argv)
{
    if (argc != 1 && argc != 3)
    {
        std::cerr << "usage: compare_lexer [<actual> <expected>]\n";
        return 1;
    }

    const std::string actualPath = argc == 3 ? argv[1] : "../lexer.txt";
    const std::string expectedPath = argc == 3 ? argv[2] : "../answers.txt";

    const std::string lexer = compare_script::readFileOrExit(actualPath);
    const std::string answers = compare_script::readFileOrExit(expectedPath);

    std::cout << (lexer == answers ? "true" : "false") << "\n";
    return 0;
}

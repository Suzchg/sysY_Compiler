// lexer 可执行程序：读 testfile.txt，无词法错误时写 lexer.txt，否则只写 error.txt。
// 输入输出与原 lexer/main.cpp 完全一致。

#include <exception>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "compiler/common/error_sink.h"
#include "compiler/common/text_io.h"
#include "compiler/lexer/lexer.h"

int main(int argc, char **argv)
{
    const std::string inputPath = argc > 1 ? argv[1] : "testfile.txt";

    std::string source;
    try
    {
        source = compiler::readFile(inputPath);
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << "\n";
        return 1;
    }

    compiler::ErrorSink errors;
    compiler::Lexer lexer(errors);
    std::vector<compiler::Token> tokens = lexer.tokenize(source);

    // 两个输出文件都会被创建（即使内容为空），与原程序一致。
    // 用二进制模式写出，避免 Windows 下把 '\n' 转成 CRLF，
    // 保证与参考答案逐字节一致（parse/semantic 阶段同样使用二进制模式）。
    std::ofstream out("lexer.txt", std::ios::binary);
    std::ofstream err("error.txt", std::ios::binary);
    if (!errors.empty())
    {
        err << errors.format(false);
    }
    else
    {
        for (size_t i = 0; i < tokens.size(); i++)
        {
            if (tokens[i].isEof())
                continue;
            out << tokens[i].code << ' ' << tokens[i].text << '\n';
        }
    }
    return 0;
}

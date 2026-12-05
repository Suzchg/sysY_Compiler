// parser 可执行程序：读 testfile.txt，无错误时写 parser.txt，否则只写 error.txt。
// 输入输出与原 parser/main.cpp 完全一致。

#include <exception>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "compiler/common/error_sink.h"
#include "compiler/common/text_io.h"
#include "compiler/lexer/lexer.h"
#include "compiler/parser/parser.h"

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

    compiler::Parser parser(tokens, errors);
    const std::string result = parser.parse();

    if (errors.empty())
    {
        std::ofstream fout("parser.txt", std::ios::binary);
        fout << result;
    }
    else
    {
        std::ofstream fout("error.txt", std::ios::binary);
        fout << errors.format(true);
    }
    return 0;
}

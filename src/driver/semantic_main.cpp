// semantic 可执行程序：读源文件并做词法、语法、语义分析。
// 有错误时只写 error.txt（按行号排序）；无错误时可写 symbol.txt。
// symbol.txt 的输出可通过 -q/--no-symbol 关闭。

#include <exception>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "compiler/codegen/mips_code_generator.h"
#include "compiler/common/error_sink.h"
#include "compiler/common/text_io.h"
#include "compiler/lexer/lexer.h"
#include "compiler/parser/parser.h"
#include "compiler/semantic/semantic_analyzer.h"

int main(int argc, char **argv)
{
    bool symbolEnabled = true;
    std::string inputPath = "testfile.txt";
    bool hasInput = false;
    bool optimize = true;
    std::string irPrefix;

    for (int i = 1; i < argc; i++)
    {
        const std::string arg = argv[i];
        if (arg == "-O0" || arg == "-O1" || arg == "-O2")
        {
            optimize = arg != "-O0";
            continue;
        }
        if (arg == "--dump-ir" && i + 1 < argc)
        {
            irPrefix = argv[++i];
            continue;
        }
        if (arg == "-S" || arg == "--symbol")
        {
            symbolEnabled = true;
            continue;
        }
        if (arg == "-q" || arg == "--no-symbol")
        {
            symbolEnabled = false;
            continue;
        }
        if (!arg.empty() && arg[0] == '-')
        {
            std::cerr << "未知选项: " << arg << "\n";
            return 2;
        }
        if (hasInput)
        {
            std::cerr << "只能指定一个输入文件\n";
            return 2;
        }
        inputPath = arg;
        hasInput = true;
    }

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

    // 语义阶段保留同一行上的全部错误。
    compiler::ErrorSink errors(false);

    compiler::Lexer lexer(errors);
    std::vector<compiler::Token> tokens = lexer.tokenize(source);

    compiler::Parser parser(tokens, errors);
    parser.parse();

    compiler::SemanticAnalyzer analyzer(errors);
    analyzer.analyze(parser.compUnit());

    if (!errors.empty())
    {
        std::ofstream fout("error.txt", std::ios::binary);
        fout << errors.format(true);
        return 0;
    }

    if (symbolEnabled)
    {
        std::ofstream fout("symbol.txt", std::ios::binary);
        fout << analyzer.symbols().format();
    }

    // 语义分析通过后生成 MIPS 目标代码。
    compiler::MipsCodeGenerator codeGenerator;
    codeGenerator.setOptimizationEnabled(optimize);
    std::ofstream mipsOut("mips.txt", std::ios::binary);
    mipsOut << codeGenerator.generate(parser.compUnit());
    if (!irPrefix.empty())
    {
        std::ofstream before(irPrefix + ".before.ir.txt", std::ios::binary);
        std::ofstream after(irPrefix + ".after.ir.txt", std::ios::binary);
        before << codeGenerator.irBeforeOptimization();
        after << codeGenerator.irAfterOptimization();
    }
    return 0;
}

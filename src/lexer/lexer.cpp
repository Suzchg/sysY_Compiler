#include "compiler/lexer/lexer.h"

#include <cctype>
#include <map>
#include <sstream>
#include <string>

namespace compiler
{
    namespace
    {

        const std::map<std::string, std::string> kKeyWords = {
            {"while", "WHILETK"},
            {"case", "CASETK"},
            {"char", "CHARTK"},
            {"else", "ELSETK"},
            {"continue", "CONTINUETK"},
            {"main", "MAINTK"},
            {"default", "DEFAULTTK"},
            {"void", "VOIDTK"},
            {"printf", "PRINTFTK"},
            {"int", "INTTK"},
            {"return", "RETURNTK"},
            {"if", "IFTK"},
            {"static", "STATICTK"},
            {"break", "BREAKTK"},
            {"switch", "SWITCHTK"},
            {"const", "CONSTTK"}};

        const std::map<std::string, std::string> kTwoChar = {
            {">=", "GEQ"},
            {"||", "OR"},
            {"!=", "NEQ"},
            {"<=", "LEQ"},
            {"==", "EQL"},
            {"&&", "AND"}};

        const std::map<std::string, std::string> kOneChar = {
            {";", "SEMICN"},
            {"<", "LSS"},
            {"!", "NOT"},
            {"=", "ASSIGN"},
            {"%", "MOD"},
            {">", "GRE"},
            {"(", "LPARENT"},
            {"[", "LBRACK"},
            {")", "RPARENT"},
            {"]", "RBRACK"},
            {"*", "MULT"},
            {"{", "LBRACE"},
            {"+", "PLUS"},
            {"}", "RBRACE"},
            {",", "COMMA"},
            {"-", "MINU"},
            {"/", "DIV"},
            {":", "COLON"}};

        void addToken(std::vector<Token> &words, const std::string &code,
                      const std::string &text, int lineNo)
        {
            Token w;
            w.code = code;
            w.text = text;
            w.line = lineNo;
            words.push_back(w);
        }

    } // namespace

    Lexer::Lexer(ErrorSink &errors)
        : errors_(errors)
    {
    }

    std::vector<Token> Lexer::tokenize(const std::string &source) const
    {
        // 用words存储扫描到的词
        std::vector<Token> words;

        // 将source转为字符串流
        std::istringstream input(source);
        std::string line;
        int lineNo = 0;              // 实际编码从1开始
        bool inBlockComment = false; // 是否在注释之内
        int commentStartLine = 0;
        // 每次从stream流中读取一行数据
        while (getline(input, line))
        {
            lineNo++;
            if (!line.empty() && line[line.size() - 1] == '\r')
            {
                // 去掉行末尾的\r符号
                line.erase(line.size() - 1);
            }
            // 从头遍历这一行
            size_t i = 0;
            while (i < line.size())
            {
                // 处理多行注释
                if (inBlockComment)
                {
                    size_t close = line.find("*/", i);

                    // npos代表find失败、即该行没有找到多行注释的结尾
                    if (close == std::string::npos)
                    {
                        i = line.size();
                        break;
                    }
                    // 找到了就跳过close
                    i = close + 2;
                    inBlockComment = false;
                    continue;
                }

                char ch = line[i];

                // 处理空白符
                if (isblank((unsigned char)ch))
                {
                    i++;
                    continue;
                }

                // 标识符 / 关键字 / 整数
                if (isalnum((unsigned char)ch) || ch == '_')
                {
                    size_t begin = i;
                    while (i < line.size() &&
                           (isalnum((unsigned char)line[i]) || line[i] == '_'))
                    {
                        i++;
                    }
                    std::string body = line.substr(begin, i - begin);
                    std::string code;
                    if (isdigit((unsigned char)body[0]))
                    {
                        code = "INTCON";
                    }
                    else
                    {
                        std::map<std::string, std::string>::const_iterator it = kKeyWords.find(body);
                        code = (it == kKeyWords.end()) ? "IDENFR" : it->second;
                    }
                    addToken(words, code, body, lineNo);
                    continue;
                }

                // 处理注释
                if (ch == '/' && i + 1 < line.size())
                {
                    if (line[i + 1] == '/')
                        break; // 行注释，本行结束
                    if (line[i + 1] == '*')
                    { // 块注释
                        inBlockComment = true;
                        commentStartLine = lineNo;
                        i += 2;
                        continue;
                    }
                }

                // 字符常量
                if (ch == '\'')
                {
                    size_t begin = i + 1;
                    size_t p = begin;
                    if (p < line.size() && line[p] == '\\')
                        p++;
                    p++;
                    if (p < line.size() && line[p] == '\'')
                    {
                        addToken(words, "CHARCON", "'" + line.substr(begin, p - begin) + "'", lineNo);
                        i = p + 1;
                    }
                    else
                    {
                        errors_.put(lineNo, 'a'); // 未闭合的字符常量
                        break;
                    }
                    continue;
                }

                // 字符串常量
                if (ch == '"')
                {
                    size_t p = i + 1;
                    size_t stop = std::string::npos;
                    while (p < line.size())
                    {
                        if (line[p] == '\\')
                        {
                            p += 2;
                            continue;
                        }
                        if (line[p] == '"')
                        {
                            stop = p;
                            break;
                        }
                        p++;
                    }
                    if (stop == std::string::npos)
                    {
                        errors_.put(lineNo, 'a'); // 未闭合的字符串
                        break;
                    }
                    addToken(words, "STRCON", "\"" + line.substr(i + 1, stop - i - 1) + "\"", lineNo);
                    i = stop + 1;
                    continue;
                }

                // 双字符运算符优先
                if (i + 1 < line.size())
                {
                    std::string two = line.substr(i, 2);
                    std::map<std::string, std::string>::const_iterator it = kTwoChar.find(two);
                    if (it != kTwoChar.end())
                    {
                        addToken(words, it->second, two, lineNo);
                        i += 2;
                        continue;
                    }
                }

                // 单字符运算符
                std::string one = line.substr(i, 1);
                std::map<std::string, std::string>::const_iterator it = kOneChar.find(one);
                if (it != kOneChar.end())
                {
                    addToken(words, it->second, one, lineNo);
                    i += 1;
                    continue;
                }

                // 单独的 '&' 和 '|'：按 '&&' 和 '||' 处理，也就是照常参与语法分析，
                // 但单词形式仍记录 '&' / '|'，并且要报一个词法错误 a
                if (ch == '&' || ch == '|')
                {
                    addToken(words, (ch == '&') ? "AND" : "OR", std::string(1, ch), lineNo);
                    errors_.put(lineNo, 'a');
                    i++;
                    continue;
                }

                errors_.put(lineNo, 'a'); // 非法符号
                i++;
            }
        }

        if (inBlockComment)
            errors_.put(commentStartLine, 'a'); // 块注释没有闭合

        // 末尾补一个文件结束符，方便语法部分判断
        addToken(words, "EOF", "", lineNo);
        return words;
    }

} // namespace compiler

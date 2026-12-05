#pragma once

#include "compiler/ast/ast.h"
#include "compiler/common/error_sink.h"
#include "compiler/semantic/symbol_table.h"

namespace compiler
{

    // 语义分析：
    //  - 建立符号表（供 symbol.txt 与后续中间代码生成使用）；
    //  - 检查 b、c、d、e、f、g、h、l、m、n 各类语义错误。
    // 词法错误 a 与语法错误 i/j/k 由 Lexer/Parser 写入同一个 ErrorSink。
    class SemanticAnalyzer
    {
    public:
        explicit SemanticAnalyzer(ErrorSink &errors);

        void analyze(const ast::CompUnit &unit);

        const SymbolTable &symbols() const { return symbols_; }

    private:
        // 表达式的类型：标量区分 int/char，数组区分元素类型。
        enum class ValueKind
        {
            Int,
            Char,
            IntArray,
            CharArray,
            Void,
            Invalid
        };

        void analyzeDecl(const ast::Decl &decl);
        void analyzeFunc(const ast::FuncDef &func);

        void checkCondition(const ast::Expr *condition);
        void analyzeStmt(const ast::Stmt &stmt);
        void analyzeBlock(const ast::Block &block);        // 新建作用域
        void analyzeBlockContents(const ast::Block &block); // 使用当前作用域
        void analyzeBlockItem(const ast::BlockItem &item);

        ValueKind analyzeExpr(const ast::Expr &expr);
        ValueKind analyzeVariable(const ast::VariableExpr &expr);
        ValueKind analyzeCall(const ast::CallExpr &expr);

        void analyzeInit(const ast::InitValue &init);
        void checkArraySize(const ast::Expr *size);
        void checkConstAssign(const ast::Expr &lhs);
        void checkFinalReturn(const ast::Block &body);

        void report(int line, char code);

        static bool isArray(ValueKind kind)
        {
            return kind == ValueKind::IntArray || kind == ValueKind::CharArray;
        }

        static bool isScalar(ValueKind kind)
        {
            return kind == ValueKind::Int || kind == ValueKind::Char;
        }

        static bool isNonScalar(ValueKind kind)
        {
            return isArray(kind) || kind == ValueKind::Void;
        }

        static ValueKind scalarKind(ast::BaseType type)
        {
            return type == ast::BaseType::Char ? ValueKind::Char : ValueKind::Int;
        }

        static ValueKind arrayKind(ast::BaseType type)
        {
            return type == ast::BaseType::Char ? ValueKind::CharArray
                                               : ValueKind::IntArray;
        }

        ErrorSink &errors_;
        SymbolTable symbols_;

        ast::BaseType currentReturnType_ = ast::BaseType::Int;
        int loopDepth_ = 0;
        int switchDepth_ = 0;
    };

} // namespace compiler

#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace compiler::ast
{

    // 基础类型。int 与 char 是两种不同的标量类型，void 仅用于函数返回类型。
    enum class BaseType
    {
        Int,
        Char,
        Void
    };

    enum class UnaryOperator
    {
        Plus,
        Minus,
        Not
    };

    enum class BinaryOperator
    {
        Add,
        Sub,
        Mul,
        Div,
        Mod,
        Less,
        Greater,
        LessEqual,
        GreaterEqual,
        Equal,
        NotEqual,
        LogicalAnd,
        LogicalOr
    };

    // ------------------------------------------------------------
    // 表达式
    // ------------------------------------------------------------
    struct Expr;
    using ExprPtr = std::unique_ptr<Expr>;

    struct Expr
    {
        enum class Kind
        {
            Number,
            Variable,
            Call,
            Unary,
            Binary,
            Cast
        };

        Expr(Kind kind, int line) : kind(kind), line(line) {}
        virtual ~Expr() = default;

        Expr(const Expr &) = delete;
        Expr &operator=(const Expr &) = delete;

        Kind kind;
        int line;
    };

    struct NumberExpr : Expr
    {
        NumberExpr(int line, long long value, bool isChar)
            : Expr(Kind::Number, line), value(value), isChar(isChar) {}

        long long value;
        bool isChar;
    };

    // 变量或数组元素：name[index]；index 为空表示整个符号。
    struct VariableExpr : Expr
    {
        VariableExpr(std::string name, int line)
            : Expr(Kind::Variable, line), name(std::move(name)) {}

        std::string name;
        ExprPtr index;
    };

    struct CallExpr : Expr
    {
        CallExpr(std::string callee, int line)
            : Expr(Kind::Call, line), callee(std::move(callee)) {}

        std::string callee;
        std::vector<ExprPtr> arguments;
    };

    struct UnaryExpr : Expr
    {
        UnaryExpr(UnaryOperator op, int line, ExprPtr operand)
            : Expr(Kind::Unary, line), op(op), operand(std::move(operand)) {}

        UnaryOperator op;
        ExprPtr operand;
    };

    struct BinaryExpr : Expr
    {
        BinaryExpr(BinaryOperator op, int line, ExprPtr lhs, ExprPtr rhs)
            : Expr(Kind::Binary, line), op(op), lhs(std::move(lhs)), rhs(std::move(rhs)) {}

        BinaryOperator op;
        ExprPtr lhs;
        ExprPtr rhs;
    };

    struct CastExpr : Expr
    {
        CastExpr(BaseType target, int line, ExprPtr operand)
            : Expr(Kind::Cast, line), target(target), operand(std::move(operand)) {}

        BaseType target;
        ExprPtr operand;
    };

    // ------------------------------------------------------------
    // 语句与块
    // ------------------------------------------------------------
    struct Decl;
    struct Stmt;
    struct Block;

    using DeclPtr = std::unique_ptr<Decl>;
    using StmtPtr = std::unique_ptr<Stmt>;
    using BlockPtr = std::unique_ptr<Block>;

    struct BlockItem
    {
        DeclPtr decl;
        StmtPtr stmt;
    };

    struct Block
    {
        std::vector<BlockItem> items;
        int endLine = 0; // 右花括号所在行
    };

    struct Stmt
    {
        enum class Kind
        {
            Assign,
            Expr,
            Block,
            If,
            While,
            Switch,
            Break,
            Continue,
            Return,
            Printf
        };

        Stmt(Kind kind, int line) : kind(kind), line(line) {}
        virtual ~Stmt() = default;

        Stmt(const Stmt &) = delete;
        Stmt &operator=(const Stmt &) = delete;

        Kind kind;
        int line;
    };

    struct AssignStmt : Stmt
    {
        explicit AssignStmt(int line) : Stmt(Kind::Assign, line) {}

        ExprPtr lhs; // VariableExpr
        ExprPtr rhs;
    };

    struct ExprStmt : Stmt
    {
        explicit ExprStmt(int line) : Stmt(Kind::Expr, line) {}

        ExprPtr expr; // 空语句时为空
    };

    struct BlockStmt : Stmt
    {
        explicit BlockStmt(int line) : Stmt(Kind::Block, line) {}

        BlockPtr block;
    };

    struct IfStmt : Stmt
    {
        explicit IfStmt(int line) : Stmt(Kind::If, line) {}

        ExprPtr condition;
        StmtPtr thenBranch;
        StmtPtr elseBranch; // 可选
    };

    struct WhileStmt : Stmt
    {
        explicit WhileStmt(int line) : Stmt(Kind::While, line) {}

        ExprPtr condition;
        StmtPtr body;
    };

    struct CaseClause
    {
        int line = 0;
        bool isDefault = false;
        long long value = 0;
        bool isChar = false;
        std::vector<BlockItem> body;
    };

    struct SwitchStmt : Stmt
    {
        explicit SwitchStmt(int line) : Stmt(Kind::Switch, line) {}

        ExprPtr selector;
        std::vector<CaseClause> cases;
    };

    struct BreakStmt : Stmt
    {
        explicit BreakStmt(int line) : Stmt(Kind::Break, line) {}
    };

    struct ContinueStmt : Stmt
    {
        explicit ContinueStmt(int line) : Stmt(Kind::Continue, line) {}
    };

    struct ReturnStmt : Stmt
    {
        explicit ReturnStmt(int line) : Stmt(Kind::Return, line) {}

        ExprPtr value; // 裸 return 时为空
    };

    struct PrintfStmt : Stmt
    {
        explicit PrintfStmt(int line) : Stmt(Kind::Printf, line) {}

        std::string format; // 带引号的原始字符串字面量
        std::vector<ExprPtr> arguments;
    };

    // ------------------------------------------------------------
    // 声明
    // ------------------------------------------------------------
    struct InitValue
    {
        int line = 0;
        bool isString = false;
        std::string stringLiteral;
        std::vector<ExprPtr> exprs;
    };

    struct ConstDef
    {
        std::string name;
        int line = 0;
        ExprPtr arraySize; // 为空表示标量
        InitValue init;
    };

    struct VarDef
    {
        std::string name;
        int line = 0;
        ExprPtr arraySize; // 为空表示标量
        bool hasInit = false;
        InitValue init;
    };

    struct Decl
    {
        enum class Kind
        {
            Const,
            Var
        };

        Decl(Kind kind, int line) : kind(kind), line(line) {}
        virtual ~Decl() = default;

        Decl(const Decl &) = delete;
        Decl &operator=(const Decl &) = delete;

        Kind kind;
        int line;
    };

    struct ConstDecl : Decl
    {
        explicit ConstDecl(int line) : Decl(Kind::Const, line) {}

        BaseType type = BaseType::Int;
        std::vector<ConstDef> defs;
    };

    struct VarDecl : Decl
    {
        explicit VarDecl(int line) : Decl(Kind::Var, line) {}

        BaseType type = BaseType::Int;
        bool isStatic = false;
        std::vector<VarDef> defs;
    };

    // ------------------------------------------------------------
    // 函数与编译单元
    // ------------------------------------------------------------
    struct Parameter
    {
        BaseType type = BaseType::Int;
        std::string name;
        int line = 0;
        bool isArray = false;
    };

    struct FuncDef
    {
        bool isMain = false;
        BaseType returnType = BaseType::Int;
        std::string name;
        int line = 0; // 函数名所在行
        std::vector<Parameter> parameters;
        BlockPtr body;
    };

    struct CompUnitItem
    {
        DeclPtr decl;
        std::unique_ptr<FuncDef> func;
    };

    struct CompUnit
    {
        std::vector<CompUnitItem> items;
    };

} // namespace compiler::ast

#include "compiler/parser/parser.h"

#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "compiler/ast/ast.h"

namespace compiler
{
    namespace
    {

        struct IdentInfo
        {
            std::string name;
            int line = 0;
        };

        long long decodeIntLiteral(const std::string &text)
        {
            try
            {
                return std::stoll(text, nullptr, 0);
            }
            catch (...)
            {
                return 0;
            }
        }

        long long decodeCharLiteral(const std::string &text)
        {
            // text 形如 'a' 或 '\n'（含两侧单引号）
            if (text.size() < 3)
                return 0;

            const size_t begin = 1;
            const size_t end = text.size() - 1;
            if (begin >= end)
                return 0;

            if (text[begin] == '\\' && begin + 1 < end)
            {
                switch (text[begin + 1])
                {
                case 'n':
                    return '\n';
                case 't':
                    return '\t';
                case 'r':
                    return '\r';
                case '0':
                    return 0;
                case '\\':
                    return '\\';
                case '\'':
                    return '\'';
                case '"':
                    return '"';
                default:
                    return static_cast<unsigned char>(text[begin + 1]);
                }
            }
            return static_cast<unsigned char>(text[begin]);
        }

    } // namespace

    // ------------------------------------------------------------
    // 语法分析：递归子程序法
    // ------------------------------------------------------------
    class Parser::Impl
    {
    public:
        Impl(const std::vector<Token> &words, ErrorSink &sink)
            : words_(words), sink_(sink), pos_(0), quiet_(0) {}

        // 分析 <CompUnit>，返回 parser.txt 的内容
        std::string run()
        {
            root_ = parse_comp_unit();
            return out_.str();
        }

        const ast::CompUnit &compUnit() const
        {
            static const ast::CompUnit empty;
            return root_ ? *root_ : empty;
        }

    private:
        const std::vector<Token> &words_;
        ErrorSink &sink_;
        size_t pos_;             // 当前单词下标
        std::ostringstream out_; // 分析结果的文本
        int quiet_;              // >0 时（回溯试探中）不产生任何输出与错误
        std::unique_ptr<ast::CompUnit> root_;

        // ---------------- 基本操作 ----------------

        const Token &here() const { return words_[pos_]; }

        const Token &look(int k) const
        {
            long idx = (long)pos_ + k;
            if (idx < 0)
                idx = 0;
            if (idx >= (long)words_.size())
                idx = (long)words_.size() - 1;
            return words_[(size_t)idx];
        }

        // 检查当前位置的Token的code是否为变量中的code
        bool at(const char *code) const { return here().code == code; }

        bool finished() const { return here().code == "EOF"; }

        // 检查是否为两个code中其中一个
        bool oneOf(const char *a, const char *b) const { return at(a) || at(b); }

        // 取走当前单词并写进结果；不越过文件结束符
        void shift()
        {
            if (finished())
                return;
            if (quiet_ == 0)
                out_ << here().code << ' ' << here().text << '\n';
            pos_++;
        }

        // 输出一个语法成分名字
        void note(const char *name)
        {
            if (quiet_ == 0)
                out_ << '<' << name << ">\n";
        }

        // 报错：试探期间不报，同一行只报一次
        void complain(int lineNo, char type)
        {
            if (quiet_ > 0)
                return;
            sink_.put(lineNo, type);
        }

        // 缺失终结符对应的错误类别码；没有规定的返回 0
        static char missCode(const char *code)
        {
            std::string c(code);
            if (c == "SEMICN")
                return 'i';
            if (c == "RPARENT")
                return 'j';
            if (c == "RBRACK")
                return 'k';
            return 0;
        }

        // 报错时用前一个单词的行号
        int prevLine() const
        {
            return pos_ > 0 ? words_[pos_ - 1].line : words_[0].line;
        }

        // 期待某个终结符：在就取走；不在则按类别码报错，并且不前进
        void want(const char *code)
        {
            if (at(code))
            {
                shift();
                return;
            }
            char type = missCode(code);
            if (type != 0)
                complain(prevLine(), type);
        }

        bool startsExp() const
        {
            return at("LPARENT") || at("IDENFR") || at("INTCON") || at("CHARCON") ||
                   at("PLUS") || at("MINU") || at("NOT");
        }

        bool startsDecl() const
        {
            return at("CONSTTK") || at("INTTK") || at("CHARTK") || at("STATICTK");
        }

        bool startsStmt() const
        {
            return at("LBRACE") || at("IFTK") || at("WHILETK") || at("SWITCHTK") ||
                   at("BREAKTK") || at("CONTINUETK") || at("RETURNTK") ||
                   at("PRINTFTK") || at("SEMICN") || startsExp();
        }

        IdentInfo parse_ident()
        {
            IdentInfo info;
            info.line = here().line;
            if (at("IDENFR"))
            {
                info.name = here().text;
                info.line = here().line;
                shift();
            }
            return info;
        }

        ast::BaseType parse_btype()
        {
            if (at("INTTK"))
            {
                shift();
                return ast::BaseType::Int;
            }
            if (at("CHARTK"))
            {
                shift();
                return ast::BaseType::Char;
            }
            return ast::BaseType::Int;
        }

        // ---------------- 编译单元与声明 ----------------

        // CompUnit -> {Decl} {FuncDef} MainFuncDef
        std::unique_ptr<ast::CompUnit> parse_comp_unit()
        {
            auto unit = std::make_unique<ast::CompUnit>();
            while (!finished())
            {
                size_t before = pos_;
                if (at("INTTK") && look(1).code == "MAINTK")
                {
                    ast::CompUnitItem item;
                    item.func = parse_main_func();
                    unit->items.push_back(std::move(item));
                }
                else if ((at("VOIDTK") || at("INTTK") || at("CHARTK")) &&
                         look(1).code == "IDENFR" && look(2).code == "LPARENT")
                {
                    ast::CompUnitItem item;
                    item.func = parse_func_def();
                    unit->items.push_back(std::move(item));
                }
                else if (startsDecl())
                {
                    ast::CompUnitItem item;
                    item.decl = parse_decl();
                    unit->items.push_back(std::move(item));
                }
                else
                {
                    pos_++;
                }
                if (pos_ == before)
                    pos_++;
            }
            note("CompUnit");
            return unit;
        }

        // Decl -> ConstDecl | VarDecl      （<Decl> 不输出）
        ast::DeclPtr parse_decl()
        {
            if (at("CONSTTK"))
                return parse_const_decl();
            return parse_var_decl();
        }

        // ConstDecl -> 'const' BType ConstDef {',' ConstDef} ';'
        std::unique_ptr<ast::ConstDecl> parse_const_decl()
        {
            auto node = std::make_unique<ast::ConstDecl>(here().line);
            shift(); // const
            node->type = parse_btype();
            node->defs.push_back(parse_const_def());
            while (at("COMMA"))
            {
                shift();
                node->defs.push_back(parse_const_def());
            }
            want("SEMICN");
            note("ConstDecl");
            return node;
        }

        // ConstDef -> Ident ['[' ConstExp ']'] '=' ConstInitVal
        ast::ConstDef parse_const_def()
        {
            ast::ConstDef def;
            IdentInfo id = parse_ident();
            def.name = id.name;
            def.line = id.line;

            if (at("LBRACK"))
            {
                shift();
                def.arraySize = parse_const_exp();
                want("RBRACK");
            }
            if (at("ASSIGN"))
                shift();
            def.init = parse_const_init_val();
            note("ConstDef");
            return def;
        }

        // ConstInitVal -> ConstExp | '{' [ConstExp {',' ConstExp}] '}' | StringConst
        ast::InitValue parse_const_init_val()
        {
            ast::InitValue value;
            value.line = here().line;

            if (at("LBRACE"))
            {
                shift();
                if (!at("RBRACE"))
                {
                    value.exprs.push_back(parse_const_exp());
                    while (at("COMMA"))
                    {
                        shift();
                        value.exprs.push_back(parse_const_exp());
                    }
                }
                want("RBRACE");
            }
            else if (at("STRCON"))
            {
                value.isString = true;
                value.stringLiteral = here().text;
                shift(); // 字符串初值
            }
            else
            {
                value.exprs.push_back(parse_const_exp());
            }
            note("ConstInitVal");
            return value;
        }

        // VarDecl -> ['static'] BType VarDef {',' VarDef} ';'
        std::unique_ptr<ast::VarDecl> parse_var_decl()
        {
            auto node = std::make_unique<ast::VarDecl>(here().line);
            if (at("STATICTK"))
            {
                node->isStatic = true;
                shift();
            }
            node->type = parse_btype();
            node->defs.push_back(parse_var_def());
            while (at("COMMA"))
            {
                shift();
                node->defs.push_back(parse_var_def());
            }
            want("SEMICN");
            note("VarDecl");
            return node;
        }

        // VarDef -> Ident ['[' ConstExp ']'] | Ident ['[' ConstExp ']'] '=' InitVal
        ast::VarDef parse_var_def()
        {
            ast::VarDef def;
            IdentInfo id = parse_ident();
            def.name = id.name;
            def.line = id.line;

            if (at("LBRACK"))
            {
                shift();
                def.arraySize = parse_const_exp();
                want("RBRACK");
            }
            if (at("ASSIGN"))
            {
                shift();
                def.hasInit = true;
                def.init = parse_init_val();
            }
            note("VarDef");
            return def;
        }

        // InitVal -> Exp | '{' [Exp {',' Exp}] '}' | StringConst
        ast::InitValue parse_init_val()
        {
            ast::InitValue value;
            value.line = here().line;

            if (at("LBRACE"))
            {
                shift();
                if (!at("RBRACE"))
                {
                    value.exprs.push_back(parse_exp());
                    while (at("COMMA"))
                    {
                        shift();
                        value.exprs.push_back(parse_exp());
                    }
                }
                want("RBRACE");
            }
            else if (at("STRCON"))
            {
                value.isString = true;
                value.stringLiteral = here().text;
                shift();
            }
            else
            {
                value.exprs.push_back(parse_exp());
            }
            note("InitVal");
            return value;
        }

        // FuncDef -> FuncType Ident '(' [FuncFParams] ')' Block
        std::unique_ptr<ast::FuncDef> parse_func_def()
        {
            auto node = std::make_unique<ast::FuncDef>();
            node->returnType = parse_func_type();
            IdentInfo id = parse_ident();
            node->name = id.name;
            node->line = id.line;

            want("LPARENT");
            if (oneOf("INTTK", "CHARTK"))
                node->parameters = parse_func_f_params();
            want("RPARENT");
            node->body = parse_block();
            note("FuncDef");
            return node;
        }

        // MainFuncDef -> 'int' 'main' '(' ')' Block
        std::unique_ptr<ast::FuncDef> parse_main_func()
        {
            auto node = std::make_unique<ast::FuncDef>();
            node->isMain = true;
            node->returnType = ast::BaseType::Int;

            shift(); // int
            node->name = here().text;
            node->line = here().line;
            shift(); // main

            want("LPARENT");
            want("RPARENT");
            node->body = parse_block();
            note("MainFuncDef");
            return node;
        }

        // FuncType -> 'void' | 'int' | 'char'
        ast::BaseType parse_func_type()
        {
            ast::BaseType type = ast::BaseType::Int;
            if (at("VOIDTK"))
                type = ast::BaseType::Void;
            else if (at("CHARTK"))
                type = ast::BaseType::Char;

            shift();
            note("FuncType");
            return type;
        }

        // FuncFParams -> FuncFParam {',' FuncFParam}
        std::vector<ast::Parameter> parse_func_f_params()
        {
            std::vector<ast::Parameter> params;
            params.push_back(parse_func_f_param());
            while (at("COMMA"))
            {
                shift();
                params.push_back(parse_func_f_param());
            }
            note("FuncFParams");
            return params;
        }

        // FuncFParam -> BType Ident ['[' ']']
        ast::Parameter parse_func_f_param()
        {
            ast::Parameter param;
            param.type = parse_btype();
            IdentInfo id = parse_ident();
            param.name = id.name;
            param.line = id.line;

            if (at("LBRACK"))
            {
                shift();
                param.isArray = true;
                want("RBRACK");
            }
            note("FuncFParam");
            return param;
        }

        // Block -> '{' {BlockItem} '}'
        std::unique_ptr<ast::Block> parse_block()
        {
            auto block = std::make_unique<ast::Block>();
            want("LBRACE");
            while (!finished() && !at("RBRACE"))
            {
                size_t before = pos_;
                if (startsDecl())
                {
                    ast::BlockItem item;
                    item.decl = parse_decl();
                    block->items.push_back(std::move(item));
                }
                else if (startsStmt())
                {
                    ast::BlockItem item;
                    item.stmt = parse_stmt();
                    block->items.push_back(std::move(item));
                }
                else
                {
                    pos_++; // 跳过无法识别的单词，继续分析
                }
                if (pos_ == before)
                    pos_++;
            }
            block->endLine = at("RBRACE") ? here().line : prevLine();
            want("RBRACE");
            note("Block");
            return block;
        }

        // Stmt 的各个候选式
        ast::StmtPtr parse_stmt()
        {
            ast::StmtPtr result;

            if (at("LBRACE"))
            {
                auto stmt = std::make_unique<ast::BlockStmt>(here().line);
                stmt->block = parse_block();
                result = std::move(stmt);
            }
            else if (at("IFTK"))
            {
                result = parse_if_stmt();
            }
            else if (at("WHILETK"))
            {
                result = parse_while_stmt();
            }
            else if (at("SWITCHTK"))
            {
                result = parse_switch_stmt();
            }
            else if (oneOf("BREAKTK", "CONTINUETK"))
            {
                const bool isBreak = at("BREAKTK");
                const int line = here().line;
                shift();
                want("SEMICN");
                if (isBreak)
                    result = std::make_unique<ast::BreakStmt>(line);
                else
                    result = std::make_unique<ast::ContinueStmt>(line);
            }
            else if (at("RETURNTK"))
            {
                auto stmt = std::make_unique<ast::ReturnStmt>(here().line);
                shift();
                if (startsExp())
                    stmt->value = parse_exp();
                want("SEMICN");
                result = std::move(stmt);
            }
            else if (at("PRINTFTK"))
            {
                result = parse_printf_stmt();
            }
            else if (at("SEMICN"))
            {
                auto stmt = std::make_unique<ast::ExprStmt>(here().line);
                shift(); // 空语句 [Exp] ';' 中 Exp 为空
                result = std::move(stmt);
            }
            else
            {
                result = parse_assign_or_exp(); // LVal '=' Exp ';' 或 [Exp] ';'
            }
            note("Stmt");
            return result;
        }

        // 'if' '(' Cond ')' Stmt ['else' Stmt]
        ast::StmtPtr parse_if_stmt()
        {
            auto stmt = std::make_unique<ast::IfStmt>(here().line);
            shift();
            want("LPARENT");
            stmt->condition = parse_cond();
            want("RPARENT");
            stmt->thenBranch = parse_stmt();
            if (at("ELSETK"))
            {
                shift();
                stmt->elseBranch = parse_stmt();
            }
            return stmt;
        }

        // 'while' '(' Cond ')' Stmt
        ast::StmtPtr parse_while_stmt()
        {
            auto stmt = std::make_unique<ast::WhileStmt>(here().line);
            shift(); // while
            want("LPARENT");
            stmt->condition = parse_cond();
            want("RPARENT");
            stmt->body = parse_stmt();
            return stmt;
        }

        // 'switch' '(' Exp ')' '{' {CaseStmt} '}'
        ast::StmtPtr parse_switch_stmt()
        {
            auto stmt = std::make_unique<ast::SwitchStmt>(here().line);
            shift(); // switch
            want("LPARENT");
            stmt->selector = parse_exp();
            want("RPARENT");
            want("LBRACE");
            while (oneOf("CASETK", "DEFAULTTK"))
                stmt->cases.push_back(parse_case_stmt());
            want("RBRACE");
            return stmt;
        }

        // CaseStmt -> 'case' Number ':' {Stmt} | 'default' ':' {Stmt}
        ast::CaseClause parse_case_stmt()
        {
            ast::CaseClause clause;
            clause.line = here().line;

            if (at("CASETK"))
            {
                shift();
                ast::ExprPtr number = parse_number();
                const auto *literal = static_cast<const ast::NumberExpr *>(number.get());
                clause.value = literal->value;
                clause.isChar = literal->isChar;
            }
            else
            {
                clause.isDefault = true;
                shift(); // default
            }
            want("COLON");
            while (!finished() && !at("RBRACE") &&
                   !oneOf("CASETK", "DEFAULTTK"))
            {
                size_t before = pos_;
                if (startsDecl())
                {
                    ast::BlockItem item;
                    item.decl = parse_decl();
                    clause.body.push_back(std::move(item));
                }
                else if (startsStmt())
                {
                    ast::BlockItem item;
                    item.stmt = parse_stmt();
                    clause.body.push_back(std::move(item));
                }
                else
                {
                    pos_++; // 跳过无法识别的单词，继续分析
                }
                if (pos_ == before)
                    pos_++;
            }
            note("CaseStmt");
            return clause;
        }

        // 'printf' '(' StringConst {',' Exp} ')' ';'
        ast::StmtPtr parse_printf_stmt()
        {
            auto stmt = std::make_unique<ast::PrintfStmt>(here().line);
            shift(); // printf
            want("LPARENT");
            if (at("STRCON"))
            {
                stmt->format = here().text;
                shift(); // StringConst
            }
            while (at("COMMA"))
            {
                shift();
                stmt->arguments.push_back(parse_exp());
            }
            want("RPARENT");
            want("SEMICN");
            return stmt;
        }

        // LVal '=' Exp ';' | [Exp] ';'
        // 这两个候选式开头都是 Ident，先按 LVal 试探一次，看后面是不是 '='
        ast::StmtPtr parse_assign_or_exp()
        {
            const int line = here().line;
            size_t back = pos_;
            bool isAssign = false;
            if (at("IDENFR"))
            {
                quiet_++;
                ast::ExprPtr probe = parse_lval();
                (void)probe;
                isAssign = at("ASSIGN");
                quiet_--;
            }
            pos_ = back; // 无论哪条路都退回来重新走一遍

            if (isAssign)
            {
                auto stmt = std::make_unique<ast::AssignStmt>(line);
                stmt->lhs = parse_lval();
                stmt->line = stmt->lhs ? stmt->lhs->line : line;
                if (at("ASSIGN"))
                    shift();
                stmt->rhs = parse_exp();
                want("SEMICN");
                return stmt;
            }

            auto stmt = std::make_unique<ast::ExprStmt>(line);
            if (startsExp())
            {
                stmt->expr = parse_exp();
                if (stmt->expr)
                    stmt->line = stmt->expr->line;
            }
            want("SEMICN");
            return stmt;
        }

        // Exp -> AddExp
        ast::ExprPtr parse_exp()
        {
            ast::ExprPtr expr = parse_add_exp();
            note("Exp");
            return expr;
        }

        // Cond -> LOrExp
        ast::ExprPtr parse_cond()
        {
            ast::ExprPtr expr = parse_lor_exp();
            note("Cond");
            return expr;
        }

        // ConstExp -> AddExp
        ast::ExprPtr parse_const_exp()
        {
            ast::ExprPtr expr = parse_add_exp();
            note("ConstExp");
            return expr;
        }

        // LVal -> Ident ['[' Exp ']']
        ast::ExprPtr parse_lval()
        {
            IdentInfo id = parse_ident();
            auto expr = std::make_unique<ast::VariableExpr>(id.name, id.line);
            if (at("LBRACK"))
            {
                shift();
                expr->index = parse_exp();
                want("RBRACK");
            }
            note("LVal");
            return expr;
        }

        // PrimaryExp -> '(' Exp ')' | LVal | Number
        ast::ExprPtr parse_primary_exp()
        {
            ast::ExprPtr expr;
            if (at("LPARENT"))
            {
                shift();
                expr = parse_exp();
                want("RPARENT");
            }
            else if (at("IDENFR"))
            {
                expr = parse_lval();
            }
            else
            {
                expr = parse_number();
            }
            note("PrimaryExp");
            return expr;
        }

        // Number -> IntConst | CharConst
        ast::ExprPtr parse_number()
        {
            const int line = here().line;
            auto expr = std::make_unique<ast::NumberExpr>(line, 0, false);
            if (oneOf("INTCON", "CHARCON"))
            {
                expr->isChar = at("CHARCON");
                expr->value = expr->isChar ? decodeCharLiteral(here().text)
                                           : decodeIntLiteral(here().text);
                shift();
            }
            note("Number");
            return expr;
        }

        // UnaryExp -> PrimaryExp | Ident '(' [FuncRParams] ')' | UnaryOp UnaryExp
        //           | '(' BType ')' UnaryExp
        ast::ExprPtr parse_unary_exp()
        {
            ast::ExprPtr expr;

            if (oneOf("PLUS", "MINU") || at("NOT"))
            {
                const int line = here().line;
                ast::UnaryOperator op = parse_unary_op();
                ast::ExprPtr operand = parse_unary_exp();
                expr = std::make_unique<ast::UnaryExpr>(op, line, std::move(operand));
            }
            else if (at("LPARENT") && isBType(look(1).code) &&
                     look(2).code == "RPARENT")
            {
                const int line = here().line;
                shift(); // '('
                ast::BaseType target = parse_btype();
                want("RPARENT");
                ast::ExprPtr operand = parse_unary_exp();
                expr = std::make_unique<ast::CastExpr>(target, line, std::move(operand));
            }
            else if (at("IDENFR") && look(1).code == "LPARENT")
            {
                IdentInfo id = parse_ident();
                shift(); // '('
                std::vector<ast::ExprPtr> arguments;
                if (startsExp())
                    arguments = parse_func_r_params();
                want("RPARENT");
                auto call = std::make_unique<ast::CallExpr>(id.name, id.line);
                call->arguments = std::move(arguments);
                expr = std::move(call);
            }
            else
            {
                expr = parse_primary_exp();
            }
            note("UnaryExp");
            return expr;
        }

        static bool isBType(const std::string &code)
        {
            return code == "INTTK" || code == "CHARTK";
        }

        // UnaryOp -> '+' | '-' | '!'
        ast::UnaryOperator parse_unary_op()
        {
            ast::UnaryOperator op = ast::UnaryOperator::Not;
            if (at("PLUS"))
                op = ast::UnaryOperator::Plus;
            else if (at("MINU"))
                op = ast::UnaryOperator::Minus;

            shift();
            note("UnaryOp");
            return op;
        }

        // FuncRParams -> Exp {',' Exp}
        std::vector<ast::ExprPtr> parse_func_r_params()
        {
            std::vector<ast::ExprPtr> args;
            args.push_back(parse_exp());
            while (at("COMMA"))
            {
                shift();
                args.push_back(parse_exp());
            }
            note("FuncRParams");
            return args;
        }

        // MulExp -> UnaryExp | MulExp ('*' | '/' | '%') UnaryExp
        ast::ExprPtr parse_mul_exp()
        {
            ast::ExprPtr left = parse_unary_exp();
            note("MulExp");
            while (at("MULT") || at("DIV") || at("MOD"))
            {
                ast::BinaryOperator op = ast::BinaryOperator::Mul;
                if (at("DIV"))
                    op = ast::BinaryOperator::Div;
                else if (at("MOD"))
                    op = ast::BinaryOperator::Mod;

                const int line = here().line;
                shift();
                ast::ExprPtr right = parse_unary_exp();
                left = std::make_unique<ast::BinaryExpr>(op, line, std::move(left),
                                                        std::move(right));
                note("MulExp");
            }
            return left;
        }

        // AddExp -> MulExp | AddExp ('+' | '-') MulExp
        ast::ExprPtr parse_add_exp()
        {
            ast::ExprPtr left = parse_mul_exp();
            note("AddExp");
            while (oneOf("PLUS", "MINU"))
            {
                const ast::BinaryOperator op = at("PLUS") ? ast::BinaryOperator::Add
                                                          : ast::BinaryOperator::Sub;
                const int line = here().line;
                shift();
                ast::ExprPtr right = parse_mul_exp();
                left = std::make_unique<ast::BinaryExpr>(op, line, std::move(left),
                                                        std::move(right));
                note("AddExp");
            }
            return left;
        }

        // RelExp -> AddExp | RelExp ('<' | '>' | '<=' | '>=') AddExp
        ast::ExprPtr parse_rel_exp()
        {
            ast::ExprPtr left = parse_add_exp();
            note("RelExp");
            while (at("LSS") || at("GRE") || at("LEQ") || at("GEQ"))
            {
                ast::BinaryOperator op = ast::BinaryOperator::Less;
                if (at("GRE"))
                    op = ast::BinaryOperator::Greater;
                else if (at("LEQ"))
                    op = ast::BinaryOperator::LessEqual;
                else if (at("GEQ"))
                    op = ast::BinaryOperator::GreaterEqual;

                const int line = here().line;
                shift();
                ast::ExprPtr right = parse_add_exp();
                left = std::make_unique<ast::BinaryExpr>(op, line, std::move(left),
                                                        std::move(right));
                note("RelExp");
            }
            return left;
        }

        // EqExp -> RelExp | EqExp ('==' | '!=') RelExp
        ast::ExprPtr parse_eq_exp()
        {
            ast::ExprPtr left = parse_rel_exp();
            note("EqExp");
            while (oneOf("EQL", "NEQ"))
            {
                const ast::BinaryOperator op = at("EQL") ? ast::BinaryOperator::Equal
                                                          : ast::BinaryOperator::NotEqual;
                const int line = here().line;
                shift();
                ast::ExprPtr right = parse_rel_exp();
                left = std::make_unique<ast::BinaryExpr>(op, line, std::move(left),
                                                        std::move(right));
                note("EqExp");
            }
            return left;
        }

        // LAndExp -> EqExp | LAndExp '&&' EqExp
        ast::ExprPtr parse_land_exp()
        {
            ast::ExprPtr left = parse_eq_exp();
            note("LAndExp");
            while (at("AND"))
            {
                const int line = here().line;
                shift();
                ast::ExprPtr right = parse_eq_exp();
                left = std::make_unique<ast::BinaryExpr>(
                    ast::BinaryOperator::LogicalAnd, line, std::move(left),
                    std::move(right));
                note("LAndExp");
            }
            return left;
        }

        // LOrExp -> LAndExp | LOrExp '||' LAndExp
        ast::ExprPtr parse_lor_exp()
        {
            ast::ExprPtr left = parse_land_exp();
            note("LOrExp");
            while (at("OR"))
            {
                const int line = here().line;
                shift();
                ast::ExprPtr right = parse_land_exp();
                left = std::make_unique<ast::BinaryExpr>(
                    ast::BinaryOperator::LogicalOr, line, std::move(left),
                    std::move(right));
                note("LOrExp");
            }
            return left;
        }
    };

    // ------------------------------------------------------------
    // 对外接口
    // ------------------------------------------------------------
    Parser::Parser(const std::vector<Token> &tokens, ErrorSink &errors)
        : impl_(new Impl(tokens, errors))
    {
    }

    Parser::~Parser() = default;

    Parser::Parser(Parser &&) noexcept = default;
    Parser &Parser::operator=(Parser &&) noexcept = default;

    std::string Parser::parse()
    {
        return impl_->run();
    }

    const ast::CompUnit &Parser::compUnit() const
    {
        return impl_->compUnit();
    }

} // namespace compiler

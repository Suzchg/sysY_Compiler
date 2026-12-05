#include "compiler/semantic/semantic_analyzer.h"

#include <cstddef>
#include <set>
#include <string>
#include <vector>

namespace compiler
{
    namespace
    {
        // 提取 printf 格式串中的 %d/%c/%s；%% 和反斜杠转义跳过
        std::vector<char> formatSpecifiers(const std::string &literal)
        {
            std::vector<char> specs;
            if (literal.size() < 2)
                return specs;

            // 跳过两端引号
            for (size_t i = 1; i + 1 < literal.size(); i++)
            {
                const char c = literal[i];
                if (c == '\\')
                {
                    i++; // 跳过转义字符
                    continue;
                }
                if (c != '%')
                    continue;

                const char next = literal[i + 1];
                if (next == '%')
                {
                    i++;
                    continue;
                }
                if (next == 'd' || next == 'c' || next == 's')
                {
                    specs.push_back(next);
                    i++;
                }
            }
            return specs;
        }
    } // namespace

    SemanticAnalyzer::SemanticAnalyzer(ErrorSink &errors)
        : errors_(errors)
    {
    }

    void SemanticAnalyzer::report(int line, char code)
    {
        errors_.put(line, code);
    }

    // 顶层入口：按源码顺序分析每个全局声明/函数定义
    void SemanticAnalyzer::analyze(const ast::CompUnit &unit)
    {
        for (const ast::CompUnitItem &item : unit.items)
        {
            if (item.decl)
                analyzeDecl(*item.decl);
            else if (item.func)
                analyzeFunc(*item.func);
        }
    }

    // ---------------- 声明 ----------------

    // 分析一条声明：查重、登记符号、分析初值
    void SemanticAnalyzer::analyzeDecl(const ast::Decl &decl)
    {
        const bool isConst = (decl.kind == ast::Decl::Kind::Const);

        if (isConst)
        {
            //对一个constDecl中的多个constDef进行直接遍历分析
            const auto &node = static_cast<const ast::ConstDecl &>(decl);

            for (const ast::ConstDef &def : node.defs)
            {
                // 1.重名只查当前作用域
                const bool duplicate =
                    !def.name.empty() && symbols_.currentScopeContains(def.name);
                if (duplicate)
                    report(def.line, 'b');
                // 2. 检查数组长度类型
                checkArraySize(def.arraySize.get());
                // 3. 不重名就登记进符号表
                if (!duplicate && !def.name.empty())
                {
                    SymbolInfo symbol;
                    symbol.name = def.name;
                    symbol.line = def.line;
                    symbol.kind = def.arraySize ? SymbolKind::Array
                                                : SymbolKind::Variable;
                    symbol.type = node.type;
                    symbol.isConst = true;
                    symbol.isArray = (def.arraySize != nullptr);
                    symbols_.declare(symbol);
                }

                // 4.即使重名，初值中的表达式也要分析
                analyzeInit(def.init);
            }
            return;
        }

        const auto &node = static_cast<const ast::VarDecl &>(decl);

        for (const ast::VarDef &def : node.defs)
        {
            const bool duplicate =
                !def.name.empty() && symbols_.currentScopeContains(def.name);
            if (duplicate)
                report(def.line, 'b');

            checkArraySize(def.arraySize.get());

            if (!duplicate && !def.name.empty())
            {
                SymbolInfo symbol;
                symbol.name = def.name;
                symbol.line = def.line;
                symbol.kind = def.arraySize ? SymbolKind::Array
                                            : SymbolKind::Variable;
                symbol.type = node.type;
                symbol.isConst = false;
                symbol.isStatic = node.isStatic;
                symbol.isArray = (def.arraySize != nullptr);
                symbols_.declare(symbol);
            }

            analyzeInit(def.init);
        }
    }

    // 分析初值中的表达式；初值本身不做类型匹配检查
    void SemanticAnalyzer::analyzeInit(const ast::InitValue &init)
    {
        for (const ast::ExprPtr &expr : init.exprs)
        {
            if (expr)
                analyzeExpr(*expr);
        }
    }

    // 数组长度必须是 int；Invalid 表示前面已经报过错，不重复报
    void SemanticAnalyzer::checkArraySize(const ast::Expr *size)
    {
        if (!size)
            return;

        const ValueKind kind = analyzeExpr(*size);

        if (kind != ValueKind::Invalid && kind != ValueKind::Int)
            report(size->line, 'e');
    }

    // ---------------- 函数 ----------------

    // 分析函数：登记函数名 -> 开作用域 -> 登记参数 -> 分析函数体
    void SemanticAnalyzer::analyzeFunc(const ast::FuncDef &func)
    {
        SymbolInfo function;
        function.name = func.name;
        function.line = func.line;
        function.kind = SymbolKind::Function;
        function.type = func.returnType;
        for (const ast::Parameter &param : func.parameters)
            function.parameters.push_back(ParameterInfo{param.type, param.isArray});

        // main 是保留字，不登记也不输出
        if (!func.isMain && !func.name.empty())
        {
            if (symbols_.currentScopeContains(func.name))
                report(func.line, 'b');
            else
                symbols_.declare(function);
        }

        // 参数和函数体顶层局部变量共用一个作用域
        symbols_.enterScope();

        for (const ast::Parameter &param : func.parameters)
        {
            if (param.name.empty())
                continue;

            SymbolInfo symbol;
            symbol.name = param.name;
            symbol.line = param.line;
            symbol.kind = param.isArray ? SymbolKind::Array : SymbolKind::Variable;
            symbol.type = param.type;
            symbol.isArray = param.isArray;

            if (!symbols_.declare(symbol))
                report(param.line, 'b');
        }

        // 保存并重置函数内的上下文
        const ast::BaseType savedReturnType = currentReturnType_;
        const int savedLoopDepth = loopDepth_;
        const int savedSwitchDepth = switchDepth_;

        currentReturnType_ = func.returnType;
        loopDepth_ = 0;
        switchDepth_ = 0;

        if (func.body)
        {
            // 函数体不额外开作用域
            analyzeBlockContents(*func.body);

            if (currentReturnType_ != ast::BaseType::Void)
                checkFinalReturn(*func.body);
        }

        currentReturnType_ = savedReturnType;
        loopDepth_ = savedLoopDepth;
        switchDepth_ = savedSwitchDepth;
        symbols_.leaveScope();
    }

    // 非 void 函数：函数体最后一项必须是带值的 return
    void SemanticAnalyzer::checkFinalReturn(const ast::Block &body)
    {
        bool endsWithValueReturn = false;

        if (!body.items.empty())
        {
            const ast::BlockItem &last = body.items.back();

            if (last.stmt && last.stmt->kind == ast::Stmt::Kind::Return)
            {
                const auto &ret = static_cast<const ast::ReturnStmt &>(*last.stmt);
                endsWithValueReturn = (ret.value != nullptr);
            }
        }

        if (!endsWithValueReturn)
            report(body.endLine, 'g');
    }

    // ---------------- 块 ----------------

    // 普通语句块：进出作用域
    void SemanticAnalyzer::analyzeBlock(const ast::Block &block)
    {
        symbols_.enterScope();
        analyzeBlockContents(block);
        symbols_.leaveScope();
    }

    // 使用当前作用域分析块内各项（函数体用这个版本）
    void SemanticAnalyzer::analyzeBlockContents(const ast::Block &block)
    {
        for (const ast::BlockItem &item : block.items)
            analyzeBlockItem(item);
    }

    void SemanticAnalyzer::analyzeBlockItem(const ast::BlockItem &item)
    {
        if (item.decl)
            analyzeDecl(*item.decl);
        else if (item.stmt)
            analyzeStmt(*item.stmt);
    }

    // ---------------- 语句 ----------------

    void SemanticAnalyzer::analyzeStmt(const ast::Stmt &stmt)
    {
        switch (stmt.kind)
        {
        // 赋值：左值先查 const，再比较两边类型
        case ast::Stmt::Kind::Assign:
        {
            const auto &node = static_cast<const ast::AssignStmt &>(stmt);

            const ValueKind lhsKind =
                node.lhs ? analyzeExpr(*node.lhs) : ValueKind::Invalid;

            if (node.lhs)
                checkConstAssign(*node.lhs);

            const ValueKind rhsKind =
                node.rhs ? analyzeExpr(*node.rhs) : ValueKind::Invalid;

            // 两边都必须是标量且类型相同；Invalid 不连锁报错
            if (lhsKind != ValueKind::Invalid && rhsKind != ValueKind::Invalid &&
                (!isScalar(lhsKind) || !isScalar(rhsKind) ||
                 lhsKind != rhsKind))
                report(node.line, 'e');
            return;
        }

        case ast::Stmt::Kind::Expr:
        {
            const auto &node = static_cast<const ast::ExprStmt &>(stmt);
            if (node.expr)
                analyzeExpr(*node.expr);
            return;
        }

        // 块语句开新作用域
        case ast::Stmt::Kind::Block:
        {
            const auto &node = static_cast<const ast::BlockStmt &>(stmt);
            if (node.block)
                analyzeBlock(*node.block);
            return;
        }

        // if 条件不能是数组/void
        case ast::Stmt::Kind::If:
        {
            const auto &node = static_cast<const ast::IfStmt &>(stmt);
            if (node.condition)
            {
                const ValueKind kind = analyzeExpr(*node.condition);
                if (isNonScalar(kind))
                    report(node.condition->line, 'e');
            }
            if (node.thenBranch)
                analyzeStmt(*node.thenBranch);
            if (node.elseBranch)
                analyzeStmt(*node.elseBranch);
            return;
        }

        // while 条件不能是数组/void；循环体内允许 break/continue
        case ast::Stmt::Kind::While:
        {
            const auto &node = static_cast<const ast::WhileStmt &>(stmt);
            if (node.condition)
            {
                const ValueKind kind = analyzeExpr(*node.condition);
                if (isNonScalar(kind))
                    report(node.condition->line, 'e');
            }

            loopDepth_++;
            if (node.body)
                analyzeStmt(*node.body);
            loopDepth_--;
            return;
        }

        // switch：case 不重复、最多一个 default，case 体不开新作用域
        case ast::Stmt::Kind::Switch:
        {
            const auto &node = static_cast<const ast::SwitchStmt &>(stmt);

            ValueKind selectorKind = ValueKind::Invalid;
            if (node.selector)
            {
                selectorKind = analyzeExpr(*node.selector);
                if (isNonScalar(selectorKind))
                    report(node.selector->line, 'e');
            }

            switchDepth_++;

            std::set<long long> caseValues;
            bool hasDefault = false;

            for (const ast::CaseClause &clause : node.cases)
            {
                if (clause.isDefault)
                {
                    if (hasDefault)
                        report(clause.line, 'n');
                    hasDefault = true;
                }
                else
                {
                    // 值已存在说明 case 重复
                    if (!caseValues.insert(clause.value).second)
                        report(clause.line, 'n');

                    // case 常量类型必须与 switch 表达式一致
                    const ValueKind caseKind =
                        clause.isChar ? ValueKind::Char : ValueKind::Int;
                    if (isScalar(selectorKind) && caseKind != selectorKind)
                        report(clause.line, 'e');
                }

                for (const ast::BlockItem &item : clause.body)
                    analyzeBlockItem(item);
            }

            switchDepth_--;
            return;
        }

        // break 只能在循环或 switch 中
        case ast::Stmt::Kind::Break:
            if (loopDepth_ == 0 && switchDepth_ == 0)
                report(stmt.line, 'm');
            return;

        // continue 只能在循环中
        case ast::Stmt::Kind::Continue:
            if (loopDepth_ == 0)
                report(stmt.line, 'm');
            return;

        // return：检查是否带值、值类型是否匹配
        case ast::Stmt::Kind::Return:
        {
            const auto &node = static_cast<const ast::ReturnStmt &>(stmt);

            if (currentReturnType_ == ast::BaseType::Void)
            {
                if (node.value)
                {
                    analyzeExpr(*node.value);
                    report(node.line, 'f');
                }
                return;
            }

            if (!node.value)
            {
                report(node.line, 'e');
                return;
            }

            const ValueKind kind = analyzeExpr(*node.value);
            if (kind != ValueKind::Invalid &&
                kind != scalarKind(currentReturnType_))
                report(node.line, 'e');
            return;
        }

        // printf：格式符个数 / 类型要与实参匹配
        case ast::Stmt::Kind::Printf:
        {
            const auto &node = static_cast<const ast::PrintfStmt &>(stmt);
            const std::vector<char> specs = formatSpecifiers(node.format);

            if (specs.size() != node.arguments.size())
                report(node.line, 'l');

            bool reportedType = false;

            for (size_t i = 0; i < node.arguments.size(); i++)
            {
                const ast::ExprPtr &argument = node.arguments[i];
                if (!argument)
                    continue;

                const ValueKind kind = analyzeExpr(*argument);

                if (kind == ValueKind::Invalid)
                    continue;
                if (i >= specs.size())
                    continue;

                ValueKind expected = ValueKind::Invalid;
                if (specs[i] == 'd')
                    expected = ValueKind::Int;
                else if (specs[i] == 'c')
                    expected = ValueKind::Char;
                else
                    expected = ValueKind::CharArray;

                // 同一个 printf 只报一次类型错误
                if (kind != expected && !reportedType)
                {
                    report(node.line, 'e');
                    reportedType = true;
                }
            }
            return;
        }
        }
    }

    // ---------------- 表达式 ----------------

    // 返回表达式的类型；Invalid 用来阻止级联报错
    SemanticAnalyzer::ValueKind SemanticAnalyzer::analyzeExpr(const ast::Expr &expr)
    {
        switch (expr.kind)
        {
        case ast::Expr::Kind::Number:
        {
            const auto &node = static_cast<const ast::NumberExpr &>(expr);
            return node.isChar ? ValueKind::Char : ValueKind::Int;
        }

        case ast::Expr::Kind::Variable:
            return analyzeVariable(static_cast<const ast::VariableExpr &>(expr));

        case ast::Expr::Kind::Call:
            return analyzeCall(static_cast<const ast::CallExpr &>(expr));

        // 一元运算：先算子节点，再按运算符定类型
        case ast::Expr::Kind::Unary:
        {
            const auto &node = static_cast<const ast::UnaryExpr &>(expr);
            const ValueKind kind =
                node.operand ? analyzeExpr(*node.operand) : ValueKind::Invalid;

            // 逻辑非结果是 int，操作数可以是 int 或 char
            if (node.op == ast::UnaryOperator::Not)
            {
                if (isNonScalar(kind))
                    report(node.line, 'e');
                return ValueKind::Int;
            }

            if (kind == ValueKind::Invalid)
                return ValueKind::Invalid;
            if (!isScalar(kind))
            {
                report(node.line, 'e');
                return ValueKind::Int;
            }

            return kind;
        }

        // 二元运算：先算两边，再按运算符合并类型
        case ast::Expr::Kind::Binary:
        {
            const auto &node = static_cast<const ast::BinaryExpr &>(expr);

            const ValueKind lhs =
                node.lhs ? analyzeExpr(*node.lhs) : ValueKind::Invalid;
            const ValueKind rhs =
                node.rhs ? analyzeExpr(*node.rhs) : ValueKind::Invalid;

            if (lhs == ValueKind::Invalid || rhs == ValueKind::Invalid)
                return ValueKind::Invalid;

            // 逻辑运算允许 int/char 混用，结果恒为 int
            if (node.op == ast::BinaryOperator::LogicalAnd ||
                node.op == ast::BinaryOperator::LogicalOr)
            {
                if (isNonScalar(lhs) || isNonScalar(rhs))
                    report(node.line, 'e');
                return ValueKind::Int;
            }

            // 其它运算要求两边同为标量且类型相同
            if (!isScalar(lhs) || !isScalar(rhs) || lhs != rhs)
            {
                report(node.line, 'e');
                return ValueKind::Int;
            }

            // 比较结果为 int，算术结果保留操作数类型
            switch (node.op)
            {
            case ast::BinaryOperator::Less:
            case ast::BinaryOperator::Greater:
            case ast::BinaryOperator::LessEqual:
            case ast::BinaryOperator::GreaterEqual:
            case ast::BinaryOperator::Equal:
            case ast::BinaryOperator::NotEqual:
                return ValueKind::Int;
            default:
                return lhs;
            }
        }

        // 显式转换：操作数必须是标量
        case ast::Expr::Kind::Cast:
        {
            const auto &node = static_cast<const ast::CastExpr &>(expr);
            const ValueKind kind =
                node.operand ? analyzeExpr(*node.operand) : ValueKind::Invalid;

            if (kind != ValueKind::Invalid && !isScalar(kind))
                report(node.line, 'e');

            return scalarKind(node.target);
        }
        }

        return ValueKind::Invalid;
    }

    // 变量/数组元素：先查名字，再检查下标
    SemanticAnalyzer::ValueKind
    SemanticAnalyzer::analyzeVariable(const ast::VariableExpr &expr)
    {
        // 先分析下标，保证下标里的错误也能报出来
        ValueKind indexKind = ValueKind::Invalid;
        if (expr.index)
            indexKind = analyzeExpr(*expr.index);

        const SymbolInfo *symbol =
            expr.name.empty() ? nullptr : symbols_.lookup(expr.name);
        if (!symbol)
        {
            if (!expr.name.empty())
                report(expr.line, 'c');
            return ValueKind::Invalid;
        }

        // 函数名不能当变量使用
        if (symbol->kind == SymbolKind::Function)
        {
            report(expr.line, 'e');
            return ValueKind::Invalid;
        }

        if (expr.index)
        {
            if (symbol->kind != SymbolKind::Array)
            {
                report(expr.line, 'e');
                return ValueKind::Invalid;
            }

            // 数组下标必须是 int
            if (indexKind != ValueKind::Invalid && indexKind != ValueKind::Int)
                report(expr.index->line, 'e');

            return scalarKind(symbol->type);
        }

        if (symbol->kind == SymbolKind::Array)
            return arrayKind(symbol->type);

        return scalarKind(symbol->type);
    }

    // 函数调用：先分析实参，再检查名字、个数和类型
    SemanticAnalyzer::ValueKind
    SemanticAnalyzer::analyzeCall(const ast::CallExpr &expr)
    {
        std::vector<ValueKind> arguments;
        arguments.reserve(expr.arguments.size());
        for (const ast::ExprPtr &argument : expr.arguments)
        {
            arguments.push_back(argument ? analyzeExpr(*argument)
                                         : ValueKind::Invalid);
        }

        const SymbolInfo *symbol =
            expr.callee.empty() ? nullptr : symbols_.lookup(expr.callee);
        if (!symbol)
        {
            if (!expr.callee.empty())
                report(expr.line, 'c');
            return ValueKind::Invalid;
        }

        if (symbol->kind != SymbolKind::Function)
        {
            report(expr.line, 'e');
            return ValueKind::Invalid;
        }

        // 参数个数不匹配：报 d 后不再比较类型
        if (arguments.size() != symbol->parameters.size())
        {
            report(expr.line, 'd');
            return symbol->type == ast::BaseType::Void
                       ? ValueKind::Void
                       : scalarKind(symbol->type);
        }

        for (size_t i = 0; i < arguments.size(); i++)
        {
            // 数组形参要求同元素类型的数组，标量形参要求同类型标量
            const ParameterInfo &param = symbol->parameters[i];
            const ValueKind expected =
                param.isArray ? arrayKind(param.type) : scalarKind(param.type);

            if (arguments[i] != ValueKind::Invalid && arguments[i] != expected)
            {
                report(expr.line, 'e');
                break;
            }
        }

        return symbol->type == ast::BaseType::Void ? ValueKind::Void
                                                   : scalarKind(symbol->type);
    }

    // 给常量赋值报 h
    void SemanticAnalyzer::checkConstAssign(const ast::Expr &lhs)
    {
        if (lhs.kind != ast::Expr::Kind::Variable)
            return;

        const auto &variable = static_cast<const ast::VariableExpr &>(lhs);
        if (variable.name.empty())
            return;

        const SymbolInfo *symbol = symbols_.lookup(variable.name);

        if (symbol && symbol->kind != SymbolKind::Function && symbol->isConst)
            report(variable.line, 'h');
    }

} // namespace compiler

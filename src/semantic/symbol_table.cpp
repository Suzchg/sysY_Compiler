#include "compiler/semantic/symbol_table.h"

#include <sstream>
#include <utility>

namespace compiler
{
    // 符号在 symbol.txt 中显示的类型名
    std::string SymbolInfo::typeName() const
    {
        const std::string base = (type == ast::BaseType::Char) ? "Char" : "Int";

        if (kind == SymbolKind::Function)
        {
            if (type == ast::BaseType::Void)
                return "VoidFunc";
            return base + "Func";
        }

        if (kind == SymbolKind::Array)
        {
            if (isConst)
                return "Const" + base + "Array";
            if (isStatic)
                return "Static" + base + "Array";
            return base + "Array";
        }

        if (isConst)
            return "Const" + base;
        if (isStatic)
            return "Static" + base;
        return base;
    }

    // 建表：先创建全局作用域，再登记内置函数
    SymbolTable::SymbolTable()
    {
        enterScope(); // 全局作用域，编号 1

        addBuiltin("get_int", ast::BaseType::Int, {});
        addBuiltin("get_char", ast::BaseType::Char, {});
        addBuiltin("put_int", ast::BaseType::Void,
                   {ParameterInfo{ast::BaseType::Int, false}});
        addBuiltin("put_char", ast::BaseType::Void,
                   {ParameterInfo{ast::BaseType::Char, false}});
        addBuiltin("get_string", ast::BaseType::Void,
                   {ParameterInfo{ast::BaseType::Char, true},
                    ParameterInfo{ast::BaseType::Int, false}});
        addBuiltin("put_string", ast::BaseType::Void,
                   {ParameterInfo{ast::BaseType::Char, true}});
    }

    // 内置函数单独存放，不占用普通作用域
    void SymbolTable::addBuiltin(const std::string &name, ast::BaseType type,std::vector<ParameterInfo> parameters)
    {
        SymbolInfo symbol;
        symbol.name = name;
        symbol.kind = SymbolKind::Function;
        symbol.type = type;
        symbol.parameters = std::move(parameters);
        builtins_[name] = std::move(symbol);
    }

    // 进入新作用域：编号递增，并压入活动栈
    int SymbolTable::enterScope()
    {
        Scope scope;
        scope.id = nextId_++;
        scopes_.push_back(std::move(scope));
        active_.push_back(scopes_.size() - 1);
        return scopes_.back().id;
    }

    // 退出作用域：只弹活动栈，已退出的作用域仍保留用于输出
    void SymbolTable::leaveScope()
    {
        if (active_.size() > 1)
            active_.pop_back();
    }

    // 只在当前作用域查重
    bool SymbolTable::currentScopeContains(const std::string &name) const
    {
        const Scope &scope = scopes_[active_.back()];
        return scope.symbols.find(name) != scope.symbols.end();
    }

    // 登记符号：重名返回 false；order 保留声明顺序用于输出
    bool SymbolTable::declare(const SymbolInfo &symbol)
    {
        Scope &scope = scopes_[active_.back()];
        if (scope.symbols.find(symbol.name) != scope.symbols.end())
            return false;

        scope.order.push_back(symbol.name);
        scope.symbols.emplace(symbol.name, symbol);
        return true;
    }

    // 查名字：从内层作用域往外层找，最后查内置函数
    const SymbolInfo *SymbolTable::lookup(const std::string &name) const
    {
        for (size_t i = active_.size(); i > 0; i--)
        {
            const Scope &scope = scopes_[active_[i - 1]];
            auto found = scope.symbols.find(name);
            if (found != scope.symbols.end())
                return &found->second;
        }

        auto builtin = builtins_.find(name);
        if (builtin != builtins_.end())
            return &builtin->second;
        return nullptr;
    }

    // 输出所有作用域：按创建顺序，符号按声明顺序
    std::string SymbolTable::format() const
    {
        std::ostringstream out;
        for (const Scope &scope : scopes_)
        {
            for (const std::string &name : scope.order)
            {
                auto found = scope.symbols.find(name);
                if (found == scope.symbols.end())
                    continue;
                out << scope.id << ' ' << name << ' '
                    << found->second.typeName() << '\n';
            }
        }
        return out.str();
    }

} // namespace compiler

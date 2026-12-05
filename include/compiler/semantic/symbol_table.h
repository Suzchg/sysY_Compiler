#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include "compiler/ast/ast.h"

namespace compiler
{

    enum class SymbolKind
    {
        Variable,
        Array,
        Function
    };

    struct ParameterInfo
    {
        ast::BaseType type = ast::BaseType::Int;
        bool isArray = false;
    };

    struct SymbolInfo
    {
        std::string name;
        int line = 0;

        SymbolKind kind = SymbolKind::Variable;
        ast::BaseType type = ast::BaseType::Int;

        bool isConst = false;
        bool isStatic = false;
        bool isArray = false;

        // 仅函数使用
        std::vector<ParameterInfo> parameters;

        // symbol.txt 中的类型名称，例如 Int、ConstIntArray、VoidFunc。
        std::string typeName() const;
    };

    // 作用域从 1 开始单调递增：1 为全局作用域。
    // 每进入一个函数体、复合语句块或 switch 的花括号都会分配一个新编号。
    // 已离开的作用域仍然保留，最终按编号输出。
    class SymbolTable
    {
    public:
        SymbolTable();

        SymbolTable(const SymbolTable &) = delete;
        SymbolTable &operator=(const SymbolTable &) = delete;

        // 进入新作用域，返回其编号。
        int enterScope();

        // 离开当前作用域；全局作用域不会被弹出。
        void leaveScope();

        // 当前作用域是否已有同名符号。
        bool currentScopeContains(const std::string &name) const;

        // 在当前作用域登记符号。重名时不登记并返回 false。
        bool declare(const SymbolInfo &symbol);

        // 从内向外查找；找不到时回退到内置库函数。
        const SymbolInfo *lookup(const std::string &name) const;

        // 生成 symbol.txt 的内容：按作用域编号递增、作用域内按声明顺序。
        // 内置库函数不会出现在输出中。
        std::string format() const;

    private:
        struct Scope
        {
            int id = 0;
            std::unordered_map<std::string, SymbolInfo> symbols;
            std::vector<std::string> order;
        };

        void addBuiltin(const std::string &name, ast::BaseType type,
                        std::vector<ParameterInfo> parameters);

        // 所有创建过的作用域，下标为 id - 1。
        std::vector<Scope> scopes_;

        // 当前活动的作用域下标，末尾为最内层。
        std::vector<size_t> active_;

        // 内置库函数：参与查找与类型检查，但不属于任何可输出的作用域。
        std::unordered_map<std::string, SymbolInfo> builtins_;

        int nextId_ = 1;
    };

} // namespace compiler

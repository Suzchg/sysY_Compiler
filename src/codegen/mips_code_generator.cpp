// 把 AST 转为三地址 IR。ir.cpp 负责 IR 分析和优化，mips_emitter.cpp 负责生成汇编。
#include "compiler/codegen/mips_code_generator.h"
#include "compiler/codegen/ir.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "compiler/ast/ast.h"

namespace compiler
{
    namespace
    {

    constexpr int kWordSize = 4; // 一个机器字的字节数

    const char *binaryOpcode(ast::BinaryOperator op)
    {
        using O = ast::BinaryOperator;
        switch (op)
        {
        case O::Add: return "add";
        case O::Sub: return "sub";
        case O::Mul: return "mul";
        case O::Div: return "div";
        case O::Mod: return "mod";
        case O::Less: return "lt";
        case O::Greater: return "gt";
        case O::LessEqual: return "le";
        case O::GreaterEqual: return "ge";
        case O::Equal: return "eq";
        case O::NotEqual: return "ne";
        case O::LogicalAnd:
        case O::LogicalOr:
            break; // genExpr emits short-circuit branches.
        }
        throw std::logic_error("Missing binary IR opcode");
    }

    // 把 value 向上对齐到 4 的倍数（栈帧、参数块都按字对齐）。
    int align4(int value)
    {
        return (value + 3) & ~3;
    }

    // 数组元素占用的字节数：char 1 字节，int 4 字节。
    int elementSize(ast::BaseType type)
    {
        return type == ast::BaseType::Char ? 1 : 4;
    }

    // 按 32 位有符号整数回绕，模拟 MIPS 寄存器上 int 运算的自然溢出。
    long long wrapInt32(long long value)
    {
        return static_cast<int32_t>(static_cast<uint32_t>(value));
    }

    // 按无符号 8 位回绕（对 256 取模），模拟 char 的存储与运算语义。
    // C++ 的 % 对负数结果为负，这里补一次 +256 修正到 [0,255]。
    long long maskChar(long long value)
    {
        long long result = value % 256;
        if (result < 0)
            result += 256;
        return result;
    }

    // 去掉字符串字面量两端的引号并处理常见转义。
    // 返回的字节序列不额外附加 '\0'：需要终止符的地方（printf 字面量、
    // 字符数组初始化补零）由调用方负责。
    std::string decodeStringLiteral(const std::string &literal)
    {
        std::string result;
        if (literal.size() < 2)
            return result;

        size_t begin = 0;
        size_t end = literal.size();
        if (literal.front() == '"' && literal.back() == '"')
        {
            begin = 1;
            end = literal.size() - 1;
        }

        for (size_t i = begin; i < end; i++)
        {
            const char c = literal[i];
            if (c != '\\')
            {
                result.push_back(c);
                continue;
            }
            if (i + 1 >= end)
            {
                result.push_back('\\');
                break;
            }

            const char escaped = literal[++i];
            switch (escaped)
            {
            case 'n':
                result.push_back('\n');
                break;
            case 't':
                result.push_back('\t');
                break;
            case 'r':
                result.push_back('\r');
                break;
            case 'a':
                result.push_back('\a');
                break;
            case 'b':
                result.push_back('\b');
                break;
            case 'f':
                result.push_back('\f');
                break;
            case 'v':
                result.push_back('\v');
                break;
            case '0':
                result.push_back('\0');
                break;
            case '\\':
            case '\'':
            case '"':
                result.push_back(escaped);
                break;
            default:
                result.push_back(escaped);
                break;
            }
        }
        return result;
    }

    // 常量折叠的结果。valid=false 表示该表达式无法在编译期求值
    // （含普通变量、函数调用、除零、越界下标等）。
    struct ConstValue
    {
        bool valid = false;
        long long value = 0;
        bool isChar = false; // 静态类型是否为 char（决定回绕方式）
    };

    // printf 格式串拆分后的一个片段：
    //   isSpec=true  -> 一个 %d/%c/%s 格式符，后续要消费一个实参
    //   isSpec=false -> 一段普通文本，直接原样输出
    struct FormatPiece
    {
        bool isSpec = false;
        char spec = '\0';
        std::string literal;
    };

    // 把已解码的格式串拆成 “普通文本” 与 “%d/%c/%s 说明符” 交替的片段。
    // "%%" 视为普通字符 '%'；未知格式符（如 %x）也按普通 '%' 处理，
    // 后面的字符继续当普通文本。
    std::vector<FormatPiece> splitFormat(const std::string &text)
    {
        std::vector<FormatPiece> pieces;
        std::string literal;

        auto flush = [&]() {
            if (!literal.empty())
            {
                FormatPiece piece;
                piece.isSpec = false;
                piece.literal = literal;
                pieces.push_back(std::move(piece));
                literal.clear();
            }
        };

        for (size_t i = 0; i < text.size(); i++)
        {
            const char c = text[i];
            if (c != '%')
            {
                literal.push_back(c);
                continue;
            }

            if (i + 1 >= text.size())
            {
                literal.push_back('%');
                continue;
            }

            const char next = text[i + 1];
            if (next == '%')
            {
                literal.push_back('%');
                i++;
                continue;
            }
            if (next == 'd' || next == 'c' || next == 's')
            {
                flush();
                FormatPiece piece;
                piece.isSpec = true;
                piece.spec = next;
                pieces.push_back(piece);
                i++;
                continue;
            }

            literal.push_back('%');
        }
        flush();
        return pieces;
    }

    } // 匿名命名空间

    class MipsCodeGenerator::Impl
    {
    public:
        // 预先登记运行时输入输出函数，使调用表达式也能查询这些函数的返回类型。
        Impl()
        {
            addBuiltin("get_int", ast::BaseType::Int);
            addBuiltin("get_char", ast::BaseType::Char);
            addBuiltin("put_int", ast::BaseType::Void);
            addBuiltin("put_char", ast::BaseType::Void);
            addBuiltin("get_string", ast::BaseType::Void);
            addBuiltin("put_string", ast::BaseType::Void);
        }
        // 先登记所有函数签名，使调用表达式能查到后面定义的函数；随后按源码顺序处理声明和函数体。
        ir::Program lower(const ast::CompUnit &unit)
        {
            scopes_.push_back({});
            collectFunctions(unit);
            for (const auto &item : unit.items)
            {
                if (item.decl)
                    genGlobalDecl(*item.decl);
                else if (item.func)
                    genFunc(*item.func);
            }
            program_.data = data_.str();
            return std::move(program_);
        }

    private:
        struct FuncSig
        {
            ast::BaseType returnType = ast::BaseType::Int;
            std::vector<ast::Parameter> parameters;
        };

        // 一个标识符在代码生成阶段需要的全部信息。
        // 每个作用域是一张 name -> VarInfo 的表，查找时从内向外。
        struct VarInfo
        {
            bool isConst = false; // const 标量会被折叠，不分配存储
            bool isChar = false;  // 元素类型是否为 char
            bool isArray = false; // 是否为数组（含数组形参）

            // 存储在 .data 中（全局变量或函数内 static 变量）。
            bool isGlobal = false;
            std::string label; // .data 中的标签，如 __v_3_x

            // 数组形参用虚拟寄存器保存指针；普通局部数组用帧内存储。
            bool isParamArray = false;

            int reg = -1; // 普通局部标量的值或数组形参的首地址所在的虚拟寄存器。
            // 普通局部数组的首地址相对帧底的字节偏移。
            int offset = 0;
            int size = 1; // 数组元素个数；标量为 1

            long long constValue = 0;          // 常量标量的值
            std::vector<long long> constArray; // 常量数组的初值
        };

        using V = ir::Value;
        // 向当前函数的 code 末尾追加一条指令，参数顺序与 Instruction 的字段一致。
        void emit(std::string op, int d = -1, V x = {}, V y = {}, std::string text = "",
                std::vector<V> args = {})
        {
            fn_->code.push_back({std::move(op), d, x, y, std::move(text), std::move(args)});
        }
        // 每次创建一个匿名结果寄存器，并立即追加定义它的指令。返回的 V 可直接作为下一条 IR 的操作数。
        V temp(std::string op, V x = {}, V y = {}, std::string text = "")
        {
            int d = fn_->newRegister();
            emit(op, d, x, y, text);
            return V::reg(d);
        }
        // 在当前位置定义标签，供条件分支或无条件跳转引用。
        void label(const std::string &s)
        {
            emit("label", -1, {}, {}, s);
        }
        // 生成以 s 为目标的无条件跳转。
        void jump(const std::string &s)
        {
            emit("jump", -1, {}, {}, s);
        }
        // 需要 char 结果时插入 byte 指令，只保留低八位；其他类型直接沿用 v。
        V trim(V v, bool c)
        {
            return c ? temp("byte", v) : v;
        }
        // 把一个内置函数名和返回类型加入签名表，供表达式类型查询使用。
        void addBuiltin(const std::string &name, ast::BaseType returnType)
        {
            FuncSig sig;
            sig.returnType = returnType;
            functions_[name] = std::move(sig);
        }

        // 将整数转换成数据段伪指令等文本需要的十进制表示。
        static std::string number(long long value)
        {
            return std::to_string(value);
        }

        // 生成一个唯一的内部标签（分支、循环、switch 等使用）。
        std::string newLabel(const std::string &prefix)
        {
            return "__L_" + prefix + "_" + std::to_string(labelCounter_++);
        }

        // 全局变量/常量数组在 .data 中的标签。
        std::string newGlobalLabel(const std::string &name)
        {
            return "__v_" + std::to_string(labelCounter_++) + "_" + name;
        }

        // 函数内 static 变量在 .data 中的标签（与全局变量区分）。
        std::string newStaticLabel(const std::string &name)
        {
            return "__s_" + std::to_string(labelCounter_++) + "_" + name;
        }

        // printf 普通文本片段在 .data 中的标签。
        std::string newStringLabel()
        {
            return "__str_" + std::to_string(stringCounter_++);
        }

        // 在当前函数栈帧中分配 bytes 字节，返回相对 $fp 的偏移。
        //
        // $fp 指向帧的最低地址，偏移从 0 开始向上增长；每次分配前后都做
        // 4 字节对齐。注意：这里只增不减，同一函数内不同块的局部变量不会
        // 复用栈槽——实现简单，代价是栈帧偏大。
        int allocFrame(int bytes)
        {
            frameSize_ = align4(frameSize_);
            const int offset = frameSize_;
            frameSize_ += bytes;
            frameSize_ = align4(frameSize_);
            return offset;
        }

        // 从最近进入的作用域向外查找，同名局部声明会遮蔽外层声明；找不到时返回空指针。
        const VarInfo *lookupVar(const std::string &name) const
        {
            for (size_t i = scopes_.size(); i > 0; i--)
            {
                const auto &scope = scopes_[i - 1];
                auto found = scope.find(name);
                if (found != scope.end())
                    return &found->second;
            }
            return nullptr;
        }

        // 求数组长度。数组长度必须是常量表达式；这里对非法值做防御性回退，
        // 正常情况下语义分析已经保证表达式合法。
        int evalArraySize(const ast::Expr *size) const
        {
            if (!size)
                return 1;

            const ConstValue value = evalConstExpr(*size);
            if (!value.valid || value.value < 0 || value.value > 100000000)
                return 1;
            return static_cast<int>(value.value);
        }

        // 把初始化列表折叠成一个定长常量数组（用于全局/static 的 .data 输出，
        // 以及局部 const 数组的逐元素写入）。
        //
        // - 长度固定为 size，缺失的元素补 0；
        // - 字符串初始化只对 char 数组有效，按字节写入，余下补 0；
        // - 表达式无法折叠时该位置保持 0（语义分析会保证全局初值可折叠）。
        std::vector<long long> constArrayValues(const ast::InitValue &init, int size,
                                                ast::BaseType type) const
        {
            std::vector<long long> values(static_cast<size_t>(std::max(size, 0)), 0);

            if (init.isString)
            {
                if (type != ast::BaseType::Char)
                    return values;
                const std::string bytes = decodeStringLiteral(init.stringLiteral);
                const size_t count = std::min(values.size(), bytes.size());
                for (size_t i = 0; i < count; i++)
                    values[i] = static_cast<unsigned char>(bytes[i]);
                return values;
            }

            const size_t count = std::min(values.size(), init.exprs.size());
            for (size_t i = 0; i < count; i++)
            {
                if (!init.exprs[i])
                    continue;
                const ConstValue value = evalConstExpr(*init.exprs[i]);
                if (!value.valid)
                    continue;
                values[i] =
                    (type == ast::BaseType::Char) ? maskChar(value.value) : wrapInt32(value.value);
            }
            return values;
        }

        // ---------------- 类型判断 ----------------

        // 轻量静态类型查询：判断一个表达式的类型是否为 char。
        //
        // AST 本身不保存语义类型（类型信息在语义分析阶段算完就丢掉了），
        // 这里按语法结构重新推导，只用于决定"运算结果要不要 andi 0xff"
        // 这类代码生成细节，不是完整的类型检查器。
        //
        // 依据语义分析的类型规则：
        //   - 比较/逻辑运算结果恒为 int；
        //   - 其他二元运算结果与操作数同类型（语义已保证两边相同）；
        //   - 一元负号保持类型，逻辑非返回 int；
        //   - 强制转换取目标类型；
        //   - 无下标的数组名表示地址，不是 char 值。
        bool exprIsChar(const ast::Expr &expr) const
        {
            switch (expr.kind)
            {
            case ast::Expr::Kind::Number:
                // 字符字面量在 AST 中带 isChar 标记。
                return static_cast<const ast::NumberExpr &>(expr).isChar;

            case ast::Expr::Kind::Variable: {
                const auto &variable = static_cast<const ast::VariableExpr &>(expr);
                const VarInfo *info = lookupVar(variable.name);
                if (!info)
                    return false;
                if (info->isArray && !variable.index)
                    return false; // 数组本身按地址使用，类型视为指针而非 char
                return info->isChar;
            }

            case ast::Expr::Kind::Call: {
                // 查函数签名表；内置函数在构造函数中已登记。
                const auto &call = static_cast<const ast::CallExpr &>(expr);
                auto found = functions_.find(call.callee);
                return found != functions_.end() && found->second.returnType == ast::BaseType::Char;
            }

            case ast::Expr::Kind::Unary: {
                const auto &unary = static_cast<const ast::UnaryExpr &>(expr);
                if (unary.op == ast::UnaryOperator::Not)
                    return false; // 逻辑非结果恒为 int
                return unary.operand && exprIsChar(*unary.operand);
            }

            case ast::Expr::Kind::Binary: {
                const auto &binary = static_cast<const ast::BinaryExpr &>(expr);
                switch (binary.op)
                {
                case ast::BinaryOperator::LogicalAnd:
                case ast::BinaryOperator::LogicalOr:
                case ast::BinaryOperator::Less:
                case ast::BinaryOperator::Greater:
                case ast::BinaryOperator::LessEqual:
                case ast::BinaryOperator::GreaterEqual:
                case ast::BinaryOperator::Equal:
                case ast::BinaryOperator::NotEqual:
                    // 比较和逻辑运算的结果恒为 int。
                    return false;
                default:
                    // 算术运算结果类型与操作数相同；语义分析保证左右同型。
                    return binary.lhs && exprIsChar(*binary.lhs);
                }
            }

            case ast::Expr::Kind::Cast:
                return static_cast<const ast::CastExpr &>(expr).target == ast::BaseType::Char;
            }
            return false;
        }

        // 生成函数体前先收集用户函数签名，使调用点能引用后面才出现的定义。
        void collectFunctions(const ast::CompUnit &unit)
        {
            for (const ast::CompUnitItem &item : unit.items)
            {
                if (!item.func)
                    continue;
                FuncSig sig;
                sig.returnType = item.func->returnType;
                sig.parameters = item.func->parameters;
                functions_[item.func->name] = std::move(sig);
            }
        }

        // 建立一个 IR 函数，为形参依次发出 param，再生成函数体、追加默认返回并记录局部存储大小。
        void genFunc(const ast::FuncDef &func)
        {
            program_.functions.push_back({});
            fn_ = &program_.functions.back();
            fn_->name = func.name;
            fn_->isMain = func.isMain;
            frameSize_ = 0;
            currentReturnType_ = func.returnType;
            scopes_.push_back({});
            for (size_t i = 0; i < func.parameters.size(); ++i)
            {
                const auto &p = func.parameters[i];
                VarInfo info;
                info.isChar = p.type == ast::BaseType::Char;
                info.isArray = p.isArray;
                info.isParamArray = p.isArray;
                info.reg = fn_->newRegister(p.name);
                // param 记录形参序号。实参究竟来自寄存器还是调用者的栈，要到汇编阶段才确定。
                emit("param", info.reg, V::imm(i));
                if (info.isChar && !info.isArray)
                    emit("byte", info.reg, V::reg(info.reg));
                scopes_.back()[p.name] = info;
            }
            if (func.body)
                genBlockContents(*func.body);
            emit("return", -1, V::imm(0));
            fn_->localBytes = align4(frameSize_);
            scopes_.pop_back();
        }
        // 解码字符串后取首字节作无符号字符值，空串返回 0。
        static int firstStringByte(const ast::InitValue &init)
        {
            const auto bytes = decodeStringLiteral(init.stringLiteral);
            return bytes.empty() ? 0 : static_cast<unsigned char>(bytes.front());
        }

        // 求静态标量初值。字符的字符串初值取首字节，表达式初值取首项并在编译期求值。
        long long constScalarValue(const ast::InitValue &init, bool isChar) const
        {
            if (init.isString && isChar)
                return firstStringByte(init);
            if (init.exprs.empty() || !init.exprs.front())
                return 0;
            const auto value = evalConstExpr(*init.exprs.front());
            return value.valid ? value.value : 0;
        }

        // 登记全局名字：常量标量保存折叠值，有存储的对象生成数据标签和静态初值。
        void genGlobalDecl(const ast::Decl &decl)
        {
            if (decl.kind == ast::Decl::Kind::Const)
            {
                const auto &node = static_cast<const ast::ConstDecl &>(decl);
                for (const ast::ConstDef &def : node.defs)
                {
                    if (def.name.empty())
                        continue;

                    const bool isArray = def.arraySize != nullptr;
                    const int size = isArray ? evalArraySize(def.arraySize.get()) : 1;

                    VarInfo info;
                    info.isConst = true;
                    info.isChar = node.type == ast::BaseType::Char;
                    info.isArray = isArray;
                    info.size = size;

                    if (isArray)
                    {
                        // 常量数组必须落地：可能被运行时下标访问或传指针。
                        info.isGlobal = true;
                        info.label = newGlobalLabel(def.name);
                        info.constArray = constArrayValues(def.init, size, node.type);
                        emitGlobalArray(info.label, node.type, size, true, info.constArray);
                    }
                    else
                    {
                        info.constValue = constScalarValue(def.init, info.isChar);
                        if (info.isChar)
                            info.constValue = maskChar(info.constValue);
                    }
                    scopes_.back()[def.name] = info;
                }
                return;
            }

            const auto &node = static_cast<const ast::VarDecl &>(decl);
            for (const ast::VarDef &def : node.defs)
            {
                if (def.name.empty())
                    continue;

                const bool isArray = def.arraySize != nullptr;
                const int size = isArray ? evalArraySize(def.arraySize.get()) : 1;

                VarInfo info;
                info.isChar = node.type == ast::BaseType::Char;
                info.isArray = isArray;
                info.size = size;
                info.isGlobal = true;
                info.label = newGlobalLabel(def.name);

                if (isArray)
                {
                    // 全局数组即使没有初值也要在 .data 中占位。
                    std::vector<long long> values;
                    if (def.hasInit)
                        values = constArrayValues(def.init, size, node.type);
                    emitGlobalArray(info.label, node.type, size, def.hasInit, values);
                }
                else
                {
                    // 全局标量初值必须是常量表达式，否则按 0 处理。
                    long long value = def.hasInit ? constScalarValue(def.init, info.isChar) : 0;
                    if (info.isChar)
                        value = maskChar(value);
                    emitGlobalScalar(info.label, node.type, value);
                }
                scopes_.back()[def.name] = info;
            }
        }

        // 在当前作用域登记声明，并按存储方式生成初始化：普通标量写虚拟寄存器，数组逐元素写入，静态对象进入数据段。
        void genLocalDecl(const ast::Decl &decl)
        {
            if (decl.kind == ast::Decl::Kind::Const)
            {
                const auto &node = static_cast<const ast::ConstDecl &>(decl);
                for (const ast::ConstDef &def : node.defs)
                {
                    if (def.name.empty())
                        continue;

                    const bool isArray = def.arraySize != nullptr;
                    const int size = isArray ? evalArraySize(def.arraySize.get()) : 1;

                    VarInfo info;
                    info.isConst = true;
                    info.isChar = node.type == ast::BaseType::Char;
                    info.isArray = isArray;
                    info.size = size;

                    if (isArray)
                    {
                        const int offset = allocFrame(size * elementSize(node.type));
                        info.offset = offset;
                        info.constArray = constArrayValues(def.init, size, node.type);
                        emitLocalArrayConst(offset, node.type, size, info.constArray);
                    }
                    else
                    {
                        info.constValue = constScalarValue(def.init, info.isChar);
                        if (info.isChar)
                            info.constValue = maskChar(info.constValue);
                    }
                    scopes_.back()[def.name] = info;
                }
                return;
            }

            const auto &node = static_cast<const ast::VarDecl &>(decl);
            for (const ast::VarDef &def : node.defs)
            {
                if (def.name.empty())
                    continue;

                const bool isArray = def.arraySize != nullptr;
                const int size = isArray ? evalArraySize(def.arraySize.get()) : 1;

                VarInfo info;
                info.isChar = node.type == ast::BaseType::Char;
                info.isArray = isArray;
                info.size = size;

                // 局部 static 的名字属于当前作用域，存储却在数据段，因此再次进入函数时仍能读到上次写入的值。
                if (node.isStatic)
                {
                    info.isGlobal = true;
                    info.label = newStaticLabel(def.name);

                    if (isArray)
                    {
                        std::vector<long long> values;
                        if (def.hasInit)
                            values = constArrayValues(def.init, size, node.type);
                        emitGlobalArray(info.label, node.type, size, def.hasInit, values);
                    }
                    else
                    {
                        long long value = def.hasInit ? constScalarValue(def.init, info.isChar) : 0;
                        if (info.isChar)
                            value = maskChar(value);
                        emitGlobalScalar(info.label, node.type, value);
                    }
                    scopes_.back()[def.name] = info;
                    continue;
                }

                if (isArray)
                {
                    // 局部数组：在栈帧里占 size * 元素大小 字节；
                    // 初值在声明位置逐元素生成（支持运行期表达式）。
                    const int offset = allocFrame(size * elementSize(node.type));
                    info.offset = offset;
                    scopes_.back()[def.name] = info;
                    if (def.hasInit)
                        genLocalArrayInit(info, node.type, size, def.init);
                }
                else
                {
                    // SysY 标量不可取地址，直接用可多次定义的虚拟寄存器。
                    info.reg = fn_->newRegister(def.name);
                    scopes_.back()[def.name] = info;

                    if (def.hasInit && def.init.isString && info.isChar)
                        emit("copy", info.reg, V::imm(firstStringByte(def.init)));
                    else if (def.hasInit && !def.init.exprs.empty() && def.init.exprs[0])
                    {
                        emit("copy", info.reg, trim(genExpr(*def.init.exprs[0]), info.isChar));
                    }
                }
            }
        }

        // 输出一个全局/static 标量到 .data。
        void emitGlobalScalar(const std::string &label, ast::BaseType type, long long value)
        {
            if (type == ast::BaseType::Char)
            {
                data_ << "  .align 0\n";
                data_ << label << ":\n";
                data_ << "  .byte " << (maskChar(value)) << "\n";
            }
            else
            {
                data_ << "  .align 2\n";
                data_ << label << ":\n";
                data_ << "  .word " << wrapInt32(value) << "\n";
            }
        }

        // 输出一个全局/static 数组到 .data。
        //   无初始化：.space 保留空间（静态存储区内容为 0）；
        //   有初始化：逐个输出 .word / .byte，缺失元素补 0。
        void emitGlobalArray(const std::string &label, ast::BaseType type, int size, bool hasInit,
                            const std::vector<long long> &values)
        {
            const int count = std::max(size, 0);
            const std::string directive = type == ast::BaseType::Char ? "  .byte " : "  .word ";

            if (type == ast::BaseType::Char)
                data_ << "  .align 0\n";
            else
                data_ << "  .align 2\n";
            data_ << label << ":\n";

            if (!hasInit)
            {
                // 无初值：只保留空间，不生成具体数据。
                // 至少留 1 字节，避免长度为 0 时生成空数组。
                const int bytes = count * elementSize(type);
                data_ << "  .space " << (bytes > 0 ? bytes : 1) << "\n";
                return;
            }

            // 有初值：逐个输出，初始化列表不足的部分补 0。
            data_ << directive;
            if (count == 0)
            {
                data_ << "0";
            }
            else
            {
                for (int i = 0; i < count; i++)
                {
                    if (i > 0)
                        data_ << ",";
                    long long value = static_cast<size_t>(i) < values.size() ? values[i] : 0;
                    if (type == ast::BaseType::Char)
                        data_ << maskChar(value);
                    else
                        data_ << wrapInt32(value);
                }
            }
            data_ << "\n";
        }

        // 在声明位置把常量数组的初值逐元素写进局部栈槽。
        // 元素值已在编译期算好，IR 只需形成元素地址，再用 store 或 store8 写入立即数。
        void emitLocalArrayConst(int offset, ast::BaseType type, int size,
                                const std::vector<long long> &values)
        {
            for (int i = 0; i < size; ++i)
            {
                V addr = temp("frame", V::imm(offset + i * elementSize(type)));
                emit(type == ast::BaseType::Char ? "store8" : "store", -1, addr,
                    V::imm(i < (int)values.size() ? values[i] : 0));
            }
        }
        // 在声明处生成普通局部数组的初始化 IR。按元素求值或取字符串字节，缺少的项写零。
        void genLocalArrayInit(const VarInfo &info, ast::BaseType type, int size,
                            const ast::InitValue &init)
        {
            auto bytes = decodeStringLiteral(init.stringLiteral);
            for (int i = 0; i < size; ++i)
            {
                V v = V::imm(0);
                if (init.isString)
                    v = V::imm(i < (int)bytes.size() ? (unsigned char)bytes[i] : 0);
                else if (i < (int)init.exprs.size() && init.exprs[i])
                    v = genExpr(*init.exprs[i]);
                V addr = temp("frame", V::imm(info.offset + i * elementSize(type)));
                emit(type == ast::BaseType::Char ? "store8" : "store", -1, addr, v);
            }
        }
        // 按源码顺序处理块中的条目，让声明及其初始化先于后续使用。
        void genBlockContents(const ast::Block &block)
        {
            for (const ast::BlockItem &item : block.items)
                genBlockItem(item);
        }

        // 块条目要么是声明，要么是语句。
        void genBlockItem(const ast::BlockItem &item)
        {
            if (item.decl)
                genLocalDecl(*item.decl);
            else if (item.stmt)
                genStmt(*item.stmt);
        }

        // 读取可变虚拟寄存器时用 copy 固定此刻的值；立即数已是确定的值，可以直接传递。
        V snapshot(V v)
        {
            return v.id < 0 ? v : temp("copy", v);
        }
        // 根据对象的存储方式取得基址：全局标签、形参中的指针，或当前帧加固定偏移。
        V base(const VarInfo &info)
        {
            if (info.isGlobal)
                return temp("address", {}, {}, info.label);
            if (info.isParamArray)
                return V::reg(info.reg);
            return temp("frame", V::imm(info.offset));
        }
        // 求左值的字节地址，供读取元素和赋值共用；是否加载该地址中的内容由调用方决定。
        V address(const ast::VariableExpr &v)
        {
            const auto &info = *lookupVar(v.name);
            // 下标表达式里的调用可能修改全局状态，因此先生成下标的求值代码，再取得基址。
            V index = v.index ? genExpr(*v.index) : V::imm(0);
            V b = base(info);
            if (!v.index)
                return b;
            // IR 地址按字节计。int 下标乘 4 后才能与基址相加，char 下标本身就是字节偏移。
            if (!info.isChar)
                index = temp("mul", index, V::imm(4));
            return temp("add", b, index);
        }
        // 递归生成表达式的求值指令，返回表示结果的 Value。立即数可直接返回，复杂表达式通常返回临时编号。
        V genExpr(const ast::Expr &e)
        {
            using K = ast::Expr::Kind;
            switch (e.kind)
            {
            case K::Number:
                return V::imm(static_cast<const ast::NumberExpr &>(e).value);
            case K::Variable: {
                const auto &v = static_cast<const ast::VariableExpr &>(e);
                const auto &info = *lookupVar(v.name);
                if (info.isConst && !info.isArray)
                    return V::imm(info.constValue);
                if (info.isArray && !v.index)
                    return snapshot(base(info));
                if (!info.isGlobal && !info.isArray)
                    return snapshot(V::reg(info.reg));
                return temp(info.isChar ? "load8" : "load", address(v));
            }
            case K::Call: {
                const auto &c = static_cast<const ast::CallExpr &>(e);
                std::vector<V> args;
                for (const auto &a : c.arguments)
                    args.push_back(snapshot(genExpr(*a)));
                int d = fn_->newRegister();
                emit("call", d, {}, {}, c.callee, args);
                return trim(V::reg(d), exprIsChar(e));
            }
            case K::Cast: {
                const auto &c = static_cast<const ast::CastExpr &>(e);
                return trim(genExpr(*c.operand), c.target == ast::BaseType::Char);
            }
            case K::Unary: {
                const auto &u = static_cast<const ast::UnaryExpr &>(e);
                V v = genExpr(*u.operand);
                if (u.op == ast::UnaryOperator::Not)
                    return temp("eq", v, V::imm(0));
                if (u.op == ast::UnaryOperator::Minus)
                    return trim(temp("sub", V::imm(0), v), exprIsChar(e));
                return v;
            }
            case K::Binary: {
                const auto &b = static_cast<const ast::BinaryExpr &>(e);
                using O = ast::BinaryOperator;
                if (b.op == O::LogicalAnd || b.op == O::LogicalOr)
                {
                    // 短路路径跳过右侧的整段 IR（其中可能有调用）。两条路径各写一次 d，在 end 汇合后读取同一结果。
                    bool isAnd = b.op == O::LogicalAnd;
                    auto alternate = newLabel("short"), end = newLabel("logic_end");
                    int d = fn_->newRegister();
                    V lhs = genExpr(*b.lhs);
                    emit(isAnd ? "bz" : "bnz", -1, lhs, {}, alternate);
                    V rhs = genExpr(*b.rhs);
                    emit("ne", d, rhs, V::imm(0));
                    jump(end);
                    label(alternate);
                    emit("copy", d, V::imm(isAnd ? 0 : 1));
                    label(end);
                    return V::reg(d);
                }
                V lhs = snapshot(genExpr(*b.lhs));
                V rhs = genExpr(*b.rhs);
                return trim(temp(binaryOpcode(b.op), lhs, rhs), exprIsChar(e));
            }
            }
            return V::imm(0);
        }
        // 按语句种类追加 IR。赋值负责写回，条件和循环用标签连接路径，return 明确结束当前执行路径。
        void genStmt(const ast::Stmt &s)
        {
            using K = ast::Stmt::Kind;
            switch (s.kind)
            {
            case K::Assign: {
                const auto &a = static_cast<const ast::AssignStmt &>(s);
                V rhs = snapshot(genExpr(*a.rhs));
                const auto &lhs = static_cast<const ast::VariableExpr &>(*a.lhs);
                auto info = *lookupVar(lhs.name);
                if (!info.isGlobal && !info.isArray)
                    emit("copy", info.reg, trim(rhs, info.isChar));
                else
                {
                    V addr = address(lhs);
                    emit(info.isChar ? "store8" : "store", -1, addr, rhs);
                }
                break;
            }
            case K::Expr: {
                const auto &e = static_cast<const ast::ExprStmt &>(s);
                if (e.expr)
                    genExpr(*e.expr);
                break;
            }
            case K::Block: {
                scopes_.push_back({});
                const auto &b = static_cast<const ast::BlockStmt &>(s);
                if (b.block)
                    genBlockContents(*b.block);
                scopes_.pop_back();
                break;
            }
            case K::If: {
                const auto &b = static_cast<const ast::IfStmt &>(s);
                auto alt = newLabel("else"), end = newLabel("endif");
                V c = genExpr(*b.condition);
                emit("bz", -1, c, {}, alt);
                genStmt(*b.thenBranch);
                jump(end);
                label(alt);
                if (b.elseBranch)
                    genStmt(*b.elseBranch);
                label(end);
                break;
            }
            case K::While: {
                const auto &w = static_cast<const ast::WhileStmt &>(s);
                auto begin = newLabel("while"), end = newLabel("endwhile");
                // 循环体生成期间，break 跳到出口，continue 跳回条件测试。栈顶保存最内层目标。
                breakTargets_.push_back(end);
                continueTargets_.push_back(begin);
                label(begin);
                V c = genExpr(*w.condition);
                emit("bz", -1, c, {}, end);
                genStmt(*w.body);
                jump(begin);
                label(end);
                breakTargets_.pop_back();
                continueTargets_.pop_back();
                break;
            }
            case K::Switch: {
                const auto &sw = static_cast<const ast::SwitchStmt &>(s);
                // 选择值只求一次。先生成比较和分派跳转，再顺序铺开各 case 的语句，以保留省略 break 时的贯穿行为。
                V selector = snapshot(genExpr(*sw.selector));
                auto end = newLabel("endswitch"), fallback = end;
                std::vector<std::string> labels;
                for (const auto &c : sw.cases)
                {
                    labels.push_back(newLabel("case"));
                    if (c.isDefault)
                        fallback = labels.back();
                }
                for (size_t i = 0; i < sw.cases.size(); ++i)
                    if (!sw.cases[i].isDefault)
                    {
                        V eq = temp("eq", selector, V::imm(sw.cases[i].value));
                        emit("bnz", -1, eq, {}, labels[i]);
                    }
                jump(fallback);
                breakTargets_.push_back(end);
                for (size_t i = 0; i < sw.cases.size(); ++i)
                {
                    label(labels[i]);
                    for (const auto &item : sw.cases[i].body)
                        genBlockItem(item);
                }
                breakTargets_.pop_back();
                label(end);
                break;
            }
            case K::Break:
                jump(breakTargets_.back());
                break;
            case K::Continue:
                jump(continueTargets_.back());
                break;
            case K::Return: {
                const auto &r = static_cast<const ast::ReturnStmt &>(s);
                V v = V::imm(0);
                if (r.value && currentReturnType_ != ast::BaseType::Void)
                    v = trim(genExpr(*r.value), currentReturnType_ == ast::BaseType::Char);
                emit("return", -1, v);
                break;
            }
            case K::Printf: {
                const auto &p = static_cast<const ast::PrintfStmt &>(s);
                std::vector<V> args;
                // 先按顺序求出所有实参，再输出格式串各段；这样后面实参中的调用会在本条 printf 开始输出前执行。
                for (const auto &arg : p.arguments)
                    args.push_back(snapshot(genExpr(*arg)));
                size_t index = 0;
                for (const auto &part : splitFormat(decodeStringLiteral(p.format)))
                {
                    V v;
                    std::string callee;
                    if (!part.isSpec)
                    {
                        auto str = newStringLabel();
                        emitStringData(str, part.literal);
                        v = temp("address", {}, {}, str);
                        callee = "put_string";
                    }
                    else
                    {
                        v = args[index++];
                        callee = part.spec == 'd'   ? "put_int"
                                : part.spec == 'c' ? "put_char"
                                                    : "put_string";
                    }
                    emit("call", -1, {}, {}, callee, {v});
                }
                break;
            }
            }
        }
        // 为输出用的文本生成带标签的字节序列，末尾追加 0 作为字符串终止符。
        void emitStringData(const std::string &label, const std::string &text)
        {
            data_ << "  .align 0\n";
            data_ << label << ":\n";
            data_ << "  .byte ";
            for (unsigned char c : text)
                data_ << static_cast<int>(c) << ",";
            data_ << "0\n";
        }

        // 在编译期间递归求值，供数组长度和常量初始化使用。valid 区分合法的零值与无法求值的表达式。
        ConstValue evalConstExpr(const ast::Expr &expr) const
        {
            ConstValue result;

            switch (expr.kind)
            {
            case ast::Expr::Kind::Number: {
                const auto &node = static_cast<const ast::NumberExpr &>(expr);
                result.valid = true;
                result.value = node.value;
                result.isChar = node.isChar;
                return result;
            }

            case ast::Expr::Kind::Variable: {
                const auto &variable = static_cast<const ast::VariableExpr &>(expr);
                const VarInfo *info = lookupVar(variable.name);
                if (!info || !info->isConst)
                    return result;

                // 常量标量：直接取值。无下标的常量数组表示地址，不可折叠。
                if (!variable.index)
                {
                    if (info->isArray)
                        return result;
                    result.valid = true;
                    result.value = info->constValue;
                    result.isChar = info->isChar;
                    return result;
                }

                // 常量数组元素：要求下标本身是常量且在界内。
                if (!info->isArray)
                    return result;

                const ConstValue index = evalConstExpr(*variable.index);
                if (!index.valid || index.value < 0 ||
                    index.value >= static_cast<long long>(info->constArray.size()))
                    return result;

                result.valid = true;
                result.value = info->constArray[static_cast<size_t>(index.value)];
                result.isChar = info->isChar;
                return result;
            }

            case ast::Expr::Kind::Unary: {
                const auto &node = static_cast<const ast::UnaryExpr &>(expr);
                if (!node.operand)
                    return result;
                const ConstValue operand = evalConstExpr(*node.operand);
                if (!operand.valid)
                    return result;

                // 逻辑非结果恒为 int。
                if (node.op == ast::UnaryOperator::Not)
                {
                    result.valid = true;
                    result.value = (operand.value == 0) ? 1 : 0;
                    result.isChar = false;
                    return result;
                }

                // 取负保持操作数类型，随后按 int/char 规则回绕。
                result.valid = true;
                result.isChar = operand.isChar;
                result.value = (node.op == ast::UnaryOperator::Minus) ? -operand.value : operand.value;
                if (result.isChar)
                    result.value = maskChar(result.value);
                else
                    result.value = wrapInt32(result.value);
                return result;
            }

            case ast::Expr::Kind::Binary: {
                const auto &node = static_cast<const ast::BinaryExpr &>(expr);

                // 短路折叠：左边已经能决定结果时，不要求右边可折叠。
                if (node.op == ast::BinaryOperator::LogicalAnd)
                {
                    const ConstValue lhs = node.lhs ? evalConstExpr(*node.lhs) : ConstValue{};
                    if (!lhs.valid)
                        return result;
                    if (lhs.value == 0)
                    {
                        result.valid = true;
                        result.value = 0;
                        return result;
                    }
                    const ConstValue rhs = node.rhs ? evalConstExpr(*node.rhs) : ConstValue{};
                    if (!rhs.valid)
                        return result;
                    result.valid = true;
                    result.value = (rhs.value != 0) ? 1 : 0;
                    return result;
                }

                if (node.op == ast::BinaryOperator::LogicalOr)
                {
                    const ConstValue lhs = node.lhs ? evalConstExpr(*node.lhs) : ConstValue{};
                    if (!lhs.valid)
                        return result;
                    if (lhs.value != 0)
                    {
                        result.valid = true;
                        result.value = 1;
                        return result;
                    }
                    const ConstValue rhs = node.rhs ? evalConstExpr(*node.rhs) : ConstValue{};
                    if (!rhs.valid)
                        return result;
                    result.valid = true;
                    result.value = (rhs.value != 0) ? 1 : 0;
                    return result;
                }

                const ConstValue lhs = node.lhs ? evalConstExpr(*node.lhs) : ConstValue{};
                const ConstValue rhs = node.rhs ? evalConstExpr(*node.rhs) : ConstValue{};
                if (!lhs.valid || !rhs.valid)
                    return result;

                // 普通二元运算：两边都必须可折叠。
                result.valid = true;
                switch (node.op)
                {
                case ast::BinaryOperator::Add:
                    result.isChar = lhs.isChar;
                    result.value = lhs.value + rhs.value;
                    break;
                case ast::BinaryOperator::Sub:
                    result.isChar = lhs.isChar;
                    result.value = lhs.value - rhs.value;
                    break;
                case ast::BinaryOperator::Mul:
                    result.isChar = lhs.isChar;
                    result.value = lhs.value * rhs.value;
                    break;
                case ast::BinaryOperator::Div:
                    // 除零不可折叠（运行时属于未定义行为）。
                    if (rhs.value == 0)
                    {
                        result.valid = false;
                        return result;
                    }
                    result.isChar = lhs.isChar;
                    result.value = lhs.value / rhs.value;
                    break;
                case ast::BinaryOperator::Mod:
                    if (rhs.value == 0)
                    {
                        result.valid = false;
                        return result;
                    }
                    result.isChar = lhs.isChar;
                    result.value = lhs.value % rhs.value;
                    break;
                case ast::BinaryOperator::Less:
                    result.value = (lhs.value < rhs.value) ? 1 : 0;
                    break;
                case ast::BinaryOperator::Greater:
                    result.value = (lhs.value > rhs.value) ? 1 : 0;
                    break;
                case ast::BinaryOperator::LessEqual:
                    result.value = (lhs.value <= rhs.value) ? 1 : 0;
                    break;
                case ast::BinaryOperator::GreaterEqual:
                    result.value = (lhs.value >= rhs.value) ? 1 : 0;
                    break;
                case ast::BinaryOperator::Equal:
                    result.value = (lhs.value == rhs.value) ? 1 : 0;
                    break;
                case ast::BinaryOperator::NotEqual:
                    result.value = (lhs.value != rhs.value) ? 1 : 0;
                    break;
                case ast::BinaryOperator::LogicalAnd:
                case ast::BinaryOperator::LogicalOr:
                    result.valid = false;
                    return result;
                }

                // 按结果类型回绕；操作数类型相同由语义分析保证。
                if (result.isChar)
                    result.value = maskChar(result.value);
                else
                    result.value = wrapInt32(result.value);
                return result;
            }

            case ast::Expr::Kind::Cast: {
                // 显式转换：结果类型取目标类型，并按目标类型回绕。
                const auto &node = static_cast<const ast::CastExpr &>(expr);
                if (!node.operand)
                    return result;
                const ConstValue operand = evalConstExpr(*node.operand);
                if (!operand.valid)
                    return result;
                result.valid = true;
                result.isChar = node.target == ast::BaseType::Char;
                result.value = result.isChar ? maskChar(operand.value) : wrapInt32(operand.value);
                return result;
            }

            case ast::Expr::Kind::Call:
                // 函数调用不是常量表达式。
                return result;
            }

            return result;
        }

        std::vector<std::unordered_map<std::string, VarInfo>> scopes_;
        std::unordered_map<std::string, FuncSig> functions_;
        std::ostringstream data_;
        ir::Program program_;
        ir::Function *fn_ = nullptr;
        int labelCounter_ = 0, stringCounter_ = 0, frameSize_ = 0;
        ast::BaseType currentReturnType_ = ast::BaseType::Int;
        std::vector<std::string> breakTargets_, continueTargets_;
    };
    // 特殊成员在 Impl 的完整定义之后定义，便于 unique_ptr 管理实现对象的生命周期。
    MipsCodeGenerator::MipsCodeGenerator() = default;
    MipsCodeGenerator::~MipsCodeGenerator() = default;
    MipsCodeGenerator::MipsCodeGenerator(MipsCodeGenerator &&) noexcept = default;
    MipsCodeGenerator &MipsCodeGenerator::operator=(MipsCodeGenerator &&) noexcept = default;
    // 一次调用完成整个编译单元的翻译，分别保存优化前后的可读 IR，再返回汇编。
    std::string MipsCodeGenerator::generate(const ast::CompUnit &unit)
    {
        // 每次生成都重新建立作用域、标签计数和数据段，以便同一生成器处理多个编译单元。
        impl_ = std::make_unique<Impl>();
        auto p = impl_->lower(unit);
        before_ = ir::format(p);
        if (optimize_)
            ir::optimize(p);
        after_ = ir::format(p);
        return ir::emitMips(p);
    }
} // 命名空间 compiler

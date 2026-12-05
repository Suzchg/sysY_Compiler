#include "compiler/codegen/ir.h"
#include <map>
#include <sstream>

namespace compiler::ir
{
// 分配函数内的下一个虚拟编号。同步追加名字，使 names[r] 始终对应编号 r。
int Function::newRegister(const std::string &name)
{
    names.push_back(name);
    return registers++;
}
// 把立即数打印成十进制，把虚拟寄存器打印成 %编号。
static std::string value(Value v)
{
    return v.id < 0 ? std::to_string(v.constant) : "%" + std::to_string(v.id);
}
// 按数据段、函数头、名字映射和指令的顺序生成可读文本。
std::string format(const Program &p)
{
    std::ostringstream out;
    out << "; three-address IR: i32 arithmetic, byte = unsigned low 8 bits\n.data\n" << p.data;
    for (const auto &f : p.functions)
    {
        out << "\nfunction " << f.name << " (local bytes " << f.localBytes << ")\n";
        // 只为有源码名字的寄存器打印对照行；下面的指令仍会打印匿名临时寄存器。
        for (int r = 0; r < f.registers; ++r)
            if (!f.names[r].empty())
                out << "; %" << r << " = " << f.names[r] << "\n";
        for (const auto &i : f.code)
        {
            if (i.op == "label")
            {
                out << i.text << ":\n";
                continue;
            }
            out << "  ";
            if (i.dest >= 0)
                out << value(Value::reg(i.dest)) << " = ";
            out << i.op;
            if (!i.text.empty())
                out << " " << i.text;
            if (i.op == "call")
            {
                out << "(";
                for (size_t a = 0; a < i.args.size(); ++a)
                    out << (a ? ", " : "") << value(i.args[a]);
                out << ")";
            }
            else if (i.op != "jump" && i.op != "address")
            {
                out << " " << value(i.x);
                if (i.op != "copy" && i.op != "byte" && i.op != "frame" && i.op != "param" &&
                    i.op != "return" && i.op != "bz" && i.op != "bnz" && i.op != "load" &&
                    i.op != "load8")
                    out << ", " << value(i.y);
            }
            out << "\n";
        }
        out << "end\n";
    }
    return out.str();
}

// 尝试在编译期计算两个立即数的运算结果。成功时写入 result，失败时保留原指令。
// 用 64 位承接中间值，最后通过 imm 收到 32 位；除零和最小负数除以 -1 均跳过。
static bool fold(const std::string &op, int64_t a, int64_t b, Value &result)
{
    int64_t n = 0;
    if (op == "add")
        n = a + b;
    else if (op == "sub")
        n = a - b;
    else if (op == "mul")
        n = a * b;
    else if (op == "div" || op == "mod")
    {
        if (!b || (a == INT32_MIN && b == -1))
            return false;
        n = op == "div" ? a / b : a % b;
    }
    else if (op == "lt")
        n = a < b;
    else if (op == "gt")
        n = a > b;
    else if (op == "le")
        n = a <= b;
    else if (op == "ge")
        n = a >= b;
    else if (op == "eq")
        n = a == b;
    else if (op == "ne")
        n = a != b;
    else
        return false;
    result = Value::imm(n);
    return true;
}
// 每条指令只处理一次。标签是新的控制流入口，之前推断的局部值可能已失效。
void optimize(Program &program)
{
    for (auto &function : program.functions)
    {
        std::map<int, Value> constants;
        auto propagate = [&](Value &operand) {
            auto known = constants.find(operand.id);
            if (known != constants.end())
                operand = known->second;
        };

        for (auto &inst : function.code)
        {
            if (inst.op == "label")
                constants.clear();
            propagate(inst.x);
            propagate(inst.y);
            for (auto &arg : inst.args)
                propagate(arg);

            if (inst.dest < 0)
                continue;
            constants.erase(inst.dest);
            Value result;
            if (inst.x.id < 0 && inst.y.id < 0 && fold(inst.op, inst.x.constant, inst.y.constant, result))
            {
                inst.op = "copy";
                inst.x = result;
            }
            else if (inst.op == "byte" && inst.x.id < 0)
            {
                inst.op = "copy";
                inst.x = Value::imm(inst.x.constant & 255);
            }
            else if (inst.y.id < 0 &&
                     ((inst.y.constant == 0 && (inst.op == "add" || inst.op == "sub")) ||
                      (inst.y.constant == 1 && (inst.op == "mul" || inst.op == "div"))))
                inst.op = "copy";

            if (inst.op == "copy" && inst.x.id < 0)
                constants[inst.dest] = inst.x;
        }
    }
}
} // namespace compiler::ir

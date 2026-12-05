// 本文件定义 IR 的文本表示，以及基于指令后继和活跃性的函数内分析。
#include "compiler/codegen/ir.h"
#include <algorithm>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>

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

// 判断操作码是否属于读取 x、y 的双目运算；比较指令也属于这一组。
bool binary(const std::string &op)
{
    return op == "add" || op == "sub" || op == "mul" || op == "div" || op == "mod" || op == "lt" ||
           op == "gt" || op == "le" || op == "ge" || op == "eq" || op == "ne";
}
// 只收集本条指令读取的虚拟寄存器。param 的序号、frame 的字节偏移以及立即数都不产生活跃值。
std::vector<int> uses(const Instruction &i)
{
    std::vector<int> u;
    auto add = [&](Value v) {
        if (v.id >= 0)
            u.push_back(v.id);
    };
    if (i.op == "call")
        for (auto a : i.args)
            add(a);
    else if (i.op != "label" && i.op != "jump" && i.op != "address" && i.op != "param" &&
             i.op != "frame")
    {
        add(i.x);
        if (binary(i.op) || i.op == "store" || i.op == "store8")
            add(i.y);
    }
    return u;
}
// 判断结果无人读取时能否删除整条指令。调用可能有副作用，即使返回值已死也要保留。
bool pure(const Instruction &i)
{
    return i.dest >= 0 && i.op != "call"; // 这里把普通内存读取视作无可观察副作用的操作。
}

// 每个下标 k 对应 f.code[k]。succ[k] 存后继指令下标，in[k]、out[k] 存活跃虚拟寄存器编号。
struct Flow
{
    std::vector<std::vector<int>> succ;
    std::vector<std::set<int>> in, out;
};
// 以指令下标为控制流图节点。条件分支既能跳到标签，也能顺序执行下一条；return 没有后继。
static Flow flow(const Function &f)
{
    int n = (int)f.code.size();
    Flow g;
    g.succ.resize(n);
    g.in.resize(n);
    g.out.resize(n);
    std::unordered_map<std::string, int> labels;
    for (int k = 0; k < n; ++k)
        if (f.code[k].op == "label")
            labels[f.code[k].text] = k;
    for (int k = 0; k < n; ++k)
    {
        const auto &i = f.code[k];
        if (i.op == "jump" || i.op == "bz" || i.op == "bnz")
            g.succ[k].push_back(labels.at(i.text));
        if (i.op != "jump" && i.op != "return" && k + 1 < n)
            g.succ[k].push_back(k + 1);
    }
    bool changed = true;
    while (changed)
    {
        changed = false;
        for (int k = n - 1; k >= 0; --k)
        {
            std::set<int> out;
            for (int s : g.succ[k])
                out.insert(g.in[s].begin(), g.in[s].end());
            // out 是所有后继入口活跃集的并集；in = (out 去掉本条定义) ∪ 本条读取。
            // 循环回边可能把活跃性传回已扫描的位置，因此外层要重复扫描直到集合稳定。
            auto in = out;
            if (f.code[k].dest >= 0)
                in.erase(f.code[k].dest);
            for (int r : uses(f.code[k]))
                in.insert(r);
            if (in != g.in[k] || out != g.out[k])
            {
                g.in[k] = std::move(in);
                g.out[k] = std::move(out);
                changed = true;
            }
        }
    }
    return g;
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
// 逐函数原地改写 IR：先在基本块内传播值、化简指令，再删除不可达指令和无用定义。
void optimize(Program &p)
{
    for (auto &f : p.functions)
    {
        // copies 记录寄存器当前可替换成的值，expressions 记录已算过的表达式及其结果。
        // 到基本块边界清空两张表。内存读取不进入表达式表，因为写内存和调用都可能改变其结果。
        std::map<int, Value> copies;
        std::map<std::string, Value> expressions;
        // 沿 copy 链追溯当前操作数，直到找到常量或没有替代值的寄存器。seen 保证遇到环也能停下。
        auto resolve = [&](Value v) {
            std::set<int> seen;
            while (v.id >= 0 && copies.count(v.id) && seen.insert(v.id).second)
                v = copies.at(v.id);
            return v;
        };
        for (auto &i : f.code)
        {
            if (i.op == "label")
            {
                copies.clear();
                expressions.clear();
                continue;
            }
            if (i.op != "param" && i.op != "frame")
            {
                i.x = resolve(i.x);
                i.y = resolve(i.y);
            }
            for (auto &a : i.args)
                a = resolve(a);
            if (binary(i.op))
            {
                Value folded;
                if (i.x.id < 0 && i.y.id < 0 && fold(i.op, i.x.constant, i.y.constant, folded))
                {
                    i.op = "copy";
                    i.x = folded;
                }
                else if (i.y.id < 0 && ((i.y.constant == 0 && (i.op == "add" || i.op == "sub")) ||
                                        (i.y.constant == 1 && (i.op == "mul" || i.op == "div"))))
                    i.op = "copy";
                else if (i.op == "mul" &&
                         ((i.x.id < 0 && i.x.constant == 0) || (i.y.id < 0 && i.y.constant == 0)))
                {
                    i.op = "copy";
                    i.x = Value::imm(0);
                }
            }
            if (i.op == "byte" && i.x.id < 0)
            {
                i.op = "copy";
                i.x = Value::imm(i.x.constant & 255);
            }
            if ((i.op == "bz" || i.op == "bnz") && i.x.id < 0)
            {
                bool taken = (i.x.constant == 0) == (i.op == "bz");
                i.op = taken ? "jump" : "nop";
            }
            if (i.dest >= 0)
            {
                // 前面已用旧映射替换本条输入；现在删除以目标寄存器为源或目的的映射，避免后续读到过期值。
                for (auto it = copies.begin(); it != copies.end();)
                {
                    if (it->first == i.dest || it->second.id == i.dest)
                        it = copies.erase(it);
                    else
                        ++it;
                }
                // 用操作码、操作数和标签构造键，相同的计算可直接引用先前结果。
                // 有名字的寄存器可能被反复赋值。它被改写后，即使表达式的寄存器编号相同，结果也可能已改变。
                if (!f.names[i.dest].empty())
                    expressions.clear();
                if (binary(i.op) || i.op == "byte" || i.op == "address" || i.op == "frame")
                {
                    auto key = i.op + ":" + value(i.x) + ":" + value(i.y) + ":" + i.text;
                    auto found = expressions.find(key);
                    if (found != expressions.end() && found->second.id != i.dest)
                    {
                        i.op = "copy";
                        i.x = found->second;
                    }
                    else
                        expressions[key] = Value::reg(i.dest);
                }
                if (i.op == "copy" && i.x.id != i.dest)
                    copies[i.dest] = i.x;
            }
            if (i.op == "jump" || i.op == "bz" || i.op == "bnz" || i.op == "return")
            {
                copies.clear();
                expressions.clear();
            }
        }
        // 从入口删除不可达代码后，再反复用活跃性删除无用定义；可达的调用和存储有副作用，必须保留。
        // 常量条件已化为 jump 或 nop。沿新的后继关系从入口遍历，才能删掉永远到不了的分支。
        auto g = flow(f);
        std::set<int> reachable;
        std::vector<int> todo = {0};
        while (!todo.empty())
        {
            int k = todo.back();
            todo.pop_back();
            if (k >= (int)f.code.size() || !reachable.insert(k).second)
                continue;
            for (int s : g.succ[k])
                todo.push_back(s);
        }
        std::vector<Instruction> kept;
        for (int k = 0; k < (int)f.code.size(); ++k)
            if (reachable.count(k) && f.code[k].op != "nop")
                kept.push_back(f.code[k]);
        f.code = std::move(kept);
        bool changed = true;
        while (changed)
        {
            changed = false;
            g = flow(f);
            kept.clear();
            for (int k = 0; k < (int)f.code.size(); ++k)
            {
                const auto &i = f.code[k];
                // 纯指令的结果若在出口已死，整条指令都能删。删除后它的输入也可能变死，所以下一轮重新算活跃集。
                if (pure(i) && !g.out[k].count(i.dest))
                {
                    changed = true;
                    continue;
                }
                auto keptInstruction = i;
                if (i.op == "call" && i.dest >= 0 && !g.out[k].count(i.dest))
                    keptInstruction.dest = -1;
                kept.push_back(std::move(keptInstruction));
            }
            f.code = std::move(kept);
        }
    }
}

// 为 MIPS 后端分配寄存器，返回按虚拟编号索引的颜色表。
// 根据实际控制流上的活跃集合建立干涉图，循环回边也参与分析。
std::vector<int> allocate(const Function &f)
{
    auto g = flow(f);
    std::vector<std::set<int>> edges(f.registers);
    std::vector<int> weight(f.registers, 0), order;
    std::set<int> acrossCall;
    auto edge = [&](int a, int b) {
        if (a != b)
        {
            edges[a].insert(b);
            edges[b].insert(a);
        }
    };
    for (int k = 0; k < (int)f.code.size(); ++k)
    {
        auto u = uses(f.code[k]);
        for (int r : u)
            ++weight[r];
        int d = f.code[k].dest;
        if (f.code[k].op == "call")
            for (int r : g.out[k])
                if (r != d)
                    // 调用结束后仍需使用的旧值必须避开调用者易失寄存器；本次调用新产生的返回值除外。
                    acrossCall.insert(r);
        if (d >= 0)
        {
            ++weight[d];
            for (int r : g.out[k])
                edge(d, r);
        }
        // 同一入口同时活跃的值两两连边，即使当前路径上没有看到它们的定义，也不能共用寄存器。
        for (int a : g.in[k])
            for (int b : g.in[k])
                edge(a, b);
    }
    for (int r = 0; r < f.registers; ++r)
        if (weight[r])
            order.push_back(r);
    std::sort(order.begin(), order.end(),
              [&](int a, int b) { return weight[a] != weight[b] ? weight[a] > weight[b] : a < b; });
    // 按静态读写次数从多到少贪心着色。干涉边两端必须选不同颜色，找不到可用颜色就保留 -1，由后端分配栈槽。
    std::vector<int> colors(f.registers, -1);
    for (int r : order)
    {
        std::set<int> used;
        for (int n : edges[r])
            if (colors[n] >= 0)
                used.insert(colors[n]);
        // 未跨调用的值优先选 $t3 至 $t7 或 $t9；跨调用的值只能选 $s0 至 $s7 或留在栈上。
        // 汇编生成器负责在函数入口保存、在出口恢复用到的被调用者保存寄存器。
        if (!acrossCall.count(r))
            for (int c = 8; c < 14; ++c)
                if (!used.count(c))
                {
                    colors[r] = c;
                    break;
                }
        if (colors[r] < 0)
            for (int c = 0; c < 8; ++c)
                if (!used.count(c))
                {
                    colors[r] = c;
                    break;
                }
    }
    return colors;
}
} // 命名空间 compiler::ir

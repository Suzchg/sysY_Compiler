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
// Only register operations and calls to other proven functions may be reused.
// Start with all candidates so mutually recursive pure functions are supported.
std::set<std::string> pureFunctions(const Program &p)
{
    std::set<std::string> names;
    for (const auto &f : p.functions)
        names.insert(f.name);
    bool changed;
    do
    {
        changed = false;
        for (const auto &f : p.functions)
            for (const auto &i : f.code)
                if (i.op == "load" || i.op == "load8" || i.op == "store" || i.op == "store8" ||
                    i.op == "frame" || (i.op == "call" && !names.count(i.text)))
                {
                    changed |= names.erase(f.name) != 0;
                    break;
                }
    } while (changed);
    return names;
}

// 逐函数原地改写 IR：先在基本块内传播值、化简指令，再删除不可达指令和无用定义。
static void simplify(Function &f, const std::set<std::string> &pureCalls)
{
    // copies 记录寄存器当前可替换成的值，expressions 记录已算过的表达式及其结果。
    // 基本块边界清空两张表；写内存和可能修改内存的调用单独使读取缓存失效。
    std::vector<int> definitions(f.registers);
    for (const auto &i : f.code)
        if (i.dest >= 0)
            ++definitions[i.dest];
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
        if ((i.op == "mul" || i.op == "add") && i.x.id < 0 && i.y.id >= 0)
            std::swap(i.x, i.y);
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
        if (i.op == "store" || i.op == "store8" ||
            (i.op == "call" && !pureCalls.count(i.text)))
        {
            for (auto it = expressions.lower_bound("load:"); it != expressions.end() &&
                 it->first.compare(0, 5, "load:") == 0;)
                it = expressions.erase(it);
            // A word reread at precisely this address sees the stored value.
            // Byte stores truncate, so forward only known constant bytes here.
            if (i.op == "store")
                expressions["load:load:" + value(i.x) + ":0:"] = i.y;
            if (i.op == "store8" && i.y.id < 0)
                expressions["load:load8:" + value(i.x) + ":0:"] = Value::imm(i.y.constant & 255);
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
            if (definitions[i.dest] > 1)
                expressions.clear();
            if (binary(i.op) || i.op == "byte" || i.op == "address" || i.op == "frame" ||
                i.op == "load" || i.op == "load8" || (i.op == "call" && pureCalls.count(i.text)))
            {
                auto key = i.op + ":" + value(i.x) + ":" + value(i.y) + ":" + i.text;
                if (i.op == "load" || i.op == "load8")
                    key = "load:" + key;
                for (Value arg : i.args)
                    key += ":" + value(arg);
                auto found = expressions.find(key);
                if (found != expressions.end() && found->second.id != i.dest)
                {
                    i.op = "copy";
                    i.x = found->second;
                    i.args.clear();
                    i.text.clear();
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

// Inline short straight-line leaf functions. Fresh registers keep mutable parameters
// private to the call, even when two actual arguments alias the same variable.
static bool inlineLeaves(Function &f, const std::map<std::string, Function> &leaves)
{
    std::vector<Instruction> code;
    bool changed = false;
    for (const auto &call : f.code)
    {
        auto callee = leaves.find(call.text);
        if (call.op != "call" || callee == leaves.end() || code.size() > f.code.size() + 250)
        {
            code.push_back(call);
            continue;
        }
        changed = true;
        const auto &leaf = callee->second;
        int offset = f.registers;
        for (const auto &name : leaf.names)
            f.newRegister(name);
        for (auto i : leaf.code)
        {
            if (i.x.id >= 0) i.x.id += offset;
            if (i.y.id >= 0) i.y.id += offset;
            if (i.dest >= 0) i.dest += offset;
            if (i.op == "param")
            {
                i.op = "copy";
                i.x = call.args.at(i.x.constant);
            }
            if (i.op == "return")
            {
                if (call.dest < 0) break;
                i.op = "copy";
                i.dest = call.dest;
            }
            code.push_back(std::move(i));
        }
    }
    f.code = std::move(code);
    return changed;
}

// The lowering pass gives each while a dedicated header and exit. Move only
// non-trapping, single-definition temporaries, never a load or a speculative call.
static void optimizeLoops(Function &f)
{
    auto &code = f.code;
    std::vector<int> defs(f.registers);
    for (const auto &i : code)
        if (i.dest >= 0) ++defs[i.dest];
    for (int h = int(code.size()) - 1; h >= 0; --h)
    {
        if (code[h].op != "label" || code[h].text.find("__L_while_") != 0) continue;
        int branch = h + 1;
        while (branch < int(code.size()) && code[branch].dest >= 0) ++branch;
        if (branch == int(code.size()) || code[branch].op != "bz" ||
            code[branch].text.find("__L_endwhile_") != 0) continue;
        int exit = branch + 1;
        while (exit < int(code.size()) &&
               !(code[exit].op == "label" && code[exit].text == code[branch].text)) ++exit;
        if (exit == int(code.size()) || code[exit-1].op != "jump" ||
            code[exit-1].text != code[h].text) continue;
        // Hoisted definitions must execute on every entry, including cases
        // where constant folding removed the original loop condition.
        std::set<std::string> labels;
        for (int k = h; k < exit; ++k)
            if (code[k].op == "label") labels.insert(code[k].text);
        auto enters = [&](const Instruction &i) {
            return (i.op == "jump" || i.op == "bz" || i.op == "bnz") && labels.count(i.text);
        };
        if (std::any_of(code.begin(), code.begin()+h, enters) ||
            std::any_of(code.begin()+exit, code.end(), enters)) continue;
        std::set<int> varying;
        for (int k = h; k < exit; ++k)
            if (code[k].dest >= 0) varying.insert(code[k].dest);
        std::vector<Instruction> invariant, condition, body;
        for (int k = h + 1; k < exit - 1; ++k)
        {
            const auto &i = code[k];
            bool movable = i.dest >= 0 && defs[i.dest] == 1 &&
                ((binary(i.op) && i.op != "div" && i.op != "mod") ||
                 ((i.op == "div" || i.op == "mod") && i.y.id < 0 && i.y.constant > 0) ||
                 i.op == "byte" || i.op == "frame" || i.op == "address");
            if (movable && !varying.count(i.x.id) && !varying.count(i.y.id))
            {
                invariant.push_back(i);
                varying.erase(i.dest);
            }
            else if (k < branch) condition.push_back(i);
            else if (k > branch) body.push_back(i);
        }
        auto header = code[h], test = code[branch];
        auto bodyLabel = header.text + "_body";
        invariant.push_back({"jump", -1, {}, {}, header.text, {}});
        invariant.push_back({"label", -1, {}, {}, bodyLabel, {}});
        invariant.insert(invariant.end(), body.begin(), body.end());
        invariant.push_back(header);
        invariant.insert(invariant.end(), condition.begin(), condition.end());
        test.op = "bnz";
        test.text = bodyLabel;
        invariant.push_back(test);
        code.erase(code.begin()+h, code.begin()+exit);
        code.insert(code.begin()+h, invariant.begin(), invariant.end());
    }
}

// SysY can pass array bases but cannot take the address of a scalar.
// Before propagation, every scalar memory access has a dedicated address IR.
// Reject unexpected pointer uses so this remains safe if lowering changes.
static void promoteGlobals(Program &p)
{
    std::set<std::string> privateToMain, readOnly;
    for (const auto &entry : p.scalarInitializers)
    {
        privateToMain.insert(entry.first);
        readOnly.insert(entry.first);
    }
    for (const auto &f : p.functions)
    {
        std::map<int, std::string> addresses;
        for (const auto &i : f.code)
        {
            if (i.op == "address")
            {
                addresses[i.dest] = i.text;
                if (!f.isMain) privateToMain.erase(i.text);
            }
            if (i.op == "call" && i.text == "main") privateToMain.clear();
            for (int r : uses(i))
            {
                auto a = addresses.find(r);
                if (a == addresses.end()) continue;
                bool store = i.op == "store" || i.op == "store8";
                if (store || (i.op != "load" && i.op != "load8"))
                    readOnly.erase(a->second);
                if (!((store || i.op == "load" || i.op == "load8") &&
                      i.x.id == r && i.y.id != r))
                    privateToMain.erase(a->second);
            }
        }
    }
    for (auto &f : p.functions)
    {
        std::map<int, std::string> addresses;
        std::map<std::string, int> promoted;
        std::vector<Instruction> init;
        for (auto &i : f.code)
        {
            if (i.op == "address") addresses[i.dest] = i.text;
            auto a = addresses.find(i.x.id);
            if (a == addresses.end()) continue;
            const auto &label = a->second;
            bool load = i.op == "load" || i.op == "load8";
            if (load && readOnly.count(label))
                i = {"copy", i.dest, Value::imm(p.scalarInitializers.at(label)), {}, {}, {}};
            else if (f.isMain && privateToMain.count(label))
            {
                if (!promoted.count(label))
                {
                    promoted[label] = f.newRegister(label);
                    init.push_back({"copy", promoted[label], Value::imm(p.scalarInitializers.at(label)), {}, {}, {}});
                }
                if (load)
                    i = {"copy", i.dest, Value::reg(promoted[label]), {}, {}, {}};
                else if (i.op == "store" || i.op == "store8")
                    i = {i.op == "store8" ? "byte" : "copy", promoted[label], i.y, {}, {}, {}};
            }
        }
        f.code.insert(f.code.begin(), init.begin(), init.end());
    }
}

// Reuse the activation when all self calls return their result directly.
// Keep parameter evaluation parallel (e.g. f(b, a)) and repeat parameter
// conversions at the loop header. A local array could escape to the next call.
static bool eliminateTailRecursion(Function &f)
{
    if (f.localBytes) return false;
    bool recursive = false;
    for (size_t k = 0; k < f.code.size(); ++k)
    {
        const auto &i = f.code[k];
        if (i.op != "call" || i.text != f.name) continue;
        if (i.dest < 0 || k+1 == f.code.size() || f.code[k+1].op != "return" ||
            f.code[k+1].x.id != i.dest) return false;
        recursive = true;
    }
    if (!recursive) return false;
    std::vector<Instruction> code;
    std::map<int, int> incoming;
    for (const auto &i : f.code)
        if (i.op == "param")
        {
            int r = f.newRegister();
            incoming[i.x.constant] = r;
            code.push_back({"param", r, i.x, {}, {}, {}});
        }
    std::string header = f.name + ".tail";
    code.push_back({"label", -1, {}, {}, header, {}});
    for (size_t k = 0; k < f.code.size(); ++k)
    {
        auto i = f.code[k];
        if (i.op == "param")
        {
            i.op = "copy";
            i.x = Value::reg(incoming.at(i.x.constant));
        }
        if (i.op != "call" || i.text != f.name)
        {
            code.push_back(std::move(i));
            continue;
        }
        std::vector<Instruction> assign;
        for (auto [arg, dest] : incoming)
        {
            int tmp = f.newRegister();
            code.push_back({"copy", tmp, i.args[arg], {}, {}, {}});
            assign.push_back({"copy", dest, Value::reg(tmp), {}, {}, {}});
        }
        code.insert(code.end(), assign.begin(), assign.end());
        code.push_back({"jump", -1, {}, {}, header, {}});
        ++k;
    }
    f.code = std::move(code);
    return true;
}

struct Range
{
    int64_t lo = INT32_MIN, hi = INT32_MAX;
};

static Range combined(Range a, Range b)
{
    return {std::min(a.lo, b.lo), std::max(a.hi, b.hi)};
}

static Range resultRange(const Instruction &i, Range x, Range y,
                         const std::map<std::string, Range> &returns)
{
    if (i.op == "copy") return x;
    if (i.op == "byte" || i.op == "load8") return {0, 255};
    if (i.op == "call" && returns.count(i.text)) return returns.at(i.text);
    if (i.op == "eq" || i.op == "lt" || i.op == "le" || i.op == "gt" ||
        i.op == "ge" || i.op == "ne") return {0, 1};
    if (i.op == "div" && y.lo == y.hi && y.lo > 0) return {x.lo/y.lo, x.hi/y.lo};
    if (i.op == "mod" && y.lo == y.hi && y.lo > 0)
        return {std::max(1-y.lo, std::min(int64_t(0), x.lo)),
                std::min(y.lo-1, std::max(int64_t(0), x.hi))};
    Range r;
    if (i.op == "add") r = {x.lo + y.lo, x.hi + y.hi};
    if (i.op == "sub") r = {x.lo - y.hi, x.hi - y.lo};
    if (r.lo < INT32_MIN || r.hi > INT32_MAX) return {};
    return r;
}

// Every intermediate approximation is conservative. A cap bounds compilation
// time for recursive cycles; an unfinished refinement only loses precision.
static void specializeRanges(Program &p)
{
    std::vector<std::vector<Range>> ranges;
    std::map<std::string, Range> returns;
    for (const auto &f : p.functions) ranges.emplace_back(f.registers);
    const Range empty{INT64_MAX, INT64_MIN};
    auto operand = [](Value v, const std::vector<Range> &r) {
        return v.id < 0 ? Range{v.constant, v.constant} : r[v.id];
    };
    for (int pass = 0; pass < 40; ++pass)
    {
        bool changed = false;
        for (size_t k = 0; k < p.functions.size(); ++k)
        {
            const auto &f = p.functions[k];
            auto &r = ranges[k];
            std::vector<Range> next(f.registers, empty);
            Range ret = empty;
            for (const auto &i : f.code)
            {
                auto x = operand(i.x, r);
                if (i.op == "return") ret = combined(ret, x);
                if (i.dest >= 0)
                    next[i.dest] = combined(next[i.dest], resultRange(i, x, operand(i.y, r), returns));
            }
            auto update = [&](Range &old, Range bound) {
                if (bound.lo <= bound.hi && (old.lo != bound.lo || old.hi != bound.hi))
                {
                    old = bound;
                    changed = true;
                }
            };
            update(returns[f.name], ret);
            for (int n = 0; n < f.registers; ++n) update(r[n], next[n]);
        }
        if (!changed) break;
    }
    for (size_t k = 0; k < p.functions.size(); ++k)
        for (auto &i : p.functions[k].code)
        {
            if ((i.op != "div" && i.op != "mod") || i.y.id >= 0 || i.y.constant <= 1) continue;
            int64_t d = i.y.constant;
            Range x = operand(i.x, ranges[k]);
            if (x.lo > -d && x.hi < d)
            {
                if (i.op == "div") i.x = Value::imm(0);
                i.op = "copy";
            }
            else if ((d & (d-1)) == 0 && x.lo >= 0)
                i.op = i.op == "div" ? "udivpow2" : "umodpow2";
            else if (i.op == "mod" && x.lo > -2*d && x.hi < 2*d)
            {
                i.op = "modnear";
                i.text = x.lo > -d ? "subtract" : x.hi < d ? "add" : "both";
            }
        }
}

void optimize(Program &p)
{
    promoteGlobals(p);
    auto pureCalls = pureFunctions(p);
    std::map<std::string, Function> leaves;
    for (auto &f : p.functions)
    {
        simplify(f, pureCalls);
        if (!f.localBytes && !f.code.empty() && f.code.size() <= 28 && f.code.back().op == "return" &&
            std::none_of(f.code.begin(), f.code.end()-1, [](const Instruction &i) {
                return i.op == "call" || i.op == "label" || i.op == "jump" ||
                       i.op == "bz" || i.op == "bnz" || i.op == "return";
            }))
            leaves.emplace(f.name, f);
    }
    for (auto &f : p.functions)
    {
        bool changed = inlineLeaves(f, leaves);
        changed |= eliminateTailRecursion(f);
        if (changed) simplify(f, pureCalls);
        optimizeLoops(f);
    }
    specializeRanges(p);
}


// 为 MIPS 后端分配寄存器，返回按虚拟编号索引的颜色表。
// 根据实际控制流上的活跃集合建立干涉图，循环回边也参与分析。
std::vector<int> allocate(const Function &f)
{
    auto g = flow(f);
    std::vector<std::set<int>> edges(f.registers);
    std::vector<int> weight(f.registers, 0), order;
    std::set<int> acrossCall;
    std::vector<std::vector<int>> copies(f.registers);
    // Weight values used inside backward branch spans, including rotated loops.
    std::vector<int> depthChange(f.code.size()+1);
    for (int k = 0; k < (int)f.code.size(); ++k)
        for (int target : g.succ[k])
            if (target <= k)
            {
                ++depthChange[target];
                --depthChange[k+1];
            }
    int depth = 0;
    auto edge = [&](int a, int b) {
        if (a != b)
        {
            edges[a].insert(b);
            edges[b].insert(a);
        }
    };
    for (int k = 0; k < (int)f.code.size(); ++k)
    {
        depth += depthChange[k];
        int frequency = 1 << std::min(depth*2, 8);
        auto u = uses(f.code[k]);
        for (int r : u)
            weight[r] += frequency;
        int d = f.code[k].dest;
        static const std::set<std::string> syscalls = {
            "get_int", "get_char", "get_string", "put_int", "put_char", "put_string"};
        if (f.code[k].op == "call" && !syscalls.count(f.code[k].text))
            for (int r : g.out[k])
                if (r != d)
                    // 调用结束后仍需使用的旧值必须避开调用者易失寄存器；本次调用新产生的返回值除外。
                    acrossCall.insert(r);
        if (d >= 0)
        {
            weight[d] += frequency;
            if (f.code[k].op == "copy" && f.code[k].x.id >= 0)
            {
                copies[d].push_back(f.code[k].x.id);
                copies[f.code[k].x.id].push_back(d);
            }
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
        for (int other : copies[r])
        {
            int c = colors[other];
            if (c >= 0 && !used.count(c) && (c < 8 || !acrossCall.count(r)))
            {
                colors[r] = c;
                break;
            }
        }
        if (colors[r] < 0 && !acrossCall.count(r))
            for (int c = 8; c < 15; ++c)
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

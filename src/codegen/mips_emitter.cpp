// 把函数 IR 逐条翻译为 MIPS，同时决定虚拟寄存器的物理位置和各函数的栈帧布局。
#include "compiler/codegen/ir.h"
#include <algorithm>
#include <map>
#include <sstream>
#include <stdexcept>

namespace compiler::ir
{
namespace
{
class Emitter
{
    std::ostringstream out;
    int localBytes = 0;
    int frame = 0;
    std::string end;
    // 输出一条缩进的汇编指令；标签由调用方单独写到行首。
    void line(const std::string &s)
    {
        out << "  " << s << "\n";
    }
    // 把立即数、偏移或寄存器序号转成汇编文本中的十进制数字。
    static std::string num(int n)
    {
        return std::to_string(n);
    }
    // 局部对象在栈帧低地址端，其后每个虚拟寄存器占一个字。
    int slot(int id) const
    {
        return localBytes + 4 * id;
    }
    // 大数组可能导致帧内偏移超出单条指令能表示的范围。
    // 访存指令只能编码有符号 16 位偏移。超出范围时用预留的 $t8 合成完整地址，再以偏移 0 访存。
    void memory(const std::string &op, const std::string &r, int offset, const std::string &base)
    {
        if (offset >= -32768 && offset <= 32767)
            line(op + " " + r + "," + num(offset) + "(" + base + ")");
        else
        {
            line("li $t8," + num(offset));
            line("addu $t8," + base + ",$t8");
            line(op + " " + r + ",0($t8)");
        }
    }
    // 生成 d = x + n。小常量可直接编码，大常量先装入 $t8 再相加。
    void addImmediate(const std::string &d, const std::string &x, int n)
    {
        if (n >= -32768 && n <= 32767)
            line("addiu " + d + "," + x + "," + num(n));
        else
        {
            line("li $t8," + num(n));
            line("addu " + d + "," + x + ",$t8");
        }
    }
    // read 返回可直接用于指令的寄存器名。只有非零常量和栈槽中的值需要先发指令装入 scratch。
    std::string read(Value v, const std::string &scratch)
    {
        if (v.id < 0)
        {
            if (!v.constant)
                return "$zero";
            line("li " + scratch + "," + num(v.constant));
            return scratch;
        }
        memory("lw", scratch, slot(v.id), "$fp");
        return scratch;
    }
    void save(int dest, const std::string &reg)
    {
        memory("sw", reg, slot(dest), "$fp");
    }
    // 源、目的物理寄存器相同时可省去一次复制。
    void move(const std::string &d, const std::string &x)
    {
        if (d != x)
            line("move " + d + "," + x);
    }
    void arithmetic(const Instruction &i, const std::string &d)
    {
        auto x = read(i.x, "$t0");
        auto y = read(i.y, "$t1");
        const auto &op = i.op;
        if (op == "add" || op == "sub")
            line(std::string(op == "add" ? "addu " : "subu ") + d + "," + x + "," + y);
        else if (op == "mul" || op == "div" || op == "mod")
        {
            line(std::string(op == "mul" ? "mult " : "div ") + x + "," + y);
            line(std::string(op == "mod" ? "mfhi " : "mflo ") + d);
        }
        else if (op == "lt" || op == "gt" || op == "le" || op == "ge")
        {
            bool reverse = op == "gt" || op == "le";
            line("slt " + d + "," + (reverse ? y : x) + "," + (reverse ? x : y));
            if (op == "le" || op == "ge")
                line("xori " + d + "," + d + ",1");
        }
        else if (op == "eq" || op == "ne")
        {
            line("xor " + d + "," + x + "," + y);
            if (op == "eq")
                line("sltiu " + d + "," + d + ",1");
            else
                line("sltu " + d + ",$zero," + d);
        }
        else
            throw std::logic_error("Unknown IR operation: " + op);
    }
    // 按操作码翻译一条 IR。跳转和存储直接结束，产生值的指令还要把结果交给分配的位置。
    void instruction(const Instruction &i)
    {
        const std::string d = "$t2";
        if (i.op == "label")
        {
            out << i.text << ":\n";
            return;
        }
        if (i.op == "jump")
        {
            line("j " + i.text);
            return;
        }
        if (i.op == "bz" || i.op == "bnz")
        {
            auto x = read(i.x, "$t0");
            line(std::string(i.op == "bz" ? "beq " : "bne ") + x + ",$zero," + i.text);
            return;
        }
        if (i.op == "return")
        {
            move("$v0", read(i.x, "$t0"));
            line("j " + end);
            return;
        }
        if (i.op == "store" || i.op == "store8")
        {
            auto x = read(i.x, "$t0"), y = read(i.y, "$t1");
            line(std::string(i.op == "store" ? "sw " : "sb ") + y + ",0(" + x + ")");
            return;
        }
        if (i.op == "call")
        {
            int extra = std::max(0, (int)i.args.size() - 4) * 4;
            // 额外实参从新 $sp 的偏移 0 起排列，整块大小向上取整到 8 字节，以保持调用边界对齐。
            int block = (extra + 7) & ~7;
            if (block)
                addImmediate("$sp", "$sp", -block);
            for (size_t a = 0; a < i.args.size(); ++a)
            {
                auto r = read(i.args[a], "$t0");
                if (a < 4)
                    move("$a" + num((int)a), r);
                else
                    memory("sw", r, (int)(a - 4) * 4, "$sp");
            }
            static const std::map<std::string, int> sys = {{"get_int", 5},    {"get_char", 12},
                                                           {"get_string", 8}, {"put_int", 1},
                                                           {"put_char", 11},  {"put_string", 4}};
            auto found = sys.find(i.text);
            if (found != sys.end())
            {
                line("li $v0," + num(found->second));
                line("syscall");
            }
            else
                line("jal " + i.text);
            if (block)
                addImmediate("$sp", "$sp", block);
            if (i.dest >= 0)
            {
                move(d, "$v0");
                save(i.dest, d);
            }
            return;
        }
        if (i.op == "param")
        {
            // 第 5 个实参位于调用前的 $sp。当前 $fp 已向下移过整个栈帧，因此要先加 frame 才能读到它。
            int n = i.x.constant;
            if (n < 4)
                move(d, "$a" + num(n));
            else
                memory("lw", d, frame + (n - 4) * 4, "$fp");
        }
        else if (i.op == "copy")
            move(d, read(i.x, "$t0"));
        else if (i.op == "byte")
        {
            auto x = read(i.x, "$t0");
            line("andi " + d + "," + x + ",255");
        }
        else if (i.op == "frame")
            addImmediate(d, "$fp", i.x.constant);
        else if (i.op == "address")
            line("la " + d + "," + i.text);
        else if (i.op == "load" || i.op == "load8")
        {
            auto x = read(i.x, "$t0");
            line(std::string(i.op == "load" ? "lw " : "lbu ") + d + ",0(" + x + ")");
        }
        else
            arithmetic(i, d);
        save(i.dest, d);
    }

  public:
    // 先写数据段和入口跳转，再为每个函数布置栈帧，生成序言、指令主体与统一尾声。
    std::string emit(const Program &p)
    {
        out << "# SysY: three-address IR -> MIPS32 (MARS, delayed branches disabled)\n.data\n";
        out << (p.data.empty() ? "  .align 2\n__empty_data:\n  .word 0\n" : p.data);
        out << "\n.text\n.globl main\n  j main\n";
        for (const auto &f : p.functions)
        {
            localBytes = f.localBytes;
            int bytes = localBytes + 4 * f.registers;
            // 最后给旧 $fp 和 $ra 留两个字，再向上取整到 8 字节。$fp 在整个函数内固定，传参时移动 $sp 不影响局部寻址。
            frame = (bytes + 8 + 7) & ~7;
            end = "__epilogue_" + f.name;
            out << "\n" << f.name << ":\n";
            addImmediate("$sp", "$sp", -frame);
            memory("sw", "$ra", frame - 4, "$sp");
            memory("sw", "$fp", frame - 8, "$sp");
            move("$fp", "$sp");
            for (const auto &i : f.code)
                instruction(i);
            // 所有 return 先把值放到 $v0 再跳到这里，共用一次恢复现场的代码。main 在这里直接执行退出系统调用。
            out << end << ":\n";
            if (f.isMain)
            {
                line("li $v0,10");
                line("syscall");
            }
            else
            {
                memory("lw", "$ra", frame - 4, "$fp");
                memory("lw", "$t0", frame - 8, "$fp");
                addImmediate("$sp", "$fp", frame);
                move("$fp", "$t0");
                line("jr $ra");
            }
        }
        return out.str();
    }
};
} // 匿名命名空间
// 为本次翻译创建独立的汇编输出缓冲，并返回完整文本。
std::string emitMips(const Program &p)
{
    return Emitter().emit(p);
}
} // 命名空间 compiler::ir

// 把函数 IR 逐条翻译为 MIPS，同时决定虚拟寄存器的物理位置和各函数的栈帧布局。
#include "compiler/codegen/ir.h"
#include <algorithm>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

namespace compiler::ir
{
// 这两个分析函数定义在 ir.cpp，分别提供寄存器分配结果和一条指令读取的虚拟编号。
std::vector<int> allocate(const Function &f);
std::vector<int> uses(const Instruction &i);
namespace
{
class Emitter
{
    std::ostringstream out;
    std::vector<int> colors, slots;
    int frame = 0, reductionLabel = 0;
    std::string bypassSelf;
    struct Memo {
        int arity, selfCalls;
        std::string table, body;
    };
    bool optimized = false;
    std::string end, base;
    const std::map<std::string, int> sys = {{"get_int", 5}, {"get_char", 12}, {"get_string", 8},
                                             {"put_int", 1}, {"put_char", 11}, {"put_string", 4}};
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
    // 把分配器的颜色编号映射成实际寄存器；预留的临时寄存器供指令展开时使用。
    static std::string physical(int color)
    {
        if (color == 14) return "$v1";
        if (color < 8)
            return "$s" + num(color);
        return "$t" + num(color == 13 ? 9 : color - 5);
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
        if (colors[v.id] >= 0)
            return physical(colors[v.id]);
        memory("lw", scratch, slots[v.id], base);
        return scratch;
    }
    // 有颜色的结果直接写入分配的寄存器；溢出结果暂放 $t2，随后由 save 写回其固定栈槽。
    std::string destination(int d)
    {
        return d >= 0 && colors[d] >= 0 ? physical(colors[d]) : "$t2";
    }
    // 计算结果如分配在栈上，把寄存器 r 的内容写回该虚拟编号对应的槽。
    void save(int d, const std::string &r)
    {
        if (d >= 0 && colors[d] < 0)
            memory("sw", r, slots[d], base);
    }
    // 源、目的物理寄存器相同时可省去一次复制。
    void move(const std::string &d, const std::string &x)
    {
        if (d != x)
            line("move " + d + "," + x);
    }
    void readInto(const std::string &d, Value v)
    {
        if (optimized && v.id < 0 && v.constant)
            line("li " + d + "," + num(v.constant));
        else if (optimized && v.id >= 0 && colors[v.id] < 0)
            memory("lw", d, slots[v.id], base);
        else
            move(d, read(v, "$t0"));
    }
    // 若 n 是正的 2 的幂，返回对应移位位数；否则返回 -1，交给普通算术路径。
    static int powerOfTwo(int n)
    {
        if (n <= 0 || (static_cast<uint32_t>(n) & (static_cast<uint32_t>(n) - 1)))
            return -1;
        int k = 0;
        while (n > 1)
        {
            n >>= 1;
            ++k;
        }
        return k;
    }
    // 为正的常量除数计算有符号乘数和右移位数，以乘积高位近似缩放后的商。
    // 乘数的最高位为 1 时，有符号乘法少计了一个被除数，发射指令时要加回来。
    static std::pair<int32_t, int> reciprocal(int divisor)
    {
        const uint64_t half = uint64_t(1) << 31;
        const uint64_t d = static_cast<uint32_t>(divisor);
        const uint64_t boundary = half - 1 - half % d;
        uint64_t q1 = half / boundary, r1 = half - q1 * boundary;
        uint64_t q2 = half / d, r2 = half - q2 * d;
        uint64_t delta;
        int p = 31;
        do
        {
            ++p;
            q1 *= 2;
            r1 *= 2;
            if (r1 >= boundary)
            {
                ++q1;
                r1 -= boundary;
            }
            q2 *= 2;
            r2 *= 2;
            if (r2 >= d)
            {
                ++q2;
                r2 -= d;
            }
            delta = d - r2;
        } while (q1 < delta || (q1 == delta && r1 == 0));
        return {static_cast<int32_t>(static_cast<uint32_t>(q2 + 1)), p - 32};
    }
    // 先尝试右操作数为常量时的专用指令序列，再处理通用的双寄存器算术和比较。
    void arithmetic(const Instruction &i, const std::string &d)
    {
        auto x = read(i.x, "$t0");
        if (optimized && i.y.id < 0)
        {
            int c = i.y.constant, shift = powerOfTwo(c);
            if (i.op == "udivpow2")
            {
                line("srl " + d + "," + x + "," + num(shift));
                return;
            }
            if (i.op == "umodpow2")
            {
                if (c <= 65536)
                    line("andi " + d + "," + x + "," + num(c-1));
                else
                {
                    line("sll " + d + "," + x + "," + num(32-shift));
                    line("srl " + d + "," + d + "," + num(32-shift));
                }
                return;
            }
            if (i.op == "modnear")
            {
                auto done = ".Lmod" + num(reductionLabel++);
                move(d, x);
                if (i.text != "add")
                {
                    line("li $t1," + num(c));
                    line("slt $t0," + d + ",$t1");
                    auto skip = i.text == "both" ? done + ".low" : done;
                    line("bne $t0,$zero," + skip);
                    line("subu " + d + "," + d + ",$t1");
                    if (i.text == "both")
                    {
                        line("j " + done);
                        out << skip << ":\n";
                    }
                }
                if (i.text != "subtract")
                {
                    line("li $t1," + num(-c));
                    line("slt $t0,$t1," + d);
                    line("bne $t0,$zero," + done);
                    line("subu " + d + "," + d + ",$t1");
                }
                out << done << ":\n";
                return;
            }
            if (i.op == "lt" && c >= -32768 && c <= 32767)
            {
                line("slti " + d + "," + x + "," + num(c));
                return;
            }
            if (i.op == "add")
            {
                addImmediate(d, x, c);
                return;
            }
            if (i.op == "sub" && c != INT32_MIN)
            {
                addImmediate(d, x, -c);
                return;
            }
            if (i.op == "mul" && shift >= 0)
            {
                line("sll " + d + "," + x + "," + num(shift));
                return;
            }
            if ((i.op == "div" || i.op == "mod") && shift >= 0)
            {
                // 除以 2^k 时，负数先加 2^k−1，再算术右移 k 位，商就向零截断。例如 -7 / 4 得 -1。
                if (shift == 0)
                {
                    move(d, i.op == "div" ? x : "$zero");
                    return;
                }
                if (shift == 1)
                    line("srl $t1," + x + ",31");
                else
                {
                    line("sra $t1," + x + ",31");
                    line("srl $t1,$t1," + num(32 - shift));
                }
                line("addu $t2," + x + ",$t1");
                if (i.op == "div")
                {
                    line("sra " + d + ",$t2," + num(shift));
                    return;
                }
                if (c <= 65536)
                    line("andi $t2,$t2," + num(c-1));
                else
                {
                    line("sll $t2,$t2," + num(32-shift));
                    line("srl $t2,$t2," + num(32-shift));
                }
                line("subu " + d + ",$t2,$t1");
                return;
            }
            if ((i.op == "div" || i.op == "mod") && c > 1)
            {
                // 正的非二次幂常量除数用定点倒数替代：取有符号乘积高位，修正并移位得到商；余数由 x−商×c 得到。
                auto [magic, bits] = reciprocal(c);
                line("li $t1," + num(magic));
                line("mult " + x + ",$t1");
                line("mfhi $t2");
                if (magic < 0)
                    line("addu $t2,$t2," + x);
                if (bits)
                    line("sra $t2,$t2," + num(bits));
                line("srl $t1,$t2,31");
                line("addu $t2,$t2,$t1");
                if (i.op == "mod")
                {
                    line("li $t1," + num(c));
                    line("mult $t2,$t1");
                    line("mflo $t1");
                    line("subu " + d + "," + x + ",$t1");
                }
                else
                    move(d, "$t2");
                return;
            }
        }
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
        else
        {
            line("xor " + d + "," + x + "," + y);
            if (op == "eq")
                line("sltiu " + d + "," + d + ",1");
            else
                line("sltu " + d + ",$zero," + d);
        }
    }
    // 按操作码翻译一条 IR。跳转和存储直接结束，产生值的指令还要把结果交给分配的位置。
    void instruction(const Instruction &i)
    {
        auto d = destination(i.dest);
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
            readInto("$v0", i.x);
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
                if (a < 4)
                    readInto("$a" + num((int)a), i.args[a]);
                else
                    memory("sw", read(i.args[a], "$t0"), (int)(a - 4) * 4, "$sp");
            }
            auto found = sys.find(i.text);
            if (found != sys.end())
            {
                line("li $v0," + num(found->second));
                line("syscall");
            }
            else
                line("jal " + (i.text == bypassSelf ? i.text + ".body" : i.text));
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
                memory("lw", d, frame + (n - 4) * 4, base);
        }
        else if (i.op == "copy")
            readInto(d, i.x);
        else if (i.op == "byte")
        {
            auto x = read(i.x, "$t0");
            line("andi " + d + "," + x + ",255");
        }
        else if (i.op == "frame")
            addImmediate(d, base, i.x.constant);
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

    // Cache completed scalar calls. Full keys and a valid bit make collisions
    // harmless. Stack-resident miss keys survive recursive replacement.
    void memoEntry(const Memo &m)
    {
        line("srl $t0,$a0,16");
        line("xor $t0,$t0,$a0");
        if (m.arity == 2)
        {
            line("sll $t1,$t0,5");
            line("addu $t0,$t0,$t1");
            line("srl $t1,$a1,16");
            line("xor $t0,$t0,$t1");
            line("xor $t0,$t0,$a1");
        }
        line("andi $t0,$t0,255");
        line("sll $t0,$t0,4");
        line("la $t1," + m.table);
        line("addu $t0,$t0,$t1");
        auto miss = m.table + ".miss";
        line("lw $t1,0($t0)");
        line("beq $t1,$zero," + miss);
        for (int a = 0; a < m.arity; ++a)
        {
            memory("lw", "$t1", 4 + 4*a, "$t0");
            line("bne $t1,$a" + num(a) + "," + miss);
        }
        line("lw $v0,12($t0)");
        line("jr $ra");
        out << miss << ":\n";
        addImmediate("$sp", "$sp", -16);
        memory("sw", "$ra", 0, "$sp");
        memory("sw", "$t0", 4, "$sp");
        for (int a = 0; a < m.arity; ++a)
            memory("sw", "$a"+num(a), 8+4*a, "$sp");
        line("jal " + m.body);
        memory("lw", "$t0", 4, "$sp");
        for (int a = 0; a < m.arity; ++a)
        {
            memory("lw", "$t1", 8+4*a, "$sp");
            memory("sw", "$t1", 4+4*a, "$t0");
        }
        line("li $t1,1");
        memory("sw", "$t1", 0, "$t0");
        memory("sw", "$v0", 12, "$t0");
        memory("lw", "$ra", 0, "$sp");
        addImmediate("$sp", "$sp", 16);
        line("jr $ra");
        out << m.body << ":\n";
    }

  public:
    // 先写数据段和入口跳转，再为每个函数布置栈帧，生成序言、指令主体与统一尾声。
    std::string emit(const Program &p, bool optimize)
    {
        optimized = optimize;
        out << "# SysY: three-address IR -> MIPS32 (MARS, delayed branches disabled)\n.data\n";
        out << (p.data.empty() ? "  .align 2\n__empty_data:\n  .word 0\n" : p.data);
        std::map<std::string, Memo> memo;
        if (optimize)
        {
            auto pure = pureFunctions(p);
            for (const auto &f : p.functions)
            {
                if (!pure.count(f.name)) continue;
                int arity = 0, self = 0;
                for (const auto &i : f.code)
                {
                    if (i.op == "param") arity = std::max(arity, i.x.constant + 1);
                    if (i.op == "call" && i.text == f.name) ++self;
                }
                if (!self || arity < 1 || arity > 2 || memo.size() >= 16) continue;
                Memo m{arity, self, f.name + ".memo", f.name + ".body"};
                memo.emplace(f.name, m);
                out << "  .align 2\n" << m.table << ":\n  .space 4096\n";
            }
        }
        out << "\n.text\n.globl main\n  j main\n";
        for (const auto &f : p.functions)
        {
            colors = optimize ? allocate(f) : std::vector<int>(f.registers, -1);
            slots.assign(f.registers, -1);
            // 从 $fp 的低偏移向高偏移依次安排局部对象、溢出槽和需要保存的 $s 寄存器。
            // 局部对象的偏移已写进 frame 指令，因此后续区域从 localBytes 之后开始分配。
            int bytes = f.localBytes;
            std::set<int> active;
            for (const auto &i : f.code)
            {
                if (i.dest >= 0)
                    active.insert(i.dest);
                for (int r : uses(i))
                    active.insert(r);
            }
            for (int r : active)
                if (colors[r] < 0)
                {
                    slots[r] = bytes;
                    bytes += 4;
                }
            std::set<int> saved;
            if (!f.isMain)
                for (int c : colors)
                    if (c >= 0 && c < 8)
                        saved.insert(c);
            std::map<int, int> saveSlots;
            for (int c : saved)
            {
                saveSlots[c] = bytes;
                bytes += 4;
            }
            // A stable stack pointer can address the whole frame directly.
            bool saveFp = !optimize, saveRa = !optimize;
            for (const auto &i : f.code)
                if (i.op == "call")
                {
                    saveFp |= i.args.size() > 4;
                    saveRa |= !f.isMain && !sys.count(i.text);
                }
            base = saveFp ? "$fp" : "$sp";
            int raOffset = bytes, fpOffset = bytes + (saveRa ? 4 : 0);
            frame = (fpOffset + (saveFp ? 4 : 0) + 7) & ~7;
            end = "__epilogue_" + f.name;
            out << "\n" << f.name << ":\n";
            bypassSelf.clear();
            if (auto it = memo.find(f.name); it != memo.end())
            {
                memoEntry(it->second);
                // A single recursive edge often visits distinct keys. Cache at
                // external entries; multiple recursive edges benefit within the tree.
                if (it->second.selfCalls == 1) bypassSelf = f.name;
            }
            if (frame)
                addImmediate("$sp", "$sp", -frame);
            if (saveRa)
                memory("sw", "$ra", raOffset, "$sp");
            if (saveFp)
            {
                memory("sw", "$fp", fpOffset, "$sp");
                move("$fp", "$sp");
            }
            for (auto [c, offset] : saveSlots)
                memory("sw", physical(c), offset, base);
            std::vector<int> reads(f.registers);
            for (const auto &i : f.code)
                for (int r : uses(i))
                    ++reads[r];
            for (size_t k = 0; k < f.code.size(); ++k)
            {
                const auto &i = f.code[k];
                if (optimize && k + 1 < f.code.size() && i.dest >= 0 && reads[i.dest] == 1)
                {
                    const auto &next = f.code[k + 1];
                    if ((i.op == "eq" || i.op == "ne") && next.x.id == i.dest &&
                        (next.op == "bz" || next.op == "bnz"))
                    {
                        auto x = read(i.x, "$t0"), y = read(i.y, "$t1");
                        bool equal = (i.op == "eq") == (next.op == "bnz");
                        line(std::string(equal ? "beq " : "bne ") + x + "," + y + "," + next.text);
                        ++k;
                        continue;
                    }
                    bool load = next.op == "load" || next.op == "load8";
                    bool store = next.op == "store" || next.op == "store8";
                    if ((load || store) && next.x.id == i.dest &&
                        (i.op == "frame" || (i.op == "add" && i.y.id < 0)))
                    {
                        auto addr = i.op == "frame" ? base : read(i.x, "$t0");
                        int offset = i.op == "frame" ? i.x.constant : i.y.constant;
                        auto r = load ? destination(next.dest) : read(next.y, "$t1");
                        memory(load ? (next.op == "load" ? "lw" : "lbu") :
                                      (next.op == "store" ? "sw" : "sb"), r, offset, addr);
                        if (load)
                            save(next.dest, r);
                        ++k;
                        continue;
                    }
                }
                if (optimize && i.op == "return" && k + 1 == f.code.size())
                {
                    if (!f.isMain)
                        readInto("$v0", i.x);
                }
                else
                    instruction(i);
            }
            out << end << ":\n";
            if (f.isMain)
            {
                line("li $v0,10");
                line("syscall");
            }
            else
            {
                for (auto [c, offset] : saveSlots)
                    memory("lw", physical(c), offset, base);
                if (saveRa)
                    memory("lw", "$ra", raOffset, base);
                if (saveFp)
                    memory("lw", "$fp", fpOffset, "$sp");
                if (frame)
                    addImmediate("$sp", "$sp", frame);
                line("jr $ra");
            }
        }
        return out.str();
    }
};
} // 匿名命名空间
// 为本次翻译创建独立的汇编输出缓冲，并返回完整文本。
std::string emitMips(const Program &p, bool allocateRegisters)
{
    return Emitter().emit(p, allocateRegisters);
}
} // 命名空间 compiler::ir

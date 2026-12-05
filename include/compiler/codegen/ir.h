#pragma once

#include <cstdint>
#include <string>
#include <set>
#include <map>
#include <vector>

namespace compiler::ir
{
// 操作数可以是有符号 32 位立即数，也可以引用当前函数的虚拟寄存器。
// 局部标量对应的寄存器可以反复写入，表达式的临时寄存器通常只定义一次。
// id < 0 时读 constant，否则 id 是当前函数的虚拟寄存器编号。imm 只保留低 32 位。
struct Value
{
    int id = -1;
    int32_t constant = 0;
    // 由较宽的计算结果构造立即数，按 IR 的字宽截取低位。
    static Value imm(int64_t n)
    {
        return {-1, static_cast<int32_t>(static_cast<uint32_t>(n))};
    }
    // 构造对已有虚拟编号 n 的引用；编号由 Function 分配。
    static Value reg(int n)
    {
        return {n, 0};
    }
};
// 字段的含义由 op 决定。以 a[i] = v 为例，store 的 x 是算好的地址，y 是 v，dest 为 -1。
// 算术指令将 x、y 的结果写入 dest；call 则用 text 指定函数名，用 args 顺序保存所有实参。
struct Instruction
{
    std::string op;
    int dest = -1;
    Value x, y;
    std::string text;
    std::vector<Value> args;
};
// code 按生成顺序存放指令，分支通过标签改变执行顺序。names 与寄存器编号一一对应。
// localBytes 只统计前端生成 IR 时预留的局部存储，完整栈帧由汇编后端计算。
struct Function
{
    std::string name;
    bool isMain = false;
    int registers = 0;
    int localBytes = 0;
    std::vector<std::string> names;
    std::vector<Instruction> code;
    // 分配一个虚拟编号，并为该编号登记源码名字；匿名临时结果使用空名。
    int newRegister(const std::string &name = "");
};
// 整个编译单元的 IR，由数据段正文和各函数的指令序列组成。
struct Program
{
    std::string data;
    std::vector<Function> functions;
    std::map<std::string, int32_t> scalarInitializers;
};
// 将所有函数的 IR 格式化为供人阅读的文本。
std::string format(const Program &program);
// 对各函数原地执行传播、化简和死代码删除。
void optimize(Program &program);
std::set<std::string> pureFunctions(const Program &program);
// 把程序翻译为 MIPS 汇编；开关控制寄存器分配及常量算术的指令选择。
std::string emitMips(const Program &program, bool allocateRegisters);
} // 命名空间 compiler::ir

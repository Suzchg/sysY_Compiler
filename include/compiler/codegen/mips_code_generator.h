#pragma once

#include <memory>
#include <string>

namespace compiler
{

namespace ast
{
struct CompUnit;
}

// SysY -> MIPS 代码生成器。
// 输入语义分析通过后的语法树，输出可直接在 MARS / SPIM 上运行的 MIPS 汇编。
// 运行时输入从标准输入读取（对应测试时的 input.txt），输出写到标准输出。
//
// 生成流程依次为 AST、三地址 IR、可选优化和 MIPS 汇编。
// 前四个参数用 $a0 至 $a3，其余参数压栈；跨调用的值保存在栈上或被调用者保存寄存器中。
//
// 生成器内部状态全部放在 Impl 中（pimpl），头文件不暴露 AST/容器的
// 实现细节，因此可以安全地移动，但不能拷贝。
class MipsCodeGenerator
{
  public:
    // 构造后即可调用 generate；每次生成时建立本次编译所需的内部状态。
    MipsCodeGenerator();
    ~MipsCodeGenerator();

    // 只保留移动语义：Impl 内含输出缓冲和符号表，复制没有意义。
    MipsCodeGenerator(MipsCodeGenerator &&) noexcept;
    MipsCodeGenerator &operator=(MipsCodeGenerator &&) noexcept;

    MipsCodeGenerator(const MipsCodeGenerator &) = delete;
    MipsCodeGenerator &operator=(const MipsCodeGenerator &) = delete;

    // 生成整个编译单元的 MIPS 汇编文本（.data + .text）。
    // 不做错误检查：调用方应保证 unit 已通过语义分析。
    std::string generate(const ast::CompUnit &unit);

    // 同一个开关控制 IR 优化、物理寄存器分配以及汇编阶段的常量算术优化。
    void setOptimizationEnabled(bool enabled)
    {
        optimize_ = enabled;
    }
    // 两个快照均由最近一次 generate 填充，可按函数对照同一段源码在优化前后的 IR。
    const std::string &irBeforeOptimization() const
    {
        return before_;
    }
    // 读取最近一次生成的优化后快照；关闭优化时，它与优化前快照相同。
    const std::string &irAfterOptimization() const
    {
        return after_;
    }

  private:
    class Impl;
    std::unique_ptr<Impl> impl_;
    bool optimize_ = true;
    std::string before_, after_;
};

} // 命名空间 compiler

# SysY 编译器 · 考试版

收到新文法后，从[上机增量开发指南](docs/上机增量开发.md)开始。指南按题型列出修改点，并推演两道从 Token 到 MIPS 的例题。

## 构建与运行

在仓库根目录执行（Windows、MinGW、C++17）：

```powershell
cmake -S . -B build/exam -G "MinGW Makefiles"
cmake --build build/exam -j
.\build\exam\Compiler.exe
```

`Compiler` 默认从**运行时的当前目录**读取 `testfile.txt`，也接受一个源文件路径。通过词法、语法、语义检查后写出 `mips.txt` 和 `symbol.txt`。发现源程序错误时写出 `error.txt` 并提前结束。程序只写当次需要的文件，之前运行产生的文件可能仍在目录中。

| 选项 | 作用 |
| --- | --- |
| `-O0` | 直接将原始 IR 翻译为 MIPS |
| `-O1`、`-O2` 或默认 | 启用同一套基本 IR 优化，包括局部常量传播、常量折叠和代数化简 |
| `--dump-ir exam` | 额外写出 `exam.before.ir.txt`、`exam.after.ir.txt` |
| `-q`、`--no-symbol` | 跳过符号表输出 |

入口在 `src/driver/semantic_main.cpp`。代码生成按 AST → 三地址 IR → MIPS32（MARS，关闭延迟分支）执行。每个虚拟寄存器在当前函数栈帧内有固定位置，跨函数调用的值也保存在栈上。

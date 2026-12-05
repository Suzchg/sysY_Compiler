# Compiler

一个按阶段拆分的小型编译器。包含词法分析、语法分析、语义分析和 MIPS 目标代码生成，各阶段都可以单独运行、单独对答案。

## 目录结构

```
compiler/
├── CMakeLists.txt
├── config.json
├── include/compiler/
│   ├── ast/              语法树节点定义
│   ├── common/           Token、ErrorSink、文件读取
│   ├── lexer/            词法分析器接口
│   ├── parser/           语法分析器接口
│   ├── semantic/         符号表与语义分析器接口
│   └── codegen/          MIPS 代码生成器接口
├── src/
│   ├── common/           公共模块实现
│   ├── lexer/            源程序 -> 单词序列
│   ├── parser/           单词序列 -> parser.txt 文本 + 语法树
│   ├── semantic/         语法树 -> 符号表 + 语义错误
│   ├── codegen/          语法树 -> 三地址 IR -> 优化 -> MIPS
│   └── driver/           各阶段可执行程序的 main
└── script/               输出比较测试脚本（不属于编译器本体）
```

依赖方向：

```
driver/lexer    ->  Lexer                     ->  ErrorSink
driver/parser   ->  Lexer + Parser            ->  ErrorSink
driver/semantic ->  Lexer + Parser + Analyzer + CodeGenerator ->  ErrorSink
```

`Lexer`、`Parser`、`SemanticAnalyzer` 都不接触文件系统，也不知道对方的存在；读写文件只发生在 `src/driver/` 里。因此后续新增的代码生成可以像现有模块一样通过公开接口接入，不会影响已有模块。

当前 CMake 入口为 `Compiler.exe`。generator 内部已使用三地址中间码，默认开启优化，
可用 `-O0` 关闭，或用 `-O2 --dump-ir 前缀` 导出优化前后 IR；默认输入输出文件不变。
实现说明及回归运行方法见 [中间码与优化](docs/07-中间码与优化.md)。

## 构建

```bash
cmake -S . -B build -G "MinGW Makefiles"
cmake --build build -j
```

生成：

- `build/lexer.exe`
- `build/parser.exe`
- `build/semantic.exe`
- `build/script/compare_lexer.exe`
- `build/script/compare_parser.exe`

## 运行

程序按相对路径读写，工作目录必须是 `build/`：

```bash
cd build
./lexer.exe      # 读 testfile.txt -> lexer.txt（无错误）或 error.txt
./parser.exe     # 读 testfile.txt -> parser.txt（无错误）或 error.txt
./semantic.exe   # 读 testfile.txt -> symbol.txt + mips.txt（无错误）或 error.txt
```

也可以显式指定输入文件，例如 `./semantic.exe some_input.txt`，输出文件名保持不变。

### 输出约定（与拆分前一致）

| 程序 | 无错误 | 有错误 |
| --- | --- | --- |
| `lexer` | 写 `lexer.txt`；`error.txt` 为空文件 | 写 `error.txt`；`lexer.txt` 为空文件 |
| `parser` | 写 `parser.txt` | 写 `error.txt`（不创建 `parser.txt`） |
| `semantic` | 写 `symbol.txt` 和 `mips.txt` | 写 `error.txt`（不创建 `symbol.txt` / `mips.txt`） |

## 语义分析

`semantic.exe` 命令行选项：

```bash
./semantic.exe                 # 默认输出 symbol.txt
./semantic.exe -S              # 同上
./semantic.exe -q              # 关闭符号表输出
./semantic.exe --no-symbol     # 同上
./semantic.exe -h              # 帮助
```

### symbol.txt

无任何错误时生成，每行三列，以单个空格分隔：

```
作用域序号 名字 类型名称
```

- 作用域序号从全局作用域 1 开始，按程序中进入作用域的先后单调递增；函数体、普通 `{}` 块各占一个作用域，`switch` 的语句体不单独占一个作用域。
- 同一作用域内按声明顺序输出；函数参数与函数体顶层局部变量同属函数的作用域。
- `main` 与内置函数 `get_int` / `get_char` / `put_int` / `put_char` / `get_string` / `put_string` 不输出。
- 类型名称：`Int` / `ConstInt` / `StaticInt`、`IntArray` / `ConstIntArray` / `StaticIntArray`、char 对应 `Char` / `ConstChar` / `StaticChar`、`CharArray` / `ConstCharArray` / `StaticCharArray`、函数 `IntFunc` / `CharFunc` / `VoidFunc`。

### error.txt

出现词法、语法或语义错误时生成，每行 `行号 错误类别码`，按行号升序排列；同一行有多个错误时全部保留。类别码覆盖 `a`–`n`：

| 码 | 含义 |
| --- | --- |
| a | 非法符号（孤立 `&` / `\|`） |
| b | 名字重定义 |
| c | 未定义的名字 |
| d | 函数参数个数不匹配 |
| e | 类型不匹配 |
| f | 无返回值函数中出现带值的 return，或有返回值函数中出现裸 return |
| g | 有返回值的函数末尾缺少带值的 return |
| h | 给常量赋值 |
| i/j/k | 缺少分号 / 右小括号 / 右中括号 |
| l | printf 格式字符与表达式个数不匹配 |
| m | 非循环块中使用 break/continue |
| n | switch 中 case 值重复或出现多个 default |

显式开关关闭符号表输出后，错误检查与 `error.txt` 的生成不受影响。

## 代码生成

语义分析没有错误时，`semantic.exe`（构建产物名 `Compiler`）会额外生成 `mips.txt`，语法为 MARS / SPIM 可接受的 MIPS 汇编：

```bash
cd build
./Compiler.exe                 # 读 testfile.txt，写 symbol.txt 和 mips.txt
java -jar Mars.jar mips.txt < input.txt
```

- 目标代码使用 MARS 的系统调用：`get_int`/`put_int`/`get_char`/`put_char`/`get_string`/`put_string` 分别对应 syscall 5/1/12/11/8/4，`printf` 按格式串拆成多次 syscall 输出。
- 函数调用遵循 MIPS o32 调用约定：前 4 个参数放 `$a0`–`$a3`，其余参数由调用者压栈。
- `int` 按 32 位处理；`char` 按无符号 8 位存储，运算结果按 256 取模回绕。
- 全局对象、函数内 `static` 对象和字符串常量在 `.data` 中分配。优化模式优先把局部标量和形参分配到寄存器，局部数组和溢出值使用栈帧。
- 已支持全局/局部数组、字符串初始化、`switch` 贯穿语义、`break`/`continue`、短路求值、递归和显式类型转换。

## 竞速作业

默认开启优化，编译入口读取当前目录的 `testfile.txt` 并写入 `mips.txt`。使用 `-O0` 生成未优化汇编，使用 `-O2` 显式开启优化。`--dump-ir test` 同时写出 `test.before.ir.txt` 和当前优化级别的 `test.after.ir.txt`。

在项目根目录执行以下命令，可以用两个优化级别编译公开程序，将两份 IR 和两份 MIPS 打包到 `build/testfile14.zip`。最后一个参数决定 ZIP 文件名和四个条目的前缀，提交前可替换成包含学号、姓名的完整前缀。

```powershell
cmake --build build
python script/package_codegen.py tests/cases/fft.sy testfile14
```

使用课程版 MARS 运行差分测试并查看 FinalCycles。可选参数 `--baseline` 接受修改前的编译器路径。卷积用例使用直接卷积计算期望结果，常量除法用例覆盖正负操作数和 32 位整数边界。

```powershell
python tests/run_codegen.py --mars D:/Download/mars-2026-BUAA.jar
```

## 测试脚本

`script/` 下两个比较程序不依赖编译器核心库，可单独使用：

```bash
cd build/script

# 默认比较 ../lexer.txt 与 ../answers.txt
./compare_lexer.exe

# 默认比较 ../parser.txt 与 ../answer.txt
./compare_parser.exe

# 或显式指定两个文件
./compare_lexer.exe path/to/actual.txt path/to/expected.txt
./compare_parser.exe path/to/actual.txt path/to/expected.txt
```

`compare_lexer` 输出 `true` / `false`；`compare_parser` 在内容不一致时会打印第一处差异的行号与两侧内容。

## 后续扩展

1. 代码生成入口是 `MipsCodeGenerator::generate(const ast::CompUnit&)`，可以在此基础上增加寄存器分配、常量折叠、窥孔优化等。
2. 需要新的命令行入口时，在 `src/driver/` 新增一个 `main.cpp` 并链接 `compiler_core` 即可。
